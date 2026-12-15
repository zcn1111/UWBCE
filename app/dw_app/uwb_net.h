#ifndef UWB_NET_H
#define UWB_NET_H

/* Shared, hardware-independent wire protocol and scheduler. Both boards use
 * identical copies; tests compile this file with a simulated radio. */
#include <stdint.h>
#include <stddef.h>

/* Automatic output is selected at runtime. Blocking printf is command-only. */
#define UWB_NET_OUTPUT_LINK         1U
#define UWB_NET_OUTPUT_POS          2U
#define UWB_NET_OUTPUT_RAW          4U
#define UWB_NET_OUTPUT_ALL          7U
#define UWB_NET_LINK_INTERVAL_MS    5000U
#define UWB_NET_RSSI_SAMPLE_MS      1000U
#define UWB_NET_RSSI_MAX_AGE_MS     5000U
#define UWB_NET_OUTPUT_MIN_MS       1000U
#define UWB_NET_OUTPUT_MAX_MS       60000U
int uwb_net_parse_output(const char *text, uint8_t *mask);

#define UWB_NET_VERSION             2U
#define UWB_NET_PREAMBLE_SYMBOLS    64U
#define UWB_NET_PAC_SYMBOLS         8U
#define UWB_NET_SFD_SYMBOLS         8U
#define UWB_NET_SFD_TIMEOUT_SYMBOLS (UWB_NET_PREAMBLE_SYMBOLS + 1U + UWB_NET_SFD_SYMBOLS - UWB_NET_PAC_SYMBOLS)
/* Restore the TAG receive baseline: SFD65 and RX200/600.
 * ANCHOR reception retains the formula-based SFD timeout. */
#define UWB_NET_TAG_SFD_TIMEOUT_SYMBOLS 65U
#define UWB_NET_TAG_SFD_FAST_RECOVERY 1U
#define UWB_NET_TAGS                20U
#define UWB_NET_ANCHORS             4U
#define UWB_NET_ATTEMPTS            4U
#define UWB_NET_SAMPLES             3U
#define UWB_NET_SUPERFRAME_US       1000000UL
#define UWB_NET_SYNC_US             20000UL
#define UWB_NET_BEACON_PREPARE_US   2000UL
#define UWB_NET_POLL_PREPARE_US     2000UL
#define UWB_NET_COMMAND_GUARD_US    20000UL
#define UWB_NET_TAG_US              40000UL
#define UWB_NET_RANGE_US            10000UL
#define UWB_NET_POLL_US             200UL
#define UWB_NET_HARD_STOP_US        9300UL
/* Restore baseline RX200/600. Its closing time stays fixed
 * at expected Resp marker + 400 UUS. ANCHOR Final keeps its existing window. */
#define UWB_NET_RX_ADVANCE_UUS      200U
#define UWB_NET_RESP_TIMEOUT_UUS    600U
#define UWB_NET_FINAL_START_UUS     5100U
#define UWB_NET_FINAL_TIMEOUT_UUS   800U
#define UWB_NET_FINAL_UUS           5400U
/* The constants above remain the original 6.8M baseline and array capacities.
 * Runtime scheduling must use net->profile instead. */
#define UWB_NET_PROFILE_6M8         0U
#define UWB_NET_PROFILE_850K        1U
#define UWB_NET_MAX_RANGE_US        15000UL
typedef struct {
    uint8_t id, attempts, samples;
    uint16_t rate_kbps, preamble_symbols, pac_symbols, sfd_symbols, sfd_timeout;
    uint32_t range_us, tag_us;
    uint16_t poll_us, hard_stop_us, tx_lead_us;
    uint16_t resp_first_uus, resp_interval_uus, rx_advance_uus, resp_timeout_uus;
    uint16_t final_uus, final_start_uus, final_timeout_uus;
    uint16_t background_guard_us;
} uwb_net_profile_t;

