#include "instance.h"
#include "uwb_net.h"

#define NET_EVENT_QUEUE 4U
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
/* One queue entry holds the paired UWBpos and UWBraw records. */
#define NET_CONSOLE_SIZE 768U
#else
#define NET_CONSOLE_SIZE 384U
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
static uint8_t diagnostics;
static uint32_t diagnostic_tick;
static char console[2][NET_CONSOLE_SIZE];
static uint16_t console_length[2];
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

static int radio_rx(void *context,uint64_t start,uint16_t timeout)
{
    int mode=DWT_START_RX_IMMEDIATE,result,fast=0;
    (void)context;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    fast=fast_sfd_pending && previous_rx_bounded && timeout && dwt_getsfdfastrecovery();
#endif
    if(fast) {
        /* The driver already cleared a pure SFD error without resetting RX.
         * Keep this path short enough to catch the remaining preamble. */
        dwt_write16bitoffsetreg(RX_FWTO_ID,RX_FWTO_OFFSET,timeout);
        mode|=DWT_NO_SYNC_PTRS;
    } else {
        radio_stop(context);
        if(!rx_timeout_configured || configured_rx_timeout!=timeout)dwt_setrxtimeout(timeout);
    }
    configured_rx_timeout=timeout;rx_timeout_configured=1;
    fast_sfd_pending=0;
    /* PRETOC=0 disables only the preamble timer. Frame timeout stays bounded. */
    if(start) {
        dwt_setdelayedtrxtime((uint32_t)(start>>8));
        mode|=DWT_START_RX_DELAYED|DWT_IDLE_ON_DLY_ERR;
    }
    /* Mark active before enabling: an immediate RX IRQ may run in that call. */
    radio_generation++;
    rx_active=1;previous_rx_bounded=(uint8_t)(timeout!=0);
    result=dwt_rxenable(mode)==DWT_SUCCESS;
    if(!result)rx_active=0;
    return result;
}

