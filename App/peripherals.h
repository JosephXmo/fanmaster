#pragma once
#include "FanController.h"

void peripheralsInit();
ClimateSample sampleClimate();
void updateDisplay(const FanSnapshot &state, const ClimateSample &sample, bool powerHint);
uint32_t flashJedecId();
