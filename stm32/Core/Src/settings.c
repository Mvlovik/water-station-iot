#include "settings.h"
#include <stddef.h>
#include <string.h>

// ----------------------------------------------------------------
// Простой CRC32 без таблиц
// ----------------------------------------------------------------
static uint32_t _crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFUL;
    while (len--) {
        crc ^= *data++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xEDB88320UL & -(crc & 1));
        }
    }
    return ~crc;
}

static uint32_t _calcCrc(const Settings *s)
{
    return _crc32((const uint8_t *)s, offsetof(Settings, crc));
}

// ----------------------------------------------------------------
// Публичные функции
// ----------------------------------------------------------------
static void trip_defaults(Settings *s)
{
    s->protections = GUARD_DEFAULT;
    s->pumpTrip = s->waterTrip = 15;
    s->lowDelay = s->highDelay = 30;
}

void Settings_SetDefaults(Settings *s)
{
    memset(s, 0, sizeof(*s));
    trip_defaults(s);
    s->magic       = SETTINGS_MAGIC;
    s->vmin = 207;
    s->vmax = 253;
    s->pressureOn  = SETTINGS_DEFAULT_P_ON;
    s->pressureOff = SETTINGS_DEFAULT_P_OFF;
    s->pumpMaxTimeSession = SETTINGS_DEFAULT_PUMP_MAX_TIME_SESSION;
    s->pumpCurrentMin = SETTINGS_DEFAULT_PUMP_I_MIN;
    s->pumpCurrentMax = SETTINGS_DEFAULT_PUMP_I_MAX;
    s->wateringCurrentMin = SETTINGS_DEFAULT_WATER_I_MIN;
    s->wateringCurrentMax = SETTINGS_DEFAULT_WATER_I_MAX;
    s->crc = _calcCrc(s);
}

uint8_t Settings_ValuesValid(const Settings *s)
{
    if (s->protections > 15 || ((s->protections & GUARD_VOLTAGE) && !s->vgain)) return 0;
    if (!s->pumpTrip || !s->waterTrip || !s->lowDelay || !s->highDelay ||
        s->lowDelay > 100 || s->highDelay > 100) return 0;
    if (s->locks > 7 || s->vmin < 1 || s->vmin >= s->vmax || s->vmax > 400 || s->vgain > 10000) return 0;
    if (s->pressureOn  <= 0.0f)      return 0;
    if (s->pressureOff <= 0.0f)      return 0;
    if (s->pumpMaxTimeSession == 0)  return 0;
    if (s->pressureOn  >= s->pressureOff) return 0;

    if (s->pressureOn > 4.9f) return 0;
    if (s->pressureOff > 4.9f) return 0;
    if (s->pumpMaxTimeSession > 86400U) return 0;

    if (s->pumpCurrentMin < 0.0f) return 0;
    if (s->pumpCurrentMax <= s->pumpCurrentMin) return 0;
    if (s->pumpCurrentMax > 30.0f) return 0;

    if (s->wateringCurrentMin < 0.0f) return 0;
    if (s->wateringCurrentMax <= s->wateringCurrentMin) return 0;
    if (s->wateringCurrentMax > 30.0f) return 0;

    return 1;
}

uint8_t Settings_IsValid(const Settings *s)
{
    if (s->magic != SETTINGS_MAGIC)  return 0;
    if (s->crc   != _calcCrc(s))     return 0;
    return Settings_ValuesValid(s);
}

/* Old on-flash layout before current limits were added. */
typedef struct {
    uint32_t magic;
    float    pressureOn;
    float    pressureOff;
    uint32_t pumpMaxTimeSession;
    uint32_t crc;
} SettingsV1;

