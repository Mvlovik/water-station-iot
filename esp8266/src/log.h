#pragma once

#include <Arduino.h>
#include <stdint.h>

#define LOG_CATEGORY_LEN 12
#define LOG_MESSAGE_LEN  180
#define LOG_QUEUE_SIZE   24

struct LogEntry {
    uint32_t ms;
    char     category[LOG_CATEGORY_LEN];
    char     message[LOG_MESSAGE_LEN];
};

void Log_Init(void);
void Log_Add(const char *category, const char *message);
void Log_Addf(const char *category, const char *fmt, ...);
void Log_Flush(void);
void Log_Json(String &out, uint8_t maxEntries);
