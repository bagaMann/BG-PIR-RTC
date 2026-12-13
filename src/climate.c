/* Adapted from the measurement, switch actions and thermostat logic in
 * slacky1965/ts0201_tz3000_zed (Apache-2.0). The two logical channels
 * share a sample. Their independent outputs are combined per destination. */
#include "zb_common.h"
#include "zcl_include.h"
#include "bdb.h"
#include "bg_pir.h"
#include "climate.h"

#define T_CL 0x0402
#define H_CL 0x0405
#define SWITCH_CL 7
#define NV_TH 0x74
#define UNKNOWN 2
#define NUM(a) (sizeof(a)/sizeof((a)[0]))
#define RO ACCESS_CONTROL_READ
#define RR (RO | ACCESS_CONTROL_REPORTABLE)
#define RWR (RR | ACCESS_CONTROL_WRITE)
#define A(id,type,access,field) {id,ZCL_DATA_TYPE_##type,access,(u8 *)&(field)}

typedef struct {
    s16 low, high, offset;
    u8 enable, inverse, scenes, on_scene, off_scene;
} channel_t;
typedef struct {
    channel_t ch[2];
    u16 interval;
    u8 repeat;
} config_t;

static config_t cfg = {
    {{-4000,12500,0,0,0,0,4,5},{0,10000,0,0,0,0,6,7}}, 10, 0
};
static config_t saved;
static u16 revision=1;
static u8 switch_type;
static s16 t_min=-4000, t_max=12500, t=-32768, raw_t;
static u16 h_min=0, h_max=10000, h=0xffff, raw_h;
static bool valid, converting, sampled, online, refresh;
static u32 last_start, errors, samples;
static u8 request[2] = {UNKNOWN, UNKNOWN};
static s16 at_change[2];

static const zclAttrInfo_t temperature[] = {
    A(0,INT16,RR,t), A(1,INT16,RO,t_min), A(2,INT16,RO,t_max),
    A(0xf000,UINT16,RWR,cfg.interval), A(0xf001,INT16,RWR,cfg.ch[0].offset),
    A(0xf002,BOOLEAN,RWR,cfg.ch[0].enable), A(0xf003,INT16,RWR,cfg.ch[0].low),
    A(0xf004,INT16,RWR,cfg.ch[0].high), A(0xf009,BOOLEAN,RWR,cfg.repeat),
    A(0xf010,BOOLEAN,RWR,cfg.ch[0].scenes), A(0xf011,UINT8,RWR,cfg.ch[0].on_scene),
    A(0xf012,UINT8,RWR,cfg.ch[0].off_scene), A(0xfffd,UINT16,RO,revision)
};
static const zclAttrInfo_t humidity[] = {
    A(0,UINT16,RR,h), A(1,UINT16,RO,h_min), A(2,UINT16,RO,h_max),
    A(0xf005,INT16,RWR,cfg.ch[1].offset), A(0xf006,BOOLEAN,RWR,cfg.ch[1].enable),
    A(0xf007,INT16,RWR,cfg.ch[1].low), A(0xf008,INT16,RWR,cfg.ch[1].high),
    A(0xf013,BOOLEAN,RWR,cfg.ch[1].scenes), A(0xf014,UINT8,RWR,cfg.ch[1].on_scene),
    A(0xf015,UINT8,RWR,cfg.ch[1].off_scene), A(0xfffd,UINT16,RO,revision)
};
#define SWITCH_TABLE(name,i) static const zclAttrInfo_t name[] = { \
    A(0,ENUM8,RO,switch_type), A(0x10,ENUM8,RWR,cfg.ch[i].inverse), A(0xfffd,UINT16,RO,revision) }
SWITCH_TABLE(temp_cfg,0);
SWITCH_TABLE(hum_cfg,1);

static status_t unsupported(zclIncoming_t *msg)
{
    (void)msg;
    return ZCL_STA_UNSUP_CLUSTER_COMMAND;
}

void rtc_register(void)
{
#define REG(ep,c,a) zcl_registerCluster(ep,c,MANUFACTURER_CODE_NONE,NUM(a),a,unsupported,NULL)
    REG(CLIMATE_EP,T_CL,temperature);
    REG(CLIMATE_EP,H_CL,humidity);
    REG(CLIMATE_EP,SWITCH_CL,temp_cfg);
    REG(HUM_CONFIG_EP,SWITCH_CL,hum_cfg);
#undef REG
}

