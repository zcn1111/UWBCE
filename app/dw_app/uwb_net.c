#include "uwb_net.h"
#include <string.h>
#include <math.h>
#include <stdlib.h>

static const uwb_net_profile_t profiles[2] = {
    {UWB_NET_PROFILE_6M8, UWB_NET_ATTEMPTS, UWB_NET_SAMPLES,
     6800, UWB_NET_PREAMBLE_SYMBOLS, UWB_NET_PAC_SYMBOLS, UWB_NET_SFD_SYMBOLS, UWB_NET_SFD_TIMEOUT_SYMBOLS,
     UWB_NET_RANGE_US, UWB_NET_TAG_US, UWB_NET_POLL_US, UWB_NET_HARD_STOP_US, 150,
     1000, 1100, UWB_NET_RX_ADVANCE_UUS, UWB_NET_RESP_TIMEOUT_UUS,
     UWB_NET_FINAL_UUS, UWB_NET_FINAL_START_UUS, UWB_NET_FINAL_TIMEOUT_UUS, 20000},
    /* 1024-symbol SHR needs >1 ms BEFORE every RMARKER, including Poll.
     * Four 12 ms rounds replace the former three-round 850K profile. */
    {UWB_NET_PROFILE_850K, 4, 3, 850, 1024, 32, 16, 1009,
     12000, 48000, 1300, 11700, 1300,
     2000, 1700, 1200, 1700, 9000, 7800, 2100, 2000}
};

const uwb_net_profile_t *uwb_net_profile(uint8_t id)
{ return id<=UWB_NET_PROFILE_850K?&profiles[id]:0; }

static int output_token(const char *text,size_t length,const char *name)
{
    size_t i;
    if(strlen(name)!=length)return 0;
    for(i=0;i<length;i++) {
        char c=text[i];
        if(c>='A' && c<='Z')c=(char)(c+('a'-'A'));
        if(c!=name[i])return 0;
    }
    return 1;
}

int uwb_net_parse_output(const char *text,uint8_t *mask)
{
    const char *at,*end;
    uint8_t result=0,bit;
    size_t length;
    if(!text || !mask || !*text)return 0;
    length=strlen(text);
    if(length==1 && text[0]>='0' && text[0]<='7') {*mask=(uint8_t)(text[0]-'0');return 1;}
    if(output_token(text,length,"off")) {*mask=0;return 1;}
    if(output_token(text,length,"all")) {*mask=UWB_NET_OUTPUT_ALL;return 1;}
    at=text;
    for(;;) {
        end=strchr(at,',');length=end?(size_t)(end-at):strlen(at);
        if(output_token(at,length,"link"))bit=UWB_NET_OUTPUT_LINK;
        else if(output_token(at,length,"pos"))bit=UWB_NET_OUTPUT_POS;
        else if(output_token(at,length,"raw"))bit=UWB_NET_OUTPUT_RAW;
        else return 0;
        result|=bit;
        if(!end)break;
        at=end+1;
    }
    *mask=result;return 1;
}

uint64_t uwb_net_us(uint32_t us)
{
    return ((uint64_t)us * UINT64_C(319488) + 2U) / 5U;
}

int64_t uwb_net_difference(uint64_t a, uint64_t b)
{
    uint64_t d = (a - b) & UWB_NET_MASK40;
    return (d & UINT64_C(0x8000000000)) ? (int64_t)d - INT64_C(0x10000000000) : (int64_t)d;
}

uint64_t uwb_net_tx_marker(uint64_t target, uint16_t delay)
{
    return ((((target - delay) & UWB_NET_MASK40) & ~UINT64_C(511)) + delay) & UWB_NET_MASK40;
}

uint16_t uwb_net_get16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
uint32_t uwb_net_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint64_t uwb_net_get40(const uint8_t *p) { return (uint64_t)uwb_net_get32(p) | ((uint64_t)p[4] << 32); }
void uwb_net_put16(uint8_t *p, uint16_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v >> 8); }
void uwb_net_put32(uint8_t *p, uint32_t v)
{
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v >> 8); p[2]=(uint8_t)(v >> 16); p[3]=(uint8_t)(v >> 24);
}
void uwb_net_put40(uint8_t *p, uint64_t v) { uwb_net_put32(p,(uint32_t)v); p[4]=(uint8_t)(v >> 32); }

