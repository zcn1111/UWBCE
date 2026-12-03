#include "bsp.h"
#include "app_ly.h"
#include "app_uwb_comm.h"
#include "instance.h"

#define KEY_DEBOUNCE_MS            30U
#define KEY_CLICK_INTERVAL_MS      1000U
#define KEY_SWITCH_CLICKS          5U

static uint8_t comm_enabled;
static uint8_t position_valid;
static uint8_t key_candidate;
static uint8_t key_stable;
static uint8_t key_clicks;
static uint32_t key_change_tick;
static uint32_t key_click_tick;
static uint32_t longitude_e7;
static uint32_t latitude_e7;
static uint32_t bt_retry_tick;

#if UWB_BLE_TEST_DATA
/* Longitude/latitude in 1e-7 degrees: four corners of a small test route. */
static const uint32_t test_positions[][2] = {
    {1163971280U, 399165270U},
    {1163972280U, 399165270U},
    {1163972280U, 399166270U},
    {1163971280U, 399166270U}
};
static uint8_t test_position_index;
#endif

static void UwbComm_SelectPort(uint8_t mode)
{
    /* Called between blocking sends, never from an interrupt. */
    HAL_NVIC_DisableIRQ(USART1_IRQn);
    HAL_UART_Abort(&UART1_Handler);
    __HAL_UART_CLEAR_IDLEFLAG(&UART1_Handler);
    __HAL_UART_CLEAR_OREFLAG(&UART1_Handler);
    HAL_NVIC_ClearPendingIRQ(USART1_IRQn);

    SWITCHTYPE = mode;
    if (mode == 2U)
        SWITCH_USB();
    else
        SWITCH_BT();

    memset(g_RxBuf1, 0, sizeof(g_RxBuf1));
    memset(g_DMARxBuf1, 0, sizeof(g_DMARxBuf1));
    g_Usart1RxSta = 0;
    Uart1VarInit();
    InitUSART1();
    g_LYSendLocalDelay = TIM2->CNT;
    bt_retry_tick = HAL_GetTick();

    /* Completed BT initialization and the phone's start flag survive routing. */
    if ((mode == 0U) && (g_LYLink == 0U))
    {
        g_LYInitPro = 1;
        g_LYInitErr = 0;
        g_RecLYOkFlag = 0;
        g_LYInitDelay = TIM2->CNT;
    }
}

void UwbComm_Init(void)
{
    comm_enabled = 1;
    position_valid = 0;
#if UWB_BLE_TEST_DATA
    test_position_index = 0;
#endif
    key_candidate = (uint8_t)READ_KEY1_STA();
    key_stable = key_candidate;
    key_clicks = 0;
    key_change_tick = HAL_GetTick();
    key_click_tick = key_change_tick;
    /* This board has no VBUS input: PB1/ADC16 is DW_SYNC, not USB detect. */
    UwbComm_SelectPort(instance_mode == TAG ? 0U : 2U);
}

static void UwbComm_ProcessKey(void)
{
    uint8_t level = (uint8_t)READ_KEY1_STA();
    uint32_t now = HAL_GetTick();

    if (level != key_candidate)
    {
        key_candidate = level;
        key_change_tick = now;
    }
    if ((uint32_t)(now - key_click_tick) > KEY_CLICK_INTERVAL_MS)
        key_clicks = 0;

    if (key_candidate != key_stable &&
        (uint32_t)(now - key_change_tick) >= KEY_DEBOUNCE_MS)
    {
        key_stable = key_candidate;
        if (key_stable == GPIO_PIN_RESET)
        {
            key_click_tick = now;
            if (++key_clicks >= KEY_SWITCH_CLICKS)
            {
                key_clicks = 0;
                UwbComm_SelectPort(SWITCHTYPE == 0U ? 2U : 0U);
            }
        }
    }
}

uint8_t UwbComm_Enabled(void)
{
    return comm_enabled;
}

void UwbComm_UpdatePosition(double lon, double lat)
{
    /* Comparisons also reject NaN and infinity before integer conversion. */
    if (!(lon >= -180.0 && lon <= 180.0 && lat >= -90.0 && lat <= 90.0))
        return;

    longitude_e7 = (uint32_t)(int32_t)(lon * 10000000.0 + (lon < 0.0 ? -0.5 : 0.5));
    latitude_e7 = (uint32_t)(int32_t)(lat * 10000000.0 + (lat < 0.0 ? -0.5 : 0.5));
    position_valid = 1;
}

uint8_t UwbComm_FillPosition(CardData_t *record)
{
    if (instance_mode != TAG)
        return 0;

#if UWB_BLE_TEST_DATA
    /* Called only when the original one-second position frame is due. */
    longitude_e7 = test_positions[test_position_index][0];
    latitude_e7 = test_positions[test_position_index][1];
    position_valid = 1;
#endif

    if (!position_valid || (!UWB_BLE_TEST_DATA && g_DevConfig.SolutionMode != 2U))
        return 0;

    record->Longitude = longitude_e7;
    record->Latitude = latitude_e7;
#if UWB_BLE_TEST_DATA
    record->PosQuality = 4;  /* Mock RTK fixed status for the legacy valid-fix checks. */
#else
    record->PosQuality = 1;  /* Valid position; do not claim an RTK fixed solution. */
#endif
    memset(record->Altitude, 0, sizeof(record->Altitude));
    record->ViewNumber = 0;  /* UWB does not measure GNSS altitude or satellites. */
#if UWB_BLE_TEST_DATA
    /* Advance per position frame, not per main-loop iteration or AT reply. */
    if (++test_position_index >= sizeof(test_positions) / sizeof(test_positions[0]))
        test_position_index = 0;
#endif
    return 1;
}

void UwbComm_Process(void)
{
    if (instance_mode != TAG)
    {
        if (SWITCHTYPE != 2U)
            UwbComm_SelectPort(2U);
        return;
    }

    UwbComm_ProcessKey();
    if (SWITCHTYPE != 0U)
        return;

    if (g_LYInitPro > 0U)
    {
        LYParam_Init();
        bt_retry_tick = HAL_GetTick();
    }
    else if (g_LYLink != 0U)
    {
        LYProcess();
    }
    else if ((uint32_t)(HAL_GetTick() - bt_retry_tick) >= 3000U)
    {
        /* Retry failed initialization without resetting the phone protocol. */
        g_LYInitPro = 1;
        g_RecLYOkFlag = 0;
        g_LYInitErr = 0;
        g_LYInitDelay = TIM2->CNT;
        bt_retry_tick = HAL_GetTick();
    }
}
