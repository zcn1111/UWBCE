/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __BSP_EXTI_H
#define __BSP_EXTI_H

#include <stdint.h>
#include "stm32l4xx.h"

extern volatile uint8_t g_recvirq;
void DW1000_IrqTimingEnable(uint8_t enabled);
uint32_t DW1000_IrqTimeHi(void);
void DW1000_IrqCycleTimingEnable(uint8_t enabled);
/* CPU cycles since this active DW GPIO callback began; no DW1000 SPI reads.
 * Returns 0 outside that callback or when cycle timing is unavailable. */
uint8_t DW1000_IrqCycleSample(uint32_t *cycles,uint32_t *clock_hz);

#endif /* __BSP_EXTI_H */