HAL_StatusTypeDef Settings_Load(Settings *s)
{
    // Читаем прямо из Flash — она маппируется в адресное пространство
    memcpy(s, (const void *)SETTINGS_FLASH_PAGE_ADDR, sizeof(Settings));

    if (Settings_IsValid(s)) {
        return HAL_OK;
    }

    /* The previous CRC occupied the first four bytes of the new tail. */
    uint32_t previous_crc;
    if (s->magic == SETTINGS_MAGIC &&
        s->protections == _crc32((const uint8_t *)s, offsetof(Settings, protections))) {
        s->protections = GUARD_DEFAULT;
        s->crc = _calcCrc(s);
        if (Settings_ValuesValid(s)) return HAL_OK;
    }
    memcpy(&previous_crc, &s->pumpTrip, sizeof(previous_crc));
    if (s->magic == SETTINGS_MAGIC &&
        previous_crc == _crc32((const uint8_t *)s, offsetof(Settings, pumpTrip))) {
        trip_defaults(s);
        s->crc = _calcCrc(s);
        if (Settings_ValuesValid(s)) return HAL_OK;
    }
    memcpy(&previous_crc, &s->vmin, sizeof(previous_crc));
    if (s->magic == SETTINGS_MAGIC &&
        previous_crc == _crc32((const uint8_t *)s, offsetof(Settings, vmin))) {
        trip_defaults(s);
        s->vmin = 207;
        s->vmax = 253;
        s->vgain = 0;
        s->locks = 0;
        s->crc = _calcCrc(s);
        if (Settings_ValuesValid(s)) return HAL_OK; /* persist on first edit */
    }

    /* Migrate the old 10-field layout, keeping pressure thresholds and the
       pump timeout. Current limits get their defaults. */
    SettingsV1 old;
    memcpy(&old, (const void *)SETTINGS_FLASH_PAGE_ADDR, sizeof(old));
    uint32_t old_crc = _crc32((const uint8_t *)&old, offsetof(SettingsV1, crc));
    if (old.magic == SETTINGS_MAGIC && old.crc == old_crc) {
        Settings_SetDefaults(s);
        s->pressureOn = old.pressureOn;
        s->pressureOff = old.pressureOff;
        s->pumpMaxTimeSession = old.pumpMaxTimeSession;
        if (Settings_ValuesValid(s)) {
            s->crc = _calcCrc(s);
            return HAL_ERROR; /* main saves the new layout */
        }
    }

    Settings_SetDefaults(s);
    // An interrupted erase or bad CRC must not silently release a lock.
    s->locks = 1;
    s->crc = _calcCrc(s);
    return HAL_ERROR;
}

HAL_StatusTypeDef Settings_Save(const Settings *s)
{
    HAL_StatusTypeDef status;

    // Пересчитываем CRC перед записью
    Settings tmp = *s;
    tmp.crc = _calcCrc(&tmp);

    /* UART retries must not erase the page when the same config is resent. */
    if (!Settings_IsValid(&tmp)) return HAL_ERROR;
    if (!memcmp(&tmp, (const void *)SETTINGS_FLASH_PAGE_ADDR, sizeof(tmp))) return HAL_OK;
    status = HAL_FLASH_Unlock();
    if (status != HAL_OK) return status;

    FLASH_EraseInitTypeDef eraseInit = {
        .TypeErase   = FLASH_TYPEERASE_PAGES,
        .PageAddress = SETTINGS_FLASH_PAGE_ADDR,
        .NbPages     = 1
    };
    uint32_t pageError = 0;
    status = HAL_FLASHEx_Erase(&eraseInit, &pageError);
    if (status != HAL_OK) {
        HAL_FLASH_Lock();
        return status;
    }

    const uint32_t *src  = (const uint32_t *)&tmp;
    uint32_t        addr = SETTINGS_FLASH_PAGE_ADDR;
    uint32_t        words = (sizeof(Settings) + 3) / 4;

    for (uint32_t i = 0; i < words; i++) {
        status = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr, src[i]);
        if (status != HAL_OK) {
            HAL_FLASH_Lock();
            return status;
        }
        addr += 4;
    }

    HAL_FLASH_Lock();
    return memcmp(&tmp, (const void *)SETTINGS_FLASH_PAGE_ADDR, sizeof(tmp)) == 0
        ? HAL_OK : HAL_ERROR;
}