static bool good(const config_t *c, bool pairs)
{
    if (c->interval < 5 || c->interval > 600 || c->repeat > 1) return false;
    for (u8 i=0; i<2; ++i) {
        const channel_t *p=&c->ch[i];
        s16 min=i?0:-4000, max=i?10000:12500, limit=i?1000:500;
        if (p->low < min || p->low >= max || p->high <= min || p->high > max ||
            (pairs && p->low >= p->high) || p->offset < -limit || p->offset > limit ||
            p->enable > 1 || p->inverse > 1 || p->scenes > 1) return false;
    }
    return true;
}

/* Validate before SDK mutation. For Write Undivided test the final pair. */
bool rtc_check_write(u8 ep, u16 cl, zclWriteRec_t *rec, u8 count, bool pairs)
{
    if (ep != CLIMATE_EP && ep != HUM_CONFIG_EP) return true;
    config_t next = cfg;
    for (u8 j=0; j<count; ++j) {
        const zclAttrInfo_t *a = zcl_findAttribute(ep,cl,rec[j].attrID);
        if (!a || !(a->access & ACCESS_CONTROL_WRITE) || a->type != rec[j].dataType)
            return false;
        u32 offset = (u32)(a->data - (u8 *)&cfg);
        u8 len = (a->type==ZCL_DATA_TYPE_INT16 || a->type==ZCL_DATA_TYPE_UINT16) ? 2 : 1;
        if (offset > sizeof(cfg)-len) return false;
        memcpy((u8 *)&next + offset, rec[j].attrData, len);
    }
    return good(&next,pairs);
}

static u16 bound_period(u16 cl)
{
    const reportCfgInfo_t *r=zcl_reportCfgInfoEntryFind(CLIMATE_EP,cl,0);
    if (!r || !r->used || r->maxInterval==0xffff || !zb_bindingTblSearched(cl,CLIMATE_EP))
        return 0;
    u16 seconds=r->minInterval?r->minInterval:r->maxInterval;
    return seconds;
}

static u32 period(void)
{
    u16 a=bound_period(T_CL), b=bound_period(H_CL);
    u16 seconds=(!a || (b && b<a)) ? b : a;
    return 1000u*(seconds && seconds<=600 ? seconds : cfg.interval);
}

void rtc_refresh(void)
{
    refresh=true;
    if (!converting) sampled=false;
}

static void evaluate(void)
{
    s32 tv=(s32)raw_t+cfg.ch[0].offset, hv=(s32)raw_h+cfg.ch[1].offset;
    t=tv<t_min?t_min:(tv>t_max?t_max:tv);
    h=hv<0?0:(hv>10000?10000:hv);
    for (u8 i=0; i<2; ++i) {
        channel_t *c=&cfg.ch[i];
        s16 v=i?(s16)h:t;
        u8 before=request[i];
        if (!c->enable) request[i]=UNKNOWN;
        else if (v<=c->low) request[i]=!c->inverse;
        else if (v>=c->high) request[i]=c->inverse;
        else if (before==UNKNOWN) request[i]=1; /* slacky initial in-band policy */
        if (request[i]!=before) at_change[i]=v;
    }
    printf("[TH] t100=%d h100=%d request=%d/%d period_ms=%d\r\n", t,h,request[0],request[1],(int)period());
}

typedef struct {
    u32 sent;
    s16 previous;
    bool started;
} report_state_t;
static report_state_t reports[2];

static u32 report_wait(u8 i, u32 now)
{
    const u16 cl=i?H_CL:T_CL;
    const reportCfgInfo_t *r=zcl_reportCfgInfoEntryFind(CLIMATE_EP,cl,0);
    report_state_t *s=&reports[i];
    if (!r || !r->used || r->maxInterval==0xffff || !zb_bindingTblSearched(cl,CLIMATE_EP)) {
        s->started=false;
        return 60000;
    }
    if (!valid || !online) return 60000;
    if (!s->started) return 0;
    u32 elapsed=now-s->sent;
    s32 delta=(i?(s16)h:t)-s->previous;
    if (delta<0) delta=-delta;
    u16 change=BUILD_U16(r->reportableChange[0],r->reportableChange[1]);
    u32 limit=r->maxInterval ? 1000u*r->maxInterval : 0xffffffffu;
    if (delta && delta>=change && 1000u*r->minInterval<limit) limit=1000u*r->minInterval;
    return elapsed>=limit ? 0 : limit-elapsed;
}

