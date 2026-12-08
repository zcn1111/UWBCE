#include "instance.h"
#include "uwb_net.h"
#include "uwb_net_phy.h"
#include <math.h>

#define NET_EVENT_QUEUE 4U
/* Leave time for the final FWTO write and RXENAB command after reading SYS_TIME.
 * Delayed RX is selected only if this much lead remains after register setup. */
#define NET_RX_ARM_GUARD_US 100U
#define NET_SFD_FAST_LEAD_UUS 120U
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
/* One queue entry holds the paired UWBpos and UWBraw records. */
#define NET_CONSOLE_SIZE 768U
#define NET_CONSOLE_QUEUE 3U
#else
#define NET_CONSOLE_SIZE 384U
#define NET_CONSOLE_QUEUE 2U
#endif

static uwb_net_t network;
static uwb_net_event_t event_queue[NET_EVENT_QUEUE];
static uint32_t event_generation[NET_EVENT_QUEUE];
static volatile uint32_t radio_generation,stale_events;
static volatile uint8_t event_read,event_write;
static volatile uint32_t event_overrun;
static volatile uint8_t rx_active,tx_active,fast_sfd_pending;
static uint8_t previous_rx_bounded;
static uint16_t configured_rx_timeout;
static uint8_t rx_timeout_configured;
static uint32_t rx_guard_fallback;
static uint32_t rx_hw_fail,rx_expired;
static uint8_t diagnostics;
static uint32_t diagnostic_tick;
static char console[NET_CONSOLE_QUEUE][NET_CONSOLE_SIZE];
static uint16_t console_length[NET_CONSOLE_QUEUE];
static uint8_t console_read,console_write,console_count,console_active;
static uint16_t console_words[NET_CONSOLE_SIZE];
static uint8_t last_tx_function;
static int32_t last_tx_load_us,last_tx_lead_us;
static uint64_t last_tx_status;
enum { NET_ERR_SFD, NET_ERR_CRC, NET_ERR_PHR, NET_ERR_RS, NET_ERR_LDE, NET_ERR_FILTER, NET_ERR_OVERRUN, NET_ERR_COUNT };
static volatile uint32_t rx_errors[NET_ERR_COUNT];
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static volatile uint32_t rx_good_events,last_rx_status;
static volatile uint16_t last_rx_length;
static volatile uint8_t last_rx_function;
typedef struct {
    uint32_t frame,tick;
    int32_t carrier;
    uint16_t pacc,noise,amp1,amp2,amp3,cir;
    uint8_t have,valid;
} net_sync_quality_t;
static volatile net_sync_quality_t sync_quality;
static volatile uint32_t sfd_listen,sfd_range;
static uint64_t sfd_window_end;
static volatile uint8_t sfd_fast_count;
static volatile uint32_t sfd_fast;
typedef struct {
    uint32_t count,early;
    int64_t offset_min,offset_max;
} net_sfd_timing_t;
static volatile net_sfd_timing_t sfd_timing[UWB_NET_ANCHORS];
typedef struct {
    uint32_t count,clock_hz,min_cycles,max_cycles;
} net_irq_timing_t;
static volatile net_irq_timing_t sfd_irq_timing;
#if UWB_NET_LINK_STATS_ONLY
/* Raw quality travels beside its queued RX event. It is published only after
 * the protocol engine accepts that exact Resp, never after a rejected frame. */
typedef struct {
    uint32_t tick,accepted_before;
    uint16_t cir,pacc;
    uint8_t anchor,sampled,valid;
} net_resp_power_t;
static net_resp_power_t event_power[NET_EVENT_QUEUE],pending_power;
static net_resp_power_t link_power[UWB_NET_ANCHORS];
static uint32_t power_read_tick[UWB_NET_ANCHORS];
static uint8_t power_read_have[UWB_NET_ANCHORS];
static uint32_t link_previous_poll,link_previous_resp[UWB_NET_ANCHORS],link_previous_tick;

static void commit_resp_power(void)
{
    if(pending_power.sampled && network.stats.resp_rx_by_anchor[pending_power.anchor]==
        pending_power.accepted_before+1U)link_power[pending_power.anchor]=pending_power;
    pending_power.sampled=0;
}

static void capture_resp_power(const uwb_net_event_t *event,net_resp_power_t *sample)
{
    uint8_t cir[2],a=network.resp_slot;
    uint32_t tick=HAL_GetTick(),errors;
    if(!diagnostics || network.phase!=UWB_NET_TAG_RESP_RX || a>=UWB_NET_ANCHORS ||
        event->length!=UWB_NET_RESP_LEN+UWB_NET_FCS || event->data[0]!=0x41 ||
        event->data[1]!=0x88 || event->data[9]!=UWB_NET_RESP || event->data[10]!=UWB_NET_VERSION ||
        uwb_net_get16(event->data+3)!=network.pan || uwb_net_get16(event->data+5)!=network.id ||
        uwb_net_get16(event->data+7)!=(UWB_NET_ANCHOR_ADDR|a) ||
        uwb_net_get32(event->data+11)!=network.frame || event->data[15]!=network.attempt ||
        uwb_net_get16(event->data+16)!=network.active_sequence)return;
    if(power_read_have[a] && (uint32_t)(tick-power_read_tick[a])<UWB_NET_RSSI_SAMPLE_MS)return;
    power_read_have[a]=1;power_read_tick[a]=tick;
    sample->anchor=a;sample->sampled=1;sample->tick=tick;errors=deca_spi_error_count();
    /* Two short reads, at most once per anchor per second. No logarithms, full
     * diagnostic dump or carrier-integrator reads in this ranging callback. */
    dwt_readfromdevice(RX_FQUAL_ID,6,sizeof(cir),cir);
    sample->cir=uwb_net_get16(cir);
    sample->pacc=(uint16_t)((dwt_read32bitreg(RX_FINFO_ID)&RX_FINFO_RXPACC_MASK)>>RX_FINFO_RXPACC_SHIFT);
    sample->valid=(uint8_t)(deca_spi_error_count()==errors && sample->cir && sample->pacc);
}
#endif
#endif

