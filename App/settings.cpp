#include "settings.h"
#include "AssetFormat.h"
#include <cstring>

namespace {
// Alternating erase pages keep the previous record readable across power failure.
extern "C" const uint8_t __fanmaster_settings_start[];
constexpr uint32_t pageSize = 1024;
constexpr uint32_t magic = 0x31425046; // FPB1
struct Record {
    uint32_t tag, generation, rpm;
    uint16_t temperatures[3];
    uint8_t duty, duties[3], reserved[2];
    uint32_t crc;
};
static_assert(sizeof(Record) == 28);
// Legacy records ended at byte 28. Read their fan settings without a Wi-Fi record.
struct Page {
    Record fan;
    WifiCredentials wifi;
    uint16_t padding;
    uint32_t wifiCrc;
};
WifiCredentials stored{};
int activePage = -1;
uint32_t generation, revision, lastAttempt;

uint32_t crc(const Record &record)
{
    return AssetFormat::crcUpdate(~0u, &record, offsetof(Record, crc)) ^ ~0u;
}

bool decode(const Record &r, OperatingSettings &settings)
{
    if (r.tag != magic || r.crc != crc(r) || r.duty > 100 ||
        r.rpm < Config::RpmControl::MIN_RPM || r.rpm > Config::RpmControl::MAX_RPM) return false;
    settings.targetRpm = r.rpm;
    settings.dutyPercent = r.duty;
    for (unsigned i=0; i<3; ++i) settings.thermalCurve.points[i] = {r.temperatures[i], r.duties[i]};
    return settings.thermalCurve.valid();
}
}

void loadSettings(FanController &fan)
{
    for (int i=0; i<2; ++i) {
        Record record;
        memcpy(&record, __fanmaster_settings_start + i*pageSize, sizeof(record));
        OperatingSettings candidate;
        if (decode(record, candidate) && (activePage < 0 || int32_t(record.generation-generation)>0)) {
            generation = record.generation;
            activePage = i;
            fan.restoreSettings(candidate);
            Page page;
            memcpy(&page, __fanmaster_settings_start+i*pageSize,sizeof(page));
            stored={};
            if (page.wifiCrc==(AssetFormat::crcUpdate(~0u,&page.wifi,sizeof(page.wifi)) ^ ~0u) &&
                memchr(page.wifi.ssid,0,sizeof(stored.ssid)) && memchr(page.wifi.password,0,sizeof(stored.password)))
                stored=page.wifi;
        }
    }
}

static bool save(FanController &fan,const WifiCredentials &credentials)
{
    OperatingSettings settings;
    const uint32_t next = fan.rememberedSettings(settings);

    lastAttempt = millis();
    Page data{};
    Record &record=data.fan;
    record.tag = magic;
    record.generation = generation+1;
    record.rpm = settings.targetRpm;
    record.duty = settings.dutyPercent;
    for (unsigned i=0; i<3; ++i) {
        record.temperatures[i] = settings.thermalCurve.points[i].temperatureDeciC;
        record.duties[i] = settings.thermalCurve.points[i].dutyPercent;
    }
    record.crc = crc(record);
    const int page = activePage == 0 ? 1 : 0;
    const uint32_t address = reinterpret_cast<uint32_t>(__fanmaster_settings_start) + page*pageSize;
    data.wifi=credentials;
    data.wifiCrc=AssetFormat::crcUpdate(~0u,&data.wifi,sizeof(data.wifi)) ^ ~0u;
    if (HAL_FLASH_Unlock() != HAL_OK) return false;
    FLASH_EraseInitTypeDef erase{};
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.PageAddress = address;
    erase.NbPages = 1;
    uint32_t error;
    auto status = HAL_FLASHEx_Erase(&erase, &error);
    for (unsigned index=0; status==HAL_OK && index<sizeof(data); index+=2) {
        const unsigned offset=(index+4)%sizeof(data);
        uint16_t value;
        memcpy(&value, reinterpret_cast<const uint8_t *>(&data)+offset, 2);
        status = HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, address+offset, value);
    }
    HAL_FLASH_Lock();
    if (status == HAL_OK && memcmp(reinterpret_cast<const void *>(address), &data, sizeof(data)) == 0) {
        revision = next;
        generation = record.generation;
        activePage = page;
        stored=credentials;
        return true;
    }
    return false;
}

const WifiCredentials &savedWifi() { return stored; }
bool saveWifi(FanController &fan,const WifiCredentials &credentials)
{
    return memcmp(&credentials,&stored,sizeof(stored))==0 || save(fan,credentials);
}
void saveChangedSettings(FanController &fan)
{
    OperatingSettings snapshot;
    if (fan.rememberedSettings(snapshot)!=revision && millis()-lastAttempt>=Config::OperatingMemory::RETRY_INTERVAL_MS)
        save(fan,stored);
}