static int range_bounded(uint64_t pt, uint64_t rr, uint64_t ft,
                  uint64_t pr, uint64_t rt, uint64_t fr, double *metres, uint32_t max_us)
{
    double ra=(double)((rr-pt)&UWB_NET_MASK40), rb=(double)((fr-rt)&UWB_NET_MASK40);
    double da=(double)((ft-rr)&UWB_NET_MASK40), db=(double)((rt-pr)&UWB_NET_MASK40);
    double limit=(double)uwb_net_us(max_us), denominator, tof;
    if (!metres || ra<=0 || rb<=0 || da<=0 || db<=0 || ra>limit || rb>limit || da>limit || db>limit) return 0;
    denominator=ra+rb+da+db;
    tof=(ra*rb-da*db)/denominator;
    *metres=tof * (299702547.0 / (499.2e6 * 128.0));
    return *metres>0.0 && *metres<=(double)UWB_NET_MAX_DISTANCE_MM/1000.0;
}

int uwb_net_range(uint64_t pt,uint64_t rr,uint64_t ft,uint64_t pr,uint64_t rt,uint64_t fr,double *metres)
{ return range_bounded(pt,rr,ft,pr,rt,fr,metres,UWB_NET_RANGE_US); }

int uwb_net_fuse(const int32_t *values, uint8_t count, int32_t threshold, double *value, uint8_t *used)
{
    int32_t sorted[8];
    uint8_t i,j,n=0,keep=0;
    double centre,sum=0;
    if (!values || !value || !used || count>8 || threshold<0) return 0;
    *used=0;
    for(i=0;i<count;i++) if(values[i]>0 && values[i]<=UWB_NET_MAX_DISTANCE_MM) sorted[n++]=values[i];
    for(i=1;i<n;i++) { int32_t x=sorted[i]; j=i; while(j && sorted[j-1]>x) { sorted[j]=sorted[j-1];j--; } sorted[j]=x; }
    if(!n) return 0;
    if(n==1) { *value=sorted[0];*used=1;return 1; }
    if(n==2) {
        if(sorted[1]-sorted[0]>threshold) return 0;
        *value=((double)sorted[0]+sorted[1])/2.0;*used=2;return 1;
    }
    centre=n%2?sorted[n/2]:((double)sorted[n/2-1]+sorted[n/2])/2.0;
    for(i=0;i<n;i++) if(fabs((double)sorted[i]-centre)<=threshold) {sum+=sorted[i];keep++;}
    if(keep<2) return 0;
    *value=sum/keep;*used=keep;return 1;
}

uint8_t uwb_net_fuse_batch(const uwb_net_batch_t *b,double metres[4],uint8_t used[4],uint32_t *time_us)
{
    uint8_t a,k,n,mask=0;
    uint32_t lo=UINT32_MAX,hi=0;
    int32_t values[UWB_NET_SAMPLES];
    double mm;
    for(a=0;a<UWB_NET_ANCHORS;a++) {
        n=0;metres[a]=-1.0;used[a]=0;
        for(k=0;k<UWB_NET_SAMPLES;k++) if(b->valid_mask[k]&(1U<<a)) values[n++]=b->distance_mm[k][a];
        if(uwb_net_fuse(values,n,UWB_NET_OUTLIER_MM,&mm,&used[a])) {
            metres[a]=mm/1000.0;mask|=(uint8_t)(1U<<a);
            /* Only retained samples contribute to the measurement timestamp. */
            for(k=0;k<UWB_NET_SAMPLES;k++) if((b->valid_mask[k]&(1U<<a)) &&
                (n<3 || fabs((double)b->distance_mm[k][a]-mm)<=UWB_NET_OUTLIER_MM)) {
                if(b->time_us[k]<lo) lo=b->time_us[k];
                if(b->time_us[k]>hi) hi=b->time_us[k];
            }
        }
    }
    if(time_us) *time_us=lo==UINT32_MAX?0:lo+(hi-lo)/2U;
    return mask;
}

static int solve2(double aa,double ab,double bb,double bx,double by,double *x,double *y)
{
    double determinant=aa*bb-ab*ab,scale=aa+bb;
    if(!(scale>0) || !(determinant>1e-8*scale*scale)) return 0;
    *x=(bb*bx-ab*by)/determinant;*y=(aa*by-ab*bx)/determinant;
    return *x==*x && *y==*y && fabs(*x)<1e7 && fabs(*y)<1e7;
}

