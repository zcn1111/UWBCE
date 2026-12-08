/* Compile the actual IRQ glue with CPU-register mocks, without ARM assembly. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define __BSP_H
#define __LOWPOWER_H
#define __APP_TOOL_H
#define _DECA_DEVICE_API_H_
typedef struct {volatile uint32_t CTRL,CYCCNT;} mock_dwt_t;
typedef struct {volatile uint32_t DEMCR;} mock_debug_t;
static mock_dwt_t mock_dwt;
static mock_debug_t mock_debug;
#define DWT (&mock_dwt)
#define CoreDebug (&mock_debug)
#define DWT_CTRL_NOCYCCNT_Msk (1UL<<25)
#define DWT_CTRL_CYCCNTENA_Msk 1UL
#define CoreDebug_DEMCR_TRCENA_Msk (1UL<<24)
#define TOOL_GPIO_PIN 1U
#define KEY1_PIN 1U
#define DW1000_IRQ_PIN 0x4000U
uint32_t SystemCoreClock=80000000;
volatile uint8_t g_dw1000_irq_flag;
void HAL_GPIO_EXTI_IRQHandler(uint16_t pin);
void dwt_isr(void);
uint32_t dwt_readsystimestamphi32(void);
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable:4828)
#endif
#include "../bsp/source/bsp_exti.c"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

static uint32_t driver_calls,register_reads,expected_entry_cycles;
static uint8_t expected_valid;
void HAL_GPIO_EXTI_IRQHandler(uint16_t pin)
{
    if(pin==DW1000_IRQ_PIN)HAL_GPIO_EXTI_Callback(pin);
}
uint32_t dwt_readsystimestamphi32(void)
{
    register_reads++;DWT->CYCCNT+=32U;return 0x12345678U;
}
void dwt_isr(void)
{
    uint32_t cycles=0,clock=0;
    driver_calls++;
    assert(DW1000_IrqCycleSample(&cycles,&clock)==expected_valid);
    if(expected_valid)assert(cycles==expected_entry_cycles && clock==SystemCoreClock);
    DWT->CYCCNT+=640U;
    assert(DW1000_IrqCycleSample(&cycles,&clock)==expected_valid);
    if(expected_valid)assert(cycles==expected_entry_cycles+640U && clock==SystemCoreClock);
}
int main(void)
{
    uint32_t cycles=0,clock=0;
    DWT->CYCCNT=1234;CoreDebug->DEMCR=0x40;
    DW1000_IrqCycleTimingEnable(0);EXTI15_10_IRQHandler();
    assert(driver_calls==1 && register_reads==0);
    assert(!(DWT->CTRL&DWT_CTRL_CYCCNTENA_Msk) && CoreDebug->DEMCR==0x40);

    DWT->CYCCNT=9000;DW1000_IrqCycleTimingEnable(1);
    assert(DWT->CYCCNT==9000 && (DWT->CTRL&DWT_CTRL_CYCCNTENA_Msk));
    assert(CoreDebug->DEMCR==(0x40U|CoreDebug_DEMCR_TRCENA_Msk));
    assert(!DW1000_IrqCycleSample(&cycles,&clock));
    expected_valid=1;EXTI15_10_IRQHandler();
    assert(driver_calls==2 && register_reads==0 && g_dw1000_irq_flag);
    assert(!DW1000_IrqCycleSample(&cycles,&clock));
    assert(!DW1000_IrqCycleSample(0,&clock) && !DW1000_IrqCycleSample(&cycles,0));

    DWT->CYCCNT=UINT32_MAX-200U;EXTI15_10_IRQHandler();
    assert(driver_calls==3 && register_reads==0); /* Unsigned cycle wrap. */

    DW1000_IrqTimingEnable(1);expected_entry_cycles=32;EXTI15_10_IRQHandler();
    assert(register_reads==1 && DW1000_IrqTimeHi()==0x12345678U);
    DW1000_IrqTimingEnable(0);expected_entry_cycles=0;

    DW1000_IrqCycleTimingEnable(0);expected_valid=0;EXTI15_10_IRQHandler();
    assert(!DW1000_IrqCycleSample(&cycles,&clock) && register_reads==1);
    DWT->CTRL=DWT_CTRL_NOCYCCNT_Msk;DW1000_IrqCycleTimingEnable(1);
    EXTI15_10_IRQHandler();assert(register_reads==1);
    assert(!DW1000_IrqCycleSample(&cycles,&clock));
    puts("IRQ cycle timing: no extra DW reads, preserved counter, wrap, disable and unsupported CPU PASS");
    return 0;
}
