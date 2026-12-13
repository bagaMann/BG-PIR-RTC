"""Compile the real climate + route engine using deterministic ZCL and I2C callbacks."""
from pathlib import Path
import tempfile
import subprocess
from test_light_wake import STUB, ROOT

extra = r'''
typedef int16_t s16;
typedef int32_t s32;
typedef struct { u8 used; u16 minInterval,maxInterval; u8 reportableChange[2]; } reportCfgInfo_t;
typedef struct { u16 id; u8 type, access; u8 *data; } zclAttrInfo_t;
typedef struct { u16 attrID; u8 dataType; u8 *attrData; } zclWriteRec_t;
typedef int zclIncoming_t;
#define ZCL_STA_UNSUP_CLUSTER_COMMAND 129
#define ZCL_DATA_TYPE_INT16 0x29
#define ZCL_DATA_TYPE_UINT16 0x21
#define ZCL_DATA_TYPE_UINT8 0x20
#define ZCL_DATA_TYPE_BOOLEAN 0x10
#define ZCL_DATA_TYPE_ENUM8 0x30
#define ACCESS_CONTROL_WRITE 2
#define ACCESS_CONTROL_READ 1
#define ACCESS_CONTROL_REPORTABLE 4
#define BUILD_U16(a,b) ((u16)(a)|((u16)(b)<<8))
#define APS_DSTADDR_EP_NOTPRESETNT 0
#define ZCL_FRAME_SERVER_CLIENT_DIR 1
static reportCfgInfo_t rc[2]={{1,10,3600,{10,0}},{1,10,3600,{10,0}}};
static bool bound[2]={true,true}, bus_ok=true;
static unsigned rcount[2], hits[256][2], last_source;
static s16 input_t=1800;
static u16 input_h=3500;
static bool bdb_isIdle(void){return true;}
static bool zb_bindingTblSearched(u16 cl,u8 ep){assert(ep==2);return bound[cl==0x405];}
static const reportCfgInfo_t *zcl_reportCfgInfoEntryFind(u8 ep,u16 cl,u16 id){
    assert(ep==2 && (cl==0x402 || cl==0x405) && !id);
    return &rc[cl==0x405];
}
static status_t zcl_sendReportCmd(u8 ep,epInfo_t *dst,bool dis,u8 dir,u16 cl,u16 id,u8 type,u8 *data){
    assert(ep==2 && !dst->dstAddrMode && dis && dir && !id && data && type==(cl==0x402?0x29:0x21));
    ++rcount[cl==0x405]; return 0;
}
static const zclAttrInfo_t *zcl_findAttribute(u8 ep,u16 cl,u16 id);
#define zcl_registerCluster(ep,cl,m,n,a,cb,r) ((void)0)
#define bdb_defaultReportingCfg(ep,p,cl,id,min,max,delta) assert(ep==2&&min==10&&max==3600&&*(delta)==10)
void board_stats(void){}
bool wht_trigger(void){return bus_ok;}
bool wht_read(s16 *tv,u16 *hv){*tv=input_t;*hv=input_h;return bus_ok;}
'''
test = r'''
#include "climate.c"
static const zclAttrInfo_t *zcl_findAttribute(u8 ep,u16 cl,u16 id) {
    if(ep!=2 || cl!=T_CL) return NULL;
    for(u8 i=0;i<NUM(temperature);i++) if(temperature[i].id==id)return &temperature[i];
    return NULL;
}
static void group(u8 i,u8 ep,u16 cl,u16 id){
    bindings[i]=(aps_binding_entry_t){.used=1,.srcEp=ep,.clusterId=cl,.dstAddrMode=1,.groupAddr=id};
}
static void step(u32 ms){now_ms+=ms;rtc_poll(true);}
static void resample(void){sampled=false;step(0);step(100);}
static void init(void){
    rtc_register();rtc_start();cfg.ch[0]=(channel_t){2000,2200,0,1,0,0,4,5};
    cfg.ch[1]=(channel_t){4000,5000,0,1,0,0,6,7};rtc_written();
}
int main(int argc,char **argv){
    assert(argc==2);init();int which=atoi(argv[1]);
    switch(which){
    case 1:
        group(0,4,6,10);group(1,5,6,20);group(2,4,6,30);group(3,5,6,30);
        resample();assert(hits[10][1]==1 && hits[20][1]==1 && hits[30][1]==1);
        input_t=2300;resample();assert(hits[10][0]==1 && !hits[30][0]);
        input_h=5500;resample();assert(hits[20][0]==1 && hits[30][0]==1);
        break;
    case 2:
        cfg.repeat=1;group(0,4,6,10);group(1,5,6,10);
        resample();step(400);input_h=5500;resample();step(60000);
        assert(!hits[10][0]&&hits[10][1]==3);break;
    case 3:
        group(0,4,5,0xab34);group(1,5,5,0x1256);group(2,4,6,4);group(3,3,5,0x6666);
        cfg.ch[0].scenes=cfg.ch[1].scenes=1;
        resample();assert(sent==2&&sent_cluster==5&&sent_command==5&&last_source==5);
        assert(sent_payload[0]==0x56&&sent_payload[1]==0x12&&sent_payload[2]==6);
        input_t=2300;resample();assert(last_source==4&&sent_payload[2]==5);
        step(400);assert(sent==5);step(1);assert(sent==5);
        break;
    case 4:
        group(0,4,6,10);group(1,5,6,20);bus_ok=false;resample();assert(!sent&&!rcount[0]);
        bus_ok=true;resample();assert(sent==2);bus_ok=false;resample();step(61000);assert(sent==2);
        break;
    case 5:
        cfg.ch[0].inverse=cfg.ch[1].inverse=1;resample();
        assert(!request[0]&&!request[1]);input_h=5000;input_t=2200;resample();
        assert(request[0]&&request[1]);input_h=4500;input_t=2100;resample();
        assert(request[0]&&request[1]);input_h=4000;input_t=2000;resample();
        assert(!request[0]&&!request[1]);break;
    case 6:
        bound[1]=false;rc[0].minInterval=60;assert(period()==60000);
        bound[1]=true;assert(period()==10000);step(0);assert(rtc_sleep_ms()==100);
        step(100);assert(rcount[0]==1&&rcount[1]==1);input_t+=10;input_h+=10;
        step(9900);step(100);assert(rcount[0]==1&&rcount[1]==2);
        step(50000);assert(rcount[0]==2);rc[1].maxInterval=0xffff;assert(period()==60000);
        step(3600000);assert(rcount[0]==3&&rcount[1]==2);break;
    case 7: {
        u8 lo[2]={0x60,9},hi[2]={0xc4,9};
        zclWriteRec_t pair[]={{0xf003,0x29,lo},{0xf004,0x29,hi}};
        assert(!rtc_check_write(2,T_CL,pair,1,true));
        assert(rtc_check_write(2,T_CL,pair,2,true));
        assert(rtc_check_write(2,T_CL,pair,2,false));
        cfg.interval=601;assert(!good(&cfg,true));break;}
    case 8:
        group(0,4,5,5);group(1,5,5,5);cfg.ch[0].scenes=cfg.ch[1].scenes=1;
        resample();assert(!sent);cfg.ch[1].on_scene=4;cfg.ch[1].off_scene=5;
        step(0);assert(sent==1&&sent_payload[2]==4);break;
    case 9:
        group(0,4,6,10);fail_queue=true;resample();assert(sent==1);
        fail_queue=false;step(80);assert(sent==2);step(400);assert(sent==3);
        cfg.ch[0].enable=0;rtc_written();step(0);assert(hits[10][0]==1);break;
    case 10:
        group(0,4,6,10);group(1,5,6,10);
        for(int i=0;i<2;++i){
            bindings[i].dstAddrMode=3;bindings[i].dstExtAddrInfo.dstEp=2;
            bindings[i].dstExtAddrInfo.extAddr[0]=10;
        }
        resample();step(500);assert(sent==1);
        rtc_poll(false);step(1);assert(sent==2);break;
    case 11:
        resample();assert(rcount[0]==1 && rcount[1]==1);
        rtc_refresh();step(0);assert(rcount[0]==1 && rcount[1]==1);
        step(100);assert(rcount[0]==2 && rcount[1]==2);
        rc[0].minInterval=900;rc[1].minInterval=60;assert(period()==60000);
        break;
    default:assert(0);
    }
    rtc_stats();
}
'''
with tempfile.TemporaryDirectory() as d:
    d=Path(d)
    s=STUB.replace('#include <stdio.h>','#include <stdio.h>\n#include <stdlib.h>')
    s=s.replace('static status_t zcl_sendCmd',extra+'\nstatic status_t zcl_sendCmd')
    s=s.replace('assert(src==3&&','assert((src==4||src==5)&&')
    s=s.replace('++sent;', '''++sent;last_source=src;
    if(cluster==5){assert(command==5&&length==3&&dst->dstAddrMode==1);
        assert(BUILD_U16(payload[0],payload[1])==dst->dstAddr.shortAddr);}
    else if(dst->dstAddrMode==1)++hits[dst->dstAddr.shortAddr][command];
    else {assert(dst->txOptions==APS_TX_OPT_ACK_TX);}''')
    for f in ('bdb.h','zcl_include.h'): (d/f).write_text('')
    (d/'zb_common.h').write_text(s)
    (d/'test.c').write_text(test)
    subprocess.run(['cc','-std=c11','-fpack-struct','-Wall','-Werror','-Wno-unused-function','-Wno-unused-const-variable',
                    '-fsanitize=undefined',f'-I{d}',f'-I{ROOT/"src"}',f'-I{ROOT/"src/include"}',str(d/'test.c'),'-o',str(d/'test')],check=True)
    for case in range(1,12):
        subprocess.run([str(d/'test'),str(case)],check=True,stdout=subprocess.DEVNULL)
print('PASS climate: separate, common and mixed routes, scenes, timers, errors, hysteresis, reporting, NV validation, retries and rejoin')