int uwb_net_solve(const double xy[4][2],const double ranges[4],uint8_t mask,
                   double dh,double *x,double *y,uint8_t *used_mask)
{
    double d[4],aa=0,ab=0,bb=0,bx=0,by=0,dx,dy,b,u,v,stepx,stepy;
    double predicted,residual,px,py,cost,next_cost,alpha,nx=0,ny=0;
    uint8_t i,ref=4,count=0,iteration,trial;
    *used_mask=0;
    if(!(dh==dh) || fabs(dh)>10000) return 0;
    for(i=0;i<4;i++) if(mask&(1U<<i)) {
        double square=ranges[i]*ranges[i]-dh*dh;
        if(!(ranges[i]>0 && ranges[i]<=(double)UWB_NET_MAX_DISTANCE_MM/1000.0) ||
            !(square>0) || !(xy[i][0]==xy[i][0]) || !(xy[i][1]==xy[i][1]) ||
            fabs(xy[i][0])>1e7 || fabs(xy[i][1])>1e7) continue;
        d[i]=sqrt(square);*used_mask|=(uint8_t)(1U<<i);count++;if(ref==4)ref=i;
    }
    if(count<3) return 0;
    /* Centre the initial linear system at the reference anchor. */
    for(i=0;i<4;i++) if(i!=ref && (*used_mask&(1U<<i))) {
        dx=xy[i][0]-xy[ref][0];dy=xy[i][1]-xy[ref][1];
        b=(d[ref]*d[ref]-d[i]*d[i]+dx*dx+dy*dy)/2.0;
        aa+=dx*dx;ab+=dx*dy;bb+=dy*dy;bx+=dx*b;by+=dy*b;
    }
    if(!solve2(aa,ab,bb,bx,by,&u,&v)) return 0;
    u+=xy[ref][0];v+=xy[ref][1];
    for(iteration=0;iteration<5;iteration++) {
        aa=ab=bb=bx=by=cost=0;
        for(i=0;i<4;i++) if(*used_mask&(1U<<i)) {
            dx=u-xy[i][0];dy=v-xy[i][1];predicted=sqrt(dx*dx+dy*dy);
            if(predicted<0.001)predicted=0.001;
            residual=d[i]-predicted;px=dx/predicted;py=dy/predicted;
            aa+=px*px;ab+=px*py;bb+=py*py;bx+=px*residual;by+=py*residual;cost+=residual*residual;
        }
        if(!solve2(aa,ab,bb,bx,by,&stepx,&stepy)) return 0;
        if(stepx*stepx+stepy*stepy<1e-6)break;
        alpha=1.0;
        for(trial=0;trial<5;trial++) {
            nx=u+alpha*stepx;ny=v+alpha*stepy;next_cost=0;
            for(i=0;i<4;i++) if(*used_mask&(1U<<i)) {
                dx=nx-xy[i][0];dy=ny-xy[i][1];residual=d[i]-sqrt(dx*dx+dy*dy);next_cost+=residual*residual;
            }
            if(next_cost<=cost)break;
            alpha*=0.5;
        }
        if(trial==5)break;
        u=nx;v=ny;
    }
    if(!(u==u) || !(v==v) || fabs(u)>1e7 || fabs(v)>1e7)return 0;
    *x=u;*y=v;return 1;
}

static uint64_t add(uint64_t a,uint64_t b) { return (a+b)&UWB_NET_MASK40; }
static uint64_t now(uwb_net_t *n) { return n->port.now(n->port.context)&UWB_NET_MASK40; }
static uint64_t tag_start(uwb_net_t *n,uint8_t id)
{ return add(n->epoch,uwb_net_us(UWB_NET_SYNC_US+(uint32_t)id*n->profile->tag_us)); }
static uint64_t range_start(uwb_net_t *n,uint8_t id,uint8_t attempt)
{ return add(tag_start(n,id),uwb_net_us((uint32_t)(attempt-1U)*n->profile->range_us)); }

static void stop(uwb_net_t *n) { n->port.stop(n->port.context);n->listening=0; }
static void idle(uwb_net_t *n) { stop(n);n->phase=UWB_NET_IDLE; }

static void begin_frame(uwb_net_t *n,uint32_t frame,uint64_t epoch)
{
    idle(n);n->frame=frame;n->epoch=epoch;n->synced=1;n->have_epoch=1;n->beacon_next=0;
    n->attempt_next=1;n->batch_posted=0;n->resp_mask=0;n->attempt_tx_mask=0;
    memset(n->cache,0,sizeof(n->cache));
    memset(&n->batch,0,sizeof(n->batch));
    memset(n->attempt_poll,0,sizeof(n->attempt_poll));
    n->batch.frame=frame;n->batch.tag=n->id;
}

static void header(uwb_net_t *n,uint8_t function,uint16_t dest,uint8_t attempt,uint16_t sequence)
{
    memset(n->tx,0,sizeof(n->tx));
    n->tx[0]=0x41;n->tx[1]=0x88;n->tx[2]=n->mac_sequence++;
    uwb_net_put16(n->tx+3,n->pan);uwb_net_put16(n->tx+5,dest);
    uwb_net_put16(n->tx+7,(uint16_t)(n->role==UWB_NET_ANCHOR_ROLE?UWB_NET_ANCHOR_ADDR|n->id:n->id));
    n->tx[9]=function;n->tx[10]=UWB_NET_VERSION;
    uwb_net_put32(n->tx+11,n->frame);n->tx[15]=attempt;uwb_net_put16(n->tx+16,sequence);
}

