/* Exercise the actual STM32 adapter; mocks count real driver operations. */
#include <assert.h>
#define __INSTANCE_H
#include "net_port_stubs/mock_instance.h"
#include "../app/dw_app/uwb_net_port.c"

mock_gpio_t mock_gpio;
mock_exti_t mock_exti;
mock_syscfg_t mock_syscfg;
UART_HandleTypeDef UART1_Handler,hUSART3;
struct mock_config g_DevConfig={0xdeca,16500,0,0};
uint8_t instance_mode,dev_id,anc_id,tag_id,sos,alarm,user_data[10],inst_ch,inst_prf;
int range_status,distance_offset_cm;
static uint32_t primask,off_calls,reset_calls,timeout_calls,preamble_calls;
static uint16_t hardware_timeout;
static int fast_spi,fast_sfd,rx_result,tx_result,bad_fast_id,immediate_rx_irq;
uint32_t __get_PRIMASK(void) {return primask;}
void __disable_irq(void) {primask=1;}
void __enable_irq(void) {primask=0;}
void __DMB(void) {}
uint32_t NVIC_GetEnableIRQ(int irq) {(void)irq;return 1;}
int HAL_GPIO_ReadPin(mock_gpio_t *gpio,uint32_t pin) {(void)gpio;(void)pin;return 0;}
uint32_t HAL_GetTick(void) {return 0;}
int HAL_UART_Transmit_IT(UART_HandleTypeDef *u,uint8_t *data,uint16_t n)
{(void)u;(void)data;(void)n;return HAL_OK;}
int deca_spi_set_fast(uint8_t enabled) {fast_spi=enabled;return 0;}
uint8_t deca_spi_is_fast(void) {return (uint8_t)fast_spi;}
uint32_t deca_spi_error_count(void) {return 0;}
void dwt_readsystime(uint8_t *p) {memset(p,0,5);}
void dwt_forcetrxoff(void) {off_calls++;}
void dwt_rxreset(void) {reset_calls++;}
int dwt_writetxdata(uint16_t n,uint8_t *data,uint16_t off)
{(void)n;(void)data;(void)off;return DWT_SUCCESS;}
void dwt_writetxfctrl(uint16_t n,uint16_t off,int ranging) {(void)n;(void)off;(void)ranging;}
void dwt_setdelayedtrxtime(uint32_t t) {(void)t;}
int dwt_starttx(int mode) {(void)mode;return tx_result;}
void dwt_readfromdevice(int reg,int off,size_t n,uint8_t *data)
{(void)reg;(void)off;memset(data,0,n);}
void dwt_write16bitoffsetreg(int reg,int off,uint16_t value)
{(void)off;assert(reg==RX_FWTO_ID);hardware_timeout=value;}
void dwt_setpreambledetecttimeout(uint16_t t) {assert(t==0);preamble_calls++;}
void dwt_setrxtimeout(uint16_t t) {hardware_timeout=t;timeout_calls++;}
int dwt_rxenable(int mode)
{
    (void)mode;
    if(immediate_rx_irq) {
        dwt_cb_data_t cb={SYS_STATUS_RXFCG,12};
        rx_good(&cb);
    }
    return rx_result;
}
uint64_t get_rx_timestamp_u64(void) {return 0;}
uint64_t get_tx_timestamp_u64(void) {return 0;}
void dwt_readrxdata(uint8_t *p,uint16_t n,uint16_t off) {(void)off;memset(p,0,n);}
void dwt_setpanid(uint16_t n) {(void)n;}
void dwt_setaddress16(uint16_t n) {(void)n;}
void dwt_setrxantennadelay(uint16_t n) {(void)n;}
void dwt_settxantennadelay(uint16_t n) {(void)n;}
void dwt_setdblrxbuffmode(int n) {assert(n==0);}
void dwt_enableframefilter(int n) {(void)n;}
void dwt_setcallbacks(mock_callback_t a,mock_callback_t b,mock_callback_t c,mock_callback_t d)
{(void)a;(void)b;(void)c;(void)d;}
int dwt_setsfdfastrecovery(int enabled) {fast_sfd=enabled;return 0;}
int dwt_getsfdfastrecovery(void) {return fast_sfd;}
uint8_t dwt_getinitxtaltrim(void) {return 16;}
uint32_t dwt_readdevid(void) {return bad_fast_id && fast_spi?0:DWT_DEVICE_ID;}
uint32_t dwt_read32bitreg(int reg) {(void)reg;return 0;}
double dwt_getrangebias(uint8_t chan,float range,uint8_t prf)
{(void)chan;(void)range;(void)prf;return 0;}