static int radio_event(void *context,uwb_net_event_t *event)
{
    uint32_t primask=__get_PRIMASK();
    (void)context;__disable_irq();
    while(event_read!=event_write) {
        uint8_t index=event_read;
        event_read=(uint8_t)((event_read+1U)%NET_EVENT_QUEUE);
        if(event_generation[index]==radio_generation) {
            *event=event_queue[index];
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

static void push_event(uint8_t kind,const dwt_cb_data_t *cb)
{
    uint8_t next=(uint8_t)((event_write+1U)%NET_EVENT_QUEUE);
    uwb_net_event_t *event;
    if(kind==UWB_NET_RX_ERROR) {
        if(cb->status&SYS_STATUS_RXSFDTO)rx_errors[NET_ERR_SFD]++;
        if(cb->status&SYS_STATUS_RXFCE)rx_errors[NET_ERR_CRC]++;
        if(cb->status&SYS_STATUS_RXPHE)rx_errors[NET_ERR_PHR]++;
        if(cb->status&SYS_STATUS_RXRFSL)rx_errors[NET_ERR_RS]++;
        if(cb->status&SYS_STATUS_LDEERR)rx_errors[NET_ERR_LDE]++;
        if(cb->status&SYS_STATUS_AFFREJ)rx_errors[NET_ERR_FILTER]++;
        if(cb->status&SYS_STATUS_RXOVRR)rx_errors[NET_ERR_OVERRUN]++;
    }
    if(kind==UWB_NET_TX_DONE)tx_active=0;
    else {
        rx_active=0;fast_sfd_pending=0;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(kind==UWB_NET_RX_ERROR &&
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
    if(kind==UWB_NET_RX_GOOD) {
        event->timestamp=get_rx_timestamp_u64();event->length=cb->datalength;
        if(event->length<=UWB_NET_MAX_FRAME) dwt_readrxdata(event->data,event->length,0);
        else {event->kind=UWB_NET_RX_ERROR;event->length=0;}
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(event->length>9)last_rx_function=event->data[9];
#endif
    } else if(kind==UWB_NET_TX_DONE) event->timestamp=get_tx_timestamp_u64();
    else {
        event->timestamp=radio_now(0);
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
    if(!text || !length || length>=NET_CONSOLE_SIZE || console_count>=2) return 0;
    memcpy(console[console_write],text,length);console_length[console_write]=length;
    console_write^=1U;console_count++;return 1;
}

static void console_poll(void)
{
    UART_HandleTypeDef *uart=console_uart();
    uint16_t i,length;
    uint8_t *data;
    if(uart->gState!=HAL_UART_STATE_READY) return;
    if(console_active) {console_active=0;console_read^=1U;console_count--;}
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
    radio_generation=stale_events=0;
    memset((void *)rx_errors,0,sizeof(rx_errors));
    rx_active=tx_active=0;fast_sfd_pending=0;previous_rx_bounded=0;
    rx_timeout_configured=0;configured_rx_timeout=0;
    last_tx_function=0;last_tx_load_us=last_tx_lead_us=0;last_tx_status=0;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    rx_good_events=last_rx_status=0;last_rx_length=0;last_rx_function=0;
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
    dwt_setsfdfastrecovery(1);
#endif
    port.context=0;port.now=radio_now;port.transmit=radio_tx;port.receive=radio_rx;
    port.stop=radio_stop;port.event=radio_event;port.correct_range=correct_distance;
    uwb_net_init(&network,&port,UWB_NETWORK_BOARD_ROLE,dev_id,g_DevConfig.PanID,g_DevConfig.AntDelay);
    diagnostics=(uint8_t)(g_DevConfig.StatisticsMode!=0);diagnostic_tick=HAL_GetTick();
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
    uwb_net_process(&network);console_poll();
    /* Give the pending position batch priority over the two diagnostic entries. */
    if(diagnostics && !network.pending && !console_count && uwb_net_background_allowed(&network) &&
        (uint32_t)(HAL_GetTick()-diagnostic_tick)>=5000U) {
        diagnostic_tick=HAL_GetTick();uwb_network_diag();
    }
}

int uwb_network_background_allowed(void) {return uwb_net_background_allowed(&network);}
int uwb_network_command_allowed(void)
{return uwb_net_background_allowed(&network) && !console_count && console_uart()->gState==HAL_UART_STATE_READY;}
int uwb_network_take_batch(uwb_net_batch_t *batch) {return uwb_net_take_batch(&network,batch);}
const uwb_net_stats_t *uwb_network_stats(void) {return &network.stats;}
void uwb_network_set_diagnostics(uint8_t enabled) {diagnostics=enabled;diagnostic_tick=HAL_GetTick();}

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
        "UWBtx func=%02X bcn_skip=%lu start_fail=%lu load_us=%ld lead_us=%ld status=%02X%08lX spi_fast=%u spi_err=%lu stale_irq=%lu plen=%u sfd_to=%u rx_adv=%u\r\n",
        last_tx_function,(unsigned long)s->beacon_skip,(unsigned long)s->tx_start_fail,
        (long)last_tx_load_us,(long)last_tx_lead_us,
        (unsigned int)(last_tx_status>>32),(unsigned long)(uint32_t)last_tx_status,
        (unsigned int)deca_spi_is_fast(),(unsigned long)deca_spi_error_count(),(unsigned long)stale_events,
        (unsigned int)UWB_NET_PREAMBLE_SYMBOLS,(unsigned int)UWB_NET_SFD_TIMEOUT_SYMBOLS,
        (unsigned int)UWB_NET_RX_ADVANCE_UUS);
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
    if(length>0 && length<(int)sizeof(line)) {
        int appended=receive_snapshot(line+length,sizeof(line)-(size_t)length);
        if(appended>0 && appended<(int)sizeof(line)-length)length+=appended;
    }
#endif
    if(length>0 && length<(int)sizeof(line)) {
        int appended=snprintf(line+length,sizeof(line)-(size_t)length,
            "UWBerr sfd=%lu crc=%lu phr=%lu rs=%lu lde=%lu filt=%lu ovr=%lu xtal=%u\r\n",
            (unsigned long)rx_errors[NET_ERR_SFD],(unsigned long)rx_errors[NET_ERR_CRC],
            (unsigned long)rx_errors[NET_ERR_PHR],(unsigned long)rx_errors[NET_ERR_RS],
            (unsigned long)rx_errors[NET_ERR_LDE],(unsigned long)rx_errors[NET_ERR_FILTER],
            (unsigned long)rx_errors[NET_ERR_OVERRUN],(unsigned int)dwt_getinitxtaltrim());
        if(appended>0 && appended<(int)sizeof(line)-length)length+=appended;
    }
    if(length>0 && length<(int)sizeof(line))uwb_network_write(line,(uint16_t)length);
}
