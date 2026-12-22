#pragma once
#include "FanController.h"
void loadSettings(FanController &fan);
void saveChangedSettings(FanController &fan);

struct WifiCredentials {
    char ssid[33];
    char password[65];
};
const WifiCredentials &savedWifi();
bool saveWifi(FanController &fan, const WifiCredentials &credentials);
