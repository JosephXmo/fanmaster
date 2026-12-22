#include "peripherals.h"
#include "network.h"
#include "W25q64.h"
#include "AssetFormat.h"
#include "oled_frame.h"
#include <cstring>

extern I2C_HandleTypeDef hi2c1;
extern SPI_HandleTypeDef hspi1;

namespace {
constexpr uint16_t oled = Config::I2c::OLED_ADDRESS << 1;
constexpr uint16_t sensor = Config::I2c::SHT30_ADDRESS << 1;
bool displayReady;
uint32_t jedec;

bool displayCommand(const uint8_t *bytes, uint16_t count)
{
    return HAL_I2C_Mem_Write(&hi2c1, oled, 0, I2C_MEMADD_SIZE_8BIT,
                             const_cast<uint8_t *>(bytes), count, 10) == HAL_OK;
}

enum class View { Unknown, Status, Boot, Hint, Off };
View view = View::Unknown;
OledFrame frame;
OledFrame displayed;
bool screenOn;

bool sendFrame()
{
    for (unsigned page = 0; page < OledFrame::height / 8; ++page) {
        auto &pixels = frame.pages[page];
        auto &previous = displayed.pages[page];
        unsigned first = 0, end = OledFrame::width;
        if (view != View::Unknown) {
            while (first < end && previous[first] == pixels[first]) ++first;
            if (first == end) continue;
            while (previous[end - 1] == pixels[end - 1]) --end;
        }
        const uint8_t position[] = {uint8_t(0xb0 | page), uint8_t(first & 15), uint8_t(0x10 | (first >> 4))};
        if (!displayCommand(position, sizeof(position)) ||
            HAL_I2C_Mem_Write(&hi2c1, oled, 0x40, I2C_MEMADD_SIZE_8BIT, pixels + first,
                              end - first, 30) != HAL_OK)
            return false;
        memcpy(previous + first, pixels + first, end - first);
    }
    return true;
}

bool crcValid(const uint8_t *word)
{
    uint8_t crc = 0xff;
    for (unsigned i=0; i<2; ++i) {
        crc ^= word[i];
        for (unsigned bit=0; bit<8; ++bit)
            crc = (crc & 0x80) ? (crc << 1) ^ 0x31 : (crc << 1);
    }
    return crc == word[2];
}
}

void peripheralsInit()
{
    uint8_t wake = 0xab;
    HAL_GPIO_WritePin(SPI1_CS_Manual_GPIO_Port, SPI1_CS_Manual_Pin, GPIO_PIN_RESET);
    HAL_SPI_Transmit(&hspi1, &wake, 1, 5);
    HAL_GPIO_WritePin(SPI1_CS_Manual_GPIO_Port, SPI1_CS_Manual_Pin, GPIO_PIN_SET);
    HAL_Delay(1);
    uint8_t tx[] = {0x9f,0,0,0}, rx[4]{};
    HAL_GPIO_WritePin(SPI1_CS_Manual_GPIO_Port, SPI1_CS_Manual_Pin, GPIO_PIN_RESET);
    if (HAL_SPI_TransmitReceive(&hspi1, tx, rx, 4, 5) == HAL_OK)
        jedec = (uint32_t(rx[1]) << 16) | (uint32_t(rx[2]) << 8) | rx[3];
    HAL_GPIO_WritePin(SPI1_CS_Manual_GPIO_Port, SPI1_CS_Manual_Pin, GPIO_PIN_SET);
    const uint8_t init[] = {0xae,0xd5,0x80,0xa8,63,0xd3,0,0x40,0x8d,0x14,0x20,2,
                           0xa1,0xc8,0xda,0x12,0x81,0xcf,0xd9,0xf1,0xdb,0x40,0xa4,0xa6};
    displayReady = displayCommand(init, sizeof(init));
}

uint32_t flashJedecId() { return jedec; }

ClimateSample sampleClimate()
{
    static ClimateSample sample;
    static bool pending;
    static uint32_t started;
    const uint32_t now = millis();
    if (pending && now-started >= 16) {
        uint8_t bytes[6];
        pending = false;
        if (HAL_I2C_Master_Receive(&hi2c1, sensor, bytes, sizeof(bytes), 10) == HAL_OK &&
            crcValid(bytes) && crcValid(bytes+3)) {
            const unsigned t = bytes[0]*256u + bytes[1], rh = bytes[3]*256u + bytes[4];
            sample = {true, -45.f+175.f*t/65535.f, 100.f*rh/65535.f, now};
        } else sample = {};
    }
    if (!pending && now-started >= Config::Sht30::SAMPLE_INTERVAL_MS) {
        uint8_t cmd[] = {0x24, 0x00}; // Single shot, high repeatability, no clock stretching.
        started = now;
        pending = HAL_I2C_Master_Transmit(&hi2c1, sensor, cmd, 2, 10) == HAL_OK;
        if (!pending) sample = {};
    }
    return sample;
}

void updateDisplay(const FanSnapshot &state, const ClimateSample &sample, bool hint)
{
    static uint32_t last;
    static bool retryPending;
    if (!displayReady) return;
    View next = View::Off;
    if (state.powerEnabled) next = View::Status;
    else if (state.waitingForPowerKey) next = View::Boot;
    else if (hint) next = View::Hint;

    const uint32_t now = millis();
    if (retryPending && now - last < Config::Oled::REFRESH_INTERVAL_MS) return;
    if (!retryPending && view == next && (next != View::Status || now - last < Config::Oled::REFRESH_INTERVAL_MS))
        return;
    last = now;
    retryPending = true;
    if (next == View::Status) {
        frame.status(Config::VERSION, state.rpm, state.appliedDutyPercent, state.mode == FanMode::Rpm,
                     state.targetRpm, state.mode == FanMode::Thermal, connectedStationIp(), sample.valid,
                     sample.temperatureC, sample.humidityPercent);
    } else if (next != View::Off) {
        frame.powerPrompt(next == View::Boot);
    }
    const bool show = next != View::Off;
    if (show && !sendFrame()) {
        view = View::Unknown; // A failed transfer may have sent part of a page.
        return;
    }
    if (show != screenOn) {
        const uint8_t command = show ? 0xaf : 0xae;
        if (!displayCommand(&command, 1)) {
            view = View::Unknown;
            return;
        }
        screenOn = show;
    }
    view = next;
    retryPending = false;
}

bool W25q64::begin() { return jedec && jedec != 0xffffff && (jedec & 0xff)==0x17; }
bool W25q64::read(uint32_t address,void *buffer,size_t length)
{
    if (address>AssetFormat::CAPACITY || length>AssetFormat::CAPACITY-address || length>65535) return false;
    uint8_t command[]={0x03,uint8_t(address>>16),uint8_t(address>>8),uint8_t(address)};
    HAL_GPIO_WritePin(SPI1_CS_Manual_GPIO_Port,SPI1_CS_Manual_Pin,GPIO_PIN_RESET);
    bool ok=HAL_SPI_Transmit(&hspi1,command,sizeof(command),10)==HAL_OK &&
            HAL_SPI_Receive(&hspi1,static_cast<uint8_t*>(buffer),length,20)==HAL_OK;
    HAL_GPIO_WritePin(SPI1_CS_Manual_GPIO_Port,SPI1_CS_Manual_Pin,GPIO_PIN_SET);
    return ok;
}
