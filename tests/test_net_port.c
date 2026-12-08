/* Exercise the actual STM32 adapter; mocks count real driver operations. */
#include <assert.h>
#define __INSTANCE_H
#include "net_port_stubs/mock_instance.h"
#include "../app/dw_app/uwb_net_port.c"

mock_gpio_t mock_gpio;
mock_exti_t mock_exti;
mock_syscfg_t mock_syscfg;
UART_HandleTypeDef UART1_Handler,hUSART3;
struct mock_config g_DevConfig={0xdeca,16500,0,0,{0}};
uint8_t instance_mode,dev_id,anc_id,tag_id,sos,alarm,user_data[10],inst_ch,inst_prf,inst_dataRate,inst_one_slot_time;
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
static char uart_log[4096];
static size_t uart_log_length;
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
{(void)u;assert(uart_log_length+n<sizeof(uart_log));memcpy(uart_log+uart_log_length,data,n);
 uart_log_length+=n;uart_log[uart_log_length]=0;return HAL_OK;}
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
    uwb_network_set_diagnostics(1);
    DW1000_IrqCycleTimingEnable(1); /* Explicitly exercise the optional timer. */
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
    mock_irq_cycle_valid=1;
    rx_error(&cb);
    assert(sfd_irq_timing.count==1 && sfd_irq_timing.clock_hz==16000000 &&
        sfd_irq_timing.min_cycles==640 && sfd_irq_timing.max_cycles==640);
    mock_irq_cycle_valid=0;
    assert(rx_enable_calls==calls+1 && rx_active && !fast_sfd_pending && sfd_fast==1);
    assert(sfd_timing[0].count==1 && sfd_timing[0].early==1 &&
        sfd_timing[0].offset_min==-(int64_t)(200U*UWB_NET_UUS) &&
        sfd_timing[0].offset_max==sfd_timing[0].offset_min);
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
    assert(sfd_timing[0].count==1 && !sfd_timing[0].early &&
        sfd_timing[0].offset_min==-(int64_t)(40U*UWB_NET_UUS));
    assert(radio_event(0,&event) && event.kind==UWB_NET_RX_ERROR);
    marker=prepare_sfd_window();calls=rx_enable_calls;mock_time=marker+40U*UWB_NET_UUS;
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast && sfd_timing[0].count==1 &&
        !sfd_timing[0].early && sfd_timing[0].offset_max==(int64_t)(40U*UWB_NET_UUS));
    prepare_sfd_window();calls=rx_enable_calls;cb.status=SYS_STATUS_RXSFDTO|SYS_STATUS_RXPHE;
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast && !sfd_timing[0].count);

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
    rx_error(&cb);assert(rx_enable_calls==calls && !sfd_fast && !sfd_timing[0].count);
    prepare_sfd_window();mock_irq_cycle_valid=1;mock_irq_clock=16000000;mock_irq_cycles=640;
    rx_error(&cb);mock_irq_cycles=1280;rx_error(&cb);
    assert(sfd_irq_timing.count==2 && sfd_irq_timing.min_cycles==640 && sfd_irq_timing.max_cycles==1280);
    mock_irq_clock=32000000;mock_irq_cycles=960;rx_error(&cb);
    assert(sfd_irq_timing.count==1 && sfd_irq_timing.clock_hz==32000000 &&
        sfd_irq_timing.min_cycles==960 && sfd_irq_timing.max_cycles==960);
    mock_irq_cycle_valid=0;mock_irq_clock=16000000;mock_irq_cycles=640;
    mock_rx_stamp=0;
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

