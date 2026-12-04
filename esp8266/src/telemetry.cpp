#include "telemetry.h"
#include "uart.h"

#include <string.h>

static TelemSample s_buf[TELEM_BUF_SIZE];
static uint32_t    s_total = 0;
static uint32_t    s_sent = 0;
static uint32_t    s_last_sample_ms = 0;
static ProtoTelemetry s_latest;

void Telemetry_Init(void)
{
    memset(&s_latest, 0, sizeof(s_latest));
    memset(s_buf, 0, sizeof(s_buf));
    s_total = 0;
    s_sent = 0;
    s_last_sample_ms = millis() - 1000u;
}

void Telemetry_OnFrame(const ProtoTelemetry &t)
{
    s_latest = t;

    uint32_t now = millis();
    if ((now - s_last_sample_ms) < 1000u) return;
    s_last_sample_ms = now;

    TelemSample &s = s_buf[s_total % TELEM_BUF_SIZE];
    s.ms = now;
    s.pressure_cbar = t.pressure_cbar;
    s.pump_current_ma = t.pump_current_ma;
    s.watering_current_ma = t.watering_current_ma;
    s.temperature_cc = t.temperature_cc;
    s.pump_faults = t.pump_faults;
    s.watering_faults = t.watering_faults;
    s.flags = t.flags;
    s_total++;

    if (s_total - s_sent > TELEM_BUF_SIZE) {
        s_sent = s_total - TELEM_BUF_SIZE;
    }
}

void Telemetry_OnEvent(const ProtoEvent &ev)
{
    (void)ev;
}

const ProtoTelemetry &Telemetry_Latest(void)
{
    return s_latest;
}

bool Telemetry_HasUnsent(void)
{
    return s_total > s_sent;
}

void Telemetry_LiveJson(String &out)
{
    const ProtoTelemetry &t = s_latest;
    out = "{\"type\":\"telemetry\",\"p\":";
    out += String(t.pressure_cbar / 100.0f, 2);
    out += ",\"c1\":";
    out += String(t.pump_current_ma / 1000.0f, 3);
    out += ",\"c2\":";
    out += String(t.watering_current_ma / 1000.0f, 3);
    out += ",\"temp\":";
    out += String(t.temperature_cc / 100.0f, 2);
    out += ",\"ep\":";
    out += String(t.pump_faults);
    out += ",\"ew\":";
    out += String(t.watering_faults);
    out += ",\"pm\":";
    out += String(t.pump_mode);
    out += ",\"pr\":";
    out += String(t.priority);
    out += ",\"flags\":";
    out += String(t.flags);
    out += ",\"online\":";
    out += (g_stm32_online ? "true" : "false");
    out += "}";
}

void Telemetry_ConfigJson(String &out)
{
    out = "{\"type\":\"config\",\"pon\":";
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
    out += "}";
}

bool Telemetry_BatchJson(String &out, uint16_t max_points, uint16_t &count)
{
    count = 0;
    if (s_total <= s_sent) return false;

    uint32_t avail = s_total - s_sent;
    if (avail > TELEM_BUF_SIZE) avail = TELEM_BUF_SIZE;
    if (avail > max_points) avail = max_points;
    if (avail == 0) return false;

    out = "{\"type\":\"history\",\"data\":[";
    for (uint32_t i = 0; i < avail; i++) {
        const TelemSample &s = s_buf[(s_sent + i) % TELEM_BUF_SIZE];
        if (i) out += ",";
        out += "{\"t\":";
        out += String(s.ms);
        out += ",\"p\":";
        out += String(s.pressure_cbar / 100.0f, 2);
        out += ",\"c1\":";
        out += String(s.pump_current_ma / 1000.0f, 3);
        out += ",\"c2\":";
        out += String(s.watering_current_ma / 1000.0f, 3);
        out += ",\"temp\":";
        out += String(s.temperature_cc / 100.0f, 2);
        out += ",\"e\":";
        out += String((uint8_t)(s.pump_faults | (s.watering_faults << 4)));
        out += ",\"s\":";
        out += String(s.flags);
        out += "}";
    }
    out += "]}";
    count = (uint16_t)avail;
    return true;
}

void Telemetry_CommitBatch(uint16_t count)
{
    if (count == 0) return;
    s_sent += count;
    if (s_sent > s_total) s_sent = s_total;
}
