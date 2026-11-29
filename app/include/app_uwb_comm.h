#ifndef APP_UWB_COMM_H
#define APP_UWB_COMM_H

#include "bsp_rtk.h"

/* KEY1 five-click USB/BT routing; BT keeps its original phone protocol. */
void UwbComm_Init(void);
void UwbComm_Process(void);
void UwbComm_UpdatePosition(double lon, double lat);
uint8_t UwbComm_Enabled(void);
uint8_t UwbComm_FillPosition(CardData_t *record);

#endif
