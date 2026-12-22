#include "app.h"
#include "network.h"
#include "ButtonControls.h"
#include "console.h"
#include "peripherals.h"
#include "settings.h"

namespace {
FanController fan;
ButtonInputs buttons;
ButtonControls controls;
bool ledEnabled = true;
bool hint;
uint32_t hintSince;

void updateLed(float rpm)
{
    using namespace Config::StatusLed;
    static bool active, on;
    static uint32_t changed;
    bool next = false;
    const uint32_t now = millis();
    const bool running = ledEnabled && rpm > 0;
    if (running) {
        const float response = std::clamp((rpm-SLOW_RPM)/(FAST_RPM-SLOW_RPM), 0.f, 1.f);
        const uint32_t interval = SLOW_FLASH_INTERVAL_MS -
            uint32_t((SLOW_FLASH_INTERVAL_MS-FAST_FLASH_INTERVAL_MS)*response);
        const uint32_t duration = on ? FLASH_ON_TIME_MS : interval-FLASH_ON_TIME_MS;
        next = !active || (now-changed>=duration ? !on : on);
    }
    active = running;
    if (on != next) {
        on = next;
        changed = now;
        HAL_GPIO_WritePin(Onboard_LED_GPIO_Port, Onboard_LED_Pin, on ? GPIO_PIN_RESET : GPIO_PIN_SET);
    }
}
}

extern "C" void Fanmaster_Init()
{
    consoleInit();
    loadSettings(fan);
    if (!fan.begin()) Error_Handler();
    buttons.begin();
    peripheralsInit();
    reportStatus(fan.snapshot());
}

void serviceLocalControls()
{
    const auto climate = sampleClimate();
    fan.updateTemperature(climate);
    fan.updatePower();
    buttons.update();
    const auto state = fan.snapshot();
    const auto actions = controls.update(buttons,state.powerEnabled,state.waitingForPowerKey);
    if (actions.powerHintRequested) { hint=true; hintSince=millis(); }
    if (actions.powerOffRequested) fan.setPowerEnabled(false);
    if (actions.powerOnRequested) fan.setPowerEnabled(true);
    if (actions.direction) fan.adjustSetting(actions.direction,actions.fine);
    if (actions.toggleLed) ledEnabled = !ledEnabled;
    if (actions.modeSwitchRequested) fan.toggleMode();
    serviceConsole(fan);
    float rpm;
    if (fan.updateRpm(rpm)) reportStatus(fan.snapshot());
    const auto updated = fan.snapshot();
    updateLed(updated.rpm);
    if (updated.powerEnabled || millis()-hintSince>=Config::Power::HINT_MS) hint=false;
    updateDisplay(updated,climate,hint);
    saveChangedSettings(fan);
}

extern "C" void Fanmaster_Update()
{
    serviceLocalControls();
    serviceNetwork(fan,sampleClimate());
    __WFI(); // SysTick and the TACH EXTI wake the foreground loop.
}
