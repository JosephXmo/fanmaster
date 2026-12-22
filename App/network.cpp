#include "network.h"
#include "esp_at.h"
#include "web_api.h"
#include "settings.h"
#include "console.h"
#include "AssetStore.h"
#include <algorithm>

namespace {
using EspAt::command;

constexpr unsigned dnsLink=4;
struct Client {
    HttpRequest request;
    bool open=false, fromAp=false, handled=false;
    unsigned generation=0;
};
Client clients[5];
AssetStore assets;
bool initialized, serving, setup, online, joinPending, broken, dnsOpen, assetReady;
uint32_t nextInit,nextJoin,offlineSince,connectedAt,nextHealth,requests;
char apName[32], stationIp[16];
const char *provisionState="idle";
WifiCredentials candidate;
struct Datagram {
    uint8_t bytes[320];
    unsigned length,used,port;
    char peer[16];
} dns;
bool due(uint32_t deadline) { return int32_t(millis()-deadline)>=0; }

void clearClient(unsigned id,bool open)
{
    unsigned generation=clients[id].generation+1;
    clients[id]={};
    clients[id].open=open;
    clients[id].generation=generation;
}
void closeSocket(unsigned id)
{
    char cmd[24]; snprintf(cmd,sizeof(cmd),"AT+CIPCLOSE=%u",id);
    command(cmd,600);
}
void idleFor(unsigned ms)
{
    auto start=millis();
    while (millis()-start<ms) { EspAt::poll(); serviceLocalControls(); }
}
bool synchronize()
{
    EspAt::setSpeed(true);
    command("",60);
    if (command("AT",180)) return true;
    EspAt::setSpeed(false);
    command("",60);
    if (!command("AT",250)) return false;
    command("AT+UART_CUR=2250000,8,1,2,0",200);
    idleFor(100);
    EspAt::setSpeed(true);
    command("",80);
    return command("AT",350);
}
void startDns()
{
    // Mode 2 allows replies to each querying client's source port.
    dnsOpen=command("AT+CIPSTART=4,\"UDP\",\"192.168.4.2\",53,53,2");
}
bool startSetup()
{
    char cmd[100];
    snprintf(cmd,sizeof(cmd),"AT+CWSAP=\"%s\",\"\",1,0",apName);
    if (!command("AT+CWMODE=3,0") || !command(cmd) ||
        !command("AT+CIPAP=\"192.168.4.1\"")) return false;
    setup=true;
    startDns();
    reportNetwork();
    return true;
}
bool start()
{
    if (!synchronize() || !command("ATE0") || !command("AT+SYSSTORE=0")) return false;
    command("AT+CIPSERVER=0,1");
    command("AT+CIPCLOSE=5");
    // Disable any previously started station before accepting credentials on the setup AP.
    if (!command("AT+CWMODE=1,0")) return false;
    command("AT+CWQAP");
    if (!command("AT+CIPMUX=1") || !command("AT+CIPDINFO=1") || !command("AT+CIPRECVMODE=0")) return false;
    for (unsigned id=0;id<5;++id) clearClient(id,false);
    setup=online=dnsOpen=false;
    dns={}; stationIp[0]=0; candidate={}; joinPending=false; provisionState="idle";
    if (!savedWifi().ssid[0] && !startSetup()) return false;
    if (!command("AT+CIPSERVER=1,80")) return false;
    command("AT+CIPSTO=15");
    offlineSince=millis(); nextJoin=millis(); nextHealth=millis()+10000;
    return true;
}
char *quoteArg(char *p,const char *s)
{
    *p++='"';
    while (*s) {
        if (*s=='"' || *s==',' || *s=='\\') *p++='\\';
        *p++=*s++;
    }
    *p++='"'; return p;
}
void join(FanController &fan,bool provision)
{
    const auto &creds=provision ? candidate : savedWifi();
    char cmd[240]="AT+CWJAP=";
    char *p=quoteArg(cmd+strlen(cmd),creds.ssid);
    *p++=','; p=quoteArg(p,creds.password); *p=0;
    stationIp[0]=0;
    bool joined=command(cmd,20000) && command("AT+CIPSTA?") && stationIp[0] && strcmp(stationIp,"0.0.0.0");
    online=joined;
    if (provision) {
        provisionState=!joined ? "connection_failed" : saveWifi(fan,candidate) ? "saved" : "storage_failed";
        if (joined && !strcmp(provisionState,"storage_failed")) { command("AT+CWQAP"); online=false; }
        candidate={}; joinPending=false;
    } else if (joined) provisionState="idle";
    if (joined) connectedAt=millis();
    nextJoin=millis()+Config::Wifi::RETRY_INTERVAL_MS;
    reportNetwork();
}
bool validCredentials(const HttpRequest &r,WifiCredentials &c)
{
    if (!formField(r.body,"ssid",c.ssid,sizeof(c.ssid)) || !c.ssid[0] ||
        !formField(r.body,"password",c.password,sizeof(c.password))) return false;
    size_t n=strlen(c.password);
    if (n==64) for (char ch:c.password) { if (ch && hexDigit(ch)<0) return false; }
    return !n || n>=8;
}

const char *reason(unsigned code)
{
    switch (code) {
    case 200: return "OK"; case 202: return "Accepted"; case 302: return "Found";
    case 400: return "Bad Request"; case 403: return "Forbidden"; case 404: return "Not Found";
    case 409: return "Conflict"; default: return "Service Unavailable";
    }
}
bool headers(unsigned id,unsigned code,const char *type,unsigned length)
{
    char text[288];
    int n=snprintf(text,sizeof(text),"HTTP/1.1 %u %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n%s\r\n",code,reason(code),type,length,
        code==302 ? "Location: http://192.168.4.1/setup\r\n" : "");
    return EspAt::send(id,text,n);
}
void handle(unsigned id,FanController &fan,const ClimateSample &sample)
{
    auto &client=clients[id];
    const unsigned generation=client.generation;
    const auto &r=client.request;
    char json[850]={};
    unsigned code=200;
    const char *type="application/json";
    const char *body=json;
    const bool setupClient=setup && client.fromAp;
    AssetFormat::Entry file{};
    bool stream=false;
    if (r.phase==HttpRequest::Invalid) code=400;
    else if (!strcmp(r.path,"/api/wifi/configure") && r.post) {
        WifiCredentials c{};
        if (!setupClient || online) code=403;
        else if (joinPending || !strcmp(provisionState,"saved")) code=409;
        else if (!validCredentials(r,c)) code=400;
        else { candidate=c; joinPending=true; provisionState="connecting"; code=202; body="{\"state\":\"connecting\"}"; }
    } else if (!strcmp(r.path,"/api/wifi/status") && !r.post) {
        if (!setupClient) code=403;
        else snprintf(json,sizeof(json),"{\"state\":\"%s\",\"connected\":%s,\"ip\":\"%s\"}",
                      provisionState,online ? "true" : "false",stationIp);
    } else if (!strncmp(r.path,"/api/",5)) code=fanApi(r,fan,sample,online,json,sizeof(json));
    else if (!r.post) {
        const bool setupPage=!strcmp(r.path,"/setup") || !strcmp(r.path,"/setup.html") || (!strcmp(r.path,"/") && setupClient);
        const char *path=setupPage ? "/setup.html" : !strcmp(r.path,"/") ? "/index.html" : r.path;
        if (setupPage && !setupClient) code=403;
        else if ((!setupPage || (assets.find("/assets/setup.css",file,serviceLocalControls) &&
                                 assets.find("/assets/setup.js",file,serviceLocalControls))) &&
                 assets.find(path,file,serviceLocalControls)) { stream=true; type=file.contentType; }
        else if (setupPage) {
            type="text/html; charset=utf-8";
            body="<!doctype html><meta name=viewport content='width=device-width'><h1>Fanmaster Wi-Fi</h1>"
                 "<form method=post action=/api/wifi/configure><label>SSID <input name=ssid required></label>"
                 "<label>Password <input name=password type=password></label><button>Connect</button></form>";
        } else if (setupClient) code=302;
        else code=!strcmp(path,"/index.html") ? 503 : 404;
    } else code=404;
    if (code>=400) snprintf(json,sizeof(json),"{\"error\":\"%s\"}",reason(code));
    unsigned length=stream ? file.length : strlen(body);
    if (headers(id,code,type,length) && client.open && client.generation==generation) {
        if (stream) {
            uint8_t block[1024];
            for (unsigned offset=0;offset<length;) {
                unsigned n=std::min<unsigned>(sizeof(block),length-offset);
                if (!assets.read(file,offset,block,n) || !EspAt::send(id,block,n)) break;
                offset+=n;
                serviceLocalControls();
                if (!client.open || client.generation!=generation) break;
            }
        } else if (length) EspAt::send(id,body,length);
    }
    if (client.open && client.generation==generation) closeSocket(id);
}
void answerDns()
{
    Datagram query=dns; dns={};
    auto *b=query.bytes;
    if (query.length<17 || (b[2]&0xf8) || b[4] || b[5]!=1) return;
    unsigned p=12;
    while (p<query.length && b[p] && b[p]<=63) p+=1+b[p];
    if (p+5>query.length || b[p]) return;
    bool a=b[p+1]==0 && (b[p+2]==1 || b[p+2]==255) && b[p+3]==0 && b[p+4]==1;
    p+=5;
    static constexpr uint8_t answer[]={0xc0,0x0c,0,1,0,1,0,0,0,10,0,4,192,168,4,1};
    if (p+sizeof(answer)>sizeof(query.bytes)) return;
    b[2]=0x84|(b[2]&1); b[3]=0; memset(b+6,0,6);
    if (a) { b[7]=1; memcpy(b+p,answer,sizeof(answer)); p+=sizeof(answer); }
    EspAt::send(dnsLink,b,p,query.peer,query.port);
}
}
const char *connectedStationIp()
{
    return serving && !broken && online && stationIp[0] ? stationIp : nullptr;
}

