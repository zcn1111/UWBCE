#ifndef UWB_NET_PHY_H
#define UWB_NET_PHY_H

#include "uwb_net.h"

/* Both firmware images use this exact PHY profile. Keep the symbolic DW1000
 * preamble setting and its numeric symbol count together for timing checks. */
#define UWB_NET_PHY_CONFIG { \
    .chan = 2, \
    .prf = DWT_PRF_64M, \
    .txPreambLength = DWT_PLEN_128, \
    .rxPAC = DWT_PAC8, \
    .txCode = 10, \
    .rxCode = 10, \
    .nsSFD = 1, \
    .dataRate = DWT_BR_6M8, \
    .phrMode = DWT_PHRMODE_STD, \
    .sfdTO = UWB_NET_SFD_TIMEOUT_SYMBOLS \
}

#endif
