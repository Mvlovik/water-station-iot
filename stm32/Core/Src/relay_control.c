#include "relay_control.h"
#include "uart.h"

/* ─── ID насосов для событий по UART ─────────────────────────────────────── */
#define PUMP_ID_RECEIVER  1
#define PUMP_ID_WATERING  2

/* ─── Минимальный интервал между физическими переключениями реле ────────── */
#define RELAY_MIN_INTERVAL_MS  1000u

/* ─── Пороги давления ─────────────────────────────────────────────────────── */
static float s_pressureOn  = 0.03f;
static float s_pressureOff = 0.05f;

/* ─── Счётчики времени (отслеживают ЖЕЛАЕМОЕ/commanded состояние) ───────── */
static RelayTimer_Handle s_pumpTimer     = {0};
static RelayTimer_Handle s_wateringTimer = {0};

/* ─── Реальное физическое состояние реле + анти-дребезг ──────────────────── */
static bool     s_pumpPhysicalOn      = false;
static bool     s_wateringPhysicalOn  = false;
static uint32_t s_pumpLastToggleMs     = 0;
static uint32_t s_wateringLastToggleMs = 0;

static RelayPriority s_priority = RELAY_PRIORITY_PUMP;
static RelayPumpMode s_pumpMode = RELAY_PUMP_MODE_AUTO;
static bool s_waitLowArmed = false;
static bool pumpLocked, wateringLocked, voltageInhibit;

void RelayControl_InhibitVoltage(bool inhibit)
{
    voltageInhibit = inhibit;
}

void RelayControl_SetLocks(uint8_t locks)
{
    pumpLocked = (locks & (LOCK_STATION | LOCK_PUMP)) != 0;
    wateringLocked = (locks & (LOCK_STATION | LOCK_WATER)) != 0;
    if (pumpLocked) RelayControl_PumpOff();
    if (wateringLocked) RelayControl_WateringOff();
    // Drop locked outputs immediately, before any flash erase.
    RelayControl_Tick();
}

/* ─── Вспомогательные функции счётчика ───────────────────────────────────── */

static void Timer_Start(RelayTimer_Handle *t)
{
    if (t->isActive) return;
    t->isActive          = true;
    t->sessionStartMs    = HAL_GetTick();
    t->currentSessionSeconds = 0;
    t->startCount++;
}

static uint32_t Timer_Stop(RelayTimer_Handle *t)
{
    if (!t->isActive) return 0;
    uint32_t elapsed = (HAL_GetTick() - t->sessionStartMs) / 1000U;
    t->currentSessionSeconds = elapsed;
    t->totalSeconds         += elapsed;
    t->isActive              = false;
    return elapsed;
}

static uint32_t Timer_GetSessionSeconds(const RelayTimer_Handle *t)
{
    if (t->isActive)
        return (HAL_GetTick() - t->sessionStartMs) / 1000U;
    return t->currentSessionSeconds;
}

static uint32_t Timer_GetTotalSeconds(const RelayTimer_Handle *t)
{
    if (t->isActive)
        return t->totalSeconds + (HAL_GetTick() - t->sessionStartMs) / 1000U;
    return t->totalSeconds;
}

static bool CanToggle(uint32_t lastToggleMs)
{
    return (HAL_GetTick() - lastToggleMs) >= RELAY_MIN_INTERVAL_MS;
}

/* ─── Приоритет ──────────────────────────────────────────────────────────── */
void RelayControl_SetPriority(RelayPriority priority)
{
    s_priority = (priority == RELAY_PRIORITY_WATERING)
               ? RELAY_PRIORITY_WATERING
               : RELAY_PRIORITY_PUMP;
}

RelayPriority RelayControl_GetPriority(void)
{
    return s_priority;
}

void RelayControl_SetWateringPriority(bool priority)
{
    RelayControl_SetPriority(priority ? RELAY_PRIORITY_WATERING : RELAY_PRIORITY_PUMP);
}

bool RelayControl_IsWateringPriority(void)
{
    return s_priority == RELAY_PRIORITY_WATERING;
}

void RelayControl_ResetPriority(void)
{
    RelayControl_SetPriority(RELAY_PRIORITY_PUMP);
    RelayControl_WateringOff();
}

/* ══════════════════════════════════════════════════════════════════════════
 * Публичный API
 * ══════════════════════════════════════════════════════════════════════════ */

void RelayControl_Init(void)
{
    HAL_GPIO_WritePin(RELAY_PUMP_PORT,     RELAY_PUMP_PIN,     GPIO_PIN_RESET);
    HAL_GPIO_WritePin(RELAY_WATERING_PORT, RELAY_WATERING_PIN, GPIO_PIN_RESET);

    s_pumpTimer     = (RelayTimer_Handle){0};
    s_wateringTimer = (RelayTimer_Handle){0};

    s_pumpPhysicalOn      = false;
    s_wateringPhysicalOn  = false;
    s_pumpLastToggleMs     = 0;
    s_wateringLastToggleMs = 0;

    s_priority = RELAY_PRIORITY_PUMP;
    s_pumpMode = RELAY_PUMP_MODE_AUTO;
    s_waitLowArmed = false;
}

