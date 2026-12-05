#include "net.h"
#include "config.h"
#include "log.h"
#include "uart.h"
#include "telemetry.h"
#include "ap_server.h"

#include <ESP8266WiFi.h>
#include <WiFiClient.h>

static WiFiClient s_client;
static NetState   s_state = NET_BOOT;
static uint32_t   s_deadline = 0;
static uint32_t   s_last_retry = 0;
static uint32_t   s_ap_check_ms = 0;
static uint32_t   s_ap_last_tcp = 0;
static bool       s_connected_event = false;
static String     s_rx_line;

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

static void go_online(void)
{
    s_state = NET_ONLINE;
    s_connected_event = true;
    send_hello();
    UART_RequestConfig();
    UART_RequestState();
    Log_Add("info", "Связь с espapi восстановлена");
}

static void enter_ap(void)
{
    s_client.stop();
    WiFi.disconnect();
    WiFi.mode(WIFI_AP);
    WiFi.softAP("Water Station", "WaterStation");
    AP_Start();
    s_state = NET_AP;
    s_ap_check_ms = millis();
    s_ap_last_tcp = millis();
    Log_Add("warning", "Связь с espapi потеряна, включён AP-режим");
    Serial.println("net: AP fallback enabled");
}

static void start_sta(uint32_t timeout_ms)
{
    s_client.stop();
    WiFi.mode(WIFI_STA);
    WiFi.begin(g_config.ssid, g_config.pass);
    s_state = NET_STA_WIFI;
    s_deadline = millis() + timeout_ms;
    s_last_retry = millis();
}

static void start_tcp(uint32_t timeout_ms)
{
    s_state = NET_STA_TCP;
    s_deadline = millis() + timeout_ms;
    s_last_retry = 0;
}

static void leave_ap_and_online(void)
{
    AP_Stop();
    WiFi.mode(WIFI_STA);
    s_state = NET_ONLINE;
    s_connected_event = true;
    send_hello();
    UART_RequestConfig();
    UART_RequestState();
    Log_Add("info", "Связь с espapi восстановлена, AP-режим выключен");
    Serial.println("net: router/site available, leaving AP");
}

void Net_Init(void)
{
    WiFi.persistent(false);
    WiFi.setAutoReconnect(true);
    s_client.setNoDelay(true);

    if (g_config.ssid[0] == '\0') {
        enter_ap();
    } else {
        start_sta(30000);
    }
}

void Net_Loop(void)
{
    switch (s_state) {
    case NET_BOOT:
        break;

    case NET_STA_WIFI:
        if (WiFi.status() == WL_CONNECTED) {
            start_tcp(30000);
        } else if ((int32_t)(millis() - s_deadline) >= 0) {
            enter_ap();
        }
        break;

    case NET_STA_TCP:
        if (s_client.connected()) {
            go_online();
        } else if ((int32_t)(millis() - s_deadline) >= 0) {
            enter_ap();
        } else if ((millis() - s_last_retry) >= 2000u) {
            s_last_retry = millis();
            if (connect_tcp()) go_online();
        }
        break;

    case NET_ONLINE:
        if (WiFi.status() != WL_CONNECTED || !s_client.connected()) {
            s_client.stop();
            s_state = NET_RECONNECT;
            s_deadline = millis() + 120000u;   /* 2 minutes */
            s_last_retry = 0;
            Log_Add("warning", "Связь с espapi потеряна");
            Serial.println("net: link lost, reconnecting");
        }
        break;

    case NET_RECONNECT:
        if ((int32_t)(millis() - s_deadline) >= 0) {
            enter_ap();
            break;
        }
        if ((millis() - s_last_retry) >= 5000u) {
            s_last_retry = millis();
            if (WiFi.status() != WL_CONNECTED) {
                WiFi.reconnect();
            } else if (!s_client.connected()) {
                if (connect_tcp()) go_online();
            }
        }
        break;

    case NET_AP:
        /* Keep the AP alive but every 60 s check WiFi + router/site. */
        if ((millis() - s_ap_check_ms) >= 60000u) {
            s_ap_check_ms = millis();
            if (g_config.ssid[0] == '\0') break;

            WiFi.mode(WIFI_AP_STA);
            if (WiFi.status() != WL_CONNECTED) {
                WiFi.begin(g_config.ssid, g_config.pass);
            }
        }

        if (WiFi.status() == WL_CONNECTED && !s_client.connected() &&
            (millis() - s_ap_last_tcp) >= 10000u) {
            s_ap_last_tcp = millis();
            if (connect_tcp()) {
                leave_ap_and_online();
            }
        }
        break;

    default:
        break;
    }
}

bool Net_IsOnline(void)
{
    return s_state == NET_ONLINE && s_client.connected();
}

bool Net_IsAp(void)
{
    return s_state == NET_AP;
}

bool Net_ConsumeConnected(void)
{
    bool v = s_connected_event;
    s_connected_event = false;
    return v;
}

bool Net_SendLine(const String &line)
{
    if (!s_client.connected()) return false;
    s_client.print(line);
    s_client.print('\n');
    s_client.flush();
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

void Net_StatusJson(String &out)
{
    out = "{\"state\":\"";
    switch (s_state) {
    case NET_STA_WIFI: out += "wifi"; break;
    case NET_STA_TCP:  out += "tcp"; break;
    case NET_ONLINE:   out += "online"; break;
    case NET_RECONNECT:out += "reconnect"; break;
    case NET_AP:       out += "ap"; break;
    default:           out += "boot"; break;
    }
    out += "\",\"wifi\":";
    out += (WiFi.status() == WL_CONNECTED ? "true" : "false");
    out += ",\"tcp\":";
    out += (s_client.connected() ? "true" : "false");
    out += ",\"ap\":";
    out += (s_state == NET_AP ? "true" : "false");
    out += ",\"ip\":\"";
    out += WiFi.localIP().toString();
    out += "\",\"rssi\":";
    out += String(WiFi.RSSI());
    out += ",\"host\":\"";
    out += g_config.host;
    out += "\",\"port\":";
    out += String(g_config.port);
    out += ",\"stm32\":";
    out += (g_stm32_online ? "true" : "false");
    out += ",\"uptime\":";
    out += String(millis() / 1000u);
    out += "}";
}

void Net_RequestReconnect(void)
{
    if (s_state == NET_AP) {
        s_ap_check_ms = millis() - 60000u;
    } else {
        s_client.stop();
        s_state = NET_RECONNECT;
        s_deadline = millis() + 120000u;
        s_last_retry = 0;
    }
}
