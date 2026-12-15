/* Exercise the actual STM32 adapter; mocks count real driver operations. */
#include <assert.h>
#include <stdlib.h>
#define __INSTANCE_H
#include "net_port_stubs/mock_instance.h"
#include "../app/dw_app/uwb_net_port.c"

mock_gpio_t mock_gpio;
mock_exti_t mock_exti;
mock_syscfg_t mock_syscfg;
UART_HandleTypeDef UART1_Handler,hUSART3;
struct mock_config g_DevConfig={0xdeca,16500,0,0,{0}};
uint8_t instance_mode,dev_id,anc_id,tag_id,sos,alarm,user_data[10],inst_ch,inst_prf,inst_dataRate,inst_one_slot_time;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
uint8_t ShowRanging;
#endif
uint32_t inst_resp_rx_timeout,inst_final_rx_timeout,inst_data_interval;
uint64_t inst_poll2final_time;
static dwt_config_t applied_phy;
static unsigned configure_calls;
void dwt_configure(dwt_config_t *config) {applied_phy=*config;configure_calls++;}
int range_status,distance_offset_cm;
static uint32_t primask,off_calls,reset_calls,timeout_calls,preamble_calls,fwto_calls;
static uint16_t hardware_timeout;
static int fast_spi,fast_sfd,rx_result,tx_result,bad_fast_id,immediate_rx_irq;
static uint64_t mock_time,delayed_rx_time;
static uint32_t timeout_setup_us;
static uint64_t hardware_rx_end;
static uint32_t rx_enable_calls;
static int last_rx_mode;
static uint32_t mock_tick,mock_spi_errors,quality_reads;
static uint8_t mock_wire[UWB_NET_MAX_FRAME];
static int32_t mock_carrier=-10000;
static uint16_t mock_pacc=UWB_NET_PREAMBLE_SYMBOLS;
static uint16_t mock_cir=500;
static int quality_spi_fail;
static int fwto_spi_fail;
static uint64_t mock_rx_stamp;
static char uart_log[8192];
static size_t uart_log_length;
static unsigned blocking_uart_calls,async_uart_calls;
static uint8_t mock_irq_cycle_enabled,mock_irq_cycle_valid;
static uint32_t mock_irq_cycles=640,mock_irq_clock=16000000;
void DW1000_IrqCycleTimingEnable(uint8_t enabled) {mock_irq_cycle_enabled=enabled!=0;}
uint8_t DW1000_IrqCycleSample(uint32_t *cycles,uint32_t *clock)
{
    if(!mock_irq_cycle_enabled || !mock_irq_cycle_valid)return 0;
    *cycles=mock_irq_cycles;*clock=mock_irq_clock;return 1;
}
uint32_t __get_PRIMASK(void) {return primask;}
void __disable_irq(void) {primask=1;}
void __enable_irq(void) {primask=0;}
void __DMB(void) {}
uint32_t NVIC_GetEnableIRQ(int irq) {(void)irq;return 1;}
int HAL_GPIO_ReadPin(mock_gpio_t *gpio,uint32_t pin) {(void)gpio;(void)pin;return 0;}
uint32_t HAL_GetTick(void) {return mock_tick;}
int HAL_UART_Transmit_IT(UART_HandleTypeDef *u,uint8_t *data,uint16_t n)
{(void)u;async_uart_calls++;assert(uart_log_length+n<sizeof(uart_log));memcpy(uart_log+uart_log_length,data,n);
 uart_log_length+=n;uart_log[uart_log_length]=0;return HAL_OK;}
int HAL_UART_Transmit(UART_HandleTypeDef *u,uint8_t *data,uint16_t n,uint32_t timeout)
{(void)u;(void)data;(void)n;(void)timeout;blocking_uart_calls++;return HAL_OK;}
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
#include ".build/uwb_fputc_0.inc"
#else
#include ".build/uwb_fputc_1.inc"
#endif
int deca_spi_set_fast(uint8_t enabled) {fast_spi=enabled;return 0;}
uint8_t deca_spi_is_fast(void) {return (uint8_t)fast_spi;}
uint32_t deca_spi_error_count(void) {return mock_spi_errors;}
void dwt_readsystime(uint8_t *p) {uwb_net_put40(p,mock_time);}
void dwt_forcetrxoff(void) {off_calls++;}
void dwt_rxreset(void) {reset_calls++;}
int dwt_writetxdata(uint16_t n,uint8_t *data,uint16_t off)
{(void)n;(void)data;(void)off;return DWT_SUCCESS;}
void dwt_writetxfctrl(uint16_t n,uint16_t off,int ranging) {(void)n;(void)off;(void)ranging;}
void dwt_setdelayedtrxtime(uint32_t t) {delayed_rx_time=(uint64_t)t<<8;}
int dwt_starttx(int mode) {(void)mode;return tx_result;}
void dwt_readfromdevice(int reg,int off,size_t n,uint8_t *data)
{
    memset(data,0,n);
    if(reg==DRX_CONF_ID && off==0x28 && n==3) {
        uint32_t raw=(uint32_t)mock_carrier&0x1fffffU;
        quality_reads++;if(quality_spi_fail)mock_spi_errors++;
        data[0]=(uint8_t)raw;data[1]=(uint8_t)(raw>>8);data[2]=(uint8_t)(raw>>16);
    } else if(reg==RX_FQUAL_ID && off==6 && n==2) {
        quality_reads++;if(quality_spi_fail)mock_spi_errors++;
        uwb_net_put16(data,mock_cir);
    } else if(reg==RX_FQUAL_ID && n==8) {
        quality_reads++;uwb_net_put16(data,12);uwb_net_put16(data+2,100);
        uwb_net_put16(data+4,140);uwb_net_put16(data+6,500);
    } else if(reg==RX_TIME_ID && off==RX_TIME_FP_AMPL1_OFFSET && n==2) {
        quality_reads++;uwb_net_put16(data,120);
    }
}
void dwt_write16bitoffsetreg(int reg,int off,uint16_t value)
{(void)off;assert(reg==RX_FWTO_ID);hardware_timeout=value;fwto_calls++;mock_time+=uwb_net_us(10);
 if(fwto_spi_fail)mock_spi_errors++;}