extern double dwt_getrangebias(uint8 chan,float range,uint8 prf);

static UART_HandleTypeDef *console_uart(void)
{
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    return &UART1_Handler;
#else
    return &hUSART3;
#endif
}

static uint64_t radio_now(void *context)
{
    uint8_t bytes[5];
    (void)context;dwt_readsystime(bytes);return uwb_net_get40(bytes);
}

static void radio_stop(void *context)
{
    uint8_t reset=(uint8_t)(rx_active || fast_sfd_pending);
    (void)context;
    radio_generation++;
    /* Single-shot RX and TX return to IDLE after their completion callback.
     * Only abort work that is still active; the ISR already recovers RX errors. */
    if(reset || tx_active)dwt_forcetrxoff();
    if(reset)dwt_rxreset();
    rx_active=tx_active=0;fast_sfd_pending=0;
}

static int radio_tx(void *context,const uint8_t *data,uint16_t length,uint64_t marker)
{
    uint64_t raw=(marker-network.antenna_delay)&UWB_NET_MASK40;
    uint64_t before,loaded;
    uint8_t status[5];
    int result;
    if(length+UWB_NET_FCS>UWB_NET_MAX_FRAME) return 0;
    last_tx_function=data[9];last_tx_status=0;
    radio_generation++;
    before=radio_now(context);
    if(dwt_writetxdata(length+UWB_NET_FCS,(uint8_t *)data,0)!=DWT_SUCCESS)return 0;
    dwt_writetxfctrl(length+UWB_NET_FCS,0,data[9]!=UWB_NET_BEACON);
    dwt_setdelayedtrxtime((uint32_t)(raw>>8));
    loaded=radio_now(context);
    last_tx_load_us=(int32_t)(uwb_net_difference(loaded,before)*5/319488);
    last_tx_lead_us=(int32_t)(uwb_net_difference(raw,loaded)*5/319488);
    tx_active=1;
    result=dwt_starttx(DWT_START_TX_DELAYED)==DWT_SUCCESS;
    if(!result) {
        tx_active=0;
        /* Read all five status bytes: TXPUTE is above the low 32 bits. */
        dwt_readfromdevice(SYS_STATUS_ID,0,sizeof(status),status);
        last_tx_status=uwb_net_get40(status);
    }
    return result;
}

static void radio_timeout(uint16_t timeout)
{
    if(!rx_timeout_configured || (configured_rx_timeout==0)!=(timeout==0))
        dwt_setrxtimeout(timeout);
    else if(timeout && configured_rx_timeout!=timeout)
        /* RXWTOE is already enabled: avoid four SPI operations for a FWTO change. */
        dwt_write16bitoffsetreg(RX_FWTO_ID,RX_FWTO_OFFSET,timeout);
    configured_rx_timeout=timeout;rx_timeout_configured=1;
}

static int radio_rx(void *context,uint64_t start,uint64_t end)
{
    int mode=DWT_START_RX_IMMEDIATE,result,fast=0;
    uint64_t current;
    int64_t ticks;
    uint16_t timeout;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    fast=fast_sfd_pending && previous_rx_bounded && end && dwt_getsfdfastrecovery();
#endif
    if(fast) {
        /* The driver already cleared a pure SFD error without resetting RX.
         * Keep this path short enough to catch the remaining preamble. */
        mode|=DWT_NO_SYNC_PTRS;
    } else radio_stop(context);
    /* PRETOC=0 disables only the preamble timer. Frame timeout stays bounded. */
    if(end) {
        if(start) {
            ticks=uwb_net_difference(end,start);
            if(ticks<=0) {rx_expired++;return 0;}
            if(ticks/UWB_NET_UUS>UINT16_MAX)return 0;
            radio_timeout((uint16_t)((uint64_t)ticks/UWB_NET_UUS));
            dwt_setdelayedtrxtime((uint32_t)(start>>8));
        } else if(!rx_timeout_configured || !configured_rx_timeout) radio_timeout(1);
        /* A check made by the scheduler before SPI setup is already out of date.
         * Refresh it after stop/reset, timeout configuration and DX_TIME writes. */
        current=radio_now(context);
        if(start && uwb_net_difference(start,current)<(int64_t)uwb_net_us(NET_RX_ARM_GUARD_US)) {
            start=0;rx_guard_fallback++;
        }
        if(!start) {
            ticks=uwb_net_difference(end,current)-(int64_t)uwb_net_us(NET_RX_ARM_GUARD_US);
            if(ticks<(int64_t)UWB_NET_UUS) {rx_expired++;return 0;}
            if(ticks/UWB_NET_UUS>UINT16_MAX)return 0;
            timeout=(uint16_t)((uint64_t)ticks/UWB_NET_UUS);
            radio_timeout(timeout);
        }
    } else {
        start=0;radio_timeout(0);
    }
    fast_sfd_pending=0;
    if(start)
        mode|=DWT_START_RX_DELAYED|DWT_IDLE_ON_DLY_ERR;
    /* Mark active before enabling: an immediate RX IRQ may run in that call. */
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    if(sfd_window_end!=end) {sfd_window_end=end;sfd_fast_count=0;}
#endif
    radio_generation++;
    rx_active=1;previous_rx_bounded=(uint8_t)(end!=0);
    result=dwt_rxenable(mode)==DWT_SUCCESS;
    if(!result) {rx_active=0;rx_hw_fail++;}
    return result;
}

