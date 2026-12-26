#include "net.h"
#include "config.h"
#include "log.h"
#include "uart.h"
#include "telemetry.h"

#include <ESP8266WiFi.h>
#include <WiFiClient.h>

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
    WiFi.setAutoReconnect(true);
    if (g_config.ssid[0]) WiFi.begin(g_config.ssid, g_config.pass);
    s_last_retry = millis() - 5000u;
}

void Net_Loop(void)
{
    if (!g_config.ssid[0]) return;
    if (s_online && s_client.connected() && WiFi.status() == WL_CONNECTED) return;
    if (s_online) {
        s_online = false;
        s_client.stop();
        s_rx_line = "";
        Log_Add("warning", "Связь с espapi потеряна");
    }
    if (millis() - s_last_retry < 5000u) return;
    s_last_retry = millis();
    if (WiFi.status() != WL_CONNECTED) {
        WiFi.reconnect();
    } else if (connect_tcp()) {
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
