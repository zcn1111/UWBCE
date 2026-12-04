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
static volatile uint8_t event_read,event_write;
static volatile uint32_t event_overrun;
static volatile uint8_t rx_active,fast_sfd_pending;
static uint8_t previous_rx_bounded;
static uint8_t diagnostics;
static uint32_t diagnostic_tick;
static char console[2][NET_CONSOLE_SIZE];
static uint16_t console_length[2];
static uint8_t console_read,console_write,console_count,console_active;
static uint16_t console_words[NET_CONSOLE_SIZE];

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
    (void)context;dwt_forcetrxoff();
    if(rx_active)dwt_rxreset();
    rx_active=0;fast_sfd_pending=0;
}

static int radio_tx(void *context,const uint8_t *data,uint16_t length,uint64_t marker)
{
    uint64_t raw=(marker-network.antenna_delay)&UWB_NET_MASK40;
    (void)context;
    if(length+UWB_NET_FCS>UWB_NET_MAX_FRAME) return 0;
    dwt_writetxdata(length+UWB_NET_FCS,(uint8_t *)data,0);
    dwt_writetxfctrl(length+UWB_NET_FCS,0,data[9]!=UWB_NET_BEACON);
    dwt_setdelayedtrxtime((uint32_t)(raw>>8));
    return dwt_starttx(DWT_START_TX_DELAYED)==DWT_SUCCESS;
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
        dwt_forcetrxoff();
        if(rx_active)dwt_rxreset();
        dwt_setpreambledetecttimeout(0);dwt_setrxtimeout(timeout);
    }
    fast_sfd_pending=0;
    /* PRETOC=0 disables only the preamble timer. Frame timeout stays bounded. */
    if(start) {
        dwt_setdelayedtrxtime((uint32_t)(start>>8));
        mode|=DWT_START_RX_DELAYED|DWT_IDLE_ON_DLY_ERR;
    }
    result=dwt_rxenable(mode)==DWT_SUCCESS;
    rx_active=(uint8_t)result;previous_rx_bounded=(uint8_t)(timeout!=0);
    return result;
}

static int radio_event(void *context,uwb_net_event_t *event)
{
    uint32_t primask=__get_PRIMASK();
    (void)context;__disable_irq();
    if(event_read==event_write) {if(!primask)__enable_irq();return 0;}
    *event=event_queue[event_read];event_read=(uint8_t)((event_read+1U)%NET_EVENT_QUEUE);
    if(!primask)__enable_irq();return 1;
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
    if(next==event_read) {event_overrun++;return;}
    event=&event_queue[event_write];event->kind=kind;event->length=0;event->status=cb->status;
    if(kind==UWB_NET_RX_GOOD) {
        rx_active=0;fast_sfd_pending=0;
        event->timestamp=get_rx_timestamp_u64();event->length=cb->datalength;
        if(event->length<=UWB_NET_MAX_FRAME) dwt_readrxdata(event->data,event->length,0);
        else {event->kind=UWB_NET_RX_ERROR;event->length=0;}
    } else if(kind==UWB_NET_TX_DONE) event->timestamp=get_tx_timestamp_u64();
    else {
        rx_active=0;fast_sfd_pending=0;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
        if(kind==UWB_NET_RX_ERROR &&
            (cb->status&(SYS_STATUS_ALL_RX_ERR|SYS_STATUS_ALL_RX_TO|SYS_STATUS_RXFCG|SYS_STATUS_RXOVRR))==SYS_STATUS_RXSFDTO)
            fast_sfd_pending=1;
#endif
        event->timestamp=radio_now(0);
    }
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
    __disable_irq();dwt_forcetrxoff();dwt_rxreset();event_read=event_write=0;event_overrun=0;
    rx_active=0;fast_sfd_pending=0;previous_rx_bounded=0;
    instance_mode=UWB_NETWORK_BOARD_ROLE;g_DevConfig.DeviceMode=instance_mode;
    if(instance_mode==ANCHOR)anc_id=dev_id;else tag_id=dev_id;
    dwt_setpanid(g_DevConfig.PanID);
    dwt_setaddress16((uint16_t)(instance_mode==ANCHOR?UWB_NET_ANCHOR_ADDR|dev_id:dev_id));
    dwt_setrxantennadelay(g_DevConfig.AntDelay);dwt_settxantennadelay(g_DevConfig.AntDelay);
    dwt_setdblrxbuffmode(0);dwt_setpreambledetecttimeout(0);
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
    if(diagnostics && uwb_net_background_allowed(&network) && (uint32_t)(HAL_GetTick()-diagnostic_tick)>=5000U) {
        diagnostic_tick=HAL_GetTick();uwb_network_diag();
    }
}

int uwb_network_background_allowed(void) {return uwb_net_background_allowed(&network);}
int uwb_network_command_allowed(void)
{return uwb_net_background_allowed(&network) && !console_count && console_uart()->gState==HAL_UART_STATE_READY;}
int uwb_network_take_batch(uwb_net_batch_t *batch) {return uwb_net_take_batch(&network,batch);}
const uwb_net_stats_t *uwb_network_stats(void) {return &network.stats;}
void uwb_network_set_diagnostics(uint8_t enabled) {diagnostics=enabled;diagnostic_tick=HAL_GetTick();}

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
}
