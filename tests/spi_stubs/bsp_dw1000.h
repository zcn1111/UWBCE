#ifndef TEST_SPI_HAL_H
#define TEST_SPI_HAL_H
#include <stdint.h>
#include <stddef.h>
#define __IO volatile
#define __STATIC_FORCEINLINE static inline
#define SPI_CR1_SPE 0x40U
#define SPI_CR1_MSTR 0x04U
#define SPI_CR1_RXONLY 0x400U
#define SPI_CR1_BIDIMODE 0x8000U
#define SPI_CR1_CRCEN 0x2000U
#define SPI_CR2_DS 0x0F00U
#define SPI_CR2_FRXTH 0x1000U
#define SPI_DATASIZE_8BIT 0x0700U
#define SPI_SR_TXE 0x02U
#define SPI_SR_RXNE 0x01U
#define SPI_SR_BSY 0x80U
#define SPI_SR_OVR 0x40U
#define SPI_SR_MODF 0x20U
#define SPI_SR_FRE 0x100U
#define HAL_SPI_STATE_READY 1U
typedef struct { volatile uint32_t CR1,CR2,SR,DR; } SPI_TypeDef;
typedef struct { SPI_TypeDef *Instance; uint32_t State; } SPI_HandleTypeDef;
typedef enum { HAL_OK=0,HAL_ERROR=1 } HAL_StatusTypeDef;
extern SPI_HandleTypeDef hspi2;
extern uint32_t SystemCoreClock;
uint32_t __get_PRIMASK(void);
void __disable_irq(void);
void __set_PRIMASK(uint32_t saved);
void test_chip_select(int active);
#define DW1000_CS_LOW() test_chip_select(1)
#define DW1000_CS_HIGH() test_chip_select(0)
HAL_StatusTypeDef HAL_SPI_Transmit(SPI_HandleTypeDef *,uint8_t *,uint16_t,uint32_t);
HAL_StatusTypeDef HAL_SPI_Receive(SPI_HandleTypeDef *,uint8_t *,uint16_t,uint32_t);
#endif
