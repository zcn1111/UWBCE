/* Radio simulation drives the production scheduler, not a separate model of it. */
#include "uwb_net.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define DEVICES 24
#define PAN 0xdeca
/* Rounded-up PRF64 SHR duration; the longer preamble must fit every RX window. */
static uint32_t preamble_us(const uwb_net_profile_t *p)
{return ((p->preamble_symbols+p->sfd_symbols)*1018U+999U)/1000U;}
static uint32_t payload_us(const uwb_net_profile_t *p,uint16_t length)
{
    uint32_t bits=8U*length;
    uint64_t bit_ps=p->rate_kbps==850?1025640U:128210U;
    bits+=48U*((bits+329U)/330U);
    return (uint32_t)((21U*UINT64_C(1025640)+(uint64_t)bits*bit_ps+999999U)/1000000U);
}
typedef struct {
    uwb_net_t net;
    uint64_t offset;
    int ppm;
    int receiving, tx_pending, airborne, generation;
    uint64_t rx_start, rx_end, tx_time;
    uint8_t wire[64];
    uint16_t wire_len;
    uwb_net_event_t events[8];
    unsigned read,write;
    int packet_pending,packet_generation;
    uint64_t packet_time;
    uwb_net_event_t packet;
    unsigned batches,valid_batches,expected_first_samples;
} device_t;
static device_t devices[DEVICES];
static uint64_t physical;
static unsigned scenario,error_injected;
static uint64_t sfd_stall_until;
static const double anchors[4][2]={{0,0},{10,0},{10,10},{0,10}};

