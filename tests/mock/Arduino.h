#pragma once
#include <stdint.h>
class String;
extern uint32_t clock_ms;
inline uint32_t millis() { return clock_ms; }
