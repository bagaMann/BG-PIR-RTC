#!/usr/bin/env python3
"""Run actual lighting controller across offline/rejoin, dark transitions and long idle."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT=Path(__file__).resolve().parents[1]
STUB=r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;typedef uint16_t u16;typedef uint32_t u32;
typedef u8 status_t;typedef u8 nv_sts_t;typedef u8 extAddr_t[8];
#define APS_BINDING_TABLE_NUM 16
#define APS_LONG_DSTADDR_WITHEP 3
#define APS_SHORT_GROUPADDR_NOEP 1
#define APS_TX_OPT_ACK_TX 4
#define ZCL_CLUSTER_GEN_LEVEL_CONTROL 8
#define ZCL_CLUSTER_GEN_ON_OFF 6
#define ZCL_CLUSTER_GEN_SCENES 5
#define ZCL_CMD_LEVEL_MOVE_TO_LEVEL_WITH_ON_OFF 4
#define ZCL_CMD_ONOFF_ON 1
#define ZCL_CMD_ONOFF_OFF 0
#define ZCL_CMD_SCENE_RECALL_SCENE 5
#define ZCL_FRAME_CLIENT_SERVER_DIR 0
#define MANUFACTURER_CODE_NONE 0xffff
#define ZCL_SEQ_NUM 0
#define ZCL_STA_SUCCESS 0
#define HA_PROFILE_ID 0x0104
#define NV_MODULE_APP 1
#define NV_SUCC 0
#define TRUE true
#define LO_UINT16(a) ((u8)(a))
#define HI_UINT16(a) ((u8)((a)>>8))
#define TL_SETSTRUCTCONTENT(s,v) memset(&(s),v,sizeof(s))
typedef struct{u8 extAddr[8];u8 dstEp;}aps_binding_extaddr_t;
typedef struct{u16 clusterId;u8 srcEp,dstAddrMode;union{u16 groupAddr;aps_binding_extaddr_t dstExtAddrInfo;};u8 used;}aps_binding_entry_t;
typedef struct{u16 profileId;u8 dstAddrMode,dstEp;union{u8 extAddr[8];u16 shortAddr;}dstAddr;u8 txOptions;}epInfo_t;
static aps_binding_entry_t bindings[16];
static u32 now_ms;static unsigned sent;static bool fail_queue, test_joined=true;
static u16 sent_cluster;static u8 sent_command,sent_payload[3];
u8 bg_occupancy;
static u32 clock_time(void){return now_ms*16000u;}
static bool clock_time_exceed(u32 old,u32 us){return clock_time()-old>us*16u;}
u32 bg_clock_ms(u32 tick){(void)tick;return now_ms;}
static bool zb_isDeviceJoinedNwk(void){return test_joined;}
static const aps_binding_entry_t *aps_bindingTblEntryGet(void){return bindings;}
static status_t zcl_sendCmd(u8 src,epInfo_t *dst,u16 cluster,u8 command,bool specific,u8 direction,bool dis,u16 manufacturer,u8 seq,u16 length,u8 *payload){
    assert(src==3&&dst->profileId==0x0104&&specific&&direction==0&&dis&&manufacturer==0xffff&&seq==0);
    assert(dst->dstAddrMode==APS_SHORT_GROUPADDR_NOEP||dst->dstEp==2);
    assert(length==0||length==3);++sent;sent_cluster=cluster;sent_command=command;
    if(length)memcpy(sent_payload,payload,length);
    return fail_queue?0x89:0;
}
static nv_sts_t nv_flashReadNew(int a,int b,int c,int len,u8 *data){(void)a;(void)b;(void)c;(void)len;(void)data;return 1;}
static nv_sts_t nv_flashWriteNew(int a,int b,int c,int len,u8 *data){(void)a;(void)b;(void)c;(void)len;(void)data;return 0;}
'''
TEST=r'''
static bool raw_pin, network_active, app_awake, stable_button, last_button;
static bool commissioning_ready;static u16 identify_time,illuminance_lux=10;
static bool illuminance_sample_ready;u8 bg_pir_pin;static int led=1;
#define LED_PIN 4
#define BG_PARENT_POLL_MS 5000
#define OTA_QUERY_SECONDS 21600
void bg_pir_poll(void){bg_pir_pin=raw_pin;bg_occupancy=raw_pin;}
static void sensors_poll(bool changed){illuminance_sample_ready=changed;}
static void poll_button(void){}
static void gpio_write(int pin,int value){assert(pin==LED_PIN);led=value;}
static bool bdb_isIdle(void){return true;}
void bg_log_poll(void){}
void rtc_poll(bool joined){(void)joined;}
static void zb_setPollRate(u32 ms){assert(ms==5000);}
static void ota_queryStart(u32 seconds){assert(seconds==21600);}
static void bind(u16 cluster,bool group){
    memset(bindings,0,sizeof(bindings));bindings[0].used=1;bindings[0].srcEp=3;
    bindings[0].clusterId=cluster;bindings[0].dstAddrMode=group?1:3;
    if(group)bindings[0].groupAddr=123;
    else{bindings[0].dstExtAddrInfo.extAddr[0]=42;bindings[0].dstExtAddrInfo.dstEp=2;}
}
static void poll(bool edge,bool joined,bool sample,u16 lux){test_joined=joined;bg_light_poll(edge,joined,sample,lux);}
int main(int argc,char **argv){
    assert(argc==2);bg_light_load_config();bg_light_save_config();
    bind(6,false);
    bg_light_config.level_occupied=180;bg_light_config.level_unoccupied=20;
    if(!strcmp(argv[1],"app_wake")){
        app_poll();now_ms=12*3600*1000u;raw_pin=true;test_joined=false;app_poll();
        assert(!sent&&led==0&&app_awake); /* LED follows the first physical edge even offline */
        now_ms+=200;app_poll();assert(led==1&&!app_awake);
        test_joined=true;app_poll();assert(sent==1&&sent_command==1&&led==0&&app_awake);
        now_ms+=121;app_poll();assert(led==1&&!app_awake&&!bg_light_busy());
    }else if(!strcmp(argv[1],"offline")){
        poll(false,true,true,10);now_ms=12*3600*1000u; /* idle across many 32-bit CPU clock wraps */
        bg_occupancy=1;poll(true,false,true,10);assert(!sent);
        now_ms+=50;poll(false,true,false,10);
        assert(sent==1&&sent_cluster==6&&sent_command==1); /* first edge must survive rejoin */
        poll(false,true,false,10);assert(sent==1); /* never replay twice */
    }else if(!strcmp(argv[1],"dark_edge")){
        bg_lux_config.enabled=1;bg_lux_config.min_lux=30;bg_lux_config.max_lux=200;
        poll(false,true,true,100);now_ms=12*3600*1000u;
        bg_occupancy=1;poll(true,true,true,10);
        assert(sent==1&&sent_cluster==6&&sent_command==1); /* unlock must not eat the PIR edge */
        poll(false,true,true,10);assert(sent==1); /* no unoccupied target while occupied */
    }else if(!strcmp(argv[1],"cancel")){
        bg_occupancy=1;poll(true,false,true,10);bg_occupancy=0;poll(true,false,true,10);
        poll(false,true,false,10);assert(sent==1&&sent_command==0); /* latest state replaces stale ON */
    }else if(!strcmp(argv[1],"disabled")){
        bg_occupancy=1;poll(true,false,true,10);bg_lux_config.occupancy_control=0;
        poll(false,true,false,10);assert(!sent);
        bg_lux_config.occupancy_control=1;poll(false,true,false,10);assert(!sent);
    }else if(!strcmp(argv[1],"blocked")){
        bg_lux_config.enabled=1;bg_lux_config.min_lux=30;bg_lux_config.max_lux=200;bg_lux_config.delay_seconds=0;
        poll(false,true,true,300);unsigned before=sent;bg_occupancy=1;poll(true,true,true,300);assert(sent==before);
    }else if(!strcmp(argv[1],"scene")){
        bind(5,true);bg_scene_config.on=1;bg_occupancy=1;poll(true,false,true,10);
        poll(false,true,false,10);assert(sent==1&&sent_command==5&&sent_payload[0]==123&&sent_payload[1]==0&&sent_payload[2]==bg_scene_config.occupied);
        assert(bg_light_busy());now_ms+=401;poll(false,true,false,10);assert(sent==2&&!bg_light_busy());
    }else if(!strcmp(argv[1],"retry")){
        bg_occupancy=1;fail_queue=true;poll(true,true,true,10);assert(sent==1&&bg_light_busy());
        now_ms+=81;fail_queue=false;poll(false,true,false,10);assert(sent==2&&!bg_light_busy());
    }else if(!strcmp(argv[1],"level")){
        bind(8,false);bg_occupancy=1;poll(true,true,true,10);
        assert(sent==1&&sent_command==4&&sent_payload[0]==180&&sent_payload[1]==30);
    }else if(!strcmp(argv[1],"unoccupied_unlock")){
        bind(8,false);bg_lux_config.enabled=1;bg_lux_config.min_lux=30;bg_lux_config.max_lux=200;
        poll(false,true,true,10);assert(sent==1&&sent_payload[0]==20);
    }else assert(false);
    unsigned before_stats=sent;bg_light_log_stats();assert(sent==before_stats);
}
'''
def main():
    source=Path(sys.argv[1]) if len(sys.argv)>1 else ROOT/'src/light.c'
    with tempfile.TemporaryDirectory() as d:
        d=Path(d);(d/'zb_common.h').write_text(STUB);(d/'zcl_include.h').write_text('')
        main_source=(ROOT/'src/main.c').read_text()
        app_poll=main_source[main_source.index('static void app_poll(void)'):main_source.index('/* This SDK frees parsed')]
        at=TEST.index('static void bind(')
        code=source.read_text()
        if 'void bg_light_log_stats(void)' not in code:
            code+='\nvoid bg_light_log_stats(void) {}\n'
        (d/'test.c').write_text(code+TEST[:at]+app_poll+TEST[at:])
        subprocess.run(['cc','-std=gnu99','-fpack-struct','-Wall','-Wextra','-Werror','-Wno-unused-function',f'-I{d}',f'-I{ROOT/"src/include"}',str(d/'test.c'),'-o',str(d/'test')],check=True)
        cases=('app_wake','offline','dark_edge','cancel','disabled','blocked','scene','retry','level','unoccupied_unlock')
        for case in ([sys.argv[2]] if len(sys.argv)>2 else cases):
            p=subprocess.run([str(d/'test'),case],capture_output=True,text=True)
            if p.returncode:raise RuntimeError(f'{case}: {p.stdout}\n{p.stderr}')
    print('PASS lighting: overnight idle, offline first edge/rejoin, dark unlock with motion, stale event cancellation, control/lux gates, scenes, level and retries')
if __name__=='__main__':main()
