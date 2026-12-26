#include "../stm32/Core/Inc/mains.h"
#include "../stm32/Core/Inc/protocol.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    uint16_t dv;
    for (unsigned int hz = 50; hz <= 60; hz += 10) {
        for (int bias = 1500; bias <= 2500; bias += 500) {
            MainsWindow w = { .rms10 = UINT16_MAX };
            for (int i = 0; i <= 200; ++i) {
                double sample = bias + 500 * sqrt(2.) * sin(6.28318530718 * hz * i / 1000.);
                mains_sample(&w, UINT32_MAX - 100u + i, (uint16_t)lround(sample));
                if (i < 200) assert(w.rms10 == UINT16_MAX);
            }
            assert(abs(w.rms10 - 5000) < 6);
            assert(mains_state(w.rms10, 460, 207, 253, &dv) == 1);
            assert(abs(dv - 2300) <= 3);
        }
    }
    assert(mains_state(2070, 1000, 207, 253, &dv) == 1);
    assert(mains_state(2530, 1000, 207, 253, &dv) == 1);
    assert(mains_state(2069, 1000, 207, 253, &dv) == 2);
    assert(mains_state(2531, 1000, 207, 253, &dv) == 3);
    assert(mains_state(0, 460, 207, 253, &dv) == 2);
    assert(mains_state(5000, 0, 207, 253, &dv) == 0);
    assert(mains_state(UINT16_MAX, 460, 207, 253, &dv) == 4);
    MainsWindow w = {0};
    for (int i=0; i<=200; ++i) mains_sample(&w, i, i == 17 ? 4095 : 2048);
    assert(w.rms10 == UINT16_MAX);
    mains_sample(&w, 409, 2000);
    assert(w.rms10 == UINT16_MAX);
    puts("RMS, tick rollover, clipping, gaps, low/high limits OK");
}