const uwb_net_profile_t *uwb_net_profile(uint8_t id);
#define UWB_NET_OUTLIER_MM          300L
#define UWB_NET_MAX_DISTANCE_MM     1000000L
#define UWB_NET_MASK40              UINT64_C(0xffffffffff)
#define UWB_NET_UUS                 UINT64_C(65536)
#define UWB_NET_MAX_FRAME           64U
#define UWB_NET_HEADER              18U
#define UWB_NET_POLL_LEN            31U
#define UWB_NET_RESP_LEN            32U
#define UWB_NET_FINAL_LEN           49U
#define UWB_NET_BEACON_LEN          50U
#define UWB_NET_FCS                 2U
#define UWB_NET_BROADCAST           0xffffU
#define UWB_NET_ANCHOR_ADDR         0x8000U
#define UWB_NET_TAG_ROLE            0U
#define UWB_NET_ANCHOR_ROLE         1U
#define UWB_NET_SFD_TIMEOUT_FOR_ROLE(role) \
    ((role)==UWB_NET_TAG_ROLE ? UWB_NET_TAG_SFD_TIMEOUT_SYMBOLS : UWB_NET_SFD_TIMEOUT_SYMBOLS)

/* New function codes intentionally prevent old firmware answering new Polls. */
#define UWB_NET_POLL                0x51U
#define UWB_NET_RESP                0x52U
#define UWB_NET_FINAL               0x53U
#define UWB_NET_BEACON              0x54U

typedef struct {
    uint8_t kind;                 /* RX_GOOD, RX_TIMEOUT, RX_ERROR, TX_DONE, RX_RECOVERED */
    uint16_t length;              /* Includes the two hardware FCS bytes. */
    uint64_t timestamp;
    uint32_t status;
    uint8_t data[UWB_NET_MAX_FRAME];
} uwb_net_event_t;

enum { UWB_NET_RX_GOOD=1, UWB_NET_RX_TIMEOUT, UWB_NET_RX_ERROR, UWB_NET_TX_DONE,
       UWB_NET_RX_RECOVERED }; /* RX error already rearmed by the adapter, same window. */

typedef struct {
    void *context;
    uint64_t (*now)(void *context);
    int (*transmit)(void *context, const uint8_t *data, uint16_t length,
                    uint64_t actual_marker);
    /* Absolute local timestamps. start=0 requests immediate RX; end=0 listens
     * continuously. The adapter must account for its own register setup time. */
    int (*receive)(void *context, uint64_t start, uint64_t end);
    void (*stop)(void *context);
    int (*event)(void *context, uwb_net_event_t *event);
    double (*correct_range)(void *context, double metres);
} uwb_net_port_t;

typedef struct {
    uint32_t frame;
    uint16_t sequence;
    uint8_t attempt;
    uint8_t valid;
    int32_t distance_mm;
} uwb_net_result_t;

typedef struct {
    uint32_t frame;
    uint8_t tag;
    uint8_t valid_mask[UWB_NET_SAMPLES];
    int32_t distance_mm[UWB_NET_SAMPLES][UWB_NET_ANCHORS];
    uint32_t time_us[UWB_NET_SAMPLES];
} uwb_net_batch_t;

typedef struct {
    uint32_t beacon_rx, beacon_tx, poll_tx, poll_rx, resp_rx, resp_tx;
    uint32_t final_tx, final_rx, valid_ranges, rx_timeout, rx_error;
    uint32_t tx_late, rx_late, rejected, stale_result, deadline;
    uint32_t missed_attempt, batches, batch_overrun, sync_loss;
    uint32_t beacon_skip, tx_start_fail;
    uint32_t resp_rx_by_anchor[UWB_NET_ANCHORS];
} uwb_net_stats_t;

enum {
    UWB_NET_IDLE=0, UWB_NET_BEACON_TX, UWB_NET_TAG_POLL_TX,
    UWB_NET_TAG_RESP_RX, UWB_NET_TAG_FINAL_TX,
    UWB_NET_ANCHOR_RESP_TX, UWB_NET_ANCHOR_FINAL_RX
};

