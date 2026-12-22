#include "FanController.h"
#include "tachometer.h"

extern TIM_HandleTypeDef htim3;

namespace {
Tachometer tach;
volatile uint32_t timerBaseUs;

uint32_t tachTimeUs()
{
    // Caller has excluded the TIM2 overflow ISR. Handle a wrap before or
    // during the counter read, including a pending interrupt at the EXTI edge.
    const uint32_t base = timerBaseUs;
    const uint32_t low = TIM2->CNT;
    if (TIM2->SR & TIM_SR_UIF) return base + 65536u + TIM2->CNT;
    return base + low;
}

void startTachClock()
{
    __HAL_RCC_TIM2_CLK_ENABLE();
    const uint32_t pclk = HAL_RCC_GetPCLK1Freq();
    const uint32_t timerHz = (RCC->CFGR & RCC_CFGR_PPRE1) ? 2 * pclk : pclk;
    TIM2->PSC = timerHz / 1000000u - 1;
    TIM2->ARR = 65535;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0;
    // Same preemption priority as EXTI0. Neither ISR can split the other's timestamp.
    HAL_NVIC_SetPriority(TIM2_IRQn, NVIC_GetPriority(FAN_TACH_EXTI_IRQn), 0);
    TIM2->DIER = TIM_DIER_UIE;
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
    TIM2->CR1 = TIM_CR1_CEN;
}

struct Key { GPIO_TypeDef *port; uint16_t pin; };
const Key keys[] = {
    {BTN_K1_GPIO_Port, BTN_K1_Pin}, {BTN_K2_GPIO_Port, BTN_K2_Pin},
    {BTN_K3_GPIO_Port, BTN_K3_Pin}, {BTN_K4_GPIO_Port, BTN_K4_Pin}
};
}

bool buttonPressed(size_t index)
{
    return HAL_GPIO_ReadPin(keys[index].port, keys[index].pin) == GPIO_PIN_RESET;
}

void FanPowerOutput::setEnabled(bool enabled)
{
    HAL_GPIO_WritePin(RLY_FANPWR_GPIO_Port, RLY_FANPWR_Pin,
        enabled == Config::Power::RELAY_ACTIVE_HIGH ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void FanController::initializePowerOutput()
{
    FanPowerOutput::setEnabled(false);
}

bool FanController::begin()
{
    initializePowerOutput();
    applyDutyLocked(0);
    // Load the compare preload before enabling the channel.
    htim3.Instance->EGR = TIM_EGR_UG;
    startTachClock();
    resetRpmWindow();
    lastRpmSampleMs_ = millis();
    return HAL_TIM_PWM_Start(&htim3, TIM_CHANNEL_4) == HAL_OK;
}

void FanController::applyDutyLocked(uint8_t percent)
{
    percent = std::min<uint8_t>(percent, 100);
    const uint32_t ticks = __HAL_TIM_GET_AUTORELOAD(&htim3) + 1;
    const uint32_t highPercent = Config::Fan::PWM_INVERTED ? 100 - percent : percent;
    __HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_4, ticks * highPercent / 100);
    currentDutyPercent_ = percent;
}

extern "C" void TIM2_IRQHandler()
{
    if (TIM2->SR & TIM_SR_UIF) {
        TIM2->SR = 0;
        timerBaseUs += 65536u;
    }
}

extern "C" void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    if (pin == FAN_TACH_Pin && (TIM2->CR1 & TIM_CR1_CEN)) tach.edge(tachTimeUs());
}

void FanController::resetRpmWindow()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    tach.reset();
    __set_PRIMASK(mask);
}

bool FanController::readPeriodRpm(float &rpm)
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    tach.expire(tachTimeUs());
    const Tachometer snapshot = tach;
    __set_PRIMASK(mask);
    return snapshot.read(rpm);
}
