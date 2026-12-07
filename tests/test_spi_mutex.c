/* Compile each production SPI adapter and inject an IRQ inside HAL calls. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef TEST_ANCHOR_SPI
#define hspi2 hSPI3
#include "../../UWBJZ/APP/platform/deca_spi.c"
#else
#include "../app/platform/deca_spi.c"
#endif

static SPI_TypeDef registers;
SPI_HandleTypeDef hspi2={&registers,HAL_SPI_STATE_READY};
uint32_t SystemCoreClock=72000000;
static int enabled,selected,pending,inject,serviced,calls,fail_call;
static uint32_t primask;

uint32_t __get_PRIMASK(void) {return primask;}
void __disable_irq(void) {primask=1;}
void __set_PRIMASK(uint32_t saved) {primask=saved;}

static void service_irq(void)
{
    if(enabled && pending) {
        uint8_t header=0x0f,value=0;
        pending=0;
        /* An unprotected main-loop transaction fails here. */
        assert(!selected);
        serviced++;
        assert(readfromspi(1,&header,1,&value)==0 && value==0xa5);
    }
}
decaIrqStatus_t decamutexon(void)
{int saved=enabled;enabled=0;return saved;}
void decamutexoff(decaIrqStatus_t saved)
{enabled=saved;service_irq();}
void test_chip_select(int active)
{if(active)assert(!selected);selected=active;}

static HAL_StatusTypeDef transfer(void)
{
    assert(selected);calls++;
    if(inject) {inject=0;pending=1;service_irq();}
    return calls==fail_call?HAL_ERROR:HAL_OK;
}
HAL_StatusTypeDef HAL_SPI_Transmit(SPI_HandleTypeDef *spi,uint8_t *p,uint16_t n,uint32_t timeout)
{(void)spi;(void)p;(void)n;(void)timeout;return transfer();}
HAL_StatusTypeDef HAL_SPI_Receive(SPI_HandleTypeDef *spi,uint8_t *p,uint16_t n,uint32_t timeout)
{(void)spi;(void)timeout;memset(p,0xa5,n);return transfer();}

static void run_case(int reading,int initially_enabled,int failure)
{
    uint8_t header[2]={0x80,0},body[4]={0};
    uint32 errors=deca_spi_error_count();
    int result;
    enabled=initially_enabled;selected=pending=serviced=calls=0;inject=1;fail_call=failure;
    result=reading?readfromspi(2,header,4,body):writetospi(2,header,4,body);
    assert(result==(failure?-1:0));
    if(reading && failure)assert(body[0]==0 && body[1]==0 && body[2]==0 && body[3]==0);
    assert(!selected && enabled==initially_enabled);
    assert(deca_spi_error_count()==errors+(failure?1U:0U));
    if(initially_enabled)assert(serviced==1 && !pending);
    else {
        assert(!serviced && pending);
        enabled=1;service_irq();assert(serviced==1 && !pending);
    }
}
int main(void)
{
    assert(!deca_spi_is_fast());
    for(int reading=0;reading<2;reading++)
        for(int initial=0;initial<2;initial++)
            for(int failure=0;failure<3;failure++)run_case(reading,initial,failure);
    {
        uint8_t header=0x0f,value=0;
        uint32 errors;
        assert(deca_spi_set_fast(1)==-1 && !deca_spi_is_fast());
        registers.CR1=SPI_CR1_SPE|SPI_CR1_MSTR;
        registers.CR2=SPI_DATASIZE_8BIT|SPI_CR2_FRXTH;
        assert(deca_spi_set_fast(1)==0 && deca_spi_is_fast());
        errors=deca_spi_error_count();registers.SR=SPI_SR_BSY;primask=0;
        assert(readfromspi(1,&header,1,&value)==-1);
        assert(!selected && !primask && value==0 && deca_spi_error_count()==errors+1);
        registers.SR=SPI_SR_TXE;primask=1;
        assert(readfromspi(1,&header,1,&value)==-1);
        assert(!selected && primask==1 && value==0 && deca_spi_error_count()==errors+2);
        assert(deca_spi_set_fast(0)==0 && !deca_spi_is_fast());
    }
    puts("SPI transaction IRQ exclusion, deferred ISR, error recovery and IRQ-state restore PASS");
    puts("Fast SPI configuration guards, bounded waits and cleanup PASS");
    return 0;
}
