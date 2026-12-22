#include "console.h"
#include "network.h"
#include "peripherals.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
// RTT channel 0. Each side writes only its own ring index.
struct Channel {
    const char *name;
    char *data;
    uint32_t capacity;
    volatile uint32_t write, read;
    uint32_t flags;
};
struct Terminal {
    char signature[16];
    int32_t upCount, downCount;
    Channel up, down;
};
static_assert(sizeof(Channel) == 24);
char tx[1024], rx[128];
}

extern "C" {
Terminal _SEGGER_RTT = {{}, 1, 1, {"Terminal",tx,sizeof(tx),0,0,0}, {"Terminal",rx,sizeof(rx),0,0,0}};
}

namespace {
void print(const char *s)
{
    auto &c = _SEGGER_RTT.up;
    uint32_t w = c.write;
    while (*s) {
        const uint32_t next = (w+1) % c.capacity;
        if (next == c.read) return;
        c.data[w] = *s++;
        w = next;
    }
    __DMB();
    c.write = w;
}

bool number(const char *s, unsigned &value)
{
    if (*s < '0' || *s > '9') return false;
    char *end;
    unsigned long parsed = strtoul(s, &end, 10);
    if (*end || parsed > 100000) return false;
    value = parsed;
    return true;
}

void command(FanController &fan, char *line)
{
    while (*line == ' ' || *line == '\t') ++line;
    size_t n = strlen(line);
    while (n && (line[n-1] == ' ' || line[n-1] == '\t')) line[--n] = 0;
    if (!n) return;
    bool ok = true;
    unsigned value;
    if (!strcmp(line,"wifi")) { reportNetwork(); return; }
    if (!strcmp(line,"status")) { reportStatus(fan.snapshot()); return; }
    if (!strcmp(line,"power on")) fan.setPowerEnabled(true);
    else if (!strcmp(line,"power off")) fan.setPowerEnabled(false);
    else if (!strcmp(line,"mode duty")) ok = fan.setMode(FanMode::Duty);
    else if (!strcmp(line,"mode rpm")) ok = fan.setMode(FanMode::Rpm);
    else if (!strcmp(line,"thermal on")) ok = fan.setThermalEnabled(true);
    else if (!strcmp(line,"thermal off")) ok = fan.setThermalEnabled(false);
    else if (!strncmp(line,"rpm ",4)) ok = number(line+4,value) && fan.setTargetRpm(value);
    else if (!strncmp(line,"curve ",6)) {
        ThermalCurve curve;
        char *field = strtok(line+6," ");
        for (auto &point : curve.points) {
            if (!field || !number(field,value) || value>950) { ok=false; break; }
            point.temperatureDeciC = value;
            field = strtok(nullptr," ");
            if (!field || !number(field,value) || value>100) { ok=false; break; }
            point.dutyPercent = value;
            field = strtok(nullptr," ");
        }
        ok = ok && !field && fan.setThermalCurve(curve);
    } else ok = number(line,value) && value<=100 && fan.setDutyPercent(value);
    print(ok ? "OK\n" : "Rejected command or operating state\n");
}
}

void consoleWrite(const char *text) { print(text); }

void consoleInit()
{
    memcpy(_SEGGER_RTT.signature, "SEGGER RTT", 11);
    print("Fanmaster Blue Pill ready\n");
}

void reportStatus(const FanSnapshot &s)
{
    char text[144];
    const char *mode = s.mode==FanMode::Duty ? "duty" : s.mode==FanMode::Rpm ? "rpm" : "thermal";
    snprintf(text,sizeof(text),"power=%u mode=%s duty=%u rpm=%u target=%u sensor=%u flash_id=%06lx\n",
             unsigned(s.powerEnabled),mode,unsigned(s.appliedDutyPercent),unsigned(s.rpm+0.5f),
             unsigned(s.targetRpm),unsigned(s.thermalSensorReady),(unsigned long)flashJedecId());
    print(text);
}

void serviceConsole(FanController &fan)
{
    static char line[80];
    static unsigned used;
    static bool overflow;
    auto &c = _SEGGER_RTT.down;
    const uint32_t end = c.write;
    __DMB();
    while (c.read != end) {
        char byte = c.data[c.read];
        __DMB();
        c.read = (c.read+1) % c.capacity;
        if (byte=='\r' || byte=='\n') {
            line[used] = 0;
            if (overflow) print("Line too long\n");
            else command(fan,line);
            used = 0;
            overflow = false;
        } else if (used < sizeof(line)-1 && byte) line[used++] = byte;
        else overflow = true;
    }
}
