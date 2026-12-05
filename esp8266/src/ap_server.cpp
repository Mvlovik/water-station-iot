#include "ap_server.h"
#include "ap_page.h"
#include "config.h"
#include "log.h"
#include "net.h"
#include "telemetry.h"
#include "uart.h"

#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <string.h>

static ESP8266WebServer server(80);
static bool s_started = false;

static String json_escape(const String &s)
{
    String o;
    o.reserve(s.length() + 8);
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if ((uint8_t)c < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

static String build_state(void)
{
    const ProtoTelemetry &t = Telemetry_Latest();

    String net;
    Net_StatusJson(net);

    String out = "{\"ok\":true,\"net\":";
    out += net;
    out += ",\"p\":";
    out += String(t.pressure_cbar / 100.0f, 2);
    out += ",\"c1\":";
    out += String(t.pump_current_ma / 1000.0f, 3);
    out += ",\"c2\":";
    out += String(t.watering_current_ma / 1000.0f, 3);
    out += ",\"temp\":";
    out += String(t.temperature_cc / 100.0f, 1);
    out += ",\"pf\":";
    out += String(t.pump_faults);
    out += ",\"wf\":";
    out += String(t.watering_faults);
    out += ",\"pm\":";
    out += String(t.pump_mode);
    out += ",\"pr\":";
    out += String(t.priority);
    out += ",\"flags\":";
    out += String(t.flags);
    out += ",\"cfg\":{\"valid\":";
    out += (g_config_valid ? "true" : "false");
    out += ",\"pon\":";
    out += String(g_stm32_config.pressure_on_cbar / 100.0f, 2);
    out += ",\"poff\":";
    out += String(g_stm32_config.pressure_off_cbar / 100.0f, 2);
    out += ",\"tmax\":";
    out += String(g_stm32_config.pump_max_time_s);
    out += ",\"ipmin\":";
    out += String(g_stm32_config.pump_current_min_ca / 100.0f, 2);
    out += ",\"ipmax\":";
    out += String(g_stm32_config.pump_current_max_ca / 100.0f, 2);
    out += ",\"iwmin\":";
    out += String(g_stm32_config.watering_current_min_ca / 100.0f, 2);
    out += ",\"iwmax\":";
    out += String(g_stm32_config.watering_current_max_ca / 100.0f, 2);
    out += "}}";
    return out;
}

static void handle_root(void)
{
    server.send_P(200, "text/html", AP_PAGE);
}

static void handle_state(void)
{
    server.send(200, "application/json", build_state());
}

static void handle_logs(void)
{
    String out;
    Log_Json(out, 20);
    server.send(200, "application/json", out);
}

static void handle_cmd(void)
{
    String c = server.arg("cmd");
    c.trim();

    if (c == "pump_fill") {
        UART_SetPumpMode(PROTO_PUMP_MODE_FILL);
    } else if (c == "pump_wait_low") {
        UART_SetPumpMode(PROTO_PUMP_MODE_WAIT_LOW);
    } else if (c == "pump_disable") {
        UART_SetPumpMode(PROTO_PUMP_MODE_DISABLED);
    } else if (c == "pump_auto") {
        UART_SetPumpMode(PROTO_PUMP_MODE_AUTO);
    } else if (c == "water_on") {
        UART_SetWatering(1);
    } else if (c == "water_off") {
        UART_SetWatering(0);
    } else if (c == "priority_pump") {
        UART_SetPriority(PROTO_PRIORITY_PUMP);
    } else if (c == "priority_water") {
        UART_SetPriority(PROTO_PRIORITY_WATERING);
    } else if (c == "clear_faults") {
        UART_ClearFaults(0xFF);
    } else if (c == "get_config") {
        UART_RequestConfig();
    } else if (c == "get_state") {
        UART_RequestState();
    } else {
        server.send(400, "text/plain", "bad command");
        return;
    }

    server.send(200, "text/plain", "OK: " + c);
}

static void handle_settings(void)
{
    float pon  = server.hasArg("pon")  ? server.arg("pon").toFloat()  : 2.0f;
    float poff = server.hasArg("poff") ? server.arg("poff").toFloat() : 3.5f;
    uint32_t tmax = server.hasArg("tmax") ? (uint32_t)server.arg("tmax").toInt() : 600u;
    float ipmin = server.hasArg("ipmin") ? server.arg("ipmin").toFloat() : 2.0f;
    float ipmax = server.hasArg("ipmax") ? server.arg("ipmax").toFloat() : 7.0f;
    float iwmin = server.hasArg("iwmin") ? server.arg("iwmin").toFloat() : 2.5f;
    float iwmax = server.hasArg("iwmax") ? server.arg("iwmax").toFloat() : 8.0f;

    if (pon <= 0.0f || poff <= pon || poff > 4.9f ||
        tmax < 1u || tmax > 86400u ||
        ipmin < 0.0f || ipmax <= ipmin || ipmax > 30.0f ||
        iwmin < 0.0f || iwmax <= iwmin || iwmax > 30.0f) {
        server.send(400, "text/plain", "bad settings");
        return;
    }

    ProtoConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.pressure_on_cbar  = (uint16_t)(pon * 100.0f + 0.5f);
    cfg.pressure_off_cbar = (uint16_t)(poff * 100.0f + 0.5f);
    cfg.pump_max_time_s   = tmax;
    cfg.pump_current_min_ca     = (uint16_t)(ipmin * 100.0f + 0.5f);
    cfg.pump_current_max_ca     = (uint16_t)(ipmax * 100.0f + 0.5f);
    cfg.watering_current_min_ca = (uint16_t)(iwmin * 100.0f + 0.5f);
    cfg.watering_current_max_ca = (uint16_t)(iwmax * 100.0f + 0.5f);

    UART_SetConfig(cfg);
    server.send(200, "text/plain", "settings queued");
}

static void handle_wifi(void)
{
    String ssid = server.arg("ssid");
    String pass = server.arg("pass");
    String host = server.arg("host");
    long port = server.hasArg("port") ? server.arg("port").toInt() : 8082;

    if (host.length() == 0) host = "192.168.10.1";
    if (port < 1 || port > 65535) port = 8082;

    memset(&g_config, 0, sizeof(g_config));
    g_config.magic = CONFIG_MAGIC;
    g_config.version = CONFIG_VERSION;
    strncpy(g_config.ssid, ssid.c_str(), sizeof(g_config.ssid) - 1);
    strncpy(g_config.pass, pass.c_str(), sizeof(g_config.pass) - 1);
    strncpy(g_config.host, host.c_str(), sizeof(g_config.host) - 1);
    g_config.port = (uint16_t)port;
    strncpy(g_config.device, "water", sizeof(g_config.device) - 1);

    bool ok = Config_Save(g_config);
    server.send(200, "text/plain", ok ? "saved, rebooting" : "save failed");
    if (ok) {
        delay(400);
        ESP.restart();
    }
}

static void handle_scan(void)
{
    /* Scanning needs station mode; keep AP alive for the page. */
    WiFi.mode(WIFI_AP_STA);
    int n = WiFi.scanNetworks();
    String out = "{\"networks\":[";
    for (int i = 0; i < n; i++) {
        if (i) out += ",";
        out += "{\"ssid\":\"";
        out += json_escape(WiFi.SSID(i));
        out += "\",\"rssi\":";
        out += String(WiFi.RSSI(i));
        out += ",\"enc\":";
        out += String(WiFi.encryptionType(i));
        out += "}";
    }
    out += "]}";
    WiFi.scanDelete();
    server.send(200, "application/json", out);
}

void AP_Start(void)
{
    if (s_started) return;

    server.on("/", HTTP_GET, handle_root);
    server.on("/api/state", HTTP_GET, handle_state);
    server.on("/api/logs", HTTP_GET, handle_logs);
    server.on("/api/cmd", HTTP_POST, handle_cmd);
    server.on("/api/settings", HTTP_POST, handle_settings);
    server.on("/api/wifi", HTTP_POST, handle_wifi);
    server.on("/api/scan", HTTP_GET, handle_scan);
    server.begin();
    s_started = true;
}

void AP_Loop(void)
{
    if (s_started) server.handleClient();
}

void AP_Stop(void)
{
    if (!s_started) return;
    server.stop();
    s_started = false;
}
