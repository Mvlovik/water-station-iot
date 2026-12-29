#include <Arduino.h>
#include <string.h>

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
    if (Net_IsOnline() && Telemetry_HasUnsent()) {
        String s;
        uint16_t count = 0;
        if (!Telemetry_BatchJson(s, 40, count)) return;
        if (!Net_SendLine(s)) return;
        Telemetry_CommitBatch(count);
    }
}

static void handle_set_config(const String &line, bool pressureOnly = false)
{
    if (!g_stm32_online || !g_config_valid) return;
    float vmin = g_stm32_config.vmin, vmax = g_stm32_config.vmax, vgain = g_stm32_config.vgain;
    json_number(line, "vmin", vmin);
    json_number(line, "vmax", vmax);
    json_number(line, "vgain", vgain);
    if (!(vmin >= 1 && vmin < vmax && vmax <= 400 && vgain >= 0 && vgain <= 10000)) return;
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

    ProtoConfig cfg = g_stm32_config;
    if (g_stm32_config.version != 4) return;
    cfg.version = 4;
    float mask;
    if (!pressureOnly) {
        if (!json_number(line,"protections",mask) || !(mask>=0 && mask<=15) || (int)mask!=mask) return;
        cfg.protections=(uint8_t)mask;
    }
    auto threshold = [&](const char *key, uint8_t limit, uint8_t &field) {
        float n;
        if (!json_number(line, key, n) || !(n >= 1 && n <= limit) || (int)n != n) return false;
        field = (uint8_t)n;
        return true;
    };
    if (!pressureOnly && (!threshold("pumpTrip", 255, cfg.pumpTrip) ||
        !threshold("waterTrip", 255, cfg.waterTrip) ||
        !threshold("lowDelay", 100, cfg.lowDelay) ||
        !threshold("highDelay", 100, cfg.highDelay))) return;
    cfg.vmin = (uint16_t)vmin;
    cfg.vmax = (uint16_t)vmax;
    cfg.vgain = (uint16_t)vgain;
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

    if (cmd == "lock_station") {
        UART_SetLock(LOCK_SET | LOCK_STATION);
    } else if (cmd == "unlock_station") {
        UART_SetLock(LOCK_STATION);
    } else if (cmd == "lock_pump") {
        UART_SetLock(LOCK_SET | LOCK_PUMP);
    } else if (cmd == "unlock_pump") {
        UART_SetLock(LOCK_PUMP);
    } else if (cmd == "lock_water") {
        UART_SetLock(LOCK_SET | LOCK_WATER);
    } else if (cmd == "unlock_water") {
        UART_SetLock(LOCK_WATER);
    } else if (cmd == "set_config") {
        handle_set_config(line);
    } else if (cmd.startsWith("set:")) {
        int comma = cmd.indexOf(',');
        if (comma < 0) return;
        String fake = "{\"cmd\":\"set_config\",\"pon\":" + cmd.substring(4, comma) +
                      ",\"poff\":" + cmd.substring(comma + 1) + "}";
        handle_set_config(fake, true);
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

// One local provisioning line on the USB adapter, never echo the password.
static void provision()
{
    static char line[110];
    static size_t n;
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\r') continue;
        if (c != '\n') {
            if (n < sizeof(line)) line[n++] = c;
            continue;
        }
        if (n >= sizeof(line)) { n = 0; continue; }
        line[n] = 0;
        n = 0;
        if (!strcmp(line,"APKEY")) { Net_PrintAPKey(); continue; }
        if (strncmp(line, "WIFI\t", 5)) continue;
        char *ssid = line + 5;
        char *pass = strchr(ssid, '\t');
        if (!pass) continue;
        *pass++ = 0;
        if (!*ssid || strlen(ssid) > 32 || strlen(pass) > 64) continue;
        AppConfig cfg = g_config;
        memset(cfg.ssid, 0, sizeof(cfg.ssid));
        memset(cfg.pass, 0, sizeof(cfg.pass));
        strcpy(cfg.ssid, ssid);
        strcpy(cfg.pass, pass);
        memset(line, 0, sizeof(line));
        if (Config_Save(cfg)) {
            Serial.println("WiFi saved");
            Serial.flush();
            ESP.restart();
        } else Serial.println("WiFi save failed");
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
    provision();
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

    if (g_config_dirty && Net_IsOnline()) {
        send_config_if_valid();
        g_config_dirty = false;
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

        static uint8_t lastState = 0;
        if ((now - s_last_live) >= 1000u || lastState != g_telemetry.mains_status) {
            lastState = g_telemetry.mains_status;
            s_last_live = now;
            send_live();
        }

        if (Telemetry_HasUnsent() && now - s_last_batch >= 10000u) {
            send_config_if_valid();
            send_history_backlog();
            // Drain one packet per loop so UART reception is serviced in between.
            s_last_batch = Telemetry_HasUnsent() ? now - 9900u : now;
        }

        String line;
        while (Net_PollLine(line)) {
            handle_command(line);
        }
    }
}