void dwt_setpreambledetecttimeout(uint16_t t) {assert(t==0);preamble_calls++;}
void dwt_setrxtimeout(uint16_t t)
{hardware_timeout=t;timeout_calls++;mock_time+=uwb_net_us(timeout_setup_us);}
int dwt_rxenable(int mode)
{
    rx_enable_calls++;
    last_rx_mode=mode;mock_time+=uwb_net_us(20);
    if((mode&DWT_START_RX_DELAYED) && uwb_net_difference(delayed_rx_time,mock_time)<0)return -1;
    hardware_rx_end=((mode&DWT_START_RX_DELAYED)?delayed_rx_time:mock_time)+(uint64_t)hardware_timeout*UWB_NET_UUS;
    if(immediate_rx_irq) {
        dwt_cb_data_t cb={SYS_STATUS_RXFCG,12};
        rx_good(&cb);
    }
    return rx_result;
}
uint64_t get_rx_timestamp_u64(void) {return mock_rx_stamp;}
uint64_t get_tx_timestamp_u64(void) {return 0;}
void dwt_readrxdata(uint8_t *p,uint16_t n,uint16_t off) {(void)off;memcpy(p,mock_wire,n);}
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
uint32_t dwt_read32bitreg(int reg)
{if(reg==RX_FINFO_ID) {quality_reads++;return (uint32_t)mock_pacc<<RX_FINFO_RXPACC_SHIFT;}return 0;}
double dwt_getrangebias(uint8_t chan,float range,uint8_t prf)
{(void)chan;(void)range;(void)prf;return 0;}

typedef enum {DBGRET_OK=0,DBGRET_ERR_ARG_ILLEGAL=103,DBGRET_ERR_OTHER=202} DbgResult_t;
static char command_log[512];
#define UWB_NETWORK_ENABLED 1
#define debug_printf(...) snprintf(command_log,sizeof(command_log),__VA_ARGS__)
#include ".build/uwb_rate_command.inc"
#include ".build/uwb_output_command.inc"
#include ".build/uwb_stat_command.inc"
#include ".build/uwb_show_command.inc"
#undef debug_printf

