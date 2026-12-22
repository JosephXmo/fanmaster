#pragma once
#include "FanController.h"

void serviceNetwork(FanController &fan, const ClimateSample &sample);
void serviceLocalControls();
void reportNetwork();
const char *connectedStationIp();