#if UWB_NET_LINK_STATS_ONLY && UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static void drain_console(void)
{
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
    drain_console();mock_tick=0;uwb_network_start();quality_reads=0;
    assert(diagnostics && !mock_irq_cycle_enabled);
    assert(!uwb_network_write("UWBpos ignored\r\n",16));
    uwb_network_diag();assert(console_count==1);
    assert(strstr(console[console_read],"poll=0 resp=0 rate_pct=nan total=0/0 total_pct=nan rssi_dbm=nan age_ms=-1"));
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
    uwb_network_diag();assert(console_count==1);
    assert(strstr(console[console_read],"anchor=A0 dt_ms=5000 poll=20 resp=17 rate_pct=85.0 total=17/20 total_pct=85.0 rssi_dbm=-79.7 age_ms=4000"));
    assert(strstr(console[console_read],"anchor=A1 dt_ms=5000 poll=20 resp=0 rate_pct=0.0 total=0/20 total_pct=0.0 rssi_dbm=nan age_ms=-1"));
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
    reads=quality_reads;uwb_network_set_diagnostics(0);
    mock_tick=11000;prepare_resp_packet(0);consume_resp();assert(quality_reads==reads);
    uwb_network_set_diagnostics(1);

    /* Tick wrap, counter deltas, no stale or zero-denominator RSSI fabrication. */
    power_read_tick[0]=UINT32_MAX-499U;power_read_have[0]=1;mock_tick=500;
    prepare_resp_packet(0);consume_resp();assert(quality_reads==reads+2 && link_power[0].valid);
    link_power[0].tick=UINT32_MAX-999U;
    link_previous_poll=UINT32_MAX-9U;link_previous_resp[0]=UINT32_MAX-4U;
    network.stats.poll_tx=10;network.stats.resp_rx_by_anchor[0]=5;
    link_previous_tick=UINT32_MAX-4499U;
    uwb_network_diag();assert(strstr(console[console_read],"dt_ms=5000 poll=20 resp=10 rate_pct=50.0"));
    assert(strstr(console[console_read],"rssi_dbm=-79.7 age_ms=1500"));drain_console();
    mock_tick=7000;uwb_network_diag();assert(strstr(console[console_read],"rate_pct=nan"));
    assert(strstr(console[console_read],"rssi_dbm=nan age_ms=8000"));drain_console();

    /* Largest valid 32-bit counters must fit all four rows in a single entry. */
    mock_tick=UINT32_MAX;link_previous_tick=0;link_previous_poll=0;
    network.frame=UINT32_MAX;
    network.stats.poll_tx=UINT32_MAX;
    for(a=0;a<UWB_NET_ANCHORS;a++) {
        network.stats.resp_rx_by_anchor[a]=UINT32_MAX;link_previous_resp[a]=0;
    }
    uwb_network_diag();assert(console_count==1 && console_length[console_read]<NET_CONSOLE_SIZE);
    assert(strstr(console[console_read],"anchor=A3") && strstr(console[console_read],"total=4294967295/4294967295"));
    drain_console();

    mock_tick=0;uwb_network_start();network.synced=0;network.phase=UWB_NET_IDLE;
    mock_tick=5000;uwb_network_process();
    assert(console_count==1 && strstr(console[console_read],"UWBlink"));drain_console();
    puts("Link-only console: per-anchor rates, RSSI formula, accepted-frame association, bounded sampling, invalid/stale data and wraps PASS");
}
#endif