static void profile_switch_tests(void)
{
    unsigned before;
    char *args[]={"uwbrate","110","extra"};
    console_count=console_active=console_read=console_write=0;
    console_uart()->gState=HAL_UART_STATE_READY;
    g_DevConfig.DwConfig.dataRate=DWT_BR_6M8;
    uwb_network_start();
    network.synced=0;network.phase=UWB_NET_IDLE;
    before=configure_calls;
    assert(!uwb_network_set_rate(110) && configure_calls==before);
    assert(Cmd_UwbRate(2,args)==DBGRET_ERR_ARG_ILLEGAL);
    assert(Cmd_UwbRate(1,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[1]="850junk";assert(Cmd_UwbRate(1,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[1]="850";
    assert(Cmd_UwbRate(0,args)==DBGRET_OK && strstr(command_log,"kbps=6800") && strstr(command_log,"rounds=4 samples=3"));
    assert(configure_calls==before);
    network.phase=UWB_NET_TAG_RESP_RX;
    assert(!uwb_network_set_rate(850) && configure_calls==before);
    assert(Cmd_UwbRate(1,args)==DBGRET_ERR_OTHER && configure_calls==before);
    network.phase=UWB_NET_IDLE;
    console_count=1;
    assert(!uwb_network_set_rate(850) && configure_calls==before);
    console_count=0;
    network.batch.valid_mask[0]=15;network.completed.valid_mask[0]=15;
    network.cache[0].valid=1;network.pending=1;network.stats.poll_tx=123;
    event_write=1;event_read=0;
    assert(Cmd_UwbRate(1,args)==DBGRET_OK && strstr(command_log,"kbps=850") &&
        strstr(command_log,"rounds=3 samples=2") && strstr(command_log,"slot_us=15000 tag_us=45000"));
    assert(configure_calls==before+1 && applied_phy.dataRate==DWT_BR_850K);
    assert(applied_phy.txPreambLength==DWT_PLEN_1024 && applied_phy.rxPAC==DWT_PAC32 && applied_phy.sfdTO==1009);
    assert(network.profile==uwb_net_profile(UWB_NET_PROFILE_850K) && network.profile->attempts==3);
    assert(!network.batch.valid_mask[0] && !network.completed.valid_mask[0] &&
        !network.cache[0].valid && !network.pending && !network.stats.poll_tx && event_read==event_write);
    assert(network.synced==(UWB_NETWORK_BOARD_ROLE==UWB_NET_ANCHOR_ROLE && dev_id==0));
    /* Saved DwConfig is the startup selector; no structure size migration. */
    uwb_network_start();assert(applied_phy.dataRate==DWT_BR_850K && network.profile->samples==2);
    network.synced=0;network.phase=UWB_NET_IDLE;
    before=configure_calls;
    assert(uwb_network_set_rate(850) && configure_calls==before);
    args[1]="6800";assert(Cmd_UwbRate(1,args)==DBGRET_OK && strstr(command_log,"kbps=6800"));
    assert(applied_phy.dataRate==DWT_BR_6M8 && applied_phy.txPreambLength==DWT_PLEN_64 &&
        applied_phy.rxPAC==DWT_PAC8 && applied_phy.sfdTO==65 && network.profile->attempts==4 &&
        network.profile->range_us==10000 && network.profile->tag_us==40000);
    g_DevConfig.DwConfig.dataRate=99;
    uwb_network_start();assert(network.profile->id==UWB_NET_PROFILE_6M8 && g_DevConfig.DwConfig.dataRate==DWT_BR_6M8);
    puts("Live profile switch: busy/invalid rejection, canonical PHY, cleared events/cache, saved-rate startup and 6.8M restore PASS");
}

static void counters_clear(void)
{off_calls=reset_calls=timeout_calls=preamble_calls=0;event_read=event_write=0;}
static int receive_window(uint64_t start,uint16_t timeout)
{
    uint64_t end=((start?start:mock_time)+(uint64_t)timeout*UWB_NET_UUS)&UWB_NET_MASK40;
    return radio_rx(0,start,timeout?end:0);
}
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static uint64_t prepare_sfd_window(void)
{
    uint64_t marker;
    uwb_network_start();
    /* Keep these short-path tests independent of the startup profile selected
     * for a hardware comparison. */
    dwt_setsfdfastrecovery(1);
    network.frame=7;network.epoch=uwb_net_us(100000);network.synced=network.have_epoch=1;
    network.phase=UWB_NET_TAG_RESP_RX;network.resp_slot=0;network.attempt=1;network.active_sequence=9;
    network.poll_tx=uwb_net_us(120200);network.hard_end=uwb_net_us(129300);
    marker=network.poll_tx+1000U*UWB_NET_UUS;
    network.window_end=marker+400U*UWB_NET_UUS;
    mock_time=marker-300U*UWB_NET_UUS;
    assert(radio_rx(0,0,network.window_end));
    mock_time=marker-200U*UWB_NET_UUS;
    return marker;
}

static void sfd_irq_tests(void)
{
    dwt_cb_data_t cb={SYS_STATUS_RXSFDTO,0};
    uwb_net_event_t event;
    uint64_t marker=prepare_sfd_window();
    uint32_t calls=rx_enable_calls,generation=radio_generation;
    rx_error(&cb);
    assert(rx_enable_calls==calls+1 && rx_active && !fast_sfd_pending && sfd_fast==1);
    assert(radio_generation==generation && event_queue[event_read].kind==UWB_NET_RX_RECOVERED);
    assert(uwb_net_difference(hardware_rx_end&UWB_NET_MASK40,network.window_end)<=0);
    /* Main loop has not consumed the error yet; the radio can receive the Resp. */
    mock_time=marker+uwb_net_us(100);mock_rx_stamp=marker;
    memset(mock_wire,0,sizeof(mock_wire));mock_wire[0]=0x41;mock_wire[1]=0x88;
    mock_wire[9]=UWB_NET_RESP;mock_wire[10]=UWB_NET_VERSION;
    uwb_net_put16(mock_wire+3,network.pan);uwb_net_put16(mock_wire+5,network.id);
    uwb_net_put16(mock_wire+7,UWB_NET_ANCHOR_ADDR);uwb_net_put32(mock_wire+11,network.frame);
    mock_wire[15]=network.attempt;uwb_net_put16(mock_wire+16,network.active_sequence);
    cb.status=SYS_STATUS_RXFCG;cb.datalength=UWB_NET_RESP_LEN+UWB_NET_FCS;rx_good(&cb);
    uwb_net_process(&network);
    assert(network.stats.rx_error==1 && network.stats.resp_rx==1 && network.stats.resp_rx_by_anchor[0]==1 &&
        network.resp_slot==1 && !network.stats.rejected);

    marker=prepare_sfd_window();cb.status=SYS_STATUS_RXSFDTO;rx_error(&cb);rx_error(&cb);
    mock_time=marker+uwb_net_us(100);mock_rx_stamp=marker;cb.status=SYS_STATUS_RXFCG;
    cb.datalength=UWB_NET_RESP_LEN+UWB_NET_FCS;rx_good(&cb);
    uwb_net_process(&network);
    assert(sfd_fast==2 && network.stats.rx_error==2 && network.stats.resp_rx==1 && !event_overrun);

    marker=prepare_sfd_window();calls=rx_enable_calls;cb.status=SYS_STATUS_RXSFDTO;
    rx_error(&cb);rx_error(&cb);rx_error(&cb);
    assert(rx_enable_calls==calls+2 && sfd_fast==2 && !rx_active);
    uwb_net_process(&network);
    assert(network.stats.rx_error==3 && network.resp_slot==1);

    prepare_sfd_window();calls=rx_enable_calls;rx_error(&cb);uwb_net_process(&network);
    assert(network.rx_retries==1 && sfd_fast==1 && rx_enable_calls==calls+1);
    rx_error(&cb);assert(rx_enable_calls==calls+1);uwb_net_process(&network);
    assert(network.rx_retries==2 && rx_enable_calls==calls+2);
    rx_error(&cb);assert(rx_enable_calls==calls+2);uwb_net_process(&network);
    assert(network.resp_slot==1); /* IRQ and main-loop recovery share the bound. */

    marker=prepare_sfd_window();radio_stop(0);
    {
        uint64_t shift=(uwb_net_us(50)-marker)&UWB_NET_MASK40;
        network.poll_tx=(network.poll_tx+shift)&UWB_NET_MASK40;
        network.epoch=(network.epoch+shift)&UWB_NET_MASK40;
        network.window_end=(network.window_end+shift)&UWB_NET_MASK40;
        network.hard_end=(network.hard_end+shift)&UWB_NET_MASK40;
        marker=(marker+shift)&UWB_NET_MASK40;mock_time=(marker-200U*UWB_NET_UUS)&UWB_NET_MASK40;
        assert(radio_rx(0,0,network.window_end));calls=rx_enable_calls;
        rx_error(&cb);
        assert(sfd_fast==1 && rx_enable_calls==calls+1 &&
            uwb_net_difference(hardware_rx_end&UWB_NET_MASK40,network.window_end)<=0);
    }

    marker=prepare_sfd_window();calls=rx_enable_calls;mock_time=marker-40U*UWB_NET_UUS;
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast);
    assert(radio_event(0,&event) && event.kind==UWB_NET_RX_ERROR);
    marker=prepare_sfd_window();calls=rx_enable_calls;mock_time=marker+40U*UWB_NET_UUS;
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast);
    prepare_sfd_window();calls=rx_enable_calls;cb.status=SYS_STATUS_RXSFDTO|SYS_STATUS_RXPHE;
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast);

    prepare_sfd_window();calls=rx_enable_calls;cb.status=SYS_STATUS_RXSFDTO;
    event_read=0;event_write=NET_EVENT_QUEUE-1;
    rx_error(&cb);assert(rx_enable_calls==calls && event_overrun && !sfd_fast);
    prepare_sfd_window();calls=rx_enable_calls;dwt_setsfdfastrecovery(0);
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast);
    prepare_sfd_window();calls=rx_enable_calls;deca_spi_set_fast(0);
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast);

    prepare_sfd_window();calls=rx_enable_calls;fwto_spi_fail=1;rx_error(&cb);fwto_spi_fail=0;
    assert(rx_enable_calls==calls && !sfd_fast && !rx_active && !rx_timeout_configured && !fast_sfd_pending);
    assert(radio_event(0,&event) && event.kind==UWB_NET_RX_ERROR);
    prepare_sfd_window();rx_result=-1;rx_error(&cb);rx_result=0;
    assert(rx_hw_fail==1 && !sfd_fast && !rx_active && !rx_timeout_configured && !fast_sfd_pending);
    assert(radio_event(0,&event) && event.kind==UWB_NET_RX_ERROR);

    prepare_sfd_window();network.phase=UWB_NET_IDLE;assert(radio_rx(0,0,0));calls=rx_enable_calls;
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast);
    puts("SFD IRQ rearm before main dispatch, good-frame preservation, two-retry bound and failure cleanup PASS");
}

