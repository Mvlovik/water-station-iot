#pragma once

#include <Arduino.h>
#include "protocol.h"

#define TELEM_BUF_SIZE 600u   /* 10 minutes at 1 Hz */

struct TelemSample {
    uint32_t ms;
    uint16_t pressure_cbar;
    int16_t  pump_current_ma;
    int16_t  watering_current_ma;
    int16_t  temperature_cc;
    uint8_t  pump_faults;
    uint8_t  watering_faults;
    uint8_t  flags;
    uint16_t mains_dv;
    uint8_t  mains_status;
};

void Telemetry_Init(void);
void Telemetry_OnFrame(const ProtoTelemetry &t);
void Telemetry_OnEvent(const ProtoEvent &ev);
void Telemetry_OnSensorEvent(const ProtoSensorEvent &ev);

const ProtoTelemetry &Telemetry_Latest(void);
bool Telemetry_HasUnsent(void);

void Telemetry_LiveJson(String &out);
void Telemetry_ConfigJson(String &out);
bool Telemetry_BatchJson(String &out, uint16_t max_points, uint16_t &count);
void Telemetry_CommitBatch(uint16_t count);