static int radio_event(void *context,uwb_net_event_t *event)
{
    uint32_t primask=__get_PRIMASK();
    (void)context;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE && UWB_NET_LINK_STATS_ONLY
    commit_resp_power();
#endif
    __disable_irq();
    while(event_read!=event_write) {
        uint8_t index=event_read;
        event_read=(uint8_t)((event_read+1U)%NET_EVENT_QUEUE);
        if(event_generation[index]==radio_generation) {
            *event=event_queue[index];
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE && UWB_NET_LINK_STATS_ONLY
            pending_power=event_power[index];
            if(pending_power.sampled)
                pending_power.accepted_before=network.stats.resp_rx_by_anchor[pending_power.anchor];
#endif
            if(!primask)__enable_irq();return 1;
        }
        /* A queued timeout from a cancelled window must not advance its successor. */
        stale_events++;
    }
    if(!primask)__enable_irq();return 0;
}

static double correct_distance(void *context,double metres)
{
    (void)context;
    return metres-dwt_getrangebias(inst_ch,(float)metres,inst_prf)-(double)distance_offset_cm/100.0;
}

#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static void capture_sfd_timing(uint64_t current,uint32_t status,uint32_t cycles,uint32_t clock_hz)
{
    uint64_t marker;
    int64_t offset;
    volatile net_sfd_timing_t *sample;
    if(!diagnostics || !previous_rx_bounded || network.phase!=UWB_NET_TAG_RESP_RX ||
        network.resp_slot>=UWB_NET_ANCHORS || sfd_window_end!=network.window_end ||
        (status&(SYS_STATUS_ALL_RX_ERR|SYS_STATUS_ALL_RX_TO|SYS_STATUS_RXFCG|SYS_STATUS_RXOVRR))!=SYS_STATUS_RXSFDTO)return;
    /* Reuse the error callback's SYS_TIME read. No SPI or unit conversion here.
     * This is callback time relative to the expected Resp, not an RF timestamp. */
    marker=(network.poll_tx+(network.profile->resp_first_uus+
        network.profile->resp_interval_uus*network.resp_slot)*UWB_NET_UUS)&UWB_NET_MASK40;
    offset=uwb_net_difference(current,marker);sample=&sfd_timing[network.resp_slot];
    if(!sample->count || offset<sample->offset_min)sample->offset_min=offset;
    if(!sample->count || offset>sample->offset_max)sample->offset_max=offset;
    sample->count++;
    if(offset<=-(int64_t)(NET_SFD_FAST_LEAD_UUS*UWB_NET_UUS))sample->early++;
    if(cycles && clock_hz) {
        if(!sfd_irq_timing.count || sfd_irq_timing.clock_hz!=clock_hz) {
            sfd_irq_timing.count=0;sfd_irq_timing.clock_hz=clock_hz;
            sfd_irq_timing.min_cycles=sfd_irq_timing.max_cycles=cycles;
        }
        if(cycles<sfd_irq_timing.min_cycles)sfd_irq_timing.min_cycles=cycles;
        if(cycles>sfd_irq_timing.max_cycles)sfd_irq_timing.max_cycles=cycles;
        sfd_irq_timing.count++;
    }
}

#if !UWB_NET_LINK_STATS_ONLY
static long sfd_offset_us(int64_t ticks)
{
    /* Format only in the background. A signed 40-bit difference fits in long
     * after conversion to physical microseconds on both target MCUs. */
    return (long)(ticks*5/319488);
}

static unsigned long irq_elapsed_us(uint32_t cycles,uint32_t clock_hz)
{
    return clock_hz?(unsigned long)((uint64_t)cycles*1000000U/clock_hz):0;
}

#endif

static int rearm_early_sfd(uint64_t current)
{
    uint64_t marker;
    int64_t remaining;
    uint32_t errors;
    uint16_t timeout;
    /* The driver has already cleared a pure SFD timeout, which needs no RX reset.
     * A bounded immediate rearm here avoids waiting for the main-loop dispatch. */
    if(!fast_sfd_pending || !previous_rx_bounded || !dwt_getsfdfastrecovery() || !deca_spi_is_fast() ||
        network.phase!=UWB_NET_TAG_RESP_RX || network.resp_slot>=UWB_NET_ANCHORS ||
        sfd_window_end!=network.window_end ||
        (unsigned)network.rx_retries+(unsigned)sfd_fast_count>=2U)return 0;
    marker=(network.poll_tx+(network.profile->resp_first_uus+
        network.profile->resp_interval_uus*network.resp_slot)*UWB_NET_UUS)&UWB_NET_MASK40;
    if(uwb_net_difference(marker,current)<(int64_t)(NET_SFD_FAST_LEAD_UUS*UWB_NET_UUS))return 0;
    remaining=uwb_net_difference(network.window_end,current)-(int64_t)uwb_net_us(NET_RX_ARM_GUARD_US);
    if(remaining<(int64_t)UWB_NET_UUS || remaining/UWB_NET_UUS>UINT16_MAX)return 0;
    timeout=(uint16_t)((uint64_t)remaining/UWB_NET_UUS);
    errors=deca_spi_error_count();
    /* RXWTOE is already enabled. Same-window recovery keeps the operation
     * generation unchanged so the error and a following good frame both survive. */
    dwt_write16bitoffsetreg(RX_FWTO_ID,RX_FWTO_OFFSET,timeout);
    configured_rx_timeout=timeout;rx_timeout_configured=1;
    if(deca_spi_error_count()!=errors)goto failed;
    rx_active=1;fast_sfd_pending=0;
    if(dwt_rxenable(DWT_START_RX_IMMEDIATE|DWT_NO_SYNC_PTRS)!=DWT_SUCCESS) {
        rx_hw_fail++;goto failed;
    }
    if(deca_spi_error_count()!=errors)goto failed;
    sfd_fast_count++;sfd_fast++;return 1;
failed:
    /* Uncertain hardware state: leave normal full recovery in charge. */
    dwt_forcetrxoff();dwt_rxreset();rx_active=0;fast_sfd_pending=0;rx_timeout_configured=0;return 0;
}