static void full_sfd_reset_tests(void)
{
    dwt_cb_data_t cb={SYS_STATUS_RXSFDTO,0};
    uint64_t marker=prepare_sfd_window(),end=network.window_end;
    uint32_t calls;
    unsigned i;
    dwt_setsfdfastrecovery(0);counters_clear();calls=rx_enable_calls;
    /* The real driver resets before calling rx_error. The adapter must neither
     * reset again nor rearm inside the IRQ when short recovery is disabled. */
    dwt_forcetrxoff();dwt_rxreset();rx_error(&cb);
    assert(!fast_sfd_pending && !rx_active && !sfd_fast && rx_enable_calls==calls);
    assert(event_queue[event_read].kind==UWB_NET_RX_ERROR);
    uwb_net_process(&network);
    assert(off_calls==1 && reset_calls==1 && rx_enable_calls==calls+1 && rx_active);
    assert(network.resp_slot==0 && network.rx_retries==1 && network.stats.rx_error==1);
    assert(network.window_end==end && uwb_net_difference(hardware_rx_end&UWB_NET_MASK40,end)<=0);

    mock_time=marker+uwb_net_us(100);mock_rx_stamp=marker;
    memset(mock_wire,0,sizeof(mock_wire));mock_wire[0]=0x41;mock_wire[1]=0x88;
    mock_wire[9]=UWB_NET_RESP;mock_wire[10]=UWB_NET_VERSION;
    uwb_net_put16(mock_wire+3,network.pan);uwb_net_put16(mock_wire+5,network.id);
    uwb_net_put16(mock_wire+7,UWB_NET_ANCHOR_ADDR);uwb_net_put32(mock_wire+11,network.frame);
    mock_wire[15]=network.attempt;uwb_net_put16(mock_wire+16,network.active_sequence);
    cb.status=SYS_STATUS_RXFCG;cb.datalength=UWB_NET_RESP_LEN+UWB_NET_FCS;rx_good(&cb);
    uwb_net_process(&network);
    assert(network.stats.resp_rx_by_anchor[0]==1 && network.resp_slot==1 && !network.stats.rejected);
    assert(off_calls==1 && reset_calls==1);

    prepare_sfd_window();dwt_setsfdfastrecovery(0);counters_clear();
    end=network.window_end;cb.status=SYS_STATUS_RXSFDTO;cb.datalength=0;
    for(i=0;i<3;i++) {
        dwt_forcetrxoff();dwt_rxreset();rx_error(&cb);uwb_net_process(&network);
        assert(off_calls==i+1 && reset_calls==i+1 && !fast_sfd_pending && !sfd_fast);
        if(i<2) {
            assert(network.resp_slot==0 && network.rx_retries==i+1 && network.window_end==end);
            assert(uwb_net_difference(hardware_rx_end&UWB_NET_MASK40,end)<=0);
        }
    }
    assert(network.stats.rx_error==3 && network.resp_slot==1 && !event_overrun);
    mock_rx_stamp=0;
    puts("Full SFD recovery: one driver reset per error, good Resp, fixed deadline and two-retry bound PASS");
}
#endif

#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static void drain_console(void)
{
    network.synced=0;network.phase=UWB_NET_IDLE;
    while(console_count || console_active)console_poll();
}

static void prepare_resp_packet(uint8_t a)
{
    uint64_t marker;
    radio_stop(0);
    network.frame=7;network.epoch=uwb_net_us(100000);network.synced=network.have_epoch=1;
    network.phase=UWB_NET_TAG_RESP_RX;network.resp_slot=a;network.attempt=1;
    network.active_sequence=9;network.poll_tx=uwb_net_us(120200);
    network.hard_end=uwb_net_us(129300);
    marker=network.poll_tx+(1000U+1100U*a)*UWB_NET_UUS;
    network.window_end=marker+400U*UWB_NET_UUS;
    mock_time=marker+uwb_net_us(100);mock_rx_stamp=marker;
    memset(mock_wire,0,sizeof(mock_wire));mock_wire[0]=0x41;mock_wire[1]=0x88;
    mock_wire[9]=UWB_NET_RESP;mock_wire[10]=UWB_NET_VERSION;
    uwb_net_put16(mock_wire+3,network.pan);uwb_net_put16(mock_wire+5,network.id);
    uwb_net_put16(mock_wire+7,(uint16_t)(UWB_NET_ANCHOR_ADDR|a));
    uwb_net_put32(mock_wire+11,network.frame);mock_wire[15]=network.attempt;
    uwb_net_put16(mock_wire+16,network.active_sequence);
}

static void consume_resp(void)
{
    dwt_cb_data_t cb={SYS_STATUS_RXFCG,UWB_NET_RESP_LEN+UWB_NET_FCS};
    rx_good(&cb);uwb_net_process(&network);commit_resp_power();
}

