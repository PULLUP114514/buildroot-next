#include "ch32v00X.h"
#include "touch_i2c.h"
#include "wchtouch.h"
#include "touch_protocol.h"
#include <string.h>

/* FR4 physical ordering differs from the ADC channel order. */
static const uint8_t channel[] = {6, 5, 1, 7, 0, 4};
static uint16_t base[6], charge[6];
static uint8_t frame[TOUCH_FRAME_SIZE] = {'T','K',1,64,
    TOUCH_CAP_POSITION | TOUCH_CAP_IRQ | TOUCH_CAP_DIAGNOSTICS,0,6,0xff,
    [57]='Q',[58]='C',[59]='R'};

/* The QC-only register is added at link time to the stock I²C endpoint. */
enum { PARK_REG = 0xe0, NONCE_LEN = 8 };
static uint8_t packet[1+4+NONCE_LEN], received;
static volatile uint8_t request, parked, nonce[NONCE_LEN];
void __real_TouchRegisters_WriteStart(void);
void __real_TouchRegisters_WriteByte(uint8_t);
void __real_TouchRegisters_WriteEnd(void);
void __real_TouchRegisters_Abort(void);
uint8_t __real_TouchRegisters_Pending(void);

void __wrap_TouchRegisters_WriteStart(void)
{
    received=0;
    __real_TouchRegisters_WriteStart();
}
void __wrap_TouchRegisters_WriteByte(uint8_t byte)
{
    if (received<sizeof(packet)) packet[received++]=byte;
    else received=sizeof(packet)+1;
    __real_TouchRegisters_WriteByte(byte);
}
void __wrap_TouchRegisters_WriteEnd(void)
{
    if (received==sizeof(packet) && packet[0]==PARK_REG && !memcmp(packet+1,"QCE1",4)) {
        for (unsigned i=0;i<NONCE_LEN;i++) nonce[i]=packet[5+i];
        request=1;
    }
    received=0;
    __real_TouchRegisters_WriteEnd();
}
void __wrap_TouchRegisters_Abort(void)
{
    received=0;
    __real_TouchRegisters_Abort();
}
uint8_t __wrap_TouchRegisters_Pending(void)
{
    return parked ? 0 : __real_TouchRegisters_Pending();
}

static void put16(unsigned i, uint16_t v) { memcpy(frame+i, &v, sizeof(v)); }
static void put32(unsigned i, uint32_t v) { memcpy(frame+i, &v, sizeof(v)); }

static void init_sampler(void)
{
    RCC_PB2PeriphClockCmd(RCC_PB2Periph_GPIOA | RCC_PB2Periph_GPIOC |
                          RCC_PB2Periph_GPIOD | RCC_PB2Periph_ADC1, ENABLE);
    GPIO_InitTypeDef pin = {.GPIO_Mode=GPIO_Mode_AIN, .GPIO_Speed=GPIO_Speed_30MHz};
    pin.GPIO_Pin=GPIO_Pin_1|GPIO_Pin_2; GPIO_Init(GPIOA,&pin);
    pin.GPIO_Pin=GPIO_Pin_3|GPIO_Pin_4|GPIO_Pin_5|GPIO_Pin_6; GPIO_Init(GPIOD,&pin);
    RCC_ADCCLKConfig(RCC_PCLK2_Div8);
    ADC_DeInit(ADC1);
    ADC_InitTypeDef adc={.ADC_ExternalTrigConv=ADC_ExternalTrigConv_None,.ADC_NbrOfChannel=1};
    ADC_Init(ADC1,&adc); ADC_Cmd(ADC1,ENABLE);
    ADC1->CTLR1 |= (1u<<24)|(1u<<25)|(1u<<26);
    for (unsigned i=0;i<6;i++)
        ADC_TKey_ChannelxMulShieldCmd(ADC1,channel[i],ENABLE);
    ADC_TKey_MulShieldCmd(ADC1,ENABLE);
    for (unsigned i=0;i<6;i++) {
        for (unsigned t=0;t<1024;t++) {
            base[i]=TKY_GetCurChannelMean(channel[i],t,16,8);
            charge[i]=t;
            if (base[i]>=3200) break;
        }
    }
    /* Match scan order after all six electrodes have their charge times. */
    uint32_t totals[6]={0};
    for (unsigned n=0;n<16;n++)
        for (unsigned i=0;i<6;i++)
            totals[i]+=TKY_GetCurChannelMean(channel[i],charge[i],16,16);
    for (unsigned i=0;i<6;i++) base[i]=(totals[i]+8)/16;
}