#if !UWB_NET_LINK_STATS_ONLY
static void capture_sync_quality(const uwb_net_event_t *event)
{
    net_sync_quality_t sample;
    uint8_t carrier[3],quality[8],amplitude[2];
    uint32_t frame,raw,errors;
    /* Only read raw registers after a good A0 beacon, at most once per frame.
     * Poll/Resp/Final callbacks never pay this diagnostic SPI cost. */
    if(!diagnostics || event->length!=UWB_NET_BEACON_LEN+UWB_NET_FCS ||
        event->data[0]!=0x41 || event->data[1]!=0x88 || event->data[9]!=UWB_NET_BEACON ||
        event->data[10]!=UWB_NET_VERSION || uwb_net_get16(event->data+3)!=network.pan ||
        uwb_net_get16(event->data+5)!=UWB_NET_BROADCAST ||
        uwb_net_get16(event->data+7)!=UWB_NET_ANCHOR_ADDR)return;
    frame=uwb_net_get32(event->data+11);
    if(sync_quality.have && sync_quality.frame==frame)return;
    memset(&sample,0,sizeof(sample));sample.have=1;sample.frame=frame;sample.tick=HAL_GetTick();
    errors=deca_spi_error_count();
    /* DW1000 UM v2.18 section 7.2.40.11: signed 21-bit DRX_CAR_INT at 0x27:28. */
    dwt_readfromdevice(DRX_CONF_ID,0x28,sizeof(carrier),carrier);
    dwt_readfromdevice(RX_FQUAL_ID,0,sizeof(quality),quality);
    dwt_readfromdevice(RX_TIME_ID,RX_TIME_FP_AMPL1_OFFSET,sizeof(amplitude),amplitude);
    sample.pacc=(uint16_t)((dwt_read32bitreg(RX_FINFO_ID)&RX_FINFO_RXPACC_MASK)>>RX_FINFO_RXPACC_SHIFT);
    raw=((uint32_t)carrier[0]|((uint32_t)carrier[1]<<8)|((uint32_t)carrier[2]<<16))&0x1fffffUL;
    sample.carrier=(raw&0x100000UL)?(int32_t)raw-0x200000L:(int32_t)raw;
    sample.noise=uwb_net_get16(quality);sample.amp1=uwb_net_get16(amplitude);
    sample.amp2=uwb_net_get16(quality+2);sample.amp3=uwb_net_get16(quality+4);sample.cir=uwb_net_get16(quality+6);
    sample.valid=(uint8_t)(deca_spi_error_count()==errors && sample.pacc!=0);
    sync_quality=sample;
}
#endif
#endif

static void push_event(uint8_t kind,const dwt_cb_data_t *cb)
{
    uint8_t next=(uint8_t)((event_write+1U)%NET_EVENT_QUEUE);
    uwb_net_event_t *event;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    uint32_t irq_cycles=0,irq_clock=0;
#endif
    if(kind==UWB_NET_RX_ERROR) {
        if(cb->status&SYS_STATUS_RXSFDTO)rx_errors[NET_ERR_SFD]++;
        if(cb->status&SYS_STATUS_RXFCE)rx_errors[NET_ERR_CRC]++;
        if(cb->status&SYS_STATUS_RXPHE)rx_errors[NET_ERR_PHR]++;
        if(cb->status&SYS_STATUS_RXRFSL)rx_errors[NET_ERR_RS]++;
        if(cb->status&SYS_STATUS_LDEERR)rx_errors[NET_ERR_LDE]++;
        if(cb->status&SYS_STATUS_AFFREJ)rx_errors[NET_ERR_FILTER]++;
        if(cb->status&SYS_STATUS_RXOVRR)rx_errors[NET_ERR_OVERRUN]++;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(cb->status&SYS_STATUS_RXSFDTO) {
            if(previous_rx_bounded)sfd_range++;else sfd_listen++;
        }
#endif
    }
    if(kind==UWB_NET_TX_DONE)tx_active=0;
    else {
        rx_active=0;fast_sfd_pending=0;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        /* Only the enabled short path leaves a pure SFD error unreset.
         * Full recovery has already reset RX in the driver callback path. */
        if(kind==UWB_NET_RX_ERROR && dwt_getsfdfastrecovery() &&
            (cb->status&(SYS_STATUS_ALL_RX_ERR|SYS_STATUS_ALL_RX_TO|SYS_STATUS_RXFCG|SYS_STATUS_RXOVRR))==SYS_STATUS_RXSFDTO)
            fast_sfd_pending=1;
#endif
    }
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    if(kind!=UWB_NET_TX_DONE)last_rx_status=cb->status;
    if(kind==UWB_NET_RX_GOOD) {
        rx_good_events++;last_rx_length=cb->datalength;last_rx_function=0;
    }
#endif
    if(next==event_read) {event_overrun++;return;}
    event=&event_queue[event_write];event->kind=kind;event->length=0;event->status=cb->status;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE && UWB_NET_LINK_STATS_ONLY
    memset(&event_power[event_write],0,sizeof(event_power[event_write]));
#endif
    if(kind==UWB_NET_RX_GOOD) {
        event->timestamp=get_rx_timestamp_u64();event->length=cb->datalength;
        if(event->length<=UWB_NET_MAX_FRAME) dwt_readrxdata(event->data,event->length,0);
        else {event->kind=UWB_NET_RX_ERROR;event->length=0;}
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(event->length>9)last_rx_function=event->data[9];
        if(event->kind==UWB_NET_RX_GOOD) {
#if UWB_NET_LINK_STATS_ONLY
            capture_resp_power(event,&event_power[event_write]);
#else
            capture_sync_quality(event);
#endif
        }
#endif
    } else if(kind==UWB_NET_TX_DONE) event->timestamp=get_tx_timestamp_u64();
    else {
        event->timestamp=radio_now(0);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(kind==UWB_NET_RX_ERROR) {
            /* CPU counter only: sample before rearm, after the existing SYS_TIME
             * read. This adds no DW1000 SPI transaction. */
            if(diagnostics)(void)DW1000_IrqCycleSample(&irq_cycles,&irq_clock);
            if(rearm_early_sfd(event->timestamp))event->kind=UWB_NET_RX_RECOVERED;
            /* Record after the existing rearm decision so observation does not
             * add work before that time-critical RXENAB command. */
            capture_sfd_timing(event->timestamp,cb->status,irq_cycles,irq_clock);
        }
#endif
    }
    event_generation[event_write]=radio_generation;
    __DMB();event_write=next;
}

