/*! ----------------------------------------------------------------------------
 * @file	deca_spi.h
 * @brief	SPI access functions
 *
 * @attention
 *
 * Copyright 2015 (c) DecaWave Ltd, Dublin, Ireland.
 *
 * All rights reserved.
 *
 * @author DecaWave
 */

#ifndef _DECA_SPI_H_
#define _DECA_SPI_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "deca_types.h"

/* Only this module requests local ARMCC5 optimization; other compilers inherit
 * their normal project options. Exposed for the diagnostic build marker. */
#if defined(__CC_ARM) && !defined(__clang__)
#define DECA_SPI_LOCAL_O2 1U
#else
#define DECA_SPI_LOCAL_O2 0U
#endif

#define DECA_MAX_SPI_HEADER_LENGTH      (3)                     // max number of bytes in header (for formating & sizing)
#define EVB1000_LCD_SUPPORT				(1)
/*! ------------------------------------------------------------------------------------------------------------------
 * Function: openspi()
 *
 * Low level abstract function to open and initialise access to the SPI device.
 * returns 0 for success, or -1 for error
 */
int openspi(void) ;

/*! ------------------------------------------------------------------------------------------------------------------
 * Function: closespi()
 *
 * Low level abstract function to close the the SPI device.
 * returns 0 for success, or -1 for error
 */
int closespi(void) ;

/* SPI 模块初始使用 HAL；网络启动自动尝试快速路径，诊断可临时切换。 */
int deca_spi_set_fast(uint8 enabled);
uint8 deca_spi_is_fast(void);
uint32 deca_spi_error_count(void);



#ifdef __cplusplus
}
#endif

#endif /* _DECA_SPI_H_ */