static int valid_header(uwb_net_t *n,const uwb_net_event_t *e,uint8_t function,uint16_t payload)
{
    return e->length==payload+UWB_NET_FCS && e->data[0]==0x41 && e->data[1]==0x88 &&
        uwb_net_get16(e->data+3)==n->pan && e->data[9]==function && e->data[10]==UWB_NET_VERSION;
}

static int tx(uwb_net_t *n,uint16_t length,uint64_t marker,uint8_t phase)
{
    stop(n);n->phase=phase;n->scheduled_tx=marker;
    if(n->port.transmit(n->port.context,n->tx,length,marker)) return 1;
    n->stats.tx_late++;n->stats.tx_start_fail++;idle(n);return 0;
}

static int receive_between(uwb_net_t *n,uint64_t start,uint64_t end)
{
    uint64_t current=now(n);
    int64_t left=uwb_net_difference(end,current);
    if(left<=(int64_t)uwb_net_us(100)) return 0;
    if(uwb_net_difference(start,current)<(int64_t)uwb_net_us(150)) start=0;
    left=uwb_net_difference(end,start?start:current);
    if(left<=0) return 0;
    if(n->port.receive(n->port.context,start,end)) return 1;
    n->stats.rx_late++;
    current=now(n);left=uwb_net_difference(end,current);
    if(left<(int64_t)uwb_net_us(150)) return 0;
    return n->port.receive(n->port.context,0,end);
}

static void tag_final(uwb_net_t *n)
{
    uint8_t a;
    if(!n->resp_mask) {idle(n);return;}
    n->final_tx=uwb_net_tx_marker(add(n->poll_tx,n->profile->final_uus*UWB_NET_UUS),n->antenna_delay);
    header(n,UWB_NET_FINAL,UWB_NET_BROADCAST,n->attempt,n->active_sequence);
    n->tx[18]=n->resp_mask;
    uwb_net_put40(n->tx+19,n->poll_tx);uwb_net_put40(n->tx+24,n->final_tx);
    for(a=0;a<UWB_NET_ANCHORS;a++) uwb_net_put40(n->tx+29+5U*a,n->resp_rx[a]);
    tx(n,UWB_NET_FINAL_LEN,n->final_tx,UWB_NET_TAG_FINAL_TX);
}

static void tag_receive(uwb_net_t *n)
{
    uint64_t expected,start;
    while(n->resp_slot<UWB_NET_ANCHORS) {
        expected=add(n->poll_tx,(n->profile->resp_first_uus+n->profile->resp_interval_uus*n->resp_slot)*UWB_NET_UUS);
        start=add(expected,(UWB_NET_MASK40+1U)-n->profile->rx_advance_uus*UWB_NET_UUS);
        n->window_end=add(start,n->profile->resp_timeout_uus*UWB_NET_UUS);
        n->rx_retries=0;n->phase=UWB_NET_TAG_RESP_RX;
        if(receive_between(n,start,n->window_end)) return;
        n->stats.rx_timeout++;n->resp_slot++;
    }
    tag_final(n);
}

static void tag_next_resp(uwb_net_t *n) { n->resp_slot++;tag_receive(n); }

static int matches_transaction(uwb_net_t *n,const uwb_net_event_t *e)
{
    return uwb_net_get32(e->data+11)==n->frame && e->data[15]==n->attempt &&
        uwb_net_get16(e->data+16)==n->active_sequence;
}

static void store_result(uwb_net_t *n,const uint8_t *p,uint8_t anchor)
{
    uint32_t frame=uwb_net_get32(p+18);
    uint8_t attempt=p[22];
    uint16_t sequence=uwb_net_get16(p+23);
    int32_t distance=(int32_t)uwb_net_get32(p+26);
    if(!p[25]) return;
    if(frame!=n->frame || attempt<1 || attempt>n->profile->samples || attempt>=n->attempt ||
        sequence!=n->attempt_sequence[attempt-1] || !(n->attempt_tx_mask&(1U<<(attempt-1))) ||
        distance<=0 || distance>UWB_NET_MAX_DISTANCE_MM) {n->stats.stale_result++;return;}
    if(n->batch.valid_mask[attempt-1]&(1U<<anchor)) return;
    n->batch.distance_mm[attempt-1][anchor]=distance;
    n->batch.valid_mask[attempt-1]|=(uint8_t)(1U<<anchor);
    n->batch.time_us[attempt-1]=UWB_NET_SYNC_US+(uint32_t)n->id*n->profile->tag_us+
        (uint32_t)(attempt-1)*n->profile->range_us+n->profile->poll_us;
}