static void tx_done(const dwt_cb_data_t *cb) {push_event(UWB_NET_TX_DONE,cb);}
static void rx_good(const dwt_cb_data_t *cb) {push_event(UWB_NET_RX_GOOD,cb);}
static void rx_timeout(const dwt_cb_data_t *cb) {push_event(UWB_NET_RX_TIMEOUT,cb);}
static void rx_error(const dwt_cb_data_t *cb) {push_event(UWB_NET_RX_ERROR,cb);}

int uwb_network_write(const char *text,uint16_t length)
{
    if(!text || !length || length>=NET_CONSOLE_SIZE || console_count>=NET_CONSOLE_QUEUE) return 0;
#if UWB_NET_LINK_STATS_ONLY
    if(length<8U || memcmp(text,"UWBlink ",8)!=0)return 0;
#endif
    memcpy(console[console_write],text,length);console_length[console_write]=length;
    console_write=(uint8_t)((console_write+1U)%NET_CONSOLE_QUEUE);console_count++;return 1;
}

static void console_poll(void)
{
    UART_HandleTypeDef *uart=console_uart();
    uint16_t i,length;
    uint8_t *data;
    if(uart->gState!=HAL_UART_STATE_READY) return;
    if(console_active) {console_active=0;console_read=(uint8_t)((console_read+1U)%NET_CONSOLE_QUEUE);console_count--;}
    if(!console_count) return;
    length=console_length[console_read];data=(uint8_t *)console[console_read];
    /* HAL consumes uint16_t elements for 9-bit/no-parity configurations. */
    if(uart->Init.WordLength==UART_WORDLENGTH_9B && uart->Init.Parity==UART_PARITY_NONE) {
        for(i=0;i<length;i++)console_words[i]=data[i];
        data=(uint8_t *)console_words;
    }
    if(HAL_UART_Transmit_IT(uart,data,length)==HAL_OK) console_active=1;
}

void uwb_network_start(void)
{
    uwb_net_port_t port;
    dwt_config_t config=UWB_NET_PHY_CONFIG;
    const uwb_net_profile_t *profile;
    uint8_t profile_id=(uint8_t)(g_DevConfig.DwConfig.dataRate==DWT_BR_850K?
        UWB_NET_PROFILE_850K:UWB_NET_PROFILE_6M8);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    unsigned timing_index;
#endif
    uint32_t primask=__get_PRIMASK();
    __disable_irq();
    /* Select the bounded 8-bit SPI path automatically; retain HAL as fallback. */
    {
        uint32_t errors=deca_spi_error_count();
        if(deca_spi_set_fast(1)==0) {
            uint32_t device=dwt_readdevid();
            if(device!=DWT_DEVICE_ID || deca_spi_error_count()!=errors)deca_spi_set_fast(0);
        }
    }
    dwt_forcetrxoff();dwt_rxreset();event_read=event_write=0;event_overrun=0;
    profile=uwb_net_profile(profile_id);
    if(profile_id==UWB_NET_PROFILE_850K) {
        const dwt_config_t slow=UWB_NET_PHY_CONFIG_850K;
        config=slow;
    }
    /* Keep the existing Flash structure: DwConfig.dataRate selects a canonical
     * complete profile. Old/unrecognised saved rates fall back to 6.8M. */
    dwt_configure(&config);g_DevConfig.DwConfig=config;
    inst_dataRate=config.dataRate;inst_ch=config.chan;inst_prf=config.prf;
    inst_one_slot_time=(uint8_t)(profile->range_us/1000U);
    inst_resp_rx_timeout=profile->resp_timeout_uus;
    inst_final_rx_timeout=profile->final_timeout_uus;
    inst_data_interval=profile->resp_interval_uus;
    inst_poll2final_time=(uint64_t)profile->final_uus*UWB_NET_UUS;
    radio_generation=stale_events=0;
    memset((void *)rx_errors,0,sizeof(rx_errors));
    rx_active=tx_active=0;fast_sfd_pending=0;previous_rx_bounded=0;
    rx_timeout_configured=0;configured_rx_timeout=0;
    rx_guard_fallback=rx_hw_fail=rx_expired=0;
    last_tx_function=0;last_tx_load_us=last_tx_lead_us=0;last_tx_status=0;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    rx_good_events=last_rx_status=0;last_rx_length=0;last_rx_function=0;
    memset((void *)&sync_quality,0,sizeof(sync_quality));sfd_listen=sfd_range=0;
    sfd_window_end=0;sfd_fast_count=0;sfd_fast=0;
    for(timing_index=0;timing_index<UWB_NET_ANCHORS;timing_index++) {
        sfd_timing[timing_index].count=sfd_timing[timing_index].early=0;
        sfd_timing[timing_index].offset_min=sfd_timing[timing_index].offset_max=0;
    }
    sfd_irq_timing.count=sfd_irq_timing.clock_hz=0;
    sfd_irq_timing.min_cycles=sfd_irq_timing.max_cycles=0;
#if UWB_NET_LINK_STATS_ONLY
    memset(event_power,0,sizeof(event_power));memset(&pending_power,0,sizeof(pending_power));
    memset(link_power,0,sizeof(link_power));memset(power_read_tick,0,sizeof(power_read_tick));
    memset(power_read_have,0,sizeof(power_read_have));
    memset(link_previous_resp,0,sizeof(link_previous_resp));
    link_previous_poll=0;link_previous_tick=HAL_GetTick();
#endif
#endif
    instance_mode=UWB_NETWORK_BOARD_ROLE;g_DevConfig.DeviceMode=instance_mode;
    if(instance_mode==ANCHOR)anc_id=dev_id;else tag_id=dev_id;
    dwt_setpanid(g_DevConfig.PanID);
    dwt_setaddress16((uint16_t)(instance_mode==ANCHOR?UWB_NET_ANCHOR_ADDR|dev_id:dev_id));
    dwt_setrxantennadelay(g_DevConfig.AntDelay);dwt_settxantennadelay(g_DevConfig.AntDelay);
    dwt_setdblrxbuffmode(0);dwt_setpreambledetecttimeout(0);
    dwt_setrxtimeout(0);configured_rx_timeout=0;rx_timeout_configured=1;
    dwt_enableframefilter(DWT_FF_DATA_EN);
    dwt_setcallbacks(tx_done,rx_good,rx_timeout,rx_error);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    dwt_setsfdfastrecovery(UWB_NET_TAG_SFD_FAST_RECOVERY);
#endif
    port.context=0;port.now=radio_now;port.transmit=radio_tx;port.receive=radio_rx;
    port.stop=radio_stop;port.event=radio_event;port.correct_range=correct_distance;
    uwb_net_init_profile(&network,&port,UWB_NETWORK_BOARD_ROLE,dev_id,
        g_DevConfig.PanID,g_DevConfig.AntDelay,profile_id);
    diagnostics=(uint8_t)(UWB_NET_LINK_STATS_ONLY || g_DevConfig.StatisticsMode!=0);
    diagnostic_tick=HAL_GetTick();
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    DW1000_IrqCycleTimingEnable((uint8_t)(diagnostics && !UWB_NET_LINK_STATS_ONLY));
#endif
    range_status=RANGE_NULL;
    if(!primask)__enable_irq();
}