typedef struct {
    uwb_net_port_t port;
    const uwb_net_profile_t *profile;
    uint8_t role, id, enabled, synced, phase, listening;
    uint8_t beacon_next, attempt_next, active_tag, attempt, resp_slot, have_epoch;
    uint8_t resp_mask, rx_retries, mac_sequence, batch_posted, pending, attempt_tx_mask;
    uint16_t pan, antenna_delay, sequence, active_sequence;
    uint16_t attempt_sequence[UWB_NET_ATTEMPTS];
    uint32_t frame;
    uint64_t epoch, hard_end, window_end, scheduled_tx, poll_tx, poll_rx, resp_tx;
    uint64_t final_tx, resp_rx[UWB_NET_ANCHORS];
    uint64_t attempt_poll[UWB_NET_ATTEMPTS];
    uwb_net_result_t cache[UWB_NET_TAGS];
    uwb_net_batch_t batch, completed;
    uwb_net_stats_t stats;
    uint8_t tx[UWB_NET_MAX_FRAME];
    uint8_t user[10], sos, alarm, battery;
} uwb_net_t;

uint64_t uwb_net_us(uint32_t us);
int64_t uwb_net_difference(uint64_t a, uint64_t b);
uint64_t uwb_net_tx_marker(uint64_t target, uint16_t antenna_delay);
uint16_t uwb_net_get16(const uint8_t *p);
uint32_t uwb_net_get32(const uint8_t *p);
uint64_t uwb_net_get40(const uint8_t *p);
void uwb_net_put16(uint8_t *p, uint16_t value);
void uwb_net_put32(uint8_t *p, uint32_t value);
void uwb_net_put40(uint8_t *p, uint64_t value);
int uwb_net_range(uint64_t poll_tx, uint64_t resp_rx, uint64_t final_tx,
                  uint64_t poll_rx, uint64_t resp_tx, uint64_t final_rx,
                  double *metres);
int uwb_net_fuse(const int32_t *values, uint8_t count, int32_t threshold,
                 double *millimetres, uint8_t *used);
uint8_t uwb_net_fuse_batch(const uwb_net_batch_t *batch, double distance_m[4],
                           uint8_t used[4], uint32_t *measurement_us);
int uwb_net_solve(const double xy[4][2], const double range_m[4], uint8_t mask,
                   double height_difference, double *x, double *y, uint8_t *used_mask);
void uwb_net_init(uwb_net_t *net, const uwb_net_port_t *port, uint8_t role,
                   uint8_t id, uint16_t pan, uint16_t antenna_delay);
void uwb_net_init_profile(uwb_net_t *net, const uwb_net_port_t *port, uint8_t role,
                   uint8_t id, uint16_t pan, uint16_t antenna_delay, uint8_t profile_id);
void uwb_net_process(uwb_net_t *net);
int uwb_net_take_batch(uwb_net_t *net, uwb_net_batch_t *batch);
int uwb_net_background_allowed(const uwb_net_t *net);

/* STM32 adapter used by dw_main; host tests supply their own port. */
void uwb_network_start(void);
void uwb_network_process(void);
int uwb_network_background_allowed(void);
int uwb_network_take_batch(uwb_net_batch_t *batch);
const uwb_net_stats_t *uwb_network_stats(void);
uint8_t uwb_network_output_mask(void);
uint32_t uwb_network_output_interval(void);
int uwb_network_set_output(uint8_t mask, uint32_t link_interval_ms);
void uwb_network_command_output(uint8_t enabled);
int uwb_network_command_output_enabled(void);
int uwb_network_write(const char *text, uint16_t length);
int uwb_network_write_batch(const uwb_net_batch_t *batch, const double distances[4],
    const uint8_t counts[4], uint32_t measured_us, int valid, uint8_t mask,
    uint8_t mode, double x, double y);
int uwb_network_command_allowed(void);
/* Local UART switch; every TAG and ANCHOR must select the same profile. */
int uwb_network_set_rate(uint16_t rate_kbps);
const uwb_net_profile_t *uwb_network_profile(void);

#endif
