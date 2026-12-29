#include "net.h"
#include "config.h"
#include "log.h"
#include "uart.h"
#include "telemetry.h"

#include <ESP8266WiFi.h>
#include <WiFiClient.h>

#include <ESP8266WebServer.h>
#include <LittleFS.h>
extern "C" {
#include <user_interface.h>
}

static ESP8266WebServer portal(80);
static uint32_t attemptAt, retryAt, trialAt;
static bool attempting, ap, wasConnected, trial;
static AppConfig candidate;
static char apKey[17];
static String token;
static const IPAddress portalIP(192,168,4,1);

static void generateKey(char *key) {
    for (unsigned i=0; i<16; ++i) key[i]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[os_random() & 31];
    key[16]=0;
}
static void beginAttempt(const AppConfig& cfg) {
    attempting=true;
    attemptAt=millis();
    WiFi.disconnect(false);
    if (cfg.ssid[0]) WiFi.begin(cfg.ssid,cfg.pass);
}
static bool localRequest() {
    return ap && portal.client().localIP()==portalIP && portal.hostHeader()=="192.168.4.1";
}
static void portalInit() {
#if __has_include("station_local.h")
#include "station_local.h"
    // A personal image seeds Wi-Fi once, preserving later changes from the portal.
    if (!LittleFS.exists("/seed-1229")) {
        AppConfig initial=g_config;
        strcpy(initial.ssid, STATION_SSID);
        strcpy(initial.pass, STATION_PASS);
        if (Config_Save(initial)) {
            g_config=initial;
            File mark=LittleFS.open("/seed-1229","w");
            if (mark) mark.close();
        }
    }
    strcpy(apKey, STATION_SETUP_KEY);
#else
    File f=LittleFS.open("/ap.key","r");
    if (!f || f.readBytes(apKey,16)!=16) {
        f.close();
        generateKey(apKey);
        f=LittleFS.open("/ap.key","w");
        if (f) f.write((const uint8_t*)apKey,16);
    }
    f.close();
#endif
    portal.on("/", HTTP_GET, [](){
        if (!localRequest()) { portal.send(403); return; }
        portal.sendHeader("Cache-Control","no-store");
        String page=F(R"HTML(<!doctype html><html lang="ru"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Водяная станция</title><style>body{background:#102336;color:#eef;font:16px system-ui;margin:9vh auto;padding:18px;max-width:390px}form{background:#1b344c;padding:22px;border-radius:20px}input,button{box-sizing:border-box;width:100%;margin:7px 0 18px;font:inherit;padding:12px;border:0;border-radius:9px}button{background:#59ddcb;color:#102336;font-weight:700}</style><h2>Водяная станция</h2><p>Подключение к Wi-Fi 2,4 ГГц</p><form method="post" action="/save"><label>Название сети<input name="ssid" required maxlength="32"></label><label>Пароль<input type="password" name="pass" autocomplete="new-password" minlength="8" maxlength="63" required></label><button>Проверить и сохранить</button>Прежняя сеть сохранится, если подключение не удастся.<input type="hidden" name="token" value=")HTML");
        page+=token; page+=F("\"></form></html>");
        portal.send(200,"text/html; charset=utf-8",page);
    });
    portal.on("/save",HTTP_POST,[](){
        if (!localRequest() || portal.arg("token")!=token) { portal.send(403); return; }
        String ssid=portal.arg("ssid"), pass=portal.arg("pass");
        if (!ssid.length() || ssid.length()>32 || pass.length()<8 || pass.length()>63 ||
            strlen(ssid.c_str())!=ssid.length() || strlen(pass.c_str())!=pass.length()) {
            portal.send(400,"text/plain; charset=utf-8","Проверьте длину имени сети и пароля.");return;
        }
        candidate=g_config;
        ssid.toCharArray(candidate.ssid,sizeof(candidate.ssid));
        pass.toCharArray(candidate.pass,sizeof(candidate.pass));
        portal.send(200,"text/html; charset=utf-8","<meta name=viewport content='width=device-width'>Проверка сети до 15 секунд. При успехе точка доступа отключится. <a href='/'>Повторить</a>");
        trial=true;trialAt=millis();attempting=false;
    });
}
static void startPortal() {
    if (ap) return;
    WiFi.mode(WIFI_AP_STA);
    char name[32],nonce[17];
    snprintf(name,sizeof(name),"Water-%06X",ESP.getChipId());
    generateKey(nonce);token=nonce;
    if (!WiFi.softAP(name,apKey,1,false,2)) return;
    ap=true;portal.begin();
    Serial.printf("AP %s 192.168.4.1\n",name);
}
static void wifiTick() {
    if (ap) portal.handleClient();
    uint32_t now=millis();
    if (trial && !attempting) {
        if (now-trialAt>=400) beginAttempt(candidate);
        return;
    }
    if (WiFi.status()==WL_CONNECTED && (!trial || WiFi.SSID()==candidate.ssid)) {
        if (trial && !Config_Save(candidate)) {
            trial=false;attempting=false;WiFi.disconnect(false);retryAt=now;return;
        }
        if (trial) g_config=candidate;
        if (!wasConnected) Serial.println(String("STA ")+WiFi.localIP().toString());
        wasConnected=true; attempting=trial=false;
        if (ap) { portal.stop();WiFi.softAPdisconnect(true);WiFi.mode(WIFI_STA);ap=false; }
        return;
    }
    if (wasConnected) { wasConnected=false;beginAttempt(g_config);return; }
    if (attempting && now-attemptAt>=15000UL) {
        WiFi.disconnect(false);attempting=trial=false;retryAt=attemptAt;startPortal();
    } else if (!attempting && !ap) startPortal();
    else if (!attempting && now-retryAt>=240000UL) beginAttempt(g_config);
}
void Net_PrintAPKey() { Serial.printf("SETUP %s\n",apKey); }