static uint64_t local_time(device_t *d,uint64_t t)
{return (uint64_t)((int64_t)t+(int64_t)t*d->ppm/1000000+(int64_t)d->offset)&UWB_NET_MASK40;}
static uint64_t physical_duration(device_t *d,int64_t local_ticks)
{return (uint64_t)((double)local_ticks/(1.0+(double)d->ppm/1e6)+0.5);}
static uint64_t clock_now(void *p) {return local_time((device_t *)p,physical);}
static void push(device_t *d,const uwb_net_event_t *event)
{
    assert(d->write-d->read<8);d->events[d->write++%8]=*event;
}
static int take(void *p,uwb_net_event_t *event)
{
    device_t *d=p;if(d->read==d->write)return 0;*event=d->events[d->read++%8];return 1;
}
static void off(void *p)
{
    device_t *d=p;d->receiving=0;d->tx_pending=0;d->generation++;
}
static int send(void *p,const uint8_t *wire,uint16_t len,uint64_t marker)
{
    device_t *d=p;int64_t lead=uwb_net_difference(marker,clock_now(p));
    if(lead<(int64_t)uwb_net_us(preamble_us(d->net.profile)+80U))return 0;
    /* Model the A0 preparation/arming budget, absent from an ideal radio. */
    if(scenario==10 && wire[9]==UWB_NET_BEACON && lead<(int64_t)uwb_net_us(1000))return 0;
    /* Tag hardware also needs time for assembling and arming its Poll. */
    if(scenario==11 && wire[9]==UWB_NET_POLL && lead<(int64_t)uwb_net_us(1000))return 0;
    assert(len+2<=64);d->tx_pending=1;d->airborne=0;d->receiving=0;
    d->tx_time=physical+physical_duration(d,lead);d->wire_len=len+2;
    memcpy(d->wire,wire,len);d->wire[len]=d->wire[len+1]=0;
    if(wire[9]==UWB_NET_POLL) {
        uint64_t nominal=(d->net.epoch+uwb_net_us(UWB_NET_SYNC_US+d->net.profile->tag_us*d->net.id+
            d->net.profile->range_us*(wire[15]-1U)+d->net.profile->poll_us))&UWB_NET_MASK40;
        uint64_t subslot=(nominal-uwb_net_us(d->net.profile->poll_us))&UWB_NET_MASK40;
        assert(llabs(uwb_net_difference(marker,nominal))<(int64_t)uwb_net_us(1));
        assert(uwb_net_difference(marker,subslot)>=(int64_t)uwb_net_us(preamble_us(d->net.profile)));
    }
    if(wire[9]==UWB_NET_BEACON) {
        static const uint32_t offsets[3]={2000,7000,12000};
        uint64_t nominal=(d->net.epoch+uwb_net_us(offsets[d->net.beacon_next-1U]))&UWB_NET_MASK40;
        assert(llabs(uwb_net_difference(marker,nominal))<(int64_t)uwb_net_us(1));
    }
    /* A new frame must not expose the previous frame's fourth distance. */
    if(wire[9]==UWB_NET_RESP && wire[15]==1)assert(!wire[25]);
    if(wire[9]!=UWB_NET_BEACON) {
        unsigned tag=d->net.role==UWB_NET_TAG_ROLE?d->net.id:d->net.active_tag;
        uint64_t subslot=(d->net.epoch+uwb_net_us(UWB_NET_SYNC_US+tag*d->net.profile->tag_us+
            (wire[15]-1U)*d->net.profile->range_us))&UWB_NET_MASK40;
        int64_t offset=uwb_net_difference(marker,subslot);
        assert(offset>=(int64_t)uwb_net_us(preamble_us(d->net.profile)));
        assert(offset+(int64_t)uwb_net_us(payload_us(d->net.profile,len+2U))<
            (int64_t)uwb_net_us(d->net.profile->hard_stop_us));
    }
    return 1;
}
static int receive(void *p,uint64_t start,uint64_t end)
{
    device_t *d=p;int64_t lead=start?uwb_net_difference(start,clock_now(p)):0;
    if(lead<0)return 0;
    d->receiving=1;d->generation++;
    d->rx_start=physical+physical_duration(d,lead);
    d->rx_end=end?physical+physical_duration(d,uwb_net_difference(end,clock_now(p))):0;
    return 1;
}
static void position(unsigned tag,double *x,double *y)
{*x=2.0+(tag%5);*y=2.0+(tag/5);}
static uint64_t propagation(device_t *a,device_t *b)
{
    device_t *tag=a->net.role==UWB_NET_TAG_ROLE?a:b;
    device_t *anc=a->net.role==UWB_NET_ANCHOR_ROLE?a:b;
    double x,y,dx,dy,range;
    if(a->net.role==b->net.role)return 100;
    position(tag->net.id,&x,&y);dx=x-anchors[anc->net.id][0];dy=y-anchors[anc->net.id][1];
    range=sqrt(dx*dx+dy*dy+1.8*1.8);
    return (uint64_t)(range*(499.2e6*128.0)/299702547.0+0.5);
}
static int dropped(device_t *source,device_t *dest)
{
    uint8_t fn=source->wire[9];uint32_t frame=uwb_net_get32(source->wire+11);
    if(scenario==12 && source->net.role==UWB_NET_ANCHOR_ROLE && source->net.id==3)return 1;
    if(scenario==13 && source->net.role==UWB_NET_ANCHOR_ROLE && source->net.id==2)return 1;
    if(scenario==15 && source->net.role==UWB_NET_ANCHOR_ROLE &&
        (source->net.id==1 || source->net.id==2))return 1;
    if(fn==UWB_NET_BEACON) {
        if(scenario==1 && frame==1 && source->net.beacon_next<3)return 1;
        if(scenario==2 && frame==1)return 1;
        if(scenario==3 && frame==2)return 1;
    }
    if(scenario==4 && fn==UWB_NET_FINAL && source->net.id==0 && source->wire[15]==1 &&
        frame==1 && dest->net.role==UWB_NET_ANCHOR_ROLE && dest->net.id==0)return 1;
    return 0;
}
static void hardware(void)
{
    unsigned i,j;
    uwb_net_event_t e;
    for(i=0;i<DEVICES;i++) {
        device_t *s=&devices[i];
        if(s->tx_pending && !s->airborne && physical+uwb_net_us(preamble_us(s->net.profile))>=s->tx_time) {
            s->airborne=1;
            for(j=0;j<DEVICES;j++) if(j!=i) {
                device_t *d=&devices[j];uint64_t delay=propagation(s,d);
                uint64_t preamble=s->tx_time-uwb_net_us(preamble_us(s->net.profile))+delay;
                uint64_t finished=s->tx_time+uwb_net_us(payload_us(s->net.profile,s->wire_len))+delay;
                if(s->net.profile!=d->net.profile || dropped(s,d) || !d->receiving || d->rx_start>preamble ||
                    (d->rx_end && d->rx_end<finished))continue;
                if(d->packet_pending && d->packet_generation==d->generation) {
                    fprintf(stderr,"overlapping packets scenario=%u dev=%u\n",scenario,j);abort();
                }
                memset(&d->packet,0,sizeof(d->packet));d->packet.kind=UWB_NET_RX_GOOD;
                d->packet.length=s->wire_len;d->packet.timestamp=local_time(d,s->tx_time+delay);
                memcpy(d->packet.data,s->wire,s->wire_len);
                if(scenario==14 && s->wire[9]==UWB_NET_BEACON && uwb_net_get32(s->wire+11)==1)
                    d->packet.data[10]=1; /* Old-profile beacons cannot join the v2 network. */
                if(scenario==6 && s->wire[9]==UWB_NET_RESP && s->net.id==0 &&
                    s->wire[15]==2 && uwb_net_get16(s->wire+5)==0 && uwb_net_get32(s->wire+11)==1)
                    uwb_net_put32(d->packet.data+18,0); /* Valid transaction, stale result. */
                if((scenario==17 || scenario==18) && s->wire[9]==UWB_NET_BEACON && uwb_net_get32(s->wire+11)==1) {
                    if(scenario==17)d->packet.data[48]^=1; /* Profile selector mismatch. */
                    else d->packet.data[40]^=1; /* Same PHY, incompatible schedule. */
                }
                if(scenario==19 && s->wire[9]==UWB_NET_RESP && s->net.id==0 &&
                    s->wire[15]==1 && uwb_net_get16(s->wire+5)==0) {
                    /* Even a valid, plausible old distance is not a new sample. */
                    uwb_net_put32(d->packet.data+18,uwb_net_get32(s->wire+11)-1U);
                    d->packet.data[22]=4;d->packet.data[25]=1;
                    uwb_net_put16(d->packet.data+23,(uint16_t)(uwb_net_get16(s->wire+16)-1U));
                    uwb_net_put32(d->packet.data+26,5000);
                }
                if(scenario==20 && s->wire[9]==UWB_NET_BEACON && uwb_net_get32(s->wire+11)==1) {
                    /* An older three-round node uses the same rate/profile ID. */
                    uwb_net_put32(d->packet.data+36,45000);
                    uwb_net_put32(d->packet.data+40,15000);
                }
                d->packet_pending=1;d->packet_generation=d->generation;d->packet_time=finished;
            }
        }
    }
    for(i=0;i<DEVICES;i++) {
        device_t *d=&devices[i];
        if(d->tx_pending && d->airborne && physical>=d->tx_time+uwb_net_us(payload_us(d->net.profile,d->wire_len))) {
            memset(&e,0,sizeof(e));e.kind=UWB_NET_TX_DONE;e.timestamp=local_time(d,d->tx_time);
            d->tx_pending=0;push(d,&e);
        }
        if(d->packet_pending && physical>=d->packet_time) {
            d->packet_pending=0;
            if(d->receiving && d->packet_generation==d->generation) {
                d->receiving=0;push(d,&d->packet);
            }
        }
        if(d->receiving && d->rx_end && physical>=d->rx_end) {
            memset(&e,0,sizeof(e));e.kind=UWB_NET_RX_TIMEOUT;e.timestamp=clock_now(d);
            d->receiving=0;push(d,&e);
        }
    }
}
static void inject_error(void)
{
    device_t *d=&devices[4];uwb_net_event_t e;uint64_t expected;
    if((scenario!=5 && scenario!=16) || error_injected || d->net.phase!=UWB_NET_TAG_RESP_RX || d->net.resp_slot!=0)return;
    expected=(d->net.poll_tx+d->net.profile->resp_first_uus*UWB_NET_UUS)&UWB_NET_MASK40;
    /* Inject a recoverable error before SHR begins; 850K SHR lasts >1 ms. */
    if(uwb_net_difference(expected,clock_now(d))>(int64_t)(scenario==5?
        uwb_net_us(preamble_us(d->net.profile))+150U*UWB_NET_UUS:150U*UWB_NET_UUS))return;
    memset(&e,0,sizeof(e));e.kind=UWB_NET_RX_ERROR;e.timestamp=clock_now(d);
    if(scenario==16) {
        e.kind=UWB_NET_RX_RECOVERED; /* Adapter has already rearmed the same window. */
        sfd_stall_until=physical+uwb_net_us(350);
    } else d->receiving=0;
    push(d,&e);error_injected=1;
}
static void check_batch(device_t *d,const uwb_net_batch_t *b)
{
    double distances[4],x,y,expected_x,expected_y;
    uint8_t used[4],mask,position_mask,expected_mask=(uint8_t)(scenario==12?7:(scenario==13?11:(scenario==15?9:15)));uint32_t t;
    d->batches++;mask=uwb_net_fuse_batch(b,distances,used,&t);
    if(scenario==3 && b->frame==2) {assert(mask==0);return;}
    assert(mask==expected_mask);
    if(scenario==15)assert(!uwb_net_solve(anchors,distances,mask,1.8,&x,&y,&position_mask));
    else {
        assert(uwb_net_solve(anchors,distances,mask,1.8,&x,&y,&position_mask));
        assert(position_mask==expected_mask);position(d->net.id,&expected_x,&expected_y);
        assert(fabs(x-expected_x)<0.03 && fabs(y-expected_y)<0.03);
    }
    for(unsigned i=0;i<4;i++) {
        unsigned expected=d->net.profile->samples;
        if(scenario==12 && i==3)expected=0;
        if(scenario==13 && i==2)expected=0;
        if(scenario==15 && (i==1 || i==2))expected=0;
        if((scenario==4 || scenario==6) && b->tag==0 && b->frame==1 && i==0)expected=d->net.profile->samples-1U;
        if(scenario==8 && b->tag==0 && b->frame==1)expected=d->net.profile->samples-1U;
        if(used[i]!=expected)fprintf(stderr,"samples rate=%u scenario=%u tag=%u frame=%u anchor=%u used=%u expected=%u masks=%u/%u/%u\n",
            d->net.profile->rate_kbps,scenario,b->tag,b->frame,i,used[i],expected,
            b->valid_mask[0],b->valid_mask[1],b->valid_mask[2]);
        assert(used[i]==expected);
    }
    assert(t>=UWB_NET_SYNC_US+(uint32_t)b->tag*d->net.profile->tag_us+d->net.profile->poll_us);
    assert(t<=UWB_NET_SYNC_US+(uint32_t)b->tag*d->net.profile->tag_us+
        (d->net.profile->samples-1U)*d->net.profile->range_us+d->net.profile->poll_us);
    d->valid_batches++;
}
static void network_test(unsigned fault,int wrap,uint8_t profile_id)
{
    uint64_t begin=wrap?UWB_NET_MASK40-uwb_net_us(400000):uwb_net_us(100000);
    uwb_net_port_t port;uwb_net_batch_t batch;
    unsigned i,step,total=0;
    scenario=fault;error_injected=0;sfd_stall_until=0;memset(devices,0,sizeof(devices));physical=begin;
    for(i=0;i<DEVICES;i++) {
        device_t *d=&devices[i];d->offset=(uint64_t)i*123456789U;
        if(scenario==7)d->ppm=(int)(i*80U/(DEVICES-1U))-40;
        if(i==0)d->ppm=0;
        memset(&port,0,sizeof(port));port.context=d;port.now=clock_now;port.transmit=send;
        port.receive=receive;port.stop=off;port.event=take;
        uwb_net_init_profile(&d->net,&port,(uint8_t)(i<4?1:0),(uint8_t)(i<4?i:i-4),PAN,16500,profile_id);
        if(scenario==9 && i>=4)d->net.sequence=65533U;
    }
    /* Include T19's second batch at 1.990 s with the 980 ms schedule. */
    for(step=0;step<100000;step++) {
        physical=begin+uwb_net_us(step*20U);hardware();inject_error();
        for(i=0;i<DEVICES;i++) {
            /* A stalled main loop misses one opportunity, never sends it late. */
            if(scenario==8 && i==4 && step>=1350 && step<1530)continue;
            if(scenario==16 && i==4 && physical<sfd_stall_until)continue;
            uwb_net_process(&devices[i].net);
            if(i>=4 && uwb_net_take_batch(&devices[i].net,&batch))check_batch(&devices[i],&batch);
        }
    }
    for(i=4;i<DEVICES;i++) {
        assert(devices[i].batches==((scenario==2 || scenario==14 || scenario==17 || scenario==18 || scenario==20)?1U:2U));
        assert(devices[i].valid_batches==((scenario==2 || scenario==3 || scenario==14 || scenario==17 || scenario==18 || scenario==20)?1U:2U));
        assert(devices[i].net.stats.poll_tx==((scenario==2 || scenario==3 || scenario==14 || scenario==17 || scenario==18 || scenario==20)?devices[i].net.profile->attempts:
            2U*devices[i].net.profile->attempts-((scenario==8 && i==4)?1U:0U)));
        assert(!devices[i].net.stats.deadline && !devices[i].net.stats.tx_late);
        if(scenario==12 || scenario==13 || scenario==15)assert(devices[i].net.stats.final_tx==2U*devices[i].net.profile->attempts);
        {
            const uwb_net_stats_t *stats=&devices[i].net.stats;
            uint32_t responses=0;
            for(unsigned a=0;a<UWB_NET_ANCHORS;a++) {
                responses+=stats->resp_rx_by_anchor[a];
                assert(stats->resp_rx_by_anchor[a]<=stats->poll_tx);
                if(scenario==15 && (a==1 || a==2))assert(!stats->resp_rx_by_anchor[a]);
            }
            assert(responses==stats->resp_rx);
        }
        total+=devices[i].batches;
    }
    if(scenario==5 || scenario==16)assert(error_injected && devices[4].net.stats.rx_error);
    if(scenario==19)assert(devices[4].net.stats.stale_result>=2);
    assert(devices[0].net.stats.beacon_tx==6);
    printf("network rate=%u scenario=%u wrap=%d batches=%u PASS\n",devices[0].net.profile->rate_kbps,scenario,wrap,total);
}
static void unit_tests(void)
{
    double value,x,y;uint8_t used,mask;
    int32_t a[]={10020,13500,10060},b[]={10020,10060,10040,13500};
    int32_t c[]={1000,3000,5000},d[]={8100,8140},e[]={8000,9000};
    uint8_t bytes[5];double ranges[4];
    assert(uwb_net_us(10000)==UINT64_C(638976000));
    assert(uwb_net_difference(10,UWB_NET_MASK40-9)==20);
    uwb_net_put40(bytes,UINT64_C(0xabcdef1234));assert(uwb_net_get40(bytes)==UINT64_C(0xabcdef1234));
    assert(uwb_net_fuse(a,3,300,&value,&used) && used==2 && fabs(value-10040)<1e-6);
    assert(uwb_net_fuse(b,4,300,&value,&used) && used==3 && fabs(value-10040)<1e-6);
    assert(!uwb_net_fuse(c,3,300,&value,&used));
    assert(uwb_net_fuse(d,2,300,&value,&used) && fabs(value-8120)<1e-6);
    assert(!uwb_net_fuse(e,2,300,&value,&used));
    assert(uwb_net_fuse(a,1,300,&value,&used) && used==1);
    assert(!uwb_net_fuse(a,0,300,&value,&used));
    for(unsigned i=0;i<4;i++)ranges[i]=sqrt((4-anchors[i][0])*(4-anchors[i][0])+(3-anchors[i][1])*(3-anchors[i][1])+1.8*1.8);
    assert(uwb_net_solve(anchors,ranges,15,1.8,&x,&y,&mask) && fabs(x-4)<1e-6 && fabs(y-3)<1e-6);
    assert(!uwb_net_solve(anchors,ranges,3,1.8,&x,&y,&mask));
    {
        const double line[4][2]={{0,0},{1,0},{2,0},{3,0}};
        assert(!uwb_net_solve(line,ranges,15,1.8,&x,&y,&mask));
    }
    ranges[0]=0.5;ranges[1]=0.5;
    assert(!uwb_net_solve(anchors,ranges,15,1.8,&x,&y,&mask));
    puts("units, fusion, geometry and height checks PASS");
}
int main(void)
{
    unit_tests();
    for(uint8_t p=0;p<=UWB_NET_PROFILE_850K;p++) {
        for(unsigned s=0;s<=20;s++)network_test(s,0,p);
        network_test(0,1,p);
    }
    return 0;
}