void uwb_network_process(void)
{
    uint8_t i;
    if(network.id!=dev_id || network.pan!=g_DevConfig.PanID || network.antenna_delay!=g_DevConfig.AntDelay)
        uwb_network_start();
    network.sos=sos;network.alarm=alarm;
    for(i=0;i<10;i++)network.user[i]=(uint8_t)user_data[i];
    uwb_net_process(&network);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE && UWB_NET_LINK_STATS_ONLY
    commit_resp_power();
#endif
    console_poll();
    /* Give the pending position batch priority over diagnostic entries. */
    if(diagnostics && !network.pending && !console_count && uwb_net_background_allowed(&network) &&
        (uint32_t)(HAL_GetTick()-diagnostic_tick)>=UWB_NET_LINK_INTERVAL_MS) {
        diagnostic_tick=HAL_GetTick();uwb_network_diag();
    }
}

int uwb_network_background_allowed(void) {return uwb_net_background_allowed(&network);}
int uwb_network_command_allowed(void)
{return uwb_net_background_allowed(&network) && !console_count && console_uart()->gState==HAL_UART_STATE_READY;}
const uwb_net_profile_t *uwb_network_profile(void) {return network.profile;}
int uwb_network_set_rate(uint16_t rate_kbps)
{
    uint8_t rate;
    if(rate_kbps==850)rate=DWT_BR_850K;
    else if(rate_kbps==6800)rate=DWT_BR_6M8;
    else return 0;
    if(!uwb_network_command_allowed())return 0;
    if(g_DevConfig.DwConfig.dataRate!=rate) {
        g_DevConfig.DwConfig.dataRate=rate;
        uwb_network_start();
    }
    return 1;
}
int uwb_network_take_batch(uwb_net_batch_t *batch) {return uwb_net_take_batch(&network,batch);}
const uwb_net_stats_t *uwb_network_stats(void) {return &network.stats;}
void uwb_network_set_diagnostics(uint8_t enabled)
{
    diagnostics=enabled;diagnostic_tick=HAL_GetTick();
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    DW1000_IrqCycleTimingEnable((uint8_t)(enabled && !UWB_NET_LINK_STATS_ONLY));
#endif
}

#if !UWB_NET_LINK_STATS_ONLY
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static int receive_snapshot(char *line,size_t capacity)
{
    uint8_t status[5],state[5];
    uint32_t pin=0,panadr,channel,config,mask,device;
    /* Read-only snapshots, taken in background; leave pending RX events intact. */
    dwt_readfromdevice(SYS_STATUS_ID,0,sizeof(status),status);
    dwt_readfromdevice(SYS_STATE_ID,0,sizeof(state),state);
    panadr=dwt_read32bitreg(PANADR_ID);channel=dwt_read32bitreg(CHAN_CTRL_ID);
    config=dwt_read32bitreg(SYS_CFG_ID);mask=dwt_read32bitreg(SYS_MASK_ID);
    device=dwt_readdevid();
    while(pin<15 && !(DW_IRQn_Pin&(1UL<<pin)))pin++;
    return snprintf(line,capacity,
        "UWBrx dev=%08lX listen=%u active=%u good=%lu last=%02X/%u last_st=%08lX spi_fast=%u spi_err=%lu stale_irq=%lu irq=%u nvic=%lu imr=%u map=%lu pin=%lu fem=%u status=%02X%08lX state=%02X%08lX panadr=%08lX chan=%08lX cfg=%08lX mask=%08lX\r\n",
        (unsigned long)device,network.listening,rx_active,(unsigned long)rx_good_events,
        last_rx_function,last_rx_length,(unsigned long)last_rx_status,
        (unsigned int)deca_spi_is_fast(),(unsigned long)deca_spi_error_count(),(unsigned long)stale_events,
        HAL_GPIO_ReadPin(DW_IRQn_GPIO_Port,DW_IRQn_Pin)==GPIO_PIN_SET,
        (unsigned long)NVIC_GetEnableIRQ(DW_IRQn_EXTI_IRQn),(EXTI->IMR1&DW_IRQn_Pin)!=0,
        (unsigned long)((SYSCFG->EXTICR[pin/4U]>>((pin%4U)*4U))&15U),
        (unsigned long)((DW_IRQn_GPIO_Port->MODER>>(pin*2U))&3U),
        HAL_GPIO_ReadPin(DW1000_PA_GPIO_PORT,DW1000_PA_GPIO_PIN)==GPIO_PIN_SET,
        status[4],(unsigned long)uwb_net_get32(status),state[4],(unsigned long)uwb_net_get32(state),
        (unsigned long)panadr,(unsigned long)channel,(unsigned long)config,(unsigned long)mask);
}
#endif

