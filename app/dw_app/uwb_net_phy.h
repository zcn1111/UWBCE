#ifndef UWB_NET_PHY_H
#define UWB_NET_PHY_H

#include "uwb_net.h"

/* The on-air PHY is shared. The receiver-only SFD timeout is selected by role
 * so a TAG comparison does not change ANCHOR reception. */
#define UWB_NET_PHY_CONFIG { \
    .chan = 2, \
    .prf = DWT_PRF_64M, \
    .txPreambLength = DWT_PLEN_64, \
    .rxPAC = DWT_PAC8, \
    .txCode = 10, \
    .rxCode = 10, \
    .nsSFD = 1, \
    .dataRate = DWT_BR_6M8, \
    .phrMode = DWT_PHRMODE_STD, \
    .sfdTO = UWB_NET_SFD_TIMEOUT_FOR_ROLE(UWB_NETWORK_BOARD_ROLE) \
}

#endif
