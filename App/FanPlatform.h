#pragma once
#include "Config.h"

#ifdef FANMASTER_BLUEPILL
#include "main.h"

inline uint32_t millis() { return HAL_GetTick(); }
// Only the foreground loop accesses controller state. EXTI owns a separate counter.
struct FanStateMutex {};
struct FanStateGuard { explicit FanStateGuard(FanStateMutex &) {} };
namespace FanPowerOutput { void setEnabled(bool enabled); }
inline void beginButton(size_t) {} // CubeMX initializes the input pins.
bool buttonPressed(size_t index);
#else
#include <mutex>
using FanStateMutex = std::mutex;
using FanStateGuard = std::lock_guard<std::mutex>;
inline void beginButton(size_t index) {
    pinMode(Config::Buttons::PINS[index], Config::Buttons::ENABLE_INTERNAL_PULLUPS ? INPUT_PULLUP : INPUT);
}
inline bool buttonPressed(size_t index) {
    return digitalRead(Config::Buttons::PINS[index]) == LOW;
}
#endif