static void link_stats_tests(void)
{
    dwt_cb_data_t cb={SYS_STATUS_RXFCG,UWB_NET_RESP_LEN+UWB_NET_FCS};
    uint32_t reads;
    unsigned a;
    drain_console();mock_tick=0;output_initialised=0;uwb_network_start();quality_reads=0;
    assert(output_mask==UWB_NET_OUTPUT_LINK);
    assert(!uwb_network_write("UWBpos ignored\r\n",16));
    link_report();assert(console_count==1);
    assert(strstr(console[console_read],"poll=0 resp=0 rate_pct=nan total=0/0 total_pct=nan rssi_dbm=nan rssi_dw_dbm=nan rx_gain_db=21.0 age_ms=-1"));
    drain_console();uart_log_length=0;uart_log[0]=0;

    mock_tick=1000;prepare_resp_packet(0);network.stats.poll_tx=1;consume_resp();
    assert(network.stats.resp_rx_by_anchor[0]==1 && link_power[0].valid && quality_reads==2);
    assert(link_power[0].pacc==64 && link_power[0].cir==500 && link_power[0].tick==1000);
    prepare_resp_packet(0);network.stats.poll_tx++;consume_resp();
    assert(quality_reads==2); /* Four attempts do not cause four quality dumps. */
    prepare_resp_packet(3);consume_resp();
    assert(quality_reads==4 && link_power[3].valid && link_power[3].anchor==3);
    mock_tick=5000;network.stats.poll_tx=20;
    network.stats.resp_rx_by_anchor[0]=17;network.stats.resp_rx_by_anchor[3]=20;
    link_report();assert(console_count==1);
    assert(strstr(console[console_read],"anchor=A0 dt_ms=5000 poll=20 resp=17 rate_pct=85.0 total=17/20 total_pct=85.0 rssi_dbm=-100.7 rssi_dw_dbm=-79.7 rx_gain_db=21.0 age_ms=4000"));
    assert(strstr(console[console_read],"anchor=A1 dt_ms=5000 poll=20 resp=0 rate_pct=0.0 total=0/20 total_pct=0.0 rssi_dbm=nan rssi_dw_dbm=nan rx_gain_db=21.0 age_ms=-1"));
    drain_console();assert(strstr(uart_log,"anchor=A3") && !strstr(uart_log,"UWBpos") && !strstr(uart_log,"UWBnet"));

    /* Each rejected header must cost zero RSSI reads and never publish power. */
    for(a=0;a<5;a++) {
        prepare_resp_packet(1);reads=quality_reads;
        if(a==0)uwb_net_put16(mock_wire+3,0xbeef);
        if(a==1)uwb_net_put16(mock_wire+5,19);
        if(a==2)uwb_net_put32(mock_wire+11,6);
        if(a==3)mock_wire[15]=2;
        if(a==4)uwb_net_put16(mock_wire+16,8);
        consume_resp();assert(quality_reads==reads && !link_power[1].sampled);
    }
    prepare_resp_packet(1);rx_good(&cb);assert(quality_reads==6);
    radio_stop(0);uwb_net_process(&network);commit_resp_power();
    assert(!link_power[1].sampled); /* Cancelled generation cannot publish RSSI. */
    mock_tick=6000;prepare_resp_packet(1);network.hard_end=mock_time;
    consume_resp();assert(!link_power[1].sampled); /* Engine deadline rejection. */

    mock_tick=7000;mock_pacc=0;prepare_resp_packet(0);consume_resp();
    assert(link_power[0].sampled && !link_power[0].valid);mock_pacc=64;
    mock_tick=8000;quality_spi_fail=1;prepare_resp_packet(0);consume_resp();
    assert(!link_power[0].valid);quality_spi_fail=0;
    mock_tick=9000;mock_cir=0;prepare_resp_packet(0);consume_resp();
    assert(!link_power[0].valid);mock_cir=500;
    mock_tick=10000;prepare_resp_packet(0);consume_resp();assert(link_power[0].valid);
    reads=quality_reads;network.phase=UWB_NET_IDLE;network.synced=0;
    assert(uwb_network_set_output(0,5000));
    mock_tick=11000;prepare_resp_packet(0);consume_resp();assert(quality_reads==reads);
    network.phase=UWB_NET_IDLE;network.synced=0;
    assert(uwb_network_set_output(UWB_NET_OUTPUT_LINK,5000));

    /* Tick wrap, counter deltas, no stale or zero-denominator RSSI fabrication. */
    power_read_tick[0]=UINT32_MAX-499U;power_read_have[0]=1;mock_tick=500;
    prepare_resp_packet(0);consume_resp();assert(quality_reads==reads+2 && link_power[0].valid);
    link_power[0].tick=UINT32_MAX-999U;
    link_previous_poll=UINT32_MAX-9U;link_previous_resp[0]=UINT32_MAX-4U;
    network.stats.poll_tx=10;network.stats.resp_rx_by_anchor[0]=5;
    link_previous_tick=UINT32_MAX-4499U;
    link_report();assert(strstr(console[console_read],"dt_ms=5000 poll=20 resp=10 rate_pct=50.0"));
    assert(strstr(console[console_read],"rssi_dbm=-100.7 rssi_dw_dbm=-79.7 rx_gain_db=21.0 age_ms=1500"));drain_console();
    mock_tick=7000;link_report();assert(strstr(console[console_read],"rate_pct=nan"));
    assert(strstr(console[console_read],"rssi_dbm=nan rssi_dw_dbm=nan rx_gain_db=21.0 age_ms=8000"));drain_console();

    /* Largest valid 32-bit counters must fit all four rows in a single entry. */
    mock_tick=UINT32_MAX;link_previous_tick=0;link_previous_poll=0;
    network.frame=UINT32_MAX;
    network.stats.poll_tx=UINT32_MAX;
    for(a=0;a<UWB_NET_ANCHORS;a++) {
        network.stats.resp_rx_by_anchor[a]=UINT32_MAX;link_previous_resp[a]=0;
    }
    link_report();assert(console_count==1 && console_length[console_read]<NET_CONSOLE_SIZE);
    assert(strstr(console[console_read],"anchor=A3") && strstr(console[console_read],"total=4294967295/4294967295"));
    drain_console();

    mock_tick=0;uwb_network_start();network.synced=0;network.phase=UWB_NET_IDLE;
    mock_tick=5000;uwb_network_process();
    assert(console_count==1 && strstr(console[console_read],"UWBlink"));drain_console();
    puts("Link-only console: per-anchor rates, RSSI formula, accepted-frame association, bounded sampling, invalid/stale data and wraps PASS");
}
#endif