static int sync_beacon(uwb_net_t *n,const uwb_net_event_t *e)
{
    uint64_t master_epoch,master_tx,delta,epoch;
    uint32_t frame;
    if(!valid_header(n,e,UWB_NET_BEACON,UWB_NET_BEACON_LEN) ||
        uwb_net_get16(e->data+7)!=UWB_NET_ANCHOR_ADDR ||
        uwb_net_get16(e->data+5)!=UWB_NET_BROADCAST ||
        uwb_net_get32(e->data+28)!=UWB_NET_SUPERFRAME_US ||
        uwb_net_get32(e->data+32)!=UWB_NET_SYNC_US ||
        uwb_net_get32(e->data+36)!=n->profile->tag_us ||
        uwb_net_get32(e->data+40)!=n->profile->range_us ||
        e->data[44]!=UWB_NET_TAGS || e->data[45]!=n->profile->attempts ||
        uwb_net_get16(e->data+46)!=n->profile->poll_us || e->data[48]!=n->profile->id) return 0;
    master_epoch=uwb_net_get40(e->data+18);master_tx=uwb_net_get40(e->data+23);
    delta=(master_tx-master_epoch)&UWB_NET_MASK40;
    if(delta>=uwb_net_us(UWB_NET_SYNC_US)) return 0;
    epoch=(e->timestamp-delta)&UWB_NET_MASK40;frame=uwb_net_get32(e->data+11);
    if(n->synced && frame==n->frame &&
        llabs(uwb_net_difference(epoch,n->epoch))<(int64_t)uwb_net_us(1000)) n->epoch=epoch;
    else begin_frame(n,frame,epoch);
    n->stats.beacon_rx++;return 1;
}

static void anchor_poll(uwb_net_t *n,const uwb_net_event_t *e)
{
    uint16_t tag=uwb_net_get16(e->data+7);
    uint8_t attempt=e->data[15];
    uint64_t expected,marker;
    uwb_net_result_t *r;
    if(!valid_header(n,e,UWB_NET_POLL,UWB_NET_POLL_LEN) || !n->synced ||
        uwb_net_get16(e->data+5)!=UWB_NET_BROADCAST || tag>=UWB_NET_TAGS ||
        uwb_net_get32(e->data+11)!=n->frame || attempt<1 || attempt>n->profile->attempts) {n->stats.rejected++;return;}
    expected=add(range_start(n,(uint8_t)tag,attempt),uwb_net_us(n->profile->poll_us));
    if(llabs(uwb_net_difference(e->timestamp,expected))>(int64_t)uwb_net_us(250)) {n->stats.rejected++;return;}
    n->active_tag=(uint8_t)tag;n->attempt=attempt;n->active_sequence=uwb_net_get16(e->data+16);
    n->poll_rx=e->timestamp;n->hard_end=add(range_start(n,(uint8_t)tag,attempt),uwb_net_us(n->profile->hard_stop_us));
    n->stats.poll_rx++;
    header(n,UWB_NET_RESP,tag,attempt,n->active_sequence);
    r=&n->cache[tag];
    uwb_net_put32(n->tx+18,r->frame);n->tx[22]=r->attempt;
    uwb_net_put16(n->tx+23,r->sequence);n->tx[25]=r->valid;
    uwb_net_put32(n->tx+26,(uint32_t)r->distance_mm);
    n->tx[30]=n->id;n->tx[31]=0;
    marker=uwb_net_tx_marker(add(n->poll_rx,(n->profile->resp_first_uus+n->profile->resp_interval_uus*n->id)*UWB_NET_UUS),n->antenna_delay);
    tx(n,UWB_NET_RESP_LEN,marker,UWB_NET_ANCHOR_RESP_TX);
}

static void anchor_finish(uwb_net_t *n,const uwb_net_event_t *e)
{
    uwb_net_result_t *r=&n->cache[n->active_tag];
    double metres;
    int valid_frame=e && valid_header(n,e,UWB_NET_FINAL,UWB_NET_FINAL_LEN) && matches_transaction(n,e) &&
        uwb_net_get16(e->data+7)==n->active_tag && uwb_net_get16(e->data+5)==UWB_NET_BROADCAST;
    r->frame=n->frame;r->sequence=n->active_sequence;r->attempt=n->attempt;r->valid=0;r->distance_mm=0;
    if(valid_frame)n->stats.final_rx++;
    if(valid_frame && (e->data[18]&(1U<<n->id)) && range_bounded(uwb_net_get40(e->data+19),
        uwb_net_get40(e->data+29+5U*n->id),uwb_net_get40(e->data+24),
        n->poll_rx,n->resp_tx,e->timestamp,&metres,n->profile->range_us)) {
        if(n->port.correct_range) metres=n->port.correct_range(n->port.context,metres);
        if(metres>0 && metres<=(double)UWB_NET_MAX_DISTANCE_MM/1000.0) {
            r->distance_mm=(int32_t)(metres*1000.0+0.5);r->valid=1;n->stats.valid_ranges++;
        }
    }
    idle(n);
}

