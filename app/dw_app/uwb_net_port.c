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
/* Holds paired position/raw records or four complete link rows including
 * antenna-feed and DW1000 power estimates plus the assumed RX net gain. */
#define NET_CONSOLE_SIZE 896U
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
static uint16_t configured_rx_timeout;
static uint8_t rx_timeout_configured;
static uint32_t rx_guard_fallback;
static uint32_t rx_hw_fail,rx_expired;
static volatile uint8_t output_mask;
static uint8_t output_initialised,command_output;
static uint32_t output_interval_ms=UWB_NET_LINK_INTERVAL_MS;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static uint32_t link_output_tick;
static uint8_t previous_rx_bounded;
static void link_report(void);
#endif
static char console[NET_CONSOLE_QUEUE][NET_CONSOLE_SIZE];
static uint16_t console_length[NET_CONSOLE_QUEUE];
static uint8_t console_read,console_write,console_count,console_active;
static uint16_t console_words[NET_CONSOLE_SIZE];
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static uint64_t sfd_window_end;
static volatile uint8_t sfd_fast_count;
static volatile uint32_t sfd_fast;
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
    if(!(output_mask&UWB_NET_OUTPUT_LINK) || network.phase!=UWB_NET_TAG_RESP_RX || a>=UWB_NET_ANCHORS ||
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
    int result;
    if(length+UWB_NET_FCS>UWB_NET_MAX_FRAME) return 0;
    radio_generation++;
    (void)context;
    if(dwt_writetxdata(length+UWB_NET_FCS,(uint8_t *)data,0)!=DWT_SUCCESS)return 0;
    dwt_writetxfctrl(length+UWB_NET_FCS,0,data[9]!=UWB_NET_BEACON);
    dwt_setdelayedtrxtime((uint32_t)(raw>>8));
    tx_active=1;
    result=dwt_starttx(DWT_START_TX_DELAYED)==DWT_SUCCESS;
    if(!result)tx_active=0;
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
    rx_active=1;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    previous_rx_bounded=(uint8_t)(end!=0);
#endif
    result=dwt_rxenable(mode)==DWT_SUCCESS;
    if(!result) {rx_active=0;rx_hw_fail++;}
    return result;
}

