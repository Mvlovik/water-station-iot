#include "settings.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned char page[1024];
static unsigned writes;
static int erase(void) { ++writes; memset(page, 0xff, sizeof(page)); return 0; }
static int program(uint32_t address, uint32_t word) {
    memcpy(page + (address - (uint32_t)(uintptr_t)page), &word, 4);
    return 0;
}
#undef SETTINGS_FLASH_PAGE_ADDR
#define SETTINGS_FLASH_PAGE_ADDR ((uintptr_t)page)
#define HAL_FLASHEx_Erase(a,b) erase()
#define HAL_FLASH_Program(t,a,w) program(a,w)
#include "../stm32/Core/Src/settings.c"

int main(void)
{
    Settings s;
    SettingsV1 v1 = { SETTINGS_MAGIC, 1.7f, 3.9f, 420, 0 };
    v1.crc = _crc32((const uint8_t*)&v1, offsetof(SettingsV1, crc));
    memcpy(page, &v1, sizeof(v1));
    Settings_Load(&s);
    assert(s.pressureOn == 1.7f && s.pumpMaxTimeSession == 420 && s.vgain == 0);
    s.pumpCurrentMax = 6.5f;
    const size_t n = offsetof(Settings, vmin);
    memcpy(page, &s, n);
    uint32_t crc = _crc32(page, n);
    memcpy(page+n, &crc, 4);
    memset(&s, 0, sizeof(s));
    assert(Settings_Load(&s) == HAL_OK);
    assert(s.pumpCurrentMax == 6.5f && s.pressureOff == 3.9f && s.vmin == 207);
    assert(s.locks == 0);
    s.locks = 5;
    s.vmin = 210;
    s.vmax = 245;
    s.vgain = 460;
    assert(Settings_Save(&s) == HAL_OK);
    assert(Settings_Save(&s) == HAL_OK && writes == 1);
    memset(&s, 0, sizeof(s));
    assert(Settings_Load(&s) == HAL_OK && s.vgain == 460 && s.vmax == 245);
    assert(s.locks == 5);
    s.pressureOff = 5.0f;
    assert(Settings_Save(&s) == HAL_ERROR && writes == 1);
    s.pressureOff = 4.9f;
    assert(Settings_ValuesValid(&s));
    s.vmin = 245;
    assert(Settings_Save(&s) == HAL_ERROR && writes == 1);
    memset(page, 0xff, sizeof(page));
    assert(Settings_Load(&s) == HAL_ERROR && s.locks == 1);
    puts("Both previous settings formats, save/reload and range checks OK");
}
