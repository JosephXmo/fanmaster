#pragma once
#include "FanController.h"
void consoleInit();
void serviceConsole(FanController &fan);
void reportStatus(const FanSnapshot &state);
void consoleWrite(const char *text);