static int radio_event(void *context,uwb_net_event_t *event)
{
    uint32_t primask=__get_PRIMASK();
    (void)context;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    commit_resp_power();
#endif
    __disable_irq();
    while(event_read!=event_write) {
        uint8_t index=event_read;
        event_read=(uint8_t)((event_read+1U)%NET_EVENT_QUEUE);
        if(event_generation[index]==radio_generation) {
            *event=event_queue[index];
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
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

#endif

static void push_event(uint8_t kind,const dwt_cb_data_t *cb)
{
    uint8_t next=(uint8_t)((event_write+1U)%NET_EVENT_QUEUE);
    uwb_net_event_t *event;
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
    if(next==event_read) {event_overrun++;return;}
    event=&event_queue[event_write];event->kind=kind;event->length=0;event->status=cb->status;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    memset(&event_power[event_write],0,sizeof(event_power[event_write]));
#endif
    if(kind==UWB_NET_RX_GOOD) {
        event->timestamp=get_rx_timestamp_u64();event->length=cb->datalength;
        if(event->length<=UWB_NET_MAX_FRAME) dwt_readrxdata(event->data,event->length,0);
        else {event->kind=UWB_NET_RX_ERROR;event->length=0;}
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(event->kind==UWB_NET_RX_GOOD)capture_resp_power(event,&event_power[event_write]);
#endif
    } else if(kind==UWB_NET_TX_DONE) event->timestamp=get_tx_timestamp_u64();
    else {
        event->timestamp=radio_now(0);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(kind==UWB_NET_RX_ERROR) {
            if(rearm_early_sfd(event->timestamp))event->kind=UWB_NET_RX_RECOVERED;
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
    {
        uint16_t at=0;
        while(at<length) {
            uint16_t left=(uint16_t)(length-at);
            uint8_t bit=0;
            if(left>=8U && memcmp(text+at,"UWBlink ",8)==0)bit=UWB_NET_OUTPUT_LINK;
            else if(left>=7U && memcmp(text+at,"UWBpos ",7)==0)bit=UWB_NET_OUTPUT_POS;
            else if(left>=7U && memcmp(text+at,"UWBraw ",7)==0)bit=UWB_NET_OUTPUT_RAW;
            if(!bit || !(output_mask&bit))return 0;
            while(at<length && text[at++]!='\n') {}
        }
    }
    memcpy(console[console_write],text,length);console_length[console_write]=length;
    console_write=(uint8_t)((console_write+1U)%NET_CONSOLE_QUEUE);console_count++;return 1;
}

int uwb_network_write_batch(const uwb_net_batch_t *batch,const double distances[4],
    const uint8_t counts[4],uint32_t measured_us,int valid,uint8_t mask,
    uint8_t mode,double x,double y)
{
    char line[NET_CONSOLE_SIZE];
    uint8_t selection=(uint8_t)(output_mask&(UWB_NET_OUTPUT_POS|UWB_NET_OUTPUT_RAW)),i,sample;
    int length=0,written;
    int32_t raw[UWB_NET_ANCHORS];
    if(!selection)return 0;
    if(selection&UWB_NET_OUTPUT_POS) {
        if(valid)length=snprintf(line,sizeof(line),
            "UWBpos tag=%u frame=%lu t_us=%lu valid=1 mask=%02X samples=%u/%u/%u/%u PosX=%.3f PosY=%.3f d0=%.3f d1=%.3f d2=%.3f d3=%.3f\r\n",
            batch->tag,(unsigned long)batch->frame,(unsigned long)measured_us,mask,
            counts[0],counts[1],counts[2],counts[3],x,y,distances[0],distances[1],distances[2],distances[3]);
        else length=snprintf(line,sizeof(line),
            "UWBpos tag=%u frame=%lu t_us=%lu valid=0 mask=%02X mode=%u samples=%u/%u/%u/%u PosX=nan PosY=nan d0=%.3f d1=%.3f d2=%.3f d3=%.3f\r\n",
            batch->tag,(unsigned long)batch->frame,(unsigned long)measured_us,mask,mode,
            counts[0],counts[1],counts[2],counts[3],distances[0],distances[1],distances[2],distances[3]);
        if(length<=0 || length>=(int)sizeof(line))return 0;
    }
    if(selection&UWB_NET_OUTPUT_RAW) {
        written=snprintf(line+length,sizeof(line)-(size_t)length,
            "UWBraw tag=%u frame=%lu unit=mm",batch->tag,(unsigned long)batch->frame);
        if(written<=0 || written>=(int)sizeof(line)-length)return 0;
        length+=written;
        for(sample=0;sample<UWB_NET_SAMPLES;sample++) {
            for(i=0;i<UWB_NET_ANCHORS;i++)
                raw[i]=(batch->valid_mask[sample]&(1U<<i))?batch->distance_mm[sample][i]:-1;
            written=snprintf(line+length,sizeof(line)-(size_t)length,
                " D%u_mask=%02X D%u=%ld/%ld/%ld/%ld",sample+1U,batch->valid_mask[sample],sample+1U,
                (long)raw[0],(long)raw[1],(long)raw[2],(long)raw[3]);
            if(written<=0 || written>=(int)sizeof(line)-length)return 0;
            length+=written;
        }
        if(length+2>=(int)sizeof(line))return 0;
        line[length++]='\r';line[length++]='\n';
    }
    return uwb_network_write(line,(uint16_t)length);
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
    if(network.phase!=UWB_NET_IDLE)return;
    /* Start only if the complete UART record fits before the next sync guard.
     * The active transfer is never aborted and a full queue never blocks radio. */
    if(network.synced) {
        uint32_t baud=uart->Init.BaudRate;
        uint32_t bits=uart->Init.WordLength==UART_WORDLENGTH_9B?11U:10U;
        uint64_t current=radio_now(0),boundary;
        int64_t age=uwb_net_difference(current,network.epoch);
        uint32_t end_us=UWB_NET_SUPERFRAME_US-network.profile->background_guard_us;
        uint32_t duration;
        if(network.role==UWB_NET_TAG_ROLE) {
            uint32_t start_us=UWB_NET_SYNC_US+(uint32_t)network.id*network.profile->tag_us;
            if(age>=(int64_t)uwb_net_us(UWB_NET_SYNC_US) &&
                age<(int64_t)uwb_net_us(start_us-UWB_NET_POLL_PREPARE_US))
                /* Drain an older record after sync, before this tag prepares
                 * its next Poll. T19 need not fit every row into the tail. */
                end_us=start_us-UWB_NET_POLL_PREPARE_US;
            else if(!network.batch_posted || age<(int64_t)uwb_net_us(start_us+network.profile->tag_us))return;
        } else if(age<(int64_t)uwb_net_us(UWB_NET_SYNC_US+UWB_NET_TAGS*network.profile->tag_us))return;
        boundary=(network.epoch+uwb_net_us(end_us))&UWB_NET_MASK40;
        if(!baud)return;
        duration=(uint32_t)(((uint64_t)length*bits*1000000U+baud-1U)/baud)+1000U;
        if(uwb_net_difference(boundary,current)<(int64_t)uwb_net_us(duration))return;
    }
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
    rx_active=tx_active=0;fast_sfd_pending=0;
    rx_timeout_configured=0;configured_rx_timeout=0;
    rx_guard_fallback=rx_hw_fail=rx_expired=0;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    previous_rx_bounded=0;
    sfd_window_end=0;sfd_fast_count=0;sfd_fast=0;
    memset(event_power,0,sizeof(event_power));memset(&pending_power,0,sizeof(pending_power));
    memset(link_power,0,sizeof(link_power));memset(power_read_tick,0,sizeof(power_read_tick));
    memset(power_read_have,0,sizeof(power_read_have));
    memset(link_previous_resp,0,sizeof(link_previous_resp));
    link_previous_poll=0;link_previous_tick=HAL_GetTick();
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
    if(!output_initialised) {
        output_mask=(uint8_t)(UWB_NETWORK_BOARD_ROLE==UWB_NET_TAG_ROLE?UWB_NET_OUTPUT_LINK:0);
        output_interval_ms=UWB_NET_LINK_INTERVAL_MS;output_initialised=1;
    }
    g_DevConfig.StatisticsMode=(uint8_t)((output_mask&UWB_NET_OUTPUT_LINK)!=0);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    ShowRanging=(uint8_t)((output_mask&(UWB_NET_OUTPUT_POS|UWB_NET_OUTPUT_RAW))!=0);
    link_output_tick=HAL_GetTick();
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
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    commit_resp_power();
#endif
    console_poll();
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    /* One position/raw batch has priority over the periodic four link rows. */
    if((output_mask&UWB_NET_OUTPUT_LINK) && !network.pending && !console_count &&
        uwb_net_background_allowed(&network) &&
        (uint32_t)(HAL_GetTick()-link_output_tick)>=output_interval_ms)link_report();
#endif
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
uint8_t uwb_network_output_mask(void) {return output_mask;}
uint32_t uwb_network_output_interval(void) {return output_interval_ms;}
void uwb_network_command_output(uint8_t enabled) {command_output=(uint8_t)(enabled!=0);}
int uwb_network_command_output_enabled(void) {return command_output!=0;}
int uwb_network_set_output(uint8_t mask,uint32_t interval_ms)
{
    uint32_t primask;
    if(mask>UWB_NET_OUTPUT_ALL || interval_ms<UWB_NET_OUTPUT_MIN_MS ||
        interval_ms>UWB_NET_OUTPUT_MAX_MS ||
        (UWB_NETWORK_BOARD_ROLE!=UWB_NET_TAG_ROLE && mask) || !uwb_network_command_allowed())return 0;
    primask=__get_PRIMASK();__disable_irq();
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    /* Each selection starts a fresh reporting window without resetting ranging. */
    memset(link_power,0,sizeof(link_power));memset(power_read_have,0,sizeof(power_read_have));
    memset(&pending_power,0,sizeof(pending_power));memset(event_power,0,sizeof(event_power));
    link_previous_poll=network.stats.poll_tx;link_previous_tick=HAL_GetTick();
    {
        unsigned a;
        for(a=0;a<UWB_NET_ANCHORS;a++)link_previous_resp[a]=network.stats.resp_rx_by_anchor[a];
    }
#endif
    output_mask=mask;output_interval_ms=interval_ms;
    g_DevConfig.StatisticsMode=(uint8_t)((mask&UWB_NET_OUTPUT_LINK)!=0);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    ShowRanging=(uint8_t)((mask&(UWB_NET_OUTPUT_POS|UWB_NET_OUTPUT_RAW))!=0);
    link_output_tick=HAL_GetTick();
#endif
    if(!primask)__enable_irq();
    return 1;
}

#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
static void link_report(void)
{
    char line[NET_CONSOLE_SIZE],rate[16],total_rate[16],rssi[24],rssi_dw[24],age[16];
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
        memcpy(rssi,"nan",4);memcpy(rssi_dw,"nan",4);memcpy(age,"-1",3);
        if(power->sampled) {
            uint32_t sample_age=tick-power->tick;
            snprintf(age,sizeof(age),"%lu",(unsigned long)sample_age);
            if(power->valid && sample_age<=UWB_NET_RSSI_MAX_AGE_MS) {
                /* PRF64 DW1000-side estimate; the second value refers it back
                 * to the antenna feed using the board's assumed net RX gain.
                 * This does not correct strong-signal compression or measure
                 * free-space power density / the antenna's directional gain. */
                double value=10.0*log10((double)power->cir*131072.0/
                    ((double)power->pacc*(double)power->pacc))-121.74;
                snprintf(rssi_dw,sizeof(rssi_dw),"%.1f",value);
                snprintf(rssi,sizeof(rssi),"%.1f",value-UWB_NET_RX_FRONTEND_GAIN_DB);
            }
        }
        written=snprintf(line+length,sizeof(line)-(size_t)length,
            "UWBlink tag=%u anchor=A%u dt_ms=%lu poll=%lu resp=%lu rate_pct=%s total=%lu/%lu total_pct=%s rssi_dbm=%s rssi_dw_dbm=%s rx_gain_db=%.1f age_ms=%s frame=%lu\r\n",
            (unsigned)network.id,a,(unsigned long)elapsed,(unsigned long)delta_poll,(unsigned long)delta_resp,
            rate,(unsigned long)received,(unsigned long)poll,total_rate,rssi,rssi_dw,
            (double)UWB_NET_RX_FRONTEND_GAIN_DB,age,(unsigned long)network.frame);
        if(written<=0 || written>=(int)sizeof(line)-length)return;
        length+=written;
    }
    if(uwb_network_write(line,(uint16_t)length)) {
        link_previous_poll=poll;link_previous_tick=tick;link_output_tick=tick;
        for(a=0;a<UWB_NET_ANCHORS;a++)link_previous_resp[a]=network.stats.resp_rx_by_anchor[a];
    }
}
#endif
