#include "log.h"
#include "net.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static LogEntry s_buf[LOG_QUEUE_SIZE];
static uint8_t  s_head = 0;   /* самый старый */
static uint8_t  s_count = 0;
static uint32_t s_last_flush_ms = 0;

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (dst_size == 0) return;
    if (src == nullptr) src = "";
    strncpy(dst, src, dst_size - 1);
    dst[dst_size - 1] = '\0';
}

static void json_escape(String &out, const char *s)
{
    if (s == nullptr) return;
    for (const char *p = s; *p; ++p) {
        char c = *p;
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if ((uint8_t)c < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
}

void Log_Init(void)
{
    memset(s_buf, 0, sizeof(s_buf));
    s_head = 0;
    s_count = 0;
    s_last_flush_ms = 0;
}

void Log_Add(const char *category, const char *message)
{
    if (s_count >= LOG_QUEUE_SIZE) {
        /* Держим последние записи: выкидываем самую старую. */
        s_head = (uint8_t)((s_head + 1u) % LOG_QUEUE_SIZE);
        s_count--;
    }
    uint8_t idx = (uint8_t)((s_head + s_count) % LOG_QUEUE_SIZE);
    LogEntry &e = s_buf[idx];
    e.ms = millis();
    copy_str(e.category, sizeof(e.category), category);
    copy_str(e.message, sizeof(e.message), message);
    s_count++;
}

void Log_Addf(const char *category, const char *fmt, ...)
{
    char tmp[LOG_MESSAGE_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    Log_Add(category, tmp);
}

void Log_Flush(void)
{
    if (!Net_IsOnline() || s_count == 0) return;

    uint32_t now = millis();
    if ((now - s_last_flush_ms) < 50u) return;
    s_last_flush_ms = now;

    /* Не больше двух строк за цикл, чтобы не блокировать UART/сеть. */
    for (uint8_t sent = 0; sent < 2u && s_count > 0; ++sent) {
        const LogEntry &e = s_buf[s_head];

        String line = "{\"type\":\"log\",\"category\":\"";
        json_escape(line, e.category);
        line += "\",\"message\":\"";
        json_escape(line, e.message);
        line += "\"}";

        if (!Net_SendLine(line)) break;

        s_head = (uint8_t)((s_head + 1u) % LOG_QUEUE_SIZE);
        s_count--;
    }
}

void Log_Json(String &out, uint8_t maxEntries)
{
    uint8_t total = s_count;
    uint8_t skip = 0;
    if (total > maxEntries) {
        skip = (uint8_t)(total - maxEntries);
        total = maxEntries;
    }

    out = "{\"logs\":[";
    for (uint8_t i = 0; i < total; ++i) {
        const LogEntry &e = s_buf[(s_head + skip + i) % LOG_QUEUE_SIZE];
        if (i) out += ',';
        out += "{\"t\":";
        out += String(e.ms / 1000u);
        out += ",\"c\":\"";
        json_escape(out, e.category);
        out += "\",\"m\":\"";
        json_escape(out, e.message);
        out += "\"}";
    }
    out += "]}";
}
