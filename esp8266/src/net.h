#pragma once

#include <Arduino.h>

void Net_Init(void);
void Net_Loop(void);

bool Net_IsOnline(void);
bool Net_ConsumeConnected(void);

bool Net_SendLine(const String &line);
bool Net_PollLine(String &line);

void Net_PrintAPKey();
