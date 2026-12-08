#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable:4828)
#endif
#include "deca_device_api.h"
#include "deca_regs.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include "uwb_net_phy.h"

static const dwt_config_t profile=UWB_NET_PHY_CONFIG;
static const dwt_config_t slow=UWB_NET_PHY_CONFIG_850K;
int main(void)
{
    assert(UWB_NET_VERSION==2 && UWB_NET_PREAMBLE_SYMBOLS==64);
    assert(profile.chan==2 && profile.prf==DWT_PRF_64M && profile.dataRate==DWT_BR_6M8);
    assert(profile.txPreambLength==DWT_PLEN_64 && profile.rxPAC==DWT_PAC8);
    assert(profile.txCode==10 && profile.rxCode==10 && profile.nsSFD==1);
    assert(profile.phrMode==DWT_PHRMODE_STD);
    assert(UWB_NET_SFD_TIMEOUT_SYMBOLS==65);
    assert(profile.sfdTO==65U);
    assert(UWB_NET_SFD_SYMBOLS==DW_NS_SFD_LEN_6M8);
    assert(UWB_NET_RX_ADVANCE_UUS==200U && UWB_NET_RESP_TIMEOUT_UUS==600U);
    assert(UWB_NET_TAG_SFD_FAST_RECOVERY==1U);
    assert(UWB_NET_RESP_TIMEOUT_UUS==UWB_NET_RX_ADVANCE_UUS+400U);
    assert(1000U+3U*1100U-UWB_NET_RX_ADVANCE_UUS+UWB_NET_RESP_TIMEOUT_UUS==4700U);
    assert(UWB_NET_FINAL_UUS==5400U && UWB_NET_FINAL_START_UUS==5100U && UWB_NET_FINAL_TIMEOUT_UUS==800U);
    assert(UWB_NET_FINAL_START_UUS+UWB_NET_FINAL_TIMEOUT_UUS==5900U);
    assert(UWB_NET_RANGE_US==10000 && UWB_NET_TAG_US==40000 && UWB_NET_ATTEMPTS==4);
    assert(slow.chan==2 && slow.prf==DWT_PRF_64M && slow.dataRate==DWT_BR_850K);
    assert(slow.txPreambLength==DWT_PLEN_1024 && slow.rxPAC==DWT_PAC32);
    assert(slow.txCode==10 && slow.rxCode==10 && slow.nsSFD==1 && slow.phrMode==DWT_PHRMODE_STD);
    assert(DW_NS_SFD_LEN_850K==16 && slow.sfdTO==1024+1+DW_NS_SFD_LEN_850K-32);
    printf("PHY v2 role=%u: PLEN64/PAC8/SFD%u, TAG Resp RX200 / ANCHOR Final RX300 and pure-SFD short TAG recovery PASS\n",
        (unsigned)UWB_NETWORK_BOARD_ROLE,(unsigned)profile.sfdTO);
    return 0;
}
