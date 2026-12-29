#ifndef INC_RELAY_CONTROL_H_
#define INC_RELAY_CONTROL_H_

#include "stm32f0xx_hal.h"
#include <stdbool.h>
#include <stdint.h>

/* ─── Пины реле ─────────────────────────────────────────────────────────── */
#define RELAY_PUMP_PORT     GPIOB
#define RELAY_PUMP_PIN      GPIO_PIN_4

#define RELAY_WATERING_PORT GPIOB
#define RELAY_WATERING_PIN  GPIO_PIN_5

#define BTN_WATERING_PORT   GPIOA
#define BTN_WATERING_PIN    GPIO_PIN_8

typedef enum {
    RELAY_PRIORITY_PUMP = 0,
    RELAY_PRIORITY_WATERING = 1
} RelayPriority;

typedef enum {
    RELAY_PUMP_MODE_AUTO = 0,
    RELAY_PUMP_MODE_FILL = 1,
    RELAY_PUMP_MODE_WAIT_LOW = 2,
    RELAY_PUMP_MODE_DISABLED = 3
} RelayPumpMode;

/* ─── Счётчик времени насоса ─────────────────────────────────────────────── */
typedef struct {
    uint32_t totalSeconds;
    uint32_t currentSessionSeconds;
    uint32_t sessionStartMs;
    uint32_t startCount;
    bool     isActive;
} RelayTimer_Handle;

/* ─── Инициализация ──────────────────────────────────────────────────────── */
void RelayControl_Init(void);
void RelayControl_InhibitVoltage(bool inhibit);
void RelayControl_SetLocks(uint8_t locks);
void RelayControl_PressureFault(void);

/* ─── Пороги давления ────────────────────────────────────────────────────── */
void RelayControl_SetThresholds(float pressureOn, float pressureOff);

/* ─── Автоматика насоса ресивера ─────────────────────────────────────────── */
void RelayControl_UpdatePump(float pressureBar);
void RelayControl_Tick(void);

/* ─── Режимы насоса ресивера ─────────────────────────────────────────────── */
void RelayControl_SetPumpMode(RelayPumpMode mode, float pressureBar);
RelayPumpMode RelayControl_GetPumpMode(void);

/* ─── Управление насосом ресивера ────────────────────────────────────────── */
void RelayControl_PumpOn(void);
void RelayControl_PumpOff(void);
void RelayControl_TogglePump(void);

/* ─── Управление насосом полива ──────────────────────────────────────────── */
void RelayControl_WateringOn(void);
void RelayControl_WateringOff(void);
void RelayControl_ToggleWatering(void);

/* ─── Приоритет ──────────────────────────────────────────────────────────── */
void RelayControl_SetPriority(RelayPriority priority);
RelayPriority RelayControl_GetPriority(void);
void RelayControl_SetWateringPriority(bool priority);
bool RelayControl_IsWateringPriority(void);
void RelayControl_ResetPriority(void);

/* ─── Состояние насосов ──────────────────────────────────────────────────── */
bool RelayControl_IsPumpActive(void);
bool RelayControl_IsWateringActive(void);
bool RelayControl_IsPumpActuallyOn(void);
bool RelayControl_IsWateringActuallyOn(void);

/* ─── Время работы ───────────────────────────────────────────────────────── */
uint32_t RelayControl_GetPumpTotalSeconds(void);
uint32_t RelayControl_GetPumpSessionSeconds(void);
uint32_t RelayControl_GetWateringTotalSeconds(void);
uint32_t RelayControl_GetWateringSessionSeconds(void);

/* ─── Сброс счётчиков ────────────────────────────────────────────────────── */
void RelayControl_ResetPumpCounters(void);
void RelayControl_ResetWateringCounters(void);

#endif /* INC_RELAY_CONTROL_H_ */