void reportNetwork()
{
    char text[160];
    snprintf(text,sizeof(text),"Wi-Fi AT=%s AP=%s STA=%s state=%s assets=%s DNS=%u HTTP=%u\n",
        serving?"ready":"starting",setup?apName:"off",online?stationIp:"offline",provisionState,
        assetReady?"ok":"missing",unsigned(dnsOpen),unsigned(requests));
    consoleWrite(text);
}
void EspAt::onDesync() { broken=true; }
void EspAt::onLine(const char *s)
{
    if (!strcmp(s,"ready")) broken=true;
    else if (!strcmp(s,"WIFI DISCONNECT")) {
        if (online) { offlineSince=millis(); nextJoin=millis()+Config::Wifi::RETRY_INTERVAL_MS; }
        online=false; stationIp[0]=0;
    } else if (!strncmp(s,"+CIPSTA:ip:\"",12)) {
        const char *end=strchr(s+12,'"');
        if (end && size_t(end-s-12)<sizeof(stationIp)) {
            memcpy(stationIp,s+12,end-s-12); stationIp[end-s-12]=0;
        }
    } else if (*s>='0' && *s<='4') {
        if (!strcmp(s+1,",CONNECT")) clearClient(*s-'0',true);
        if (!strcmp(s+1,",CLOSED")) clearClient(*s-'0',false);
    }
}
void EspAt::onPacket(unsigned id,size_t length,const char *peer,unsigned port)
{
    if (id>=5) return;
    if (id==dnsLink && dnsOpen) {
        dns={};
        if (peer && !strncmp(peer,"192.168.4.",10) && strlen(peer)<sizeof(dns.peer) &&
            length<=sizeof(dns.bytes)) {
            strcpy(dns.peer,peer); dns.port=port; dns.length=length;
        }
        return;
    }
    if (!clients[id].open) clearClient(id,true);
    clients[id].fromAp=peer && !strncmp(peer,"192.168.4.",10);
}
void EspAt::onByte(unsigned id,uint8_t byte)
{
    if (id>=5) return;
    if (id==dnsLink && dnsOpen) {
        if (dns.used<dns.length) dns.bytes[dns.used++]=byte;
    } else clients[id].request.put(byte);
}
void serviceNetwork(FanController &fan,const ClimateSample &sample)
{
    if (!initialized) {
        snprintf(apName,sizeof(apName),"%s%06lX",Config::Wifi::SETUP_AP_PREFIX,
            (unsigned long)((HAL_GetUIDw0()^HAL_GetUIDw1()^HAL_GetUIDw2())&0xffffff));
        assetReady=assets.begin(); initialized=true;
    }
    if (!serving || broken) {
        if (!due(nextInit)) return;
        serving=false;
        broken=false;
        serving=start(); nextInit=millis()+3000;
        reportNetwork();
        return;
    }
    EspAt::poll();
    if (broken) return;
    if (dns.length && dns.used==dns.length) answerDns();
    for (unsigned i=0;i<5;++i) {
        auto &client=clients[i];
        if (client.open && !client.handled && (client.request.phase==HttpRequest::Ready || client.request.phase==HttpRequest::Invalid)) {
            client.handled=true;
            ++requests;
            handle(i,fan,sample);
        }
    }
    if (joinPending) join(fan,true);
    else if (!online && savedWifi().ssid[0] && due(nextJoin)) join(fan,false);
    if (!online && !setup && millis()-offlineSince>=Config::Wifi::SETUP_AFTER_FAILURE_MS) {
        if (!startSetup()) broken=true;
    } else if (online && setup && strcmp(provisionState,"storage_failed") &&
               millis()-connectedAt>=Config::Wifi::SETUP_CLOSE_GRACE_MS) {
        if (dnsOpen) { closeSocket(dnsLink); dnsOpen=false; dns={}; }
        if (command("AT+CWMODE=1")) setup=false;
        else broken=true;
    }
    if (due(nextHealth)) { if (!command("AT",300)) broken=true; nextHealth=millis()+10000; }
}