int main(void)
{
    uint8_t frame[UWB_NET_MAX_FRAME]={0};
    char expected_phy[64];
    dwt_cb_data_t cb={SYS_STATUS_RXFCG,12};
    snprintf(expected_phy,sizeof(expected_phy),"plen=64 sfd_to=%u rx_adv=%u",
        65U,
        UWB_NETWORK_BOARD_ROLE==UWB_NET_TAG_ROLE?200U:300U);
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
    uwb_network_start();
    cb.status=SYS_STATUS_RXSFDTO|SYS_STATUS_RXFCE|SYS_STATUS_RXPHE;rx_error(&cb);
    assert(rx_errors[NET_ERR_SFD]==1 && rx_errors[NET_ERR_CRC]==1 && rx_errors[NET_ERR_PHR]==1);
    assert(!rx_errors[NET_ERR_LDE]);
    uwb_network_diag();
#if UWB_NET_LINK_STATS_ONLY
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    assert(console_count==1 && strstr(console[console_read],"UWBlink tag=0 anchor=A0") &&
        !strstr(console[console_read],"UWBnet"));
#else
    assert(console_count==0);
#endif
#else
    assert(console_count==NET_CONSOLE_QUEUE && strstr(console[NET_CONSOLE_QUEUE-1],"UWBerr sfd=1 crc=1 phr=1") &&
        strstr(console[NET_CONSOLE_QUEUE-1],"xtal=16") && strstr(console[1],expected_phy) &&
        strstr(console[1],"rx_hw_fail=0 rx_expired=0"));
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    assert(strstr(console[NET_CONSOLE_QUEUE-1],"sfd_reset=0"));
#endif
#endif
    while(console_count || console_active)console_poll();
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
#if !UWB_NET_LINK_STATS_ONLY
    uwb_network_start();uwb_network_set_diagnostics(1);mock_tick=1000;
    mock_wire[0]=0x41;mock_wire[1]=0x88;mock_wire[9]=UWB_NET_BEACON;mock_wire[10]=UWB_NET_VERSION;
    uwb_net_put16(mock_wire+3,network.pan);uwb_net_put16(mock_wire+5,UWB_NET_BROADCAST);
    uwb_net_put16(mock_wire+7,UWB_NET_ANCHOR_ADDR);uwb_net_put32(mock_wire+11,42);
    cb.status=SYS_STATUS_RXFCG;cb.datalength=UWB_NET_BEACON_LEN+UWB_NET_FCS;
    rx_good(&cb);event_read=event_write;
    assert(quality_reads==4 && sync_quality.valid && sync_quality.frame==42 && sync_quality.carrier==-10000 &&
        sync_quality.pacc==UWB_NET_PREAMBLE_SYMBOLS && sync_quality.noise==12 && sync_quality.amp1==120 && sync_quality.cir==500);
    rx_good(&cb);event_read=event_write;assert(quality_reads==4); /* Other copies cost no extra quality reads. */
    mock_wire[9]=UWB_NET_RESP;cb.datalength=UWB_NET_RESP_LEN+UWB_NET_FCS;
    rx_good(&cb);event_read=event_write;assert(quality_reads==4); /* Critical ranging path stays untouched. */
    mock_wire[9]=UWB_NET_BEACON;cb.datalength=UWB_NET_BEACON_LEN+UWB_NET_FCS;uwb_net_put32(mock_wire+11,43);
    uwb_net_put16(mock_wire+3,0xbeef);rx_good(&cb);event_read=event_write;assert(quality_reads==4);
    uwb_net_put16(mock_wire+3,network.pan);mock_carrier=10000;
    rx_good(&cb);event_read=event_write;assert(quality_reads==8 && sync_quality.carrier==10000);
    mock_tick=1050;uart_log_length=0;uart_log[0]=0;uwb_network_diag();
    assert(console_count==3 && strstr(console[2],"UWBqual") && strstr(console[2],"frame=43 valid=1 age_ms=50") &&
        strstr(console[2],"ci=10000 ppm=-9.313") && strstr(console[2],"fp=120/100/140 cir=500") &&
        strstr(console[2],"UWBwin tag=0") && strstr(console[2],"sfd3=0/0/0/0"));
    assert(!uwb_network_write("overflow",8));
    console_poll();console_poll();assert(uwb_network_write("MARK\r\n",6));
    while(console_count || console_active)console_poll();
    assert(strstr(uart_log,"UWBnet")<strstr(uart_log,"UWBtx") &&
        strstr(uart_log,"UWBtx")<strstr(uart_log,"UWBerr") &&
        strstr(uart_log,"UWBqual")<strstr(uart_log,"MARK"));
    {
        unsigned i,last;
        for(i=0;i<UWB_NET_ANCHORS;i++) {
            sfd_timing[i].count=sfd_timing[i].early=UINT32_MAX;
            sfd_timing[i].offset_min=-(int64_t)uwb_net_us(8600000);
            sfd_timing[i].offset_max=(int64_t)uwb_net_us(8600000);
        }
        sfd_irq_timing.count=UINT32_MAX;sfd_irq_timing.clock_hz=16000000;
        sfd_irq_timing.min_cycles=640;sfd_irq_timing.max_cycles=1280;
        uwb_network_diag();
        last=(console_write+NET_CONSOLE_QUEUE-1U)%NET_CONSOLE_QUEUE;
        assert(console_count==3 && console_length[last]<NET_CONSOLE_SIZE &&
            strstr(console[last],"sfd3=4294967295/4294967295/-8600000/8600000") &&
            strstr(console[last],"irq_n=4294967295 irq_hz=16000000 irq_us=40/80"));
        while(console_count || console_active)console_poll();
    }
    quality_spi_fail=1;uwb_net_put32(mock_wire+11,44);rx_good(&cb);event_read=event_write;
    assert(!sync_quality.valid && sync_quality.frame==44);quality_spi_fail=0;
    mock_pacc=0;uwb_net_put32(mock_wire+11,45);rx_good(&cb);event_read=event_write;
    assert(!sync_quality.valid);
    cb.status=SYS_STATUS_RXSFDTO;previous_rx_bounded=0;rx_error(&cb);event_read=event_write;
    previous_rx_bounded=1;rx_error(&cb);event_read=event_write;assert(sfd_listen==1 && sfd_range==1);
    uwb_network_set_diagnostics(0);uwb_net_put32(mock_wire+11,46);cb.status=SYS_STATUS_RXFCG;
    {uint32_t reads=quality_reads;rx_good(&cb);assert(quality_reads==reads);}
    puts("Beacon-only quality sampling, carrier sign, sample validity and 3-entry UART queue PASS");
#else
    link_stats_tests();
#endif
    full_sfd_reset_tests();
    sfd_irq_tests();
#endif
    profile_switch_tests();
    printf("radio adapter role=%u: transitions, recovery, stale events and error diagnostics PASS\n",UWB_NETWORK_BOARD_ROLE);
    return 0;
}
