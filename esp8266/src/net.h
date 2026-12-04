#pragma once

#include <Arduino.h>

enum NetState {
    NET_BOOT = 0,
    NET_STA_WIFI,
    NET_STA_TCP,
    NET_ONLINE,
    NET_RECONNECT,
    NET_AP
};

void Net_Init(void);
void Net_Loop(void);

bool Net_IsOnline(void);
bool Net_IsAp(void);
bool Net_ConsumeConnected(void);

bool Net_SendLine(const String &line);
bool Net_PollLine(String &line);

void Net_StatusJson(String &out);
void Net_RequestReconnect(void);
