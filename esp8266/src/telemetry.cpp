#include "telemetry.h"
#include "log.h"
#include "uart.h"

#include <stdio.h>
#include <string.h>

static TelemSample s_buf[TELEM_BUF_SIZE];
static uint32_t    s_total = 0;
static uint32_t    s_sent = 0;
static uint32_t    s_last_sample_ms = 0;
static ProtoTelemetry s_latest;

static uint32_t s_last_sensor_event_ms = 0;
static bool     s_have_prev_pressure = false;
static bool     s_prev_pressure_fault = false;
static bool     s_prev_pressure_valid = false;

static const char *sensor_reason_text(uint8_t reason)
{
    switch (reason) {
    case PROTO_SENSOR_REASON_I2C:        return "потеря связи по I2C";
    case PROTO_SENSOR_REASON_STALE:      return "нет валидных данных";
    case PROTO_SENSOR_REASON_FROZEN:     return "давление не меняется";
    case PROTO_SENSOR_REASON_IMPLAUSIBLE:return "недостоверные показания";
    default:                             return "неизвестная причина";
    }
}

static void duration_text(char *out, size_t out_size, uint32_t seconds)
{
    if (seconds < 60u) {
        snprintf(out, out_size, "%lu с", (unsigned long)seconds);
    } else if (seconds < 3600u) {
        snprintf(out, out_size, "%lu мин %lu с",
                 (unsigned long)(seconds / 60u), (unsigned long)(seconds % 60u));
    } else {
        snprintf(out, out_size, "%lu ч %lu мин",
                 (unsigned long)(seconds / 3600u),
                 (unsigned long)((seconds % 3600u) / 60u));
    }
}

void Telemetry_Init(void)
{
    memset(&s_latest, 0, sizeof(s_latest));
    memset(s_buf, 0, sizeof(s_buf));
    s_total = 0;
    s_sent = 0;
    s_last_sample_ms = millis() - 1000u;
    s_last_sensor_event_ms = millis() - 10000u;
    s_have_prev_pressure = false;
    s_prev_pressure_fault = false;
    s_prev_pressure_valid = false;
}

void Telemetry_OnFrame(const ProtoTelemetry &t)
{
    s_latest = t;

    bool pressureFault = (t.pump_faults & 0x02u) != 0;
    bool pressureValid = (t.flags & PROTO_FLAG_PRESSURE_VALID) != 0;
    uint32_t now = millis();
    bool recentEvent = (now - s_last_sensor_event_ms) < 3000u;

    if (!s_have_prev_pressure) {
        if (pressureFault) {
            Log_Add("error", "Датчик давления: авария (по телеметрии)");
        }
    } else {
        if (pressureFault && !s_prev_pressure_fault && !recentEvent) {
            Log_Add("error", "Датчик давления: авария (по телеметрии)");
        }
        if (!pressureFault && s_prev_pressure_fault && !recentEvent) {
            Log_Add("recovery", "Датчик давления: ошибка снята (по телеметрии)");
        }
        if (!pressureValid && s_prev_pressure_valid && !recentEvent) {
            Log_Add("warning", "Датчик давления: нет достоверных данных (по телеметрии)");
        }
        if (pressureValid && !s_prev_pressure_valid && !recentEvent &&
            !pressureFault) {
            Log_Add("info", "Датчик давления: данные снова достоверны (по телеметрии)");
        }
    }
    s_have_prev_pressure = true;
    s_prev_pressure_fault = pressureFault;
    s_prev_pressure_valid = pressureValid;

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
    s.mains_dv = t.mains_dv;
    s.mains_status = t.mains_status;
    s_total++;

    if (s_total - s_sent > TELEM_BUF_SIZE) {
        s_sent = s_total - TELEM_BUF_SIZE;
    }
}

void Telemetry_OnEvent(const ProtoEvent &ev)
{
    (void)ev;
}

void Telemetry_OnSensorEvent(const ProtoSensorEvent &ev)
{
    char duration[32];
    duration_text(duration, sizeof(duration), ev.duration_s);
    const char *reason = sensor_reason_text(ev.reason);
    float pressure = ev.pressure_cbar / 100.0f;

    switch (ev.event) {
    case PROTO_SENSOR_EVT_FAULT:
        if (ev.reason == PROTO_SENSOR_REASON_FROZEN) {
            Log_Addf("error",
                     "Датчик давления: давление не меняется %s при работающем насосе; "
                     "насос выключен (%.2f бар, raw 0x%06lX)",
                     duration, pressure, (unsigned long)ev.raw_pressure);
        } else {
            Log_Addf("error",
                     "Датчик давления: %s; насос выключен (%.2f бар, raw 0x%06lX)",
                     reason, pressure, (unsigned long)ev.raw_pressure);
        }
        break;

    case PROTO_SENSOR_EVT_RECOVERED:
        Log_Addf("recovery",
                 "Датчик давления восстановлен через %s, попыток %u, "
                 "давление %.2f бар; ошибка снята",
                 duration, (unsigned)ev.recovery_count, pressure);
        break;

    case PROTO_SENSOR_EVT_FROZEN_WARN:
        if (ev.flags & PROTO_SENSOR_FLAG_PRESSURE_VALID) {
            Log_Addf("warning",
                     "Датчик давления: данные не меняются %s (насос выключен) — "
                     "предупреждение (%.2f бар, raw 0x%06lX)",
                     duration, pressure, (unsigned long)ev.raw_pressure);
        } else {
            Log_Addf("warning",
                     "Датчик давления: данные не меняются %s; ошибка не снята "
                     "(%.2f бар, raw 0x%06lX)",
                     duration, pressure, (unsigned long)ev.raw_pressure);
        }
        break;

    case PROTO_SENSOR_EVT_STILL_FAULT:
        Log_Addf("warning",
                 "Датчик давления не восстановлен: %s, попыток %u (%s)",
                 duration, (unsigned)ev.recovery_count, reason);
        break;

    case PROTO_SENSOR_EVT_RECOVERING:
        Log_Addf("info", "Датчик давления: восстановление шины, попытка %u",
                 (unsigned)ev.recovery_count + 1u);
        break;

    default:
        break;
    }

    s_last_sensor_event_ms = millis();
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
    out += String(t.priority & 1u);
    if (t.priority & LOCK_SET) {
        out += ",\"locks\":";
        out += String((t.priority >> 1) & LOCK_ALL);
    }
    out += ",\"flags\":";
    out += String(t.flags);
    out += ",\"voltage\":";
    out += String(t.mains_dv / 10.0f, 1);
    out += ",\"vrms10\":";
    out += String(t.adc_rms_x10);
    out += ",\"vstate\":";
    out += String(t.mains_status);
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
    out += ",\"vmin\":";
    out += String(g_stm32_config.vmin);
    out += ",\"vmax\":";
    out += String(g_stm32_config.vmax);
    out += ",\"vgain\":";
    out += String(g_stm32_config.vgain);
    out += ",\"pumpTrip\":";
    out += String(g_stm32_config.pumpTrip);
    out += ",\"waterTrip\":";
    out += String(g_stm32_config.waterTrip);
    out += ",\"lowDelay\":";
    out += String(g_stm32_config.lowDelay);
    out += ",\"highDelay\":";
    out += String(g_stm32_config.highDelay);
    out += ",\"protections\":";
    out += String(g_stm32_config.version==4 ? (int)g_stm32_config.protections : -1);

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

    out = "{\"type\":\"history\",\"now\":";
    out += String(millis());
    out += ",\"data\":[";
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
        out += ",\"dv\":";
        out += String(s.mains_dv);
        out += ",\"vs\":";
        out += String(s.mains_status);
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