static void output_mode_tests(void)
{
    char *args[]={"uwbout","off","5000","extra"};
    uint8_t parsed=99;
    unsigned calls=configure_calls,blocking=blocking_uart_calls;
    console_count=console_active=console_read=console_write=0;
    uart_log_length=0;uart_log[0]=0;
    network.synced=0;network.phase=UWB_NET_IDLE;
    assert(!uwb_network_command_output_enabled());
    assert(test_board_fputc('x',0)=='x' && blocking_uart_calls==blocking);
    assert(Cmd_UwbOutput(0,args)==DBGRET_OK);
    assert(Cmd_UwbOutput(3,args)==DBGRET_ERR_ARG_ILLEGAL);
    assert(uwb_net_parse_output("LINK,pos",&parsed) && parsed==3);
    assert(uwb_net_parse_output("raw,link,pos",&parsed) && parsed==7);
    assert(!uwb_net_parse_output("link,",&parsed) && !uwb_net_parse_output("link,,raw",&parsed));
    assert(!uwb_net_parse_output("diag",&parsed) && !uwb_net_parse_output("8",&parsed));
    assert(!uwb_net_parse_output("off,pos",&parsed) && !uwb_net_parse_output("",&parsed));
    args[1]="diag";assert(Cmd_UwbOutput(1,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[1]="off";args[2]="999";assert(Cmd_UwbOutput(2,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[2]="60001";assert(Cmd_UwbOutput(2,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[2]="1000junk";assert(Cmd_UwbOutput(2,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[2]="-1000";assert(Cmd_UwbOutput(2,args)==DBGRET_ERR_ARG_ILLEGAL);
    args[2]="5000";assert(Cmd_UwbOutput(2,args)==DBGRET_OK);
    assert(!output_mask && !uwb_network_write("UWBpos test\r\n",13));
    uwb_network_command_output(1);
    assert(test_board_fputc('K',0)=='K' && blocking_uart_calls==blocking+1);
    uwb_network_command_output(0);test_board_fputc('x',0);
    assert(blocking_uart_calls==blocking+1);
    assert(configure_calls==calls);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    {
        uwb_net_batch_t batch={0};
        double distances[4]={1,2,3,4};
        uint8_t counts[4]={2,2,1,1};
        unsigned mask,i;
        char numeric[2]={0};
        batch.tag=19;batch.frame=12;batch.valid_mask[0]=15;batch.valid_mask[1]=3;
        for(i=0;i<4;i++)batch.distance_mm[0][i]=(int32_t)(1000U+100U*i);
        for(mask=0;mask<=7;mask++) {
            drain_console();network.stats.poll_tx=42;network.cache[0].valid=1;
            numeric[0]=(char)('0'+mask);args[1]=numeric;
            assert(Cmd_UwbOutput(1,args)==DBGRET_OK && output_mask==mask);
            assert(network.stats.poll_tx==42 && network.cache[0].valid && configure_calls==calls);
            assert(uwb_network_write_batch(&batch,distances,counts,20000,1,15,2,1.25,2.5)==((mask&6U)!=0));
            if(mask&6U) {
                const char *row=console[console_read];
                assert((strstr(row,"UWBpos ")!=0)==((mask&2U)!=0));
                assert((strstr(row,"UWBraw ")!=0)==((mask&4U)!=0));
                if(mask&2U)assert(strstr(row,"valid=1") && strstr(row,"PosX=1.250 PosY=2.500"));
                if(mask&4U)assert(strstr(row,"D1=1000/1100/1200/1300") &&
                    strstr(row,"D3_mask=00 D3=-1/-1/-1/-1"));
            }
        }
        drain_console();args[1]="pos";assert(Cmd_UwbOutput(1,args)==DBGRET_OK);
        assert(!uwb_network_write("UWBpos good\r\nUWBraw disabled\r\n",30));
        assert(uwb_network_write_batch(&batch,distances,counts,20000,0,3,2,100,200));
        assert(strstr(console[console_read],"valid=0") && strstr(console[console_read],"PosX=nan PosY=nan"));
        drain_console();args[1]="link,pos";assert(Cmd_UwbOutput(1,args)==DBGRET_OK);
        assert(uwb_network_write("UWBpos test\r\n",13));
        assert(Cmd_UwbOutput(1,args)==DBGRET_ERR_OTHER); /* Never cancel a queued record. */
        while(console_count<NET_CONSOLE_QUEUE)assert(uwb_network_write("UWBpos test\r\n",13));
        assert(!uwb_network_write("UWBpos test\r\n",13));
        drain_console();
        /* A record waits through ranging and the end-of-cycle sync guard. */
        assert(uwb_network_write("UWBpos test\r\n",13));
        network.synced=1;network.batch_posted=1;network.epoch=uwb_net_us(100000);
        network.phase=UWB_NET_TAG_RESP_RX;mock_time=network.epoch+uwb_net_us(930000);
        i=async_uart_calls;console_poll();assert(async_uart_calls==i && !console_active);
        network.phase=UWB_NET_IDLE;mock_time=network.epoch+uwb_net_us(979500);
        console_poll();assert(async_uart_calls==i && !console_active);
        mock_time=network.epoch+uwb_net_us(930000);console_poll();
        assert(async_uart_calls==i+1 && console_active);drain_console();
        assert(uwb_network_write("UWBpos test\r\n",13));
        network.synced=1;network.batch_posted=0;network.id=19;network.phase=UWB_NET_IDLE;
        mock_time=network.epoch+uwb_net_us(UWB_NET_SYNC_US);
        i=async_uart_calls;console_poll();assert(async_uart_calls==i+1 && console_active);
        network.id=dev_id;drain_console();
        /* Runtime choices survive a rate/ID restart; a fresh boot restores LINK. */
        uwb_network_start();assert(output_mask==3 && output_interval_ms==5000);
        network.synced=0;network.phase=UWB_NET_IDLE;args[1]="1";
        assert(Cmd_SetShowMode(1,args)==DBGRET_OK && output_mask==7);
        args[1]="0";assert(Cmd_SetShowMode(1,args)==DBGRET_OK && output_mask==1);
        assert(Cmd_SetStatMode(1,args)==DBGRET_OK && output_mask==0);
        args[1]="1";assert(Cmd_SetStatMode(1,args)==DBGRET_OK && output_mask==1);
        mock_tick=0;args[1]="link";args[2]="1000";
        assert(Cmd_UwbOutput(2,args)==DBGRET_OK && output_interval_ms==1000);
        network.synced=network.have_epoch=network.pending=0;network.phase=UWB_NET_IDLE;
        mock_tick=999;uwb_network_process();assert(!console_count);
        mock_tick=1000;uwb_network_process();assert(console_count==1);drain_console();
        mock_tick=1999;uwb_network_process();assert(!console_count);
        mock_tick=2000;uwb_network_process();assert(console_count==1);drain_console();
        console_uart()->gState=1;assert(Cmd_UwbOutput(1,args)==DBGRET_ERR_OTHER);
        console_uart()->gState=HAL_UART_STATE_READY;
        output_initialised=0;uwb_network_start();assert(output_mask==1 && output_interval_ms==5000);
    }
#else
    args[1]="link";assert(Cmd_UwbOutput(1,args)==DBGRET_ERR_ARG_ILLEGAL && !output_mask);
    assert(!uwb_network_set_output(1,5000));
#endif
    puts("Runtime output: strict command parsing, masks, no radio reset, raw/position validity, queue bounds, sync guard and command-only printf PASS");
}

static void three_round_background_tests(void)
{
    const uwb_net_profile_t *p=uwb_net_profile(UWB_NET_PROFILE_850K);
    assert(p->attempts==3 && p->samples==2 && p->range_us==15000 && p->tag_us==45000);
    assert(UWB_NET_SYNC_US+UWB_NET_TAGS*p->tag_us==920000);
    g_DevConfig.DwConfig.dataRate=DWT_BR_850K;uwb_network_start();
    network.synced=1;network.phase=UWB_NET_IDLE;network.epoch=uwb_net_us(100000);
    network.batch_posted=1;network.id=19;
    mock_time=network.epoch+uwb_net_us(920000);assert(uwb_network_command_allowed());
    mock_time=network.epoch+uwb_net_us(979999);assert(uwb_network_command_allowed());
    mock_time=network.epoch+uwb_net_us(980000);assert(!uwb_network_command_allowed());
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    {
        uwb_net_batch_t batch={0};
        double distances[4]={75,75,75,75};uint8_t counts[4]={2,2,2,2};
        unsigned calls=async_uart_calls;
        network.synced=0;assert(uwb_network_set_output(6,5000));
        batch.tag=19;batch.frame=2;
        for(unsigned s=0;s<2;s++) {
            batch.valid_mask[s]=15;
            for(unsigned a=0;a<4;a++)batch.distance_mm[s][a]=75000;
        }
        assert(uwb_network_write_batch(&batch,distances,counts,884000,1,15,2,50,50));
        assert(strstr(console[console_read],"D3_mask=00 D3=-1/-1/-1/-1"));
        network.synced=1;mock_time=network.epoch+uwb_net_us(920000);
        console_poll();assert(async_uart_calls==calls+1 && console_active);
        mock_time=network.epoch+uwb_net_us(960000);console_poll();
        assert(!console_count && uwb_network_command_allowed());
        /* The largest four-row LINK record still needs a later UART window. */
        network.synced=0;assert(uwb_network_set_output(UWB_NET_OUTPUT_LINK,5000));
        mock_tick=UINT32_MAX;network.frame=UINT32_MAX;
        network.stats.poll_tx=UINT32_MAX;link_previous_poll=link_previous_tick=0;
        for(unsigned a=0;a<4;a++) {
            network.stats.resp_rx_by_anchor[a]=UINT32_MAX;link_previous_resp[a]=0;
            link_power[a].sampled=link_power[a].valid=1;
            link_power[a].tick=UINT32_MAX-5000U;
            link_power[a].cir=1;link_power[a].pacc=4095;
        }
        link_report();assert(console_count==1 && console_length[console_read]==856);
        calls=async_uart_calls;
        network.synced=1;mock_time=network.epoch+uwb_net_us(920000);
        console_poll();assert(async_uart_calls==calls && !console_active);
        assert(!uwb_network_command_allowed());
        /* Complete this record next cycle, before T19's Poll preparation. */
        network.epoch+=uwb_net_us(UWB_NET_SUPERFRAME_US);network.batch_posted=0;
        mock_time=network.epoch+uwb_net_us(20000);console_poll();
        assert(async_uart_calls==calls+1 && console_active);
        mock_time=network.epoch+uwb_net_us(100000);console_poll();
        assert(!console_count && !uwb_network_command_allowed());
        network.batch_posted=1;
        mock_time=network.epoch+uwb_net_us(920000);assert(uwb_network_command_allowed());
        network.batch_posted=0;
        network.id=0;mock_time=network.epoch+uwb_net_us(20000);
        assert(!uwb_network_command_allowed()); /* No unsigned pre-slot underflow. */
    }
#else
    mock_time=network.epoch+uwb_net_us(919999);assert(!uwb_network_command_allowed());
#endif
    network.id=dev_id;network.synced=0;g_DevConfig.DwConfig.dataRate=DWT_BR_6M8;
    uwb_network_start();
    puts("850K three rounds: 920 ms schedule, T19 two-sample output, long LINK deferral and sync guard PASS");
}

#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static void rssi_frontend_tests(void)
{
    unsigned p,a,reads=quality_reads;
    for(p=0;p<2;p++) {
        drain_console();uart_log_length=0;uart_log[0]=0;
        g_DevConfig.DwConfig.dataRate=(uint8_t)(p?DWT_BR_850K:DWT_BR_6M8);
        uwb_network_start();network.synced=0;network.phase=UWB_NET_IDLE;
        assert(uwb_network_set_output(UWB_NET_OUTPUT_LINK,5000));
        mock_tick=5000;network.stats.poll_tx=20;
        for(a=0;a<2;a++) {
            link_power[a].sampled=link_power[a].valid=1;link_power[a].tick=mock_tick;
            network.stats.resp_rx_by_anchor[a]=20;
        }
        link_power[0].cir=500;link_power[0].pacc=64;
        link_power[1].cir=60000;link_power[1].pacc=1024;
        link_report();assert(console_count==1);
        assert(strstr(console[console_read],"rssi_dbm=-100.7 rssi_dw_dbm=-79.7 rx_gain_db=21.0 age_ms=0"));
        assert(strstr(console[console_read],"rssi_dbm=-104.0 rssi_dw_dbm=-83.0 rx_gain_db=21.0 age_ms=0"));
        assert(strstr(console[console_read],"rssi_dbm=nan rssi_dw_dbm=nan rx_gain_db=21.0 age_ms=-1"));
        drain_console();
        mock_tick=10000;link_report();
        assert(strstr(console[console_read],"rssi_dbm=-100.7 rssi_dw_dbm=-79.7 rx_gain_db=21.0 age_ms=5000"));
        drain_console();
        mock_tick=10001;link_report();
        assert(strstr(console[console_read],"rssi_dbm=nan rssi_dw_dbm=nan rx_gain_db=21.0 age_ms=5001"));
        drain_console();
        /* Maximum counters plus all four valid, longest numeric RSSI fields. */
        mock_tick=UINT32_MAX;network.frame=UINT32_MAX;network.id=19;
        network.stats.poll_tx=UINT32_MAX;link_previous_poll=link_previous_tick=0;
        for(a=0;a<4;a++) {
            network.stats.resp_rx_by_anchor[a]=UINT32_MAX;link_previous_resp[a]=0;
            link_power[a].sampled=link_power[a].valid=1;
            link_power[a].tick=UINT32_MAX-5000U;
            link_power[a].cir=1;link_power[a].pacc=4095;
        }
        uart_log_length=0;uart_log[0]=0;link_report();
        assert(console_count==1 && console_length[console_read]==856);
        assert(console_length[console_read]<NET_CONSOLE_SIZE);
        assert(strstr(console[console_read],"rssi_dbm=-163.8 rssi_dw_dbm=-142.8 rx_gain_db=21.0 age_ms=5000"));
        assert(strstr(console[console_read],"anchor=A3"));
        drain_console();
        /* Stale samples can have ten-digit ages; none may become a number. */
        for(a=0;a<4;a++)link_power[a].tick=0;
        link_previous_poll=link_previous_tick=0;
        for(a=0;a<4;a++)link_previous_resp[a]=0;
        link_report();assert(console_count==1 && console_length[console_read]<NET_CONSOLE_SIZE);
        assert(strstr(console[console_read],"rssi_dbm=nan rssi_dw_dbm=nan rx_gain_db=21.0 age_ms=4294967295"));
        drain_console();assert(quality_reads==reads);
    }
    network.id=dev_id;g_DevConfig.DwConfig.dataRate=DWT_BR_6M8;uwb_network_start();
    puts("RSSI frontend: DW/antenna reference, PRF64 accumulation, both PHYs, age boundary and full four-row records PASS");
}
#endif

int main(void)
{
    uint8_t frame[UWB_NET_MAX_FRAME]={0};
    UART1_Handler.Init.BaudRate=hUSART3.Init.BaudRate=115200;
    dwt_cb_data_t cb={SYS_STATUS_RXFCG,12};
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    fast_sfd=0;
#endif
    uwb_network_start();
    assert(!primask);
    assert(fast_spi);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    assert(fast_sfd==1);
#else
    assert(!fast_sfd);
#endif
    bad_fast_id=1;uwb_network_start();assert(!fast_spi);bad_fast_id=0;uwb_network_start();
    counters_clear();
    assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));
    assert(!off_calls && !reset_calls && timeout_calls==1 && !preamble_calls);
    {
        uint16_t bounded=hardware_timeout;
        uint32_t writes=fwto_calls;
        rx_good(&cb);assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));
        assert(hardware_timeout==bounded && fwto_calls==writes);
    }
    rx_good(&cb);assert(!rx_active);
    assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));
    assert(!off_calls && !reset_calls && timeout_calls==1 && hardware_timeout<UWB_NET_RESP_TIMEOUT_UUS);
    radio_stop(0);assert(off_calls==1 && reset_calls==1);
    radio_stop(0);assert(off_calls==1 && reset_calls==1);

    counters_clear();assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));
    cb.status=SYS_STATUS_RXPHE;
    /* The real ISR already forces off/resets before reporting this error. */
    dwt_forcetrxoff();dwt_rxreset();rx_error(&cb);
    assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));
    assert(off_calls==1 && reset_calls==1 && !timeout_calls);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    /* Full recovery remains covered independently of the retained default. */
    dwt_setsfdfastrecovery(0);
    cb.status=SYS_STATUS_RXSFDTO;
    dwt_forcetrxoff();dwt_rxreset();rx_error(&cb);
    assert(!fast_sfd_pending);
    assert(receive_window(0,300) && hardware_timeout<300);
    assert(off_calls==2 && reset_calls==2 && !timeout_calls);
    cb.status=SYS_STATUS_RXFCG;rx_good(&cb);
    assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS) && hardware_timeout<UWB_NET_RESP_TIMEOUT_UUS && !timeout_calls);
    dwt_setsfdfastrecovery(UWB_NET_TAG_SFD_FAST_RECOVERY);
