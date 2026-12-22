#include "esp_at.h"
#include "network.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern UART_HandleTypeDef huart2;
namespace {
constexpr unsigned capacity = 4096;
uint8_t ring[capacity];
volatile unsigned wraps;
unsigned consumed;
char line[240];
unsigned used, link;
size_t remaining;
bool discardLine, waitingPrompt;
enum class Reply { Waiting, Ok, Error, Prompt, Sent };
Reply reply;

void consume(uint8_t byte)
{
    if (remaining) {
        EspAt::onByte(link,byte);
        --remaining;
        return;
    }
    if (waitingPrompt && byte=='>' && used==0) {
        reply=Reply::Prompt;
        return;
    }
    if (byte=='\n') {
        if (used && !discardLine) {
            line[used]=0;
            if (!strcmp(line,"OK")) reply=Reply::Ok;
            else if (!strcmp(line,"SEND OK")) reply=Reply::Sent;
            else if (!strcmp(line,"ERROR") || !strcmp(line,"FAIL") || !strcmp(line,"SEND FAIL") ||
                     !strncmp(line,"busy ",5)) reply=Reply::Error;
            EspAt::onLine(line);
        }
        used=0;
        discardLine=false;
        return;
    }
    if (byte=='\r' || (!used && byte==' ')) return;
    if (byte==':' && used>=5 && !strncmp(line,"+IPD,",5) && !discardLine) {
        line[used]=0;
        char *end;
        unsigned id=strtoul(line+5,&end,10);
        if (*end!=',') { EspAt::onDesync(); return; }
        size_t length=strtoul(end+1,&end,10);
        char *peer=nullptr;
        unsigned port=0;
        if (*end==',') {
            peer=end+1;
            if (*peer=='"') ++peer;
            char *comma=strchr(peer,',');
            if (comma) {
                *comma=0;
                if (comma>peer && comma[-1]=='"') comma[-1]=0;
                port=strtoul(comma+1,nullptr,10);
            }
        }
        used=0; link=id; remaining=length;
        EspAt::onPacket(id,length,peer,port);
        return;
    }
    if (used+1<sizeof(line)) line[used++]=byte;
    else discardLine=true;
}

bool wait(Reply goal,unsigned timeout)
{
    const auto start=millis();
    // Local control stays live during a station join, socket timeout or missing ESP.
    while (millis()-start<timeout) {
        EspAt::poll();
        if (reply==goal) return true;
        if (reply==Reply::Error) return false;
        serviceLocalControls();
    }
    return false;
}
bool writeBytes(const void *p, size_t n)
{
    return HAL_UART_Transmit(&huart2,(uint8_t*)p,n,50)==HAL_OK;
}
bool issue(const char *cmd)
{
    reply=Reply::Waiting;
    return (!*cmd || writeBytes(cmd,strlen(cmd))) && writeBytes("\r\n",2);
}
}

extern "C" void DMA1_Channel6_IRQHandler()
{
    if (DMA1->ISR & DMA_ISR_TCIF6) { DMA1->IFCR=DMA_IFCR_CTCIF6; ++wraps; }
}

void EspAt::setSpeed(bool fast)
{
    __HAL_RCC_DMA1_CLK_ENABLE();
    USART2->CR3 &= ~USART_CR3_DMAR;
    DMA1_Channel6->CCR=0;
    huart2.Init.BaudRate=fast ? 2250000 : 115200;
    huart2.Init.WordLength=fast ? UART_WORDLENGTH_9B : UART_WORDLENGTH_8B;
    huart2.Init.Parity=fast ? UART_PARITY_EVEN : UART_PARITY_NONE;
    HAL_UART_Init(&huart2);
    (void)USART2->SR; (void)USART2->DR;
    DMA1->IFCR=DMA_IFCR_CGIF6;
    wraps=0; consumed=0; used=0; remaining=0; discardLine=false;
    DMA1_Channel6->CPAR=(uint32_t)&USART2->DR;
    DMA1_Channel6->CMAR=(uint32_t)ring;
    DMA1_Channel6->CNDTR=capacity;
    HAL_NVIC_SetPriority(DMA1_Channel6_IRQn,2,0);
    HAL_NVIC_EnableIRQ(DMA1_Channel6_IRQn);
    DMA1_Channel6->CCR=DMA_CCR_MINC|DMA_CCR_CIRC|DMA_CCR_TCIE|DMA_CCR_EN;
    USART2->CR3 |= USART_CR3_DMAR;
}

void EspAt::poll()
{
    unsigned w,n;
    do {
        w=wraps; n=capacity-DMA1_Channel6->CNDTR;
    } while (w!=wraps || (DMA1->ISR & DMA_ISR_TCIF6));
    unsigned produced=w*capacity+n;
    if (produced-consumed>capacity) {
        consumed=produced; used=0; remaining=0; reply=Reply::Error;
        onDesync();
    }
    while (consumed!=produced) consume(ring[consumed++ % capacity]);
}
bool EspAt::command(const char *cmd,unsigned timeout)
{
    poll();
    return issue(cmd) && wait(Reply::Ok,timeout);
}
bool EspAt::send(unsigned id,const void *data,size_t size,const char *peer,unsigned port)
{
    char cmd[96];
    if (peer) snprintf(cmd,sizeof(cmd),"AT+CIPSEND=%u,%u,\"%s\",%u",id,unsigned(size),peer,port);
    else snprintf(cmd,sizeof(cmd),"AT+CIPSEND=%u,%u",id,unsigned(size));
    waitingPrompt=true;
    bool ok=issue(cmd) && wait(Reply::Prompt,1600);
    waitingPrompt=false;
    if (!ok) return false;
    reply=Reply::Waiting;
    return writeBytes(data,size) && wait(Reply::Sent,1800);
}
