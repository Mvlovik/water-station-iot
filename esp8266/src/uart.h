#pragma once

#include <Arduino.h>
#include "protocol.h"

extern ProtoTelemetry g_telemetry;
extern ProtoConfig    g_stm32_config;
extern bool           g_config_dirty;
extern bool           g_config_valid;
extern bool           g_stm32_online;
extern uint32_t       g_last_stm32_ms;

void UART_Init(void);
void UART_Loop(void);

void UART_RequestConfig(void);
void UART_RequestState(void);
void UART_SetConfig(const ProtoConfig &cfg);
void UART_SetPumpMode(uint8_t mode);
void UART_SetWatering(uint8_t on);
void UART_SetLock(uint8_t command);
void UART_SetPriority(uint8_t priority);
void UART_ClearFaults(uint8_t mask);
