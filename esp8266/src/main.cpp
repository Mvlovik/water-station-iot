#include <Arduino.h>
#include <string.h>

#include "ap_server.h"
#include "config.h"
#include "log.h"
#include "net.h"
#include "protocol.h"
#include "telemetry.h"
#include "uart.h"

static uint32_t s_last_live = 0;
static uint32_t s_last_batch = 0;
static uint32_t s_last_cfg_req = 0;
static bool     s_was_online = false;

static bool json_number(const String &line, const char *key, float &out)
{
    String pat = "\"";
    pat += key;
    pat += "\":";
    int p = line.indexOf(pat);
    if (p < 0) return false;
    p += pat.length();
    while (p < (int)line.length() && (line[p] == ' ' || line[p] == '\t')) p++;
    int e = p;
    while (e < (int)line.length()) {
        char c = line[e];
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') e++;
        else break;
    }
    if (e == p) return false;
    out = line.substring(p, e).toFloat();
    return true;
}

static void send_config_if_valid(void)
{
    if (!g_config_valid) return;
    String s;
    Telemetry_ConfigJson(s);
    Net_SendLine(s);
}

static void send_live(void)
{
    String s;
    Telemetry_LiveJson(s);
    Net_SendLine(s);
}

static void send_history_backlog(void)
{
    while (Net_IsOnline() && Telemetry_HasUnsent()) {
        String s;
        uint16_t count = 0;
        if (!Telemetry_BatchJson(s, 60, count)) break;
        if (!Net_SendLine(s)) break;
        Telemetry_CommitBatch(count);
    }
}

static void handle_set_config(const String &line)
{
    float pon, poff, tmax, ipmin, ipmax, iwmin, iwmax;
    pon  = g_stm32_config.pressure_on_cbar / 100.0f;
    poff = g_stm32_config.pressure_off_cbar / 100.0f;
    tmax = (float)g_stm32_config.pump_max_time_s;
    ipmin = g_stm32_config.pump_current_min_ca / 100.0f;
    ipmax = g_stm32_config.pump_current_max_ca / 100.0f;
    iwmin = g_stm32_config.watering_current_min_ca / 100.0f;
    iwmax = g_stm32_config.watering_current_max_ca / 100.0f;

    json_number(line, "pon", pon);
    json_number(line, "poff", poff);
    json_number(line, "tmax", tmax);
    json_number(line, "ipmin", ipmin);
    json_number(line, "ipmax", ipmax);
    json_number(line, "iwmin", iwmin);
    json_number(line, "iwmax", iwmax);

    if (pon <= 0.0f || poff <= pon || poff > 4.9f ||
        tmax < 1.0f || tmax > 86400.0f ||
        ipmin < 0.0f || ipmax <= ipmin || ipmax > 30.0f ||
        iwmin < 0.0f || iwmax <= iwmin || iwmax > 30.0f) {
        return;
    }

    ProtoConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.pressure_on_cbar  = (uint16_t)(pon * 100.0f + 0.5f);
    cfg.pressure_off_cbar = (uint16_t)(poff * 100.0f + 0.5f);
    cfg.pump_max_time_s   = (uint32_t)(tmax + 0.5f);
    cfg.pump_current_min_ca     = (uint16_t)(ipmin * 100.0f + 0.5f);
    cfg.pump_current_max_ca     = (uint16_t)(ipmax * 100.0f + 0.5f);
    cfg.watering_current_min_ca = (uint16_t)(iwmin * 100.0f + 0.5f);
    cfg.watering_current_max_ca = (uint16_t)(iwmax * 100.0f + 0.5f);
    UART_SetConfig(cfg);
}

static void handle_command(String line)
{
    line.trim();
    if (line.length() == 0) return;

    String cmd;
    if (line[0] == '{') {
        int p = line.indexOf("\"cmd\"");
        if (p < 0) return;
        int c = line.indexOf(':', p);
        int a = line.indexOf('"', c + 1);
        int b = line.indexOf('"', a + 1);
        if (c < 0 || a < 0 || b < 0) return;
        cmd = line.substring(a + 1, b);
    } else {
        cmd = line;
    }

    if (cmd == "set_config") {
        handle_set_config(line);
    } else if (cmd.startsWith("set:")) {
        int comma = cmd.indexOf(',');
        if (comma < 0) return;
        String fake = "{\"cmd\":\"set_config\",\"pon\":" + cmd.substring(4, comma) +
                      ",\"poff\":" + cmd.substring(comma + 1) + "}";
        handle_set_config(fake);
    } else if (cmd == "pump_fill" || cmd == "pump_on") {
        UART_SetPumpMode(PROTO_PUMP_MODE_FILL);
    } else if (cmd == "pump_wait_low") {
        UART_SetPumpMode(PROTO_PUMP_MODE_WAIT_LOW);
    } else if (cmd == "pump_disable" || cmd == "pump_off") {
        UART_SetPumpMode(PROTO_PUMP_MODE_DISABLED);
    } else if (cmd == "pump_auto") {
        UART_SetPumpMode(PROTO_PUMP_MODE_AUTO);
    } else if (cmd == "water_on" || cmd == "irr_on") {
        UART_SetWatering(1);
    } else if (cmd == "water_off" || cmd == "irr_off") {
        UART_SetWatering(0);
    } else if (cmd == "priority_pump") {
        UART_SetPriority(PROTO_PRIORITY_PUMP);
    } else if (cmd == "priority_water") {
        UART_SetPriority(PROTO_PRIORITY_WATERING);
    } else if (cmd == "clear_faults" || cmd == "clear_errors") {
        UART_ClearFaults(0xFF);
    } else if (cmd == "get_config") {
        UART_RequestConfig();
    } else if (cmd == "get_state") {
        UART_RequestState();
    }
}

void setup()
{
    Serial.begin(115200);
    Serial.println();
    Serial.println("water: boot");

    Config_Load(g_config);
    UART_Init();
    Telemetry_Init();
    Log_Init();
    Net_Init();

    UART_RequestConfig();
}

void loop()
{
    UART_Loop();
    Net_Loop();
    Log_Flush();

    if (g_stm32_online && !s_was_online) {
        UART_RequestConfig();
        UART_RequestState();
    }
    s_was_online = g_stm32_online;

    if (!g_config_valid && (millis() - s_last_cfg_req) >= 5000u) {
        s_last_cfg_req = millis();
        UART_RequestConfig();
    }

    if (Net_IsAp()) {
        AP_Loop();
    }

    if (Net_ConsumeConnected()) {
        send_config_if_valid();
        send_history_backlog();
        send_live();
        s_last_live = millis();
        s_last_batch = millis();
    }

    if (Net_IsOnline()) {
        uint32_t now = millis();

        if ((now - s_last_live) >= 2000u) {
            s_last_live = now;
            send_live();
        }

        if ((now - s_last_batch) >= 30000u) {
            s_last_batch = now;
            send_config_if_valid();
            send_history_backlog();
        }

        String line;
        while (Net_PollLine(line)) {
            handle_command(line);
        }
    }
}