static WiFiClient s_client;
static uint32_t s_last_retry = 0;
static bool s_connected_event = false;
static bool s_online = false;
static String s_rx_line;

static bool connect_tcp(void)
{
    s_client.stop();
    s_client.setNoDelay(true);
    s_client.setTimeout(3000);

    IPAddress ip;
    if (!ip.fromString(g_config.host)) {
        if (!WiFi.hostByName(g_config.host, ip)) return false;
    }

    if (!s_client.connect(ip, g_config.port)) return false;
    s_client.setNoDelay(true);
    return true;
}

static void send_hello(void)
{
    String line = "{\"type\":\"hello\",\"dev\":\"";
    line += g_config.device;
    line += "\",\"fw\":\"2.0\",\"proto\":2}";
    Net_SendLine(line);

    if (g_config_valid) {
        String cfg;
        Telemetry_ConfigJson(cfg);
        Net_SendLine(cfg);
    }
}

void Net_Init(void)
{
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    portalInit();
    beginAttempt(g_config);
    s_last_retry = millis() - 5000u;
}

void Net_Loop(void)
{
    wifiTick();
    if (s_online && s_client.connected() && WiFi.status() == WL_CONNECTED) return;
    if (s_online) {
        s_online = false;
        s_client.stop();
        s_rx_line = "";
        Log_Add("warning", "Связь с espapi потеряна");
    }
    if (millis() - s_last_retry < 5000u) return;
    s_last_retry = millis();
    if (WiFi.status() == WL_CONNECTED && !trial && connect_tcp()) {
        s_online = s_connected_event = true;
        send_hello();
        UART_RequestConfig();
        UART_RequestState();
        Log_Add("info", "Связь с espapi восстановлена");
    }
}

bool Net_IsOnline(void) { return s_online && s_client.connected(); }

bool Net_ConsumeConnected(void)
{
    bool v = s_connected_event;
    s_connected_event = false;
    return v;
}

bool Net_SendLine(const String &line)
{
    if (!s_client.connected()) return false;
    if (s_client.print(line) != line.length() || s_client.print('\n') != 1) {
        s_client.stop();
        return false;
    }
    return true;
}

bool Net_PollLine(String &line)
{
    while (s_client.available()) {
        char c = (char)s_client.read();
        if (c == '\r') continue;
        if (c == '\n') {
            line = s_rx_line;
            s_rx_line = "";
            return line.length() > 0;
        }
        s_rx_line += c;
        if (s_rx_line.length() > 1024) s_rx_line = "";
    }
    return false;
}