static void rx_failure(uwb_net_t *n)
{
    if(n->phase==UWB_NET_TAG_RESP_RX || n->phase==UWB_NET_ANCHOR_FINAL_RX) {
        if(n->rx_retries++<2 && receive_between(n,0,n->window_end)) return;
        if(n->phase==UWB_NET_TAG_RESP_RX) tag_next_resp(n);else anchor_finish(n,0);
    }
}

static void handle_event(uwb_net_t *n,const uwb_net_event_t *e)
{
    uint64_t start;
    if(n->phase!=UWB_NET_IDLE && n->phase!=UWB_NET_BEACON_TX &&
        uwb_net_difference(now(n),n->hard_end)>=0) {n->stats.deadline++;idle(n);return;}
    if(e->kind==UWB_NET_TX_DONE) {
        if(llabs(uwb_net_difference(e->timestamp,n->scheduled_tx))>(int64_t)uwb_net_us(5)) {
            n->stats.rejected++;return;
        }
        switch(n->phase) {
        case UWB_NET_BEACON_TX:n->stats.beacon_tx++;idle(n);break;
        case UWB_NET_TAG_POLL_TX:
            n->poll_tx=e->timestamp;n->attempt_poll[n->attempt-1]=e->timestamp;
            n->attempt_tx_mask|=(uint8_t)(1U<<(n->attempt-1));
            n->stats.poll_tx++;n->resp_slot=0;tag_receive(n);break;
        case UWB_NET_TAG_FINAL_TX:n->stats.final_tx++;idle(n);break;
        case UWB_NET_ANCHOR_RESP_TX:
            n->resp_tx=e->timestamp;n->stats.resp_tx++;n->phase=UWB_NET_ANCHOR_FINAL_RX;n->rx_retries=0;
            start=add(n->poll_rx,n->profile->final_start_uus*UWB_NET_UUS);
            n->window_end=add(start,n->profile->final_timeout_uus*UWB_NET_UUS);
            if(!receive_between(n,start,n->window_end)) anchor_finish(n,0);
            break;
        default:break;
        }
        return;
    }
    if(e->kind==UWB_NET_RX_ERROR || e->kind==UWB_NET_RX_TIMEOUT || e->kind==UWB_NET_RX_RECOVERED) {
        n->listening=0;
        if(e->kind==UWB_NET_RX_TIMEOUT)n->stats.rx_timeout++;else n->stats.rx_error++;
        if(e->kind==UWB_NET_RX_RECOVERED && n->phase==UWB_NET_TAG_RESP_RX) {
            /* Keep the receiver and queued good frame intact. The adapter has
             * already consumed one of this window's two recovery attempts. */
            n->rx_retries++;return;
        }
        rx_failure(n);return;
    }
    if(e->kind!=UWB_NET_RX_GOOD) return;
    n->listening=0;
    if(n->phase==UWB_NET_IDLE) {
        if(!(n->role==UWB_NET_ANCHOR_ROLE && n->id==0) && sync_beacon(n,e)) return;
        if(n->role==UWB_NET_ANCHOR_ROLE) anchor_poll(n,e);
    } else if(n->phase==UWB_NET_TAG_RESP_RX) {
        if(valid_header(n,e,UWB_NET_RESP,UWB_NET_RESP_LEN) && matches_transaction(n,e) &&
            uwb_net_get16(e->data+5)==n->id &&
            uwb_net_get16(e->data+7)==(UWB_NET_ANCHOR_ADDR|n->resp_slot)) {
            n->resp_rx[n->resp_slot]=e->timestamp;n->resp_mask|=(uint8_t)(1U<<n->resp_slot);
            store_result(n,e->data,n->resp_slot);n->stats.resp_rx++;
            n->stats.resp_rx_by_anchor[n->resp_slot]++;tag_next_resp(n);
        } else {n->stats.rejected++;rx_failure(n);}
    } else if(n->phase==UWB_NET_ANCHOR_FINAL_RX) {
        if(valid_header(n,e,UWB_NET_FINAL,UWB_NET_FINAL_LEN) && matches_transaction(n,e) &&
            uwb_net_get16(e->data+7)==n->active_tag) anchor_finish(n,e);
        else {n->stats.rejected++;rx_failure(n);}
    }
}