void RelayControl_SetThresholds(float pressureOn, float pressureOff)
{
    s_pressureOn  = pressureOn;
    s_pressureOff = pressureOff;
}

void RelayControl_SetPumpMode(RelayPumpMode mode, float pressureBar)
{
    if (pumpLocked) return;
    s_pumpMode = mode;
    s_waitLowArmed = false;

    switch (mode) {
    case RELAY_PUMP_MODE_AUTO:
        if (!s_pumpTimer.isActive && pressureBar <= s_pressureOn) {
            Timer_Start(&s_pumpTimer);
        } else if (s_pumpTimer.isActive && pressureBar >= s_pressureOff) {
            Timer_Stop(&s_pumpTimer);
        }
        break;

    case RELAY_PUMP_MODE_FILL:
        if (pressureBar >= s_pressureOff) {
            if (s_pumpTimer.isActive) Timer_Stop(&s_pumpTimer);
            s_pumpMode = RELAY_PUMP_MODE_AUTO;
        } else if (!s_pumpTimer.isActive) {
            Timer_Start(&s_pumpTimer);
        }
        break;

    case RELAY_PUMP_MODE_WAIT_LOW:
        if (s_pumpTimer.isActive) Timer_Stop(&s_pumpTimer);
        /* Если давление уже ниже порога - насос нужно запустить сразу.
           Иначе ждём, пока давление поднимется выше порога и снова упадёт.
           Раньше здесь было (pressureBar > s_pressureOn), из-за чего при
           низком давлении насос мог не запуститься вообще. */
        s_waitLowArmed = true;
        break;

    case RELAY_PUMP_MODE_DISABLED:
    default:
        s_pumpMode = RELAY_PUMP_MODE_DISABLED;
        if (s_pumpTimer.isActive) Timer_Stop(&s_pumpTimer);
        break;
    }
}

RelayPumpMode RelayControl_GetPumpMode(void)
{
    return s_pumpMode;
}

void RelayControl_UpdatePump(float pressureBar)
{
    if (pumpLocked) return;
    switch (s_pumpMode) {
    case RELAY_PUMP_MODE_DISABLED:
        if (s_pumpTimer.isActive) Timer_Stop(&s_pumpTimer);
        break;

    case RELAY_PUMP_MODE_WAIT_LOW:
        if (pressureBar > s_pressureOn) {
            s_waitLowArmed = true;
        }
        if (s_waitLowArmed && pressureBar <= s_pressureOn) {
            s_pumpMode = RELAY_PUMP_MODE_AUTO;
            s_waitLowArmed = false;
            Timer_Start(&s_pumpTimer);
        }
        break;

    case RELAY_PUMP_MODE_FILL:
        if (pressureBar >= s_pressureOff) {
            if (s_pumpTimer.isActive) Timer_Stop(&s_pumpTimer);
            s_pumpMode = RELAY_PUMP_MODE_AUTO;
        } else if (!s_pumpTimer.isActive) {
            Timer_Start(&s_pumpTimer);
        }
        break;

    case RELAY_PUMP_MODE_AUTO:
    default:
        if (!s_pumpTimer.isActive && pressureBar <= s_pressureOn) {
            Timer_Start(&s_pumpTimer);
        } else if (s_pumpTimer.isActive && pressureBar >= s_pressureOff) {
            Timer_Stop(&s_pumpTimer);
        }
        break;
    }
}

void RelayControl_Tick(void)
{
    bool pumpWanted     = !voltageInhibit && !pumpLocked && s_pumpTimer.isActive;
    bool wateringWanted = !voltageInhibit && !wateringLocked && s_wateringTimer.isActive;

    bool pumpDesiredPhysical;
    bool wateringDesiredPhysical;

    if (s_priority == RELAY_PRIORITY_WATERING) {
        wateringDesiredPhysical = wateringWanted;

        bool wateringBlocksPump = wateringWanted || s_wateringPhysicalOn;
        pumpDesiredPhysical = pumpWanted && !wateringBlocksPump;
    } else {
        pumpDesiredPhysical = pumpWanted;

        bool pumpBlocksWatering = pumpWanted || s_pumpPhysicalOn;
        wateringDesiredPhysical = wateringWanted && !pumpBlocksWatering;
    }

    /* Насос ресивера */
    if (pumpDesiredPhysical != s_pumpPhysicalOn && (voltageInhibit || pumpLocked || CanToggle(s_pumpLastToggleMs))) {
        s_pumpPhysicalOn = pumpDesiredPhysical;
        HAL_GPIO_WritePin(RELAY_PUMP_PORT, RELAY_PUMP_PIN,
                           pumpDesiredPhysical ? GPIO_PIN_SET : GPIO_PIN_RESET);
        s_pumpLastToggleMs = HAL_GetTick();
#ifndef WATER_STANDALONE
        UART_sendEventPump(PUMP_ID_RECEIVER, pumpWanted, s_pumpPhysicalOn,
                            Timer_GetSessionSeconds(&s_pumpTimer));
#endif
    }

    /* Насос полива */
    if (wateringDesiredPhysical != s_wateringPhysicalOn && (voltageInhibit || wateringLocked || CanToggle(s_wateringLastToggleMs))) {
        s_wateringPhysicalOn = wateringDesiredPhysical;
        HAL_GPIO_WritePin(RELAY_WATERING_PORT, RELAY_WATERING_PIN,
                           wateringDesiredPhysical ? GPIO_PIN_SET : GPIO_PIN_RESET);
        s_wateringLastToggleMs = HAL_GetTick();
#ifndef WATER_STANDALONE
        UART_sendEventPump(PUMP_ID_WATERING, wateringWanted, s_wateringPhysicalOn,
                            Timer_GetSessionSeconds(&s_wateringTimer));
#endif
    }
}

