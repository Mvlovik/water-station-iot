#include "config.h"

#include <LittleFS.h>
#include <string.h>

static const char *kConfigPath = "/config.bin";

AppConfig g_config;

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (dst_size == 0) return;
    if (src == nullptr) src = "";
    strncpy(dst, src, dst_size - 1);
    dst[dst_size - 1] = '\0';
}

void Config_Defaults(AppConfig &cfg)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = CONFIG_MAGIC;
    cfg.version = CONFIG_VERSION;
    copy_str(cfg.ssid, sizeof(cfg.ssid), "");
    copy_str(cfg.pass, sizeof(cfg.pass), "");
    copy_str(cfg.host, sizeof(cfg.host), "192.168.10.1");
    cfg.port = 8082;
    copy_str(cfg.device, sizeof(cfg.device), "water");
}

bool Config_Load(AppConfig &cfg)
{
    Config_Defaults(cfg);

    if (!LittleFS.begin()) {
        LittleFS.format();
        if (!LittleFS.begin()) return false;
    }

    File f = LittleFS.open(kConfigPath, "r");
    if (!f) return false;

    AppConfig tmp;
    size_t n = f.readBytes((char *)&tmp, sizeof(tmp));
    f.close();

    if (n != sizeof(tmp) || tmp.magic != CONFIG_MAGIC ||
        tmp.version != CONFIG_VERSION) {
        return false;
    }

    tmp.ssid[sizeof(tmp.ssid) - 1] = '\0';
    tmp.pass[sizeof(tmp.pass) - 1] = '\0';
    tmp.host[sizeof(tmp.host) - 1] = '\0';
    tmp.device[sizeof(tmp.device) - 1] = '\0';
    cfg = tmp;
    return true;
}

bool Config_Save(const AppConfig &cfg)
{
    if (!LittleFS.begin()) {
        LittleFS.format();
        if (!LittleFS.begin()) return false;
    }

    AppConfig tmp = cfg;
    tmp.magic = CONFIG_MAGIC;
    tmp.version = CONFIG_VERSION;
    tmp.ssid[sizeof(tmp.ssid) - 1] = '\0';
    tmp.pass[sizeof(tmp.pass) - 1] = '\0';
    tmp.host[sizeof(tmp.host) - 1] = '\0';
    tmp.device[sizeof(tmp.device) - 1] = '\0';

    File f = LittleFS.open("/config.new", "w");
    if (!f) return false;
    size_t n = f.write((const uint8_t *)&tmp, sizeof(tmp));
    f.close();
    return n == sizeof(tmp) && LittleFS.rename("/config.new", kConfigPath);
}