void uwb_net_init(uwb_net_t *n,const uwb_net_port_t *port,uint8_t role,uint8_t id,uint16_t pan,uint16_t antenna_delay)
{
    uwb_net_init_profile(n,port,role,id,pan,antenna_delay,UWB_NET_PROFILE_6M8);
}

void uwb_net_init_profile(uwb_net_t *n,const uwb_net_port_t *port,uint8_t role,uint8_t id,
                          uint16_t pan,uint16_t antenna_delay,uint8_t profile_id)
{
    memset(n,0,sizeof(*n));n->port=*port;n->role=role;n->id=id;n->pan=pan;n->antenna_delay=antenna_delay;
    n->profile=uwb_net_profile(profile_id);
    if(!n->profile)return;
    n->enabled=(role==UWB_NET_TAG_ROLE && id<UWB_NET_TAGS) || (role==UWB_NET_ANCHOR_ROLE && id<UWB_NET_ANCHORS);
    if(!n->enabled) return;
    if(role==UWB_NET_ANCHOR_ROLE && id==0) begin_frame(n,1,add(now(n),uwb_net_us(10000)));
}

static void master_beacon(uwb_net_t *n,uint64_t current)
{
    static const uint32_t offsets[3]={2000,7000,12000};
    uint64_t target,marker;
    if(n->beacon_next>=3) return;
    target=add(n->epoch,uwb_net_us(offsets[n->beacon_next]));
    /* Stopping RX and programming the radio also consume this lead time.
     * Prepare early; the hardware marker remains at 2/7/12 ms. */
    if(uwb_net_difference(current,target)<-(int64_t)uwb_net_us(UWB_NET_BEACON_PREPARE_US)) return;
    n->beacon_next++;
    if(uwb_net_difference(target,current)<(int64_t)uwb_net_us(n->profile->tx_lead_us)) {
        n->stats.tx_late++;n->stats.beacon_skip++;return;
    }
    marker=uwb_net_tx_marker(target,n->antenna_delay);
    header(n,UWB_NET_BEACON,UWB_NET_BROADCAST,0,0);
    uwb_net_put40(n->tx+18,n->epoch);uwb_net_put40(n->tx+23,marker);
    uwb_net_put32(n->tx+28,UWB_NET_SUPERFRAME_US);uwb_net_put32(n->tx+32,UWB_NET_SYNC_US);
    uwb_net_put32(n->tx+36,n->profile->tag_us);uwb_net_put32(n->tx+40,n->profile->range_us);
    n->tx[44]=UWB_NET_TAGS;n->tx[45]=n->profile->attempts;
    uwb_net_put16(n->tx+46,n->profile->poll_us);n->tx[48]=n->profile->id;
    n->hard_end=add(marker,uwb_net_us(1000));
    tx(n,UWB_NET_BEACON_LEN,marker,UWB_NET_BEACON_TX);
}

static void tag_schedule(uwb_net_t *n,uint64_t current)
{
    uint64_t start,marker,end=add(tag_start(n,n->id),uwb_net_us(n->profile->tag_us));
    if(uwb_net_difference(current,end)>=0) {
        if(!n->batch_posted) {
            idle(n);if(n->pending)n->stats.batch_overrun++;
            n->completed=n->batch;n->pending=1;n->batch_posted=1;n->stats.batches++;
        }
        return;
    }
    if(n->attempt_next>n->profile->attempts) return;
    start=range_start(n,n->id,n->attempt_next);
    /* Preparation may run before the subslot; only the fixed marker goes on air. */
    if(uwb_net_difference(current,start)<-(int64_t)uwb_net_us(UWB_NET_POLL_PREPARE_US)) return;
    n->attempt=n->attempt_next++;n->active_sequence=++n->sequence;
    n->attempt_sequence[n->attempt-1]=n->active_sequence;
    n->resp_mask=0;memset(n->resp_rx,0,sizeof(n->resp_rx));
    marker=uwb_net_tx_marker(add(start,uwb_net_us(n->profile->poll_us)),n->antenna_delay);
    if(uwb_net_difference(marker,current)<(int64_t)uwb_net_us(n->profile->tx_lead_us)) {n->stats.missed_attempt++;return;}
    n->hard_end=add(start,uwb_net_us(n->profile->hard_stop_us));
    header(n,UWB_NET_POLL,UWB_NET_BROADCAST,n->attempt,n->active_sequence);
    n->tx[18]=n->sos;n->tx[19]=n->alarm;n->tx[20]=n->battery;memcpy(n->tx+21,n->user,10);
    tx(n,UWB_NET_POLL_LEN,marker,UWB_NET_TAG_POLL_TX);
}