#endif
    radio_stop(0);counters_clear();
    frame[9]=UWB_NET_FINAL;
    assert(radio_tx(0,frame,UWB_NET_FINAL_LEN,uwb_net_us(1000)) && tx_active);
    tx_done(&cb);radio_stop(0);assert(!tx_active && !off_calls && !reset_calls);
    assert(radio_tx(0,frame,UWB_NET_FINAL_LEN,uwb_net_us(1000)));
    radio_stop(0);assert(off_calls==1 && !reset_calls);

    counters_clear();immediate_rx_irq=1;
    assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS) && !rx_active);immediate_rx_irq=0;
    radio_stop(0);assert(!off_calls);
    rx_result=-1;assert(!receive_window(0,UWB_NET_RESP_TIMEOUT_UUS) && !rx_active && rx_hw_fail==1);rx_result=0;
    tx_result=-1;assert(!radio_tx(0,frame,UWB_NET_FINAL_LEN,uwb_net_us(1000)) && !tx_active);tx_result=0;
    event_read=0;event_write=3;tx_active=1;tx_done(&cb);
    assert(!tx_active && event_overrun);
    {
        uwb_net_event_t event;
        counters_clear();cb.status=SYS_STATUS_RXRFTO;
        assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));rx_timeout(&cb);
        /* Software has already moved on before the queued timeout is consumed. */
        assert(receive_window(0,UWB_NET_RESP_TIMEOUT_UUS));
        assert(!radio_event(0,&event) && stale_events==1);
        cb.status=SYS_STATUS_RXFCG;rx_good(&cb);
        assert(radio_event(0,&event) && event.kind==UWB_NET_RX_GOOD);
    }
    uwb_network_start();mock_time=uwb_net_us(1000);timeout_setup_us=250;
    /* The requested RX start is future at entry, but passes during register setup. */
    {
        uint64_t start=mock_time+uwb_net_us(200);
        uint64_t end=start+UWB_NET_RESP_TIMEOUT_UUS*UWB_NET_UUS;
        assert(radio_rx(0,start,end));
        assert(rx_guard_fallback==1 && !(last_rx_mode&DWT_START_RX_DELAYED) &&
            uwb_net_difference(hardware_rx_end,end)<=0);
        radio_stop(0);
    }
    uwb_network_start();mock_time=uwb_net_us(1000);
    {
        uint64_t end=mock_time+uwb_net_us(200);
        uint32_t calls=rx_enable_calls;
        assert(!radio_rx(0,mock_time+uwb_net_us(100),end));
        assert(rx_enable_calls==calls && !rx_active && rx_expired==1 && !rx_hw_fail);
    }
    timeout_setup_us=0;uwb_network_start();mock_time=UWB_NET_MASK40-uwb_net_us(50);
    {
        uint64_t end=(mock_time+uwb_net_us(500))&UWB_NET_MASK40;
        assert(radio_rx(0,0,end));
        assert(uwb_net_difference(hardware_rx_end&UWB_NET_MASK40,end)<=0);
    }
    radio_stop(0);mock_time=uwb_net_us(1000);
    {
        uint64_t start=mock_time+uwb_net_us(1000);
        uint64_t end=start+UWB_NET_RESP_TIMEOUT_UUS*UWB_NET_UUS;
        uint32_t guards=rx_guard_fallback;
        assert(radio_rx(0,start,end) && (last_rx_mode&DWT_START_RX_DELAYED));
        assert(rx_guard_fallback==guards && uwb_net_difference(hardware_rx_end,end)<=0);
    }
    puts("RX setup latency, absolute deadlines, expired windows and timer wrap PASS");
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    link_stats_tests();
    full_sfd_reset_tests();
    sfd_irq_tests();
#endif
    profile_switch_tests();
    output_mode_tests();
    three_round_background_tests();
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    rssi_frontend_tests();
#endif
    printf("radio adapter role=%u: transitions, recovery, stale events and runtime output PASS\n",UWB_NETWORK_BOARD_ROLE);
    return 0;
}
