#pragma once
#include <cstdint>

struct ClimateSample {
    bool valid = false;
    float temperatureC = 0.0f;
    float humidityPercent = 0.0f;
    uint32_t sampledAtMs = 0;
};