static u32 retry_report[2];
static bool delayed(u32 now, u32 due) {return due && (s32)(now-due)<0;}
static void send_report(u8 i, u32 now)
{
    if (delayed(now,retry_report[i]) || report_wait(i,now)) return;
    epInfo_t dst;
    TL_SETSTRUCTCONTENT(dst,0);
    dst.profileId=HA_PROFILE_ID;
    dst.dstAddrMode=APS_DSTADDR_EP_NOTPRESETNT;
    status_t st=zcl_sendReportCmd(CLIMATE_EP,&dst,TRUE,ZCL_FRAME_SERVER_CLIENT_DIR,
                i?H_CL:T_CL,0,i?ZCL_DATA_TYPE_UINT16:ZCL_DATA_TYPE_INT16,i?(u8 *)&h:(u8 *)&t);
    printf("[TH_REP] ep=2 cl=%04x value=%d st=%02x\r\n",i?H_CL:T_CL,i?(s16)h:t,st);
    retry_report[i]=st?now+1000:0;
    if (!st) reports[i]=(report_state_t){now,i?(s16)h:t,true};
}

void rtc_start(void)
{
    config_t nv;
    if (nv_flashReadNew(1,NV_MODULE_APP,NV_TH,sizeof(nv),(u8 *)&nv)==NV_SUCC && good(&nv,true))
        cfg=nv;
    saved=cfg;
    u16 change=10;
    bdb_defaultReportingCfg(CLIMATE_EP,HA_PROFILE_ID,T_CL,0,10,3600,(u8 *)&change);
    bdb_defaultReportingCfg(CLIMATE_EP,HA_PROFILE_ID,H_CL,0,10,3600,(u8 *)&change);
}

void rtc_written(void)
{
    if (!memcmp(&cfg,&saved,sizeof(cfg))) return;
    for (u8 i=0;i<2;++i) {
        channel_t *a=&cfg.ch[i], *b=&saved.ch[i];
        if (a->enable!=b->enable || a->inverse!=b->inverse || a->low!=b->low || a->high!=b->high)
            request[i]=UNKNOWN;
    }
    if (valid) evaluate();
    if (nv_flashWriteNew(1,NV_MODULE_APP,NV_TH,sizeof(cfg),(u8 *)&cfg)==NV_SUCC)
        saved=cfg;
    else printf("[TH] config save failed\r\n");
}

#include "control.inc"

void rtc_poll(bool joined)
{
    u32 now=bg_clock_ms(clock_time());
    if (!joined) {
        refresh=false;
        reports[0].started=reports[1].started=false;
        forget_routes();
    } else online=true;
    if (!converting && (!sampled || now-last_start>=period())) {
        last_start=now;
        sampled=true;
        converting=wht_trigger();
        if (!converting) {valid=false; ++errors;}
    } else if (converting && now-last_start>=100) {
        converting=false;
        valid=wht_read(&raw_t,&raw_h);
        if (valid) {++samples; evaluate();}
        else {++errors; printf("[TH] read failed, check CRC/bus\r\n");}
    }
    if (!valid) {
        t=-32768;
        h=0xffff;
    }
    if (online && bdb_isIdle()) {
        route_commands(now);
        if (valid && refresh && !converting) {
            reports[0].started=reports[1].started=false;
            refresh=false;
        }
        if (valid && (!refresh || !converting)) {send_report(0,now); send_report(1,now);}
    }
}

u32 rtc_sleep_ms(void)
{
    u32 now=bg_clock_ms(clock_time());
    u32 due=converting?100:period();
    u32 wait=now-last_start>=due?0:due-(now-last_start);
    if (online) {
        for (u8 i=0; i<2 && !(refresh && converting); ++i) {
            u32 r=delayed(now,retry_report[i])?retry_report[i]-now:report_wait(i,now);
            if (r<wait) wait=r;
        }
        if (next_route && (s32)(next_route-now)<=0) return 0;
        if (next_route && next_route-now<wait) wait=next_route-now;
    }
    return wait;
}

void rtc_stats(void)
{
    board_stats();
    printf("[THSTAT] valid=%d samples=%d errors=%d t100=%d h100=%d interval=%d repeat=%d\r\n",
           valid,(int)samples,(int)errors,t,h,cfg.interval,cfg.repeat);
    for (u8 i=0; i<2; ++i) {
        const channel_t *c=&cfg.ch[i];
        printf("[THCFG] ep=%d enable=%d mode=%d low=%d high=%d offset=%d scenes=%d on=%d off=%d req=%d\r\n",
               TEMP_EP+i,c->enable,c->inverse,c->low,c->high,c->offset,c->scenes,c->on_scene,c->off_scene,request[i]);
    }
}