void uwb_net_process(uwb_net_t *n)
{
    uwb_net_event_t e;
    uint64_t current;
    int64_t age;
    unsigned events=0;
    int listen;
    if(!n->enabled) return;
    while(events++<4 && n->port.event(n->port.context,&e)) handle_event(n,&e);
    current=now(n);age=uwb_net_difference(current,n->epoch);
    if(n->synced && age>=(int64_t)uwb_net_us(UWB_NET_SUPERFRAME_US)) {
        if(n->role==UWB_NET_ANCHOR_ROLE && n->id==0) {
            uint32_t skipped=(uint32_t)((uint64_t)age/uwb_net_us(UWB_NET_SUPERFRAME_US));
            begin_frame(n,n->frame+skipped,add(n->epoch,(uint64_t)skipped*uwb_net_us(UWB_NET_SUPERFRAME_US)));
        } else {n->synced=0;n->stats.sync_loss++;idle(n);}
        current=now(n);age=uwb_net_difference(current,n->epoch);
    }
    if(n->phase!=UWB_NET_IDLE) {
        if(uwb_net_difference(current,n->hard_end)>=0) {n->stats.deadline++;idle(n);}
        else if((n->phase==UWB_NET_TAG_RESP_RX || n->phase==UWB_NET_ANCHOR_FINAL_RX) &&
            uwb_net_difference(current,n->window_end)>=0) {
            n->stats.rx_timeout++;
            if(n->phase==UWB_NET_TAG_RESP_RX) tag_next_resp(n);else anchor_finish(n,0);
        }
        return;
    }
    if(n->synced) {
        if(n->role==UWB_NET_ANCHOR_ROLE && n->id==0) master_beacon(n,current);
        else if(n->role==UWB_NET_TAG_ROLE) tag_schedule(n,current);
    }
    if(n->phase!=UWB_NET_IDLE) return;
    if(!n->synced && n->have_epoch && n->role==UWB_NET_TAG_ROLE &&
        age>=(int64_t)uwb_net_us(UWB_NET_SUPERFRAME_US+UWB_NET_SYNC_US+(uint32_t)(n->id+1U)*n->profile->tag_us)) {
        n->epoch=add(n->epoch,uwb_net_us(UWB_NET_SUPERFRAME_US));n->frame++;
        if(n->pending)n->stats.batch_overrun++;
        memset(&n->completed,0,sizeof(n->completed));n->completed.frame=n->frame;n->completed.tag=n->id;
        n->pending=1;n->stats.batches++;
        age=uwb_net_difference(current,n->epoch);
    }
    listen=!n->synced || age<0 || age<(int64_t)uwb_net_us(UWB_NET_SYNC_US) ||
        age>=(int64_t)uwb_net_us(UWB_NET_SUPERFRAME_US-2000);
    if(n->role==UWB_NET_ANCHOR_ROLE && n->synced &&
        age<(int64_t)uwb_net_us(UWB_NET_SYNC_US+UWB_NET_TAGS*n->profile->tag_us)) listen=1;
    if(listen && !n->listening) {
        if(n->port.receive(n->port.context,0,0)) n->listening=1;else n->stats.rx_late++;
    } else if(!listen && n->listening) stop(n);
}

int uwb_net_take_batch(uwb_net_t *n,uwb_net_batch_t *batch)
{
    if(!n->pending) return 0;
    *batch=n->completed;n->pending=0;return 1;
}

int uwb_net_background_allowed(const uwb_net_t *n)
{
    int64_t age;
    uint32_t start_us;
    if(n->phase!=UWB_NET_IDLE) return 0;
    if(!n->synced) return 1;
    age=uwb_net_difference(n->port.now(n->port.context),n->epoch);
    if(n->role==UWB_NET_TAG_ROLE) {
        start_us=UWB_NET_SYNC_US+(uint32_t)n->id*n->profile->tag_us;
        /* The 12 ms profile leaves only 20 ms after T19. Permit commands and
         * draining last cycle's output before this tag's slot as well; retain
         * a 20 ms command guard plus the radio preparation time. */
        if(n->profile->background_guard_us<20000U &&
            start_us>UWB_NET_POLL_PREPARE_US+UWB_NET_COMMAND_GUARD_US &&
            age>=(int64_t)uwb_net_us(UWB_NET_SYNC_US) &&
            age<(int64_t)uwb_net_us(start_us-UWB_NET_POLL_PREPARE_US-UWB_NET_COMMAND_GUARD_US))return 1;
        return n->batch_posted &&
            age<(int64_t)uwb_net_us(UWB_NET_SUPERFRAME_US-n->profile->background_guard_us);
    }
    return age>=(int64_t)uwb_net_us(UWB_NET_SYNC_US+UWB_NET_TAGS*n->profile->tag_us) &&
        age<(int64_t)uwb_net_us(UWB_NET_SUPERFRAME_US-n->profile->background_guard_us);
}
