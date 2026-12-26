#pragma once
#include <stdint.h>
#include <math.h>

typedef struct {
    uint32_t start, last, sum, squares;
    uint16_t count, rms10;
    uint8_t clipped;
} MainsWindow;

/* At most 200 samples of 12 bits: even the sum of squares fits uint32_t.
   Measure AC only, tracking the amplifier bias independently each window. */
static inline void mains_sample(MainsWindow *w, uint32_t ms, uint16_t raw)
{
    if (w->count && w->last == ms) return;
    if (w->count && ms - w->start >= 200u) {
        uint16_t result = UINT16_MAX;
        if (!w->clipped && w->count >= 190 && ms - w->start <= 205u) {
            float mean = (float)w->sum / w->count;
            float var = (float)w->squares / w->count - mean * mean;
            if (mean > 250 && mean < 3845)
                result = var > 0 ? (uint16_t)(sqrtf(var) * 10.f + .5f) : 0;
        }
        *w = (MainsWindow){ .rms10 = result };
    }
    if (!w->count) w->start = ms;
    w->last = ms;
    w->count++;
    w->sum += raw;
    w->squares += (uint32_t)raw * raw;
    if (raw < 5 || raw > 4090) w->clipped = 1;
}

static inline uint8_t mains_state(uint16_t rms10, uint16_t gain, uint16_t lo,
                                  uint16_t hi, uint16_t *dv)
{
    *dv = 0;
    if (!gain) return 0;
    if (rms10 == UINT16_MAX) return 4;
    *dv = ((uint32_t)rms10 * gain + 500u) / 1000u;
    return *dv < lo * 10u ? 2 : *dv > hi * 10u ? 3 : 1;
}
