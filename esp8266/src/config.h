#pragma once

#include <Arduino.h>

#define CONFIG_MAGIC   0x57535431u   /* "WST1" */
#define CONFIG_VERSION 1u

struct AppConfig {
    uint32_t magic;
    uint16_t version;
    char     ssid[33];
    char     pass[65];
    char     host[64];
    uint16_t port;
    char     device[32];
};

extern AppConfig g_config;

void Config_Defaults(AppConfig &cfg);
bool Config_Load(AppConfig &cfg);
bool Config_Save(const AppConfig &cfg);
