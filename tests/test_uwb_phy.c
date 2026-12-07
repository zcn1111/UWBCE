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
int main(void)
{
    assert(UWB_NET_VERSION==2 && UWB_NET_PREAMBLE_SYMBOLS==128);
    assert(profile.chan==2 && profile.prf==DWT_PRF_64M && profile.dataRate==DWT_BR_6M8);
    assert(profile.txPreambLength==DWT_PLEN_128 && profile.rxPAC==DWT_PAC8);
    assert(profile.txCode==10 && profile.rxCode==10 && profile.nsSFD==1);
    assert(profile.phrMode==DWT_PHRMODE_STD && profile.sfdTO==129);
    assert(UWB_NET_SFD_SYMBOLS==DW_NS_SFD_LEN_6M8);
    assert(UWB_NET_RESP_TIMEOUT_UUS==UWB_NET_RX_ADVANCE_UUS+400U);
    assert(1000U+3U*1100U-UWB_NET_RX_ADVANCE_UUS+UWB_NET_RESP_TIMEOUT_UUS==4700U);
    assert(UWB_NET_FINAL_START_UUS==UWB_NET_FINAL_UUS-UWB_NET_RX_ADVANCE_UUS);
    assert(UWB_NET_FINAL_START_UUS+UWB_NET_FINAL_TIMEOUT_UUS==5900U);
    assert(UWB_NET_RANGE_US==10000 && UWB_NET_TAG_US==40000 && UWB_NET_ATTEMPTS==4);
    puts("PHY v2: PLEN128/PAC8/SFD129, earlier RX and unchanged deadlines PASS");
    return 0;
}
