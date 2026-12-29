// settings.h
#ifndef INC_SETTINGS_H_
#define INC_SETTINGS_H_

#include "stm32f0xx_hal.h"
#include <stdint.h>

// Последняя страница Flash STM32F042K6 (32KB, страницы по 1KB)
#define SETTINGS_FLASH_PAGE_ADDR   0x08007C00UL
#define SETTINGS_FLASH_PAGE_SIZE   1024U

#define SETTINGS_MAGIC             0xDEADBEEFUL

#define GUARD_VOLTAGE 1u
#define GUARD_PUMP_LOW 2u
#define GUARD_WATER_LOW 4u
#define GUARD_TIMEOUT 8u
#define GUARD_DEFAULT 14u
// Значения по умолчанию
#define SETTINGS_DEFAULT_P_ON      2.0f
#define SETTINGS_DEFAULT_P_OFF     3.5f
#define SETTINGS_DEFAULT_PUMP_MAX_TIME_SESSION    600
#define SETTINGS_DEFAULT_PUMP_I_MIN      2.0f
#define SETTINGS_DEFAULT_PUMP_I_MAX      7.0f
#define SETTINGS_DEFAULT_WATER_I_MIN     2.5f
#define SETTINGS_DEFAULT_WATER_I_MAX     8.0f

typedef struct {
    uint32_t magic;        // Признак валидности
    float    pressureOn;   // Нижний порог — включить насос
    float    pressureOff;  // Верхний порог — выключить насос
    uint32_t pumpMaxTimeSession;  // Макс. время сессии в СЕКУНДАХ
    float    pumpCurrentMin;      // Нижняя граница тока насоса, А
    float    pumpCurrentMax;      // Верхняя граница тока насоса, А
    float    wateringCurrentMin;  // Нижняя граница тока полива, А
    float    wateringCurrentMax;  // Верхняя граница тока полива, А
    uint16_t vmin, vmax, vgain, locks;
    uint8_t pumpTrip, waterTrip;   // 0.1 A with relay off
    uint8_t lowDelay, highDelay;    // 0.1 s
    uint32_t protections;     // GUARD_*; aligned flash word
    uint32_t crc;          // CRC32 для проверки целостности
} Settings;

HAL_StatusTypeDef Settings_Load(Settings *s);
HAL_StatusTypeDef Settings_Save(const Settings *s);
void              Settings_SetDefaults(Settings *s);
uint8_t           Settings_ValuesValid(const Settings *s);
uint8_t           Settings_IsValid(const Settings *s);

#endif /* INC_SETTINGS_H_ */
