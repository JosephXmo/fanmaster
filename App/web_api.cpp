#include "web_api.h"
#include <cmath>

namespace {
const char *boolean(bool b) { return b ? "true" : "false"; }
const char *modeName(FanMode mode) {
    return mode==FanMode::Thermal ? "thermal" : mode==FanMode::Rpm ? "rpm" : "duty";
}
bool fieldNumber(const char *body,const char *key,unsigned max,unsigned &out,bool deci=false)
{
    char field[24];
    if (!formField(body,key,field,sizeof(field)) || *field<'0' || *field>'9') return false;
    unsigned n=0;
    const char *p=field;
    while (*p>='0' && *p<='9') {
        n=n*10+unsigned(*p++-'0'); if (n>max) return false;
    }
    if (deci) {
        n*=10;
        if (*p=='.' && p[1]>='0' && p[1]<='9') { n+=unsigned(p[1]-'0'); p+=2; }
    }
    out=n;
    return !*p && n<=max;
}
void decimal(char *out,int tenths)
{
    snprintf(out,16,"%s%u.%u",tenths<0 ? "-" : "",unsigned(abs(tenths))/10,unsigned(abs(tenths))%10);
}
void status(FanController &fan,const ClimateSample &sample,bool online,char *json,size_t size)
{
    const auto s=fan.snapshot();
    char t[16]="null", h[16]="null", points[3][16];
    if (sample.valid && std::isfinite(sample.temperatureC) && std::isfinite(sample.humidityPercent)) {
        decimal(t,lroundf(sample.temperatureC*10)); decimal(h,lroundf(sample.humidityPercent*10));
    }
    for (unsigned i=0;i<3;++i) decimal(points[i],s.thermalCurve.points[i].temperatureDeciC);
    snprintf(json,size,
        "{\"firmware_version\":\"%s\",\"updater_available\":false,\"updater_next_boot\":false,\"updater_supported\":false,"
        "\"rpm\":%u,\"duty_percent\":%u,\"wifi_connected\":%s,\"power_enabled\":%s,\"power_starting\":%s,"
        "\"power_waiting_for_key\":%s,\"temperature_c\":%s,\"humidity_percent\":%s,\"poll_interval_ms\":%u,"
        "\"mode\":\"%s\",\"target_rpm\":%u,\"manual_duty_percent\":%u,\"min_rpm\":%u,\"max_rpm\":%u,"
        "\"control_revision\":%u,\"fixed_mode\":\"%s\",\"thermal_sensor_ready\":%s,\"thermal_exit_reason\":\"%s\","
        "\"thermal_points\":[{\"temperature_c\":%s,\"duty_percent\":%u},{\"temperature_c\":%s,\"duty_percent\":%u},"
        "{\"temperature_c\":%s,\"duty_percent\":%u}]}",
        Config::VERSION,unsigned(s.rpm+.5f),s.appliedDutyPercent,boolean(online),boolean(s.powerEnabled),
        boolean(s.powerStarting),boolean(s.waitingForPowerKey),t,h,unsigned(Config::Web::POLL_INTERVAL_MS),
        modeName(s.mode),unsigned(s.targetRpm),s.manualDutyPercent,unsigned(Config::RpmControl::MIN_RPM),
        unsigned(Config::RpmControl::MAX_RPM),unsigned(s.controlRevision),modeName(s.fixedMode),
        boolean(s.thermalSensorReady),s.thermalExitReason==ThermalExitReason::Sensor ? "sensor" :
        s.thermalExitReason==ThermalExitReason::Manual ? "manual" : "none",points[0],s.thermalCurve.points[0].dutyPercent,
        points[1],s.thermalCurve.points[1].dutyPercent,points[2],s.thermalCurve.points[2].dutyPercent);
}
}

int fanApi(const HttpRequest &r,FanController &fan,const ClimateSample &sample,bool online,char *json,size_t size)
{
    unsigned value;
    bool accepted=true;
    if (!r.post) {
        if (strcmp(r.path,"/api/status")) return 404;
    } else if (!strcmp(r.path,"/api/fan/power")) {
        if (!fieldNumber(r.body,"enabled",1,value)) return 400;
        fan.setPowerEnabled(value);
    } else if (!strcmp(r.path,"/api/fan/duty")) {
        if (!fieldNumber(r.body,"duty",100,value)) return 400;
        accepted=fan.setDutyPercent(value);
    } else if (!strcmp(r.path,"/api/fan/rpm")) {
        if (!fieldNumber(r.body,"rpm",Config::RpmControl::MAX_RPM,value) || value<Config::RpmControl::MIN_RPM) return 400;
        accepted=fan.setTargetRpm(value);
    } else if (!strcmp(r.path,"/api/fan/mode")) {
        char m[8];
        if (!formField(r.body,"mode",m,sizeof(m)) || (strcmp(m,"duty") && strcmp(m,"rpm"))) return 400;
        accepted=fan.setMode(!strcmp(m,"rpm") ? FanMode::Rpm : FanMode::Duty);
    } else if (!strcmp(r.path,"/api/thermal/mode")) {
        if (!fieldNumber(r.body,"enabled",1,value)) return 400;
        accepted=fan.setThermalEnabled(value);
    } else if (!strcmp(r.path,"/api/thermal/curve")) {
        ThermalCurve curve;
        for (unsigned i=0;i<3;++i) {
            char key[]={'t',char('1'+i),0};
            if (!fieldNumber(r.body,key,950,value,true)) return 400;
            curve.points[i].temperatureDeciC=value;
            key[0]='d';
            if (!fieldNumber(r.body,key,100,value)) return 400;
            curve.points[i].dutyPercent=value;
        }
        if (!fan.setThermalCurve(curve)) return 400;
    } else return 404;
    if (!accepted) return 409;
    status(fan,sample,online,json,size);
    return 200;
}