/* ─── Управление насосом ресивера ────────────────────────────────────────── */
void RelayControl_PumpOn(void)
{
    if (pumpLocked) return;
    s_pumpMode = RELAY_PUMP_MODE_FILL;
    s_waitLowArmed = false;
    if (!s_pumpTimer.isActive) {
        Timer_Start(&s_pumpTimer);
    }
}

void RelayControl_PressureFault(void)
{
    // Stop the request but retain AUTO for a confirmed sensor recovery.
    // Never replay a manual fill or turn a disabled mode into AUTO.
    if (s_pumpMode == RELAY_PUMP_MODE_AUTO && !pumpLocked)
        Timer_Stop(&s_pumpTimer);
    else
        RelayControl_PumpOff();
}

void RelayControl_PumpOff(void)
{
    s_pumpMode = RELAY_PUMP_MODE_DISABLED;
    s_waitLowArmed = false;
    if (s_pumpTimer.isActive) {
        Timer_Stop(&s_pumpTimer);
    }
}

void RelayControl_TogglePump(void)
{
    if (s_pumpTimer.isActive) {
        RelayControl_PumpOff();
    } else {
        RelayControl_PumpOn();
    }
}

/* ─── Управление насосом полива ──────────────────────────────────────────── */
void RelayControl_WateringOn(void)
{
    if (wateringLocked || s_wateringTimer.isActive) return;
    Timer_Start(&s_wateringTimer);
}

void RelayControl_WateringOff(void)
{
    if (!s_wateringTimer.isActive) return;
    Timer_Stop(&s_wateringTimer);
}

void RelayControl_ToggleWatering(void)
{
    if (s_wateringTimer.isActive)
        RelayControl_WateringOff();
    else
        RelayControl_WateringOn();
}

/* ─── Состояние насосов ──────────────────────────────────────────────────── */
bool RelayControl_IsPumpActive(void)     { return s_pumpTimer.isActive; }
bool RelayControl_IsWateringActive(void) { return s_wateringTimer.isActive; }

bool RelayControl_IsPumpActuallyOn(void)     { return s_pumpPhysicalOn; }
bool RelayControl_IsWateringActuallyOn(void) { return s_wateringPhysicalOn; }

/* ─── Время работы ───────────────────────────────────────────────────────── */
uint32_t RelayControl_GetPumpTotalSeconds(void)   { return Timer_GetTotalSeconds(&s_pumpTimer); }
uint32_t RelayControl_GetPumpSessionSeconds(void) { return Timer_GetSessionSeconds(&s_pumpTimer); }

uint32_t RelayControl_GetWateringTotalSeconds(void)   { return Timer_GetTotalSeconds(&s_wateringTimer); }
uint32_t RelayControl_GetWateringSessionSeconds(void) { return Timer_GetSessionSeconds(&s_wateringTimer); }

/* ─── Сброс счётчиков ────────────────────────────────────────────────────── */
void RelayControl_ResetPumpCounters(void)
{
    uint32_t startMs   = s_pumpTimer.sessionStartMs;
    bool     isActive  = !voltageInhibit && !pumpLocked && s_pumpTimer.isActive;
    s_pumpTimer        = (RelayTimer_Handle){0};
    if (isActive) {
        s_pumpTimer.isActive       = true;
        s_pumpTimer.sessionStartMs = startMs;
    }
}

void RelayControl_ResetWateringCounters(void)
{
    uint32_t startMs  = s_wateringTimer.sessionStartMs;
    bool     isActive = !voltageInhibit && !wateringLocked && s_wateringTimer.isActive;
    s_wateringTimer   = (RelayTimer_Handle){0};
    if (isActive) {
        s_wateringTimer.isActive       = true;
        s_wateringTimer.sessionStartMs = startMs;
    }
}