static void counters_clear(void)
{off_calls=reset_calls=timeout_calls=preamble_calls=0;event_read=event_write=0;}
int main(void)
{
    uint8_t frame[UWB_NET_MAX_FRAME]={0};
    dwt_cb_data_t cb={SYS_STATUS_RXFCG,12};
    uwb_network_start();
    assert(!primask);
    assert(fast_spi);
    bad_fast_id=1;uwb_network_start();assert(!fast_spi);bad_fast_id=0;uwb_network_start();
    counters_clear();
    assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS));
    assert(!off_calls && !reset_calls && timeout_calls==1 && !preamble_calls);
    rx_good(&cb);assert(!rx_active);
    assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS));
    assert(!off_calls && !reset_calls && timeout_calls==1 && hardware_timeout==UWB_NET_RESP_TIMEOUT_UUS);
    radio_stop(0);assert(off_calls==1 && reset_calls==1);
    radio_stop(0);assert(off_calls==1 && reset_calls==1);

    counters_clear();assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS));
    cb.status=SYS_STATUS_RXPHE;
    /* The real ISR already forces off/resets before reporting this error. */
    dwt_forcetrxoff();dwt_rxreset();rx_error(&cb);
    assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS));
    assert(off_calls==1 && reset_calls==1 && !timeout_calls);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    cb.status=SYS_STATUS_RXSFDTO;rx_error(&cb);
    assert(radio_rx(0,0,300) && hardware_timeout==300);
    assert(off_calls==1 && reset_calls==1 && !timeout_calls);
    cb.status=SYS_STATUS_RXFCG;rx_good(&cb);
    assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS) && hardware_timeout==UWB_NET_RESP_TIMEOUT_UUS && timeout_calls==1);
#endif
    radio_stop(0);counters_clear();
    frame[9]=UWB_NET_FINAL;
    assert(radio_tx(0,frame,UWB_NET_FINAL_LEN,uwb_net_us(1000)) && tx_active);
    tx_done(&cb);radio_stop(0);assert(!tx_active && !off_calls && !reset_calls);
    assert(radio_tx(0,frame,UWB_NET_FINAL_LEN,uwb_net_us(1000)));
    radio_stop(0);assert(off_calls==1 && !reset_calls);

    counters_clear();immediate_rx_irq=1;
    assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS) && !rx_active);immediate_rx_irq=0;
    radio_stop(0);assert(!off_calls);
    rx_result=-1;assert(!radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS) && !rx_active);rx_result=0;
    tx_result=-1;assert(!radio_tx(0,frame,UWB_NET_FINAL_LEN,uwb_net_us(1000)) && !tx_active);tx_result=0;
    event_read=0;event_write=3;tx_active=1;tx_done(&cb);
    assert(!tx_active && event_overrun);
    {
        uwb_net_event_t event;
        counters_clear();cb.status=SYS_STATUS_RXRFTO;
        assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS));rx_timeout(&cb);
        /* Software has already moved on before the queued timeout is consumed. */
        assert(radio_rx(0,0,UWB_NET_RESP_TIMEOUT_UUS));
        assert(!radio_event(0,&event) && stale_events==1);
        cb.status=SYS_STATUS_RXFCG;rx_good(&cb);
        assert(radio_event(0,&event) && event.kind==UWB_NET_RX_GOOD);
    }
    uwb_network_start();
    cb.status=SYS_STATUS_RXSFDTO|SYS_STATUS_RXFCE|SYS_STATUS_RXPHE;rx_error(&cb);
    assert(rx_errors[NET_ERR_SFD]==1 && rx_errors[NET_ERR_CRC]==1 && rx_errors[NET_ERR_PHR]==1);
    assert(!rx_errors[NET_ERR_LDE]);
    uwb_network_diag();
    assert(console_count==2 && strstr(console[1],"UWBerr sfd=1 crc=1 phr=1") &&
        strstr(console[1],"xtal=16") && strstr(console[1],"plen=128 sfd_to=129 rx_adv=300"));
    printf("radio adapter role=%u: transitions, recovery, stale events and error diagnostics PASS\n",UWB_NETWORK_BOARD_ROLE);
    return 0;
}
