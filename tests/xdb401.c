// cc -Itests/xdb_mock -Istm32/Core/Inc tests/xdb401.c -o test_sensor
#include <assert.h>
#include <stdio.h>
#include "../stm32/Core/Src/xdb401.c"

static XDB401_Handle sensor;
static I2C_HandleTypeDef bus;

static void reset(bool running) {
    ms = 1401; // ADC zero calibration can finish after the first second.
    failP = failT = 0;
    raw = 0x200000; // 1.25 bar
    temp = 0x1480;  // 20.5 C
    XDB401_Init(&sensor, &bus);
    XDB401_SetPumpRunning(&sensor, running);
}

static void advance(unsigned duration) {
    while (duration--) {
        XDB401_Poll(&sensor);
        ++ms;
    }
}

int main(void) {
    reset(false);
    assert(!XDB401_IsDataValid(&sensor));
    advance(500);
    assert(XDB401_IsDataValid(&sensor) && !sensor.eventCount);
    assert(sensor.tempValid && sensor.lastTemperatureC == 20.5f);
    failT = 1;
    advance(60000);
    assert(!sensor.tempValid && XDB401_IsDataValid(&sensor));
    failT = 0;
    temp = 0xfd80;
    advance(500);
    assert(sensor.tempValid && sensor.lastTemperatureC == -2.5f);
    temp = 0;
    advance(500);
    assert(sensor.tempValid && sensor.lastTemperatureC == 0);
    reset(false);
    failT = 1;
    advance(500);
    assert(!sensor.tempValid);
    reset(false);
    for (int i = 0; i < 620; ++i) {
        temp ^= 1;
        advance(100);
    }
    assert(sensor.frozenWarned && XDB401_IsDataValid(&sensor));
    reset(true);
    advance(11000);
    assert(sensor.frozen && !XDB401_IsDataValid(&sensor));
    XDB401_SetPumpRunning(&sensor, false);
    advance(1200);
    raw += 50000;
    advance(100);
    raw -= 50000;
    advance(6000);
    assert(!XDB401_IsDataValid(&sensor));
    raw += 50000;
    advance(6000);
    assert(XDB401_IsDataValid(&sensor));
    for (int pattern = 0; pattern < 2; ++pattern) {
        reset(true);
        for (int i = 0; i < 110; ++i) {
            raw = i % 2 ? (pattern ? 0x700000 : 0x200001) : 0x200000;
            advance(100);
        }
        assert(!XDB401_IsDataValid(&sensor));
    }
    reset(true);
    for (int i = 0; i < 250; ++i) {
        raw += 1000;
        advance(100);
    }
    assert(XDB401_IsDataValid(&sensor));
    failP = 1;
    advance(650);
    assert(!XDB401_IsDataValid(&sensor));
    reset(false);
    raw = 0x800000;
    advance(1000);
    assert(!XDB401_IsDataValid(&sensor));
    puts("XDB401 startup, noise, recovery, loss, motion and temperature OK");
}