static int format_rx_errors(char *line,size_t capacity)
{
    return snprintf(line,capacity,
        "UWBerr sfd=%lu crc=%lu phr=%lu rs=%lu lde=%lu filt=%lu ovr=%lu xtal=%u\r\n",
        (unsigned long)rx_errors[NET_ERR_SFD],(unsigned long)rx_errors[NET_ERR_CRC],
        (unsigned long)rx_errors[NET_ERR_PHR],(unsigned long)rx_errors[NET_ERR_RS],
        (unsigned long)rx_errors[NET_ERR_LDE],(unsigned long)rx_errors[NET_ERR_FILTER],
        (unsigned long)rx_errors[NET_ERR_OVERRUN],(unsigned int)dwt_getinitxtaltrim());
}

void uwb_network_diag(void)
{
    char line[NET_CONSOLE_SIZE];
    const uwb_net_stats_t *s=&network.stats;
    int length=snprintf(line,sizeof(line),
        "UWBnet ver=%u role=%u id=%u enabled=%u sync=%u frame=%lu bcn=%lu/%lu poll=%lu/%lu resp=%lu/%lu final=%lu/%lu range=%lu rx_to=%lu rx_err=%lu tx_late=%lu rx_late=%lu reject=%lu stale=%lu deadline=%lu skip=%lu batch=%lu overrun=%lu irq_overrun=%lu\r\n",
        UWB_NET_VERSION,network.role,network.id,network.enabled,network.synced,(unsigned long)network.frame,
        (unsigned long)s->beacon_tx,(unsigned long)s->beacon_rx,(unsigned long)s->poll_tx,(unsigned long)s->poll_rx,
        (unsigned long)s->resp_tx,(unsigned long)s->resp_rx,(unsigned long)s->final_tx,(unsigned long)s->final_rx,
        (unsigned long)s->valid_ranges,(unsigned long)s->rx_timeout,(unsigned long)s->rx_error,
        (unsigned long)s->tx_late,(unsigned long)s->rx_late,(unsigned long)s->rejected,
        (unsigned long)s->stale_result,(unsigned long)s->deadline,(unsigned long)s->missed_attempt,
        (unsigned long)s->batches,(unsigned long)s->batch_overrun,(unsigned long)event_overrun);
    if(length>0 && length<(int)sizeof(line))uwb_network_write(line,(uint16_t)length);
    length=snprintf(line,sizeof(line),
        "UWBtx func=%02X bcn_skip=%lu start_fail=%lu load_us=%ld lead_us=%ld status=%02X%08lX spi_fast=%u spi_err=%lu stale_irq=%lu plen=%u sfd_to=%u rx_adv=%u rx_guard=%lu rx_hw_fail=%lu rx_expired=%lu\r\n",
        last_tx_function,(unsigned long)s->beacon_skip,(unsigned long)s->tx_start_fail,
        (long)last_tx_load_us,(long)last_tx_lead_us,
        (unsigned int)(last_tx_status>>32),(unsigned long)(uint32_t)last_tx_status,
        (unsigned int)deca_spi_is_fast(),(unsigned long)deca_spi_error_count(),(unsigned long)stale_events,
        (unsigned int)network.profile->preamble_symbols,
        (unsigned int)g_DevConfig.DwConfig.sfdTO,
        /* Report the actual window for this board: TAG Resp or ANCHOR Final. */
        (unsigned int)(UWB_NETWORK_BOARD_ROLE==UWB_NET_TAG_ROLE?network.profile->rx_advance_uus:
            network.profile->final_uus-network.profile->final_start_uus),(unsigned long)rx_guard_fallback,
        (unsigned long)rx_hw_fail,(unsigned long)rx_expired);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    if(length>0 && length<(int)sizeof(line)) {
        int appended=receive_snapshot(line+length,sizeof(line)-(size_t)length);
        if(appended>0 && appended<(int)sizeof(line)-length)length+=appended;
    }
#endif
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_ANCHOR_ROLE
    if(length>0 && length<(int)sizeof(line)) {
        int appended=format_rx_errors(line+length,sizeof(line)-(size_t)length);
        if(appended>0 && appended<(int)sizeof(line)-length)length+=appended;
    }
#endif
    if(length>0 && length<(int)sizeof(line))uwb_network_write(line,(uint16_t)length);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    {
        uint32_t primask=__get_PRIMASK();
        net_sync_quality_t sample;
        net_sfd_timing_t timing[UWB_NET_ANCHORS];
        net_irq_timing_t irq_timing;
        unsigned i;
        double ppm;
        __disable_irq();sample=sync_quality;
        for(i=0;i<UWB_NET_ANCHORS;i++)timing[i]=sfd_timing[i];
        irq_timing=sfd_irq_timing;
        if(!primask)__enable_irq();
        /* CH2 / 6.8 Mbps factor from UM v2.18 table 35. Relative to A0;
         * this is diagnostic only, never an automatic XTAL trim. */
        ppm=sample.valid?(double)sample.carrier*-0.0009313:0.0;
        int appended;
        length=format_rx_errors(line,sizeof(line));
        if(length<=0 || length>=(int)sizeof(line))return;
        appended=snprintf(line+length,sizeof(line)-(size_t)length,
            "UWBqual tag=%u src=A0 frame=%lu valid=%u age_ms=%lu ci=%ld ppm=%.3f pacc=%u noise=%u fp=%u/%u/%u cir=%u resp=%lu/%lu/%lu/%lu sfd_listen=%lu sfd_range=%lu sfd_fast=%lu sfd_reset=%u\r\n",
            network.id,(unsigned long)sample.frame,sample.valid,
            (unsigned long)(sample.have?(uint32_t)(HAL_GetTick()-sample.tick):0),
            (long)sample.carrier,ppm,sample.pacc,sample.noise,sample.amp1,sample.amp2,sample.amp3,sample.cir,
            (unsigned long)s->resp_rx_by_anchor[0],(unsigned long)s->resp_rx_by_anchor[1],
            (unsigned long)s->resp_rx_by_anchor[2],(unsigned long)s->resp_rx_by_anchor[3],
            (unsigned long)sfd_listen,(unsigned long)sfd_range,(unsigned long)sfd_fast,
            (unsigned int)!dwt_getsfdfastrecovery());
        if(appended<=0 || appended>=(int)sizeof(line)-length)return;
        length+=appended;
        appended=snprintf(line+length,sizeof(line)-(size_t)length,
            "UWBwin tag=%u frame=%lu sfd0=%lu/%lu/%ld/%ld sfd1=%lu/%lu/%ld/%ld sfd2=%lu/%lu/%ld/%ld sfd3=%lu/%lu/%ld/%ld irq_n=%lu irq_hz=%lu irq_us=%lu/%lu spi_o2=%u\r\n",
            (unsigned int)network.id,(unsigned long)network.frame,
            (unsigned long)timing[0].count,(unsigned long)timing[0].early,sfd_offset_us(timing[0].offset_min),sfd_offset_us(timing[0].offset_max),
            (unsigned long)timing[1].count,(unsigned long)timing[1].early,sfd_offset_us(timing[1].offset_min),sfd_offset_us(timing[1].offset_max),
            (unsigned long)timing[2].count,(unsigned long)timing[2].early,sfd_offset_us(timing[2].offset_min),sfd_offset_us(timing[2].offset_max),
            (unsigned long)timing[3].count,(unsigned long)timing[3].early,sfd_offset_us(timing[3].offset_min),sfd_offset_us(timing[3].offset_max),
            (unsigned long)irq_timing.count,(unsigned long)irq_timing.clock_hz,
            irq_elapsed_us(irq_timing.min_cycles,irq_timing.clock_hz),irq_elapsed_us(irq_timing.max_cycles,irq_timing.clock_hz),
            (unsigned int)DECA_SPI_LOCAL_O2);
        /* Preserve the existing error/quality records if the optional row cannot fit. */
        if(appended>0 && appended<(int)sizeof(line)-length)length+=appended;
        if(length>0 && length<(int)sizeof(line))uwb_network_write(line,(uint16_t)length);
    }
#endif
}

