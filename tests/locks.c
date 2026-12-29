#include <assert.h>
#include <stdio.h>
#include "stm32f0xx_hal.h"
#undef HAL_GetTick
static uint32_t ms, pins;
#define HAL_GetTick() ms
#define GPIO_PIN_4 16u
#define GPIO_PIN_5 32u
#define GPIO_PIN_SET 1
#define GPIO_PIN_RESET 0
#define HAL_GPIO_WritePin(port, pin, state) do { if (state) pins |= pin; else pins &= ~(pin); } while (0)
#include "../stm32/Core/Src/relay_control.c"
void UART_sendEventPump(uint8_t id, bool cmd, bool actual, uint32_t seconds) {}

int main(void) {
    RelayControl_Init();
    RelayControl_SetThresholds(2.5f, 3.0f);
    ms = 2000;
    RelayControl_UpdatePump(1);
    RelayControl_Tick();
    assert(pins == GPIO_PIN_4);
    RelayControl_PressureFault();
    assert(!RelayControl_IsPumpActive() && RelayControl_GetPumpMode() == RELAY_PUMP_MODE_AUTO);
    RelayControl_UpdatePump(1);
    assert(RelayControl_IsPumpActive());
    RelayControl_SetLocks(LOCK_PUMP);
    RelayControl_PressureFault();
    assert(RelayControl_GetPumpMode() == RELAY_PUMP_MODE_DISABLED);
    assert(!pins);
    RelayControl_WateringOn();
    RelayControl_Tick();
    assert(pins == GPIO_PIN_5);
    RelayControl_SetLocks(LOCK_STATION | LOCK_PUMP);
    assert(!pins);
    ms += 2000;
    RelayControl_SetPumpMode(RELAY_PUMP_MODE_FILL, 0);
    RelayControl_SetPumpMode(RELAY_PUMP_MODE_WAIT_LOW, 0);
    RelayControl_SetPumpMode(RELAY_PUMP_MODE_AUTO, 0);
    RelayControl_UpdatePump(0);
    RelayControl_TogglePump();
    RelayControl_ToggleWatering();
    RelayControl_SetWateringPriority(true);
    RelayControl_Tick();
    assert(!pins && !RelayControl_IsPumpActive() && !RelayControl_IsWateringActive());
    RelayControl_SetLocks(LOCK_PUMP);
    RelayControl_PumpOn();
    RelayControl_Tick();
    assert(!pins);
    RelayControl_SetLocks(LOCK_WATER);
    RelayControl_WateringOn();
    RelayControl_SetPumpMode(RELAY_PUMP_MODE_AUTO, 1);
    RelayControl_Tick();
    assert(pins == GPIO_PIN_4 && !RelayControl_IsWateringActive());
    RelayControl_InhibitVoltage(true);
    RelayControl_Tick();
    assert(!pins);
    RelayControl_SetLocks(0);
    RelayControl_WateringOn();
    RelayControl_SetWateringPriority(true);
    ms += 2000;
    RelayControl_Tick();
    assert(!pins);
    RelayControl_InhibitVoltage(false);
    RelayControl_Tick();
    assert(pins == GPIO_PIN_5);
    RelayControl_InhibitVoltage(true);
    RelayControl_Tick();
    assert(!pins);
    puts("Immediate shutoff, priority, automatic, manual and nested locks OK");
}