int main(void)
{
    SystemCoreClockUpdate();
    put16(TOUCH_OFF_POSITION,TOUCH_POSITION_INVALID);
    TouchI2C_Init(frame);
    init_sampler();
    SysTick->CTLR=0;
    SysTick->CNT=0;
    SysTick->SR=0;
    SysTick->CTLR=1;
    uint32_t seq=0,contacts=0,prev=0;
    for (;;) {
        if (request) {
            uint32_t irq;
            __asm volatile ("csrrc %0, mstatus, %1" : "=r"(irq) : "r"(0x88) : "memory");
            request=0;
            if (!parked) {
                ADC_Cmd(ADC1,DISABLE);
                RCC_PB2PeriphClockCmd(RCC_PB2Periph_ADC1,DISABLE);
                SysTick->CTLR=0;
                frame[TOUCH_OFF_STATUS]=TOUCH_STATUS_READY;
                frame[TOUCH_OFF_PEAK]=0xff;
                put16(TOUCH_OFF_KEY_MASK,0);
                put16(TOUCH_OFF_POSITION,TOUCH_POSITION_INVALID);
                frame[59]='E';
                parked=1;
            }
            for (unsigned i=0;i<NONCE_LEN;i++) frame[TOUCH_OFF_STRENGTH+i]=nonce[i];
            put32(TOUCH_OFF_SEQUENCE,++seq); put32(TOUCH_OFF_SEQUENCE_END,seq);
            TouchI2C_Publish(frame);
            GPIOC->BSHR=GPIO_Pin_0;
            __asm volatile ("csrw mstatus, %0" : : "r"(irq) : "memory");
        }
        /* Keep the debug clock live so the next FEL run can halt this SRAM
         * program without resetting through the installed Flash firmware. */
        if (parked) continue;
        uint32_t now=SysTick->CNT/(SystemCoreClock/8000u);
        if (now-prev<10) continue;
        prev=now;
        unsigned sum=0,weighted=0,largest=0,peak=0xff,mask=0;
        for (unsigned i=0;i<6;i++) {
            unsigned raw=TKY_GetCurChannelMean(channel[i],charge[i],16,16);
            unsigned diff=raw<base[i]?base[i]-raw:0;
            put16(TOUCH_OFF_BASELINE+2*i,base[i]);
            put16(TOUCH_OFF_STRENGTH+2*i,diff);
            if (diff<((frame[TOUCH_OFF_KEY_MASK]&(1u<<i))?100u:120u)) continue;
            sum+=diff; weighted+=i*diff; mask|=1u<<i;
            if (diff>largest) {largest=diff;peak=i;}
        }
        if (sum && !(frame[TOUCH_OFF_STATUS]&TOUCH_STATUS_TOUCH)) contacts++;
        uint8_t state=TOUCH_STATUS_READY | (sum?(TOUCH_STATUS_TOUCH|TOUCH_STATUS_POSITION_VALID):0);
        /* Do not continuously assert the level IRQ for an idle pad. */
        if (!sum && frame[TOUCH_OFF_STATUS]==state) continue;
        frame[TOUCH_OFF_STATUS]=state; frame[TOUCH_OFF_PEAK]=peak;
        put16(TOUCH_OFF_POSITION,sum?(weighted*1023u)/(5u*sum):TOUCH_POSITION_INVALID);
        put16(TOUCH_OFF_KEY_MASK,mask); put32(TOUCH_OFF_UPTIME,now);
        put32(TOUCH_OFF_SEQUENCE,++seq); put32(TOUCH_OFF_SEQUENCE_END,seq);
        /* The RAM build identifies itself in the upper bytes of the contact ID. */
        frame[TOUCH_OFF_CONTACT_COUNT]=(uint8_t)contacts;
        TouchI2C_Publish(frame);
    }
}