#else /* UWB_NET_LINK_STATS_ONLY */

void uwb_network_diag(void)
{
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    char line[NET_CONSOLE_SIZE],rate[16],total_rate[16],rssi[24],age[16];
    uint32_t tick=HAL_GetTick(),poll=network.stats.poll_tx;
    uint32_t delta_poll=poll-link_previous_poll,elapsed=tick-link_previous_tick;
    unsigned a;
    int length=0,written;
    if(console_count>=NET_CONSOLE_QUEUE)return;
    for(a=0;a<UWB_NET_ANCHORS;a++) {
        uint32_t received=network.stats.resp_rx_by_anchor[a];
        uint32_t delta_resp=received-link_previous_resp[a];
        const net_resp_power_t *power=&link_power[a];
        if(delta_poll)snprintf(rate,sizeof(rate),"%.1f",100.0*(double)delta_resp/(double)delta_poll);
        else memcpy(rate,"nan",4);
        if(poll)snprintf(total_rate,sizeof(total_rate),"%.1f",100.0*(double)received/(double)poll);
        else memcpy(total_rate,"nan",4);
        memcpy(rssi,"nan",4);memcpy(age,"-1",3);
        if(power->sampled) {
            uint32_t sample_age=tick-power->tick;
            snprintf(age,sizeof(age),"%lu",(unsigned long)sample_age);
            if(power->valid && sample_age<=UWB_NET_LINK_INTERVAL_MS) {
                /* DW1000 UM 4.7.2, PRF64: raw receive-power estimate in dBm.
                 * No speculative strong-signal or external-LNA correction. */
                double value=10.0*log10((double)power->cir*131072.0/
                    ((double)power->pacc*(double)power->pacc))-121.74;
                snprintf(rssi,sizeof(rssi),"%.1f",value);
            }
        }
        written=snprintf(line+length,sizeof(line)-(size_t)length,
            "UWBlink tag=%u anchor=A%u dt_ms=%lu poll=%lu resp=%lu rate_pct=%s total=%lu/%lu total_pct=%s rssi_dbm=%s age_ms=%s frame=%lu\r\n",
            (unsigned)network.id,a,(unsigned long)elapsed,(unsigned long)delta_poll,(unsigned long)delta_resp,
            rate,(unsigned long)received,(unsigned long)poll,total_rate,rssi,age,(unsigned long)network.frame);
        if(written<=0 || written>=(int)sizeof(line)-length)return;
        length+=written;
    }
    if(uwb_network_write(line,(uint16_t)length)) {
        link_previous_poll=poll;link_previous_tick=tick;
        for(a=0;a<UWB_NET_ANCHORS;a++)link_previous_resp[a]=network.stats.resp_rx_by_anchor[a];
    }
#endif
}
#endif
