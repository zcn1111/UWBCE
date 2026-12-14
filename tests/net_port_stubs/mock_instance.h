#ifndef MOCK_NET_INSTANCE_H
#define MOCK_NET_INSTANCE_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "uwb_net.h"
#ifdef _MSC_VER
#pragma warning(push)
/* Vendor register comments contain legacy encoding; constants are ASCII. */
#pragma warning(disable:4828)
#endif
#include "deca_regs.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
typedef uint8_t uint8;
#ifndef UWB_NETWORK_BOARD_ROLE
#define UWB_NETWORK_BOARD_ROLE UWB_NET_TAG_ROLE
#endif
#define TAG UWB_NET_TAG_ROLE
#define ANCHOR UWB_NET_ANCHOR_ROLE
#define RANGE_NULL 0
#define DWT_DEVICE_ID 0xDECA0130UL
#define DWT_SUCCESS 0
#define DWT_START_TX_DELAYED 1
#define DWT_START_RX_IMMEDIATE 0
#define DWT_START_RX_DELAYED 1
#define DWT_IDLE_ON_DLY_ERR 2
#define DWT_NO_SYNC_PTRS 4
#define DECA_SPI_LOCAL_O2 0U
#define DWT_FF_DATA_EN 8
#define DWT_BR_6M8 2
#define DWT_BR_850K 1
#define DWT_PRF_64M 2
#define DWT_PLEN_64 0x04
#define DWT_PLEN_1024 0x08
#define DWT_PAC8 0
#define DWT_PAC32 2
#define DWT_PHRMODE_STD 0
typedef struct {
    uint8_t chan,prf,txPreambLength,rxPAC,txCode,rxCode,nsSFD,dataRate,phrMode;
    uint16_t sfdTO;
} dwt_config_t;
void dwt_configure(dwt_config_t *);
#define HAL_UART_STATE_READY 0
#define HAL_OK 0
#define UART_WORDLENGTH_9B 9
#define UART_PARITY_NONE 0
#define GPIO_PIN_SET 1
#define DW_IRQn_Pin (1UL<<14)
#define DW_IRQn_EXTI_IRQn 40
typedef struct {uint32_t MODER,IDR;} mock_gpio_t;
extern mock_gpio_t mock_gpio;
#define DW_IRQn_GPIO_Port (&mock_gpio)
#define DW1000_PA_GPIO_PORT (&mock_gpio)
#define DW1000_PA_GPIO_PIN (1UL<<8)
typedef struct {uint32_t IMR1;} mock_exti_t;
typedef struct {uint32_t EXTICR[4];} mock_syscfg_t;
extern mock_exti_t mock_exti;
extern mock_syscfg_t mock_syscfg;
#define EXTI (&mock_exti)
#define SYSCFG (&mock_syscfg)
typedef struct {int gState;struct {int WordLength,Parity;uint32_t BaudRate;} Init;} UART_HandleTypeDef;
typedef struct {uint32_t status;uint16_t datalength;} dwt_cb_data_t;
typedef void (*mock_callback_t)(const dwt_cb_data_t *);
extern UART_HandleTypeDef UART1_Handler,hUSART3;
extern struct mock_config {uint16_t PanID,AntDelay;uint8_t DeviceMode,StatisticsMode;dwt_config_t DwConfig;} g_DevConfig;
extern uint8_t instance_mode,dev_id,anc_id,tag_id,sos,alarm,user_data[10],inst_ch,inst_prf,inst_dataRate,inst_one_slot_time;
#if UWB_NETWORK_BOARD_ROLE == UWB_NET_TAG_ROLE
extern uint8_t ShowRanging;
#endif
extern uint32_t inst_resp_rx_timeout,inst_final_rx_timeout,inst_data_interval;
extern uint64_t inst_poll2final_time;
extern int range_status,distance_offset_cm;
uint32_t __get_PRIMASK(void);
void __disable_irq(void);
void __enable_irq(void);
void __DMB(void);
uint32_t NVIC_GetEnableIRQ(int irq);
int HAL_GPIO_ReadPin(mock_gpio_t *,uint32_t pin);
uint32_t HAL_GetTick(void);
void DW1000_IrqCycleTimingEnable(uint8_t);
uint8_t DW1000_IrqCycleSample(uint32_t *,uint32_t *);
int HAL_UART_Transmit_IT(UART_HandleTypeDef *,uint8_t *,uint16_t);
int deca_spi_set_fast(uint8_t enabled);
uint8_t deca_spi_is_fast(void);
uint32_t deca_spi_error_count(void);
void dwt_readsystime(uint8_t *);
void dwt_forcetrxoff(void);
void dwt_rxreset(void);
int dwt_writetxdata(uint16_t,uint8_t *,uint16_t);
void dwt_writetxfctrl(uint16_t,uint16_t,int);
void dwt_setdelayedtrxtime(uint32_t);
int dwt_starttx(int);
void dwt_readfromdevice(int,int,size_t,uint8_t *);
void dwt_write16bitoffsetreg(int,int,uint16_t);
void dwt_setpreambledetecttimeout(uint16_t);
void dwt_setrxtimeout(uint16_t);
int dwt_rxenable(int);
uint64_t get_rx_timestamp_u64(void);
uint64_t get_tx_timestamp_u64(void);
void dwt_readrxdata(uint8_t *,uint16_t,uint16_t);
void dwt_setpanid(uint16_t);
void dwt_setaddress16(uint16_t);
void dwt_setrxantennadelay(uint16_t);
void dwt_settxantennadelay(uint16_t);
void dwt_setdblrxbuffmode(int);
void dwt_enableframefilter(int);
void dwt_setcallbacks(mock_callback_t,mock_callback_t,mock_callback_t,mock_callback_t);
int dwt_setsfdfastrecovery(int);
int dwt_getsfdfastrecovery(void);
uint8_t dwt_getinitxtaltrim(void);
uint32_t dwt_readdevid(void);
uint32_t dwt_read32bitreg(int);
#endif
