#!/usr/bin/env python3
"""Exercise actual firmware send/schedule/ADC code against deterministic SDK stubs."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUB = r'''
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t s32;
typedef u8 status_t; typedef u8 nv_sts_t; typedef u8 extAddr_t[8];
#define APS_BINDING_TABLE_NUM 16
#define APS_LONG_DSTADDR_WITHEP 3
#define APS_SHORT_GROUPADDR_NOEP 1
#define APS_TX_OPT_ACK_TX 4
#define ZCL_CLUSTER_MS_OCCUPANCY_SENSING 0x0406
#define ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT 0x0400
#define ZCL_CLUSTER_GEN_POWER_CFG 1
#define ZCL_CLUSTER_GEN_ON_OFF 6
#define ZCL_CLUSTER_GEN_LEVEL_CONTROL 8
#define ZCL_ATTRID_OCCUPANCY 0
#define ZCL_ATTRID_MEASURED_VALUE 0
#define ZCL_DATA_TYPE_BITMAP8 0x18
#define ZCL_DATA_TYPE_UINT16 0x21
#define ZCL_STA_SUCCESS 0
#define ZCL_FRAME_SERVER_CLIENT_DIR 1
#define HA_PROFILE_ID 0x0104
#define TRUE true
#define GPIO_PB6 1
#define GPIO_PB5 4
#define VOLTAGE_DETECT_ADC_PIN 5
#define DRV_ADC_BASE_MODE 0
#define DRV_ADC_VBAT_MODE 1
#define PM_PIN_PULLUP_10K 1
#define PM_PIN_UP_DOWN_FLOAT 0
#define PIR_PIN 14
#define CLOCK_16M_SYS_TIMER_CLK_1US 16
#define NV_MODULE_APP 1
#define NV_SUCC 0
#define TL_SETSTRUCTCONTENT(s,v) memset(&(s),v,sizeof(s))
#define BUILD_U16(a,b) ((u16)(a)|((u16)(b)<<8))
typedef struct {u8 extAddr[8];u8 dstEp;} aps_binding_extaddr_t;
typedef struct {u16 clusterId;u8 srcEp,dstAddrMode;union{u16 groupAddr;aps_binding_extaddr_t dstExtAddrInfo;};u8 used;} aps_binding_entry_t;
typedef struct {u16 profileId;u8 dstAddrMode,dstEp;union{u8 extAddr[8];u16 shortAddr;}dstAddr;u8 txOptions;} epInfo_t;
typedef struct {u8 used,endPoint;u16 profileID,clusterID,attrID;u8 dataType;u16 minInterval,maxInterval;u8 reportableChange[8];} reportCfgInfo_t;
typedef struct {u16 attrID;u8 dataType;u8 *attrData;} zclReport_t;
typedef struct {u8 numAttr;zclReport_t attrList[1];} zclReportCmd_t;
typedef struct {u32 timeout;} ev_timer_event_t;
typedef struct {u8 dstAddrMode;u16 clusterId;u8 dstEndpoint,apsCnt,status;} apsdeDataConf_t;
static u32 now_ms;
static bool joined=true, idle=true, configured;
static int pir_pin, adc_mode=DRV_ADC_VBAT_MODE, adc_reads, vbat_reads, lux_reads;
static u16 input_vbat=3000, input_lux=100;
static unsigned report_calls[16], power_checks, timer_cancels;
static int fail_destination=-1;
static aps_binding_entry_t bindings[16];
static reportCfgInfo_t config;
static ev_timer_event_t timer;
static u8 battery_voltage=0xff,battery_percent=0xff;
static u16 battery_mv,illuminance=0xffff,illuminance_lux=0xffff,illuminance_max=36991;
static bool illuminance_sample_ready;
static u32 clock_time(void){return now_ms*16000u;}
static u32 bg_clock_ms(u32 tick){(void)tick;return now_ms;}
static bool clock_time_exceed(u32 tick,u32 us){return clock_time()-tick>us*16u;}
static bool zb_isDeviceJoinedNwk(void){return joined;}
static bool bdb_isIdle(void){return idle;}
static int gpio_read(int pin){assert(pin==PIR_PIN);return pir_pin;}
static void gpio_write(int pin,int value){assert(pin==GPIO_PB6);(void)value;}
static void gpio_set_output_en(int pin,int value){assert(pin==GPIO_PB6);(void)value;}
static void gpio_setup_up_down_resistor(int pin,int value){assert(pin==GPIO_PB5);(void)value;}
static void drv_adc_mode_pin_set(int mode,int pin){assert((mode==DRV_ADC_BASE_MODE&&pin==GPIO_PB5)||(mode==DRV_ADC_VBAT_MODE&&pin==5));adc_mode=mode;}
static u16 drv_get_adc_data(void){++adc_reads;if(adc_mode==DRV_ADC_VBAT_MODE){++vbat_reads;return input_vbat;}++lux_reads;return input_lux;}
static const aps_binding_entry_t *aps_bindingTblEntryGet(void){return bindings;}
static const reportCfgInfo_t *zcl_reportCfgInfoEntryFind(u8 ep,u16 cluster,u16 attr){assert(ep==1&&cluster==0x0400&&attr==0);return configured?&config:NULL;}
static void report_handler(void){++power_checks;}
static ev_timer_event_t *schedule(s32(*cb)(void*),void *arg,u32 ms){(void)cb;(void)arg;timer.timeout=ms;return &timer;}
static void cancel(ev_timer_event_t **event){assert(*event==&timer);++timer_cancels;}
#define TL_ZB_TIMER_SCHEDULE schedule
#define TL_ZB_TIMER_CANCEL cancel
static status_t zcl_sendReportCmd(u8 ep,epInfo_t *dst,bool dis,u8 dir,u16 cluster,u16 attr,u8 type,u8 *value){
    assert(ep==1&&dst->profileId==HA_PROFILE_ID&&dis&&dir==ZCL_FRAME_SERVER_CLIENT_DIR&&attr==0);
    unsigned id;
    if(dst->dstAddrMode==APS_LONG_DSTADDR_WITHEP){assert(dst->dstEp==2&&dst->txOptions==APS_TX_OPT_ACK_TX);id=dst->dstAddr.extAddr[0];}
    else{assert(dst->dstAddrMode==APS_SHORT_GROUPADDR_NOEP&&dst->dstEp==0&&dst->txOptions==0);id=dst->dstAddr.shortAddr;}
    assert(id<16);++report_calls[id];
    if(cluster==0x0406){assert(type==0x18&&*value<=1);}
    else{assert(cluster==0x0400&&type==0x21);u16 v;memcpy(&v,value,2);assert(v==illuminance);}
    return (int)id==fail_destination?0x89:0;
}
static status_t zcl_sendReportAttrsCmd(u8 ep,epInfo_t *dst,bool dis,u8 dir,u16 cluster,zclReportCmd_t *report){
    assert(report->numAttr==1);zclReport_t *a=&report->attrList[0];
    return zcl_sendReportCmd(ep,dst,dis,dir,cluster,a->attrID,a->dataType,a->attrData);
}
static nv_sts_t nv_flashReadNew(int a,int b,int c,int d,u8 *v){(void)a;(void)b;(void)c;(void)d;(void)v;return 1;}
static nv_sts_t nv_flashWriteNew(int a,int b,int c,int d,u8 *v){(void)a;(void)b;(void)c;(void)d;(void)v;return 0;}
'''

def main():
    source = (ROOT/'src/main.c').read_text()
    battery = source[source.index('static u16 sample_battery('):source.index('/* ZCL MeasuredValue')]
    lux = source[source.index('static u16 encode_illuminance('):source.index('static void init_reporting(')]
    constants = '\n'.join(line for line in source.splitlines() if line.startswith(('#define SENSOR_SAMPLE_MS ', '#define BATTERY_SAMPLE_MS ')))+'\n'
    assert 'TL_ZB_TIMER_SCHEDULE(battery_tick, NULL, BATTERY_SAMPLE_MS)' in source
    assert 'clock_time_exceed(voltage_tick, 200000u)' in source
    assert 'sensors_poll(was_pir != bg_pir_pin || was_occupied != (bg_occupancy != 0))' in source
    test = (ROOT/'tests/test_sensors.c').read_text()
    with tempfile.TemporaryDirectory() as d:
        d=Path(d)
        (d/'zb_common.h').write_text(STUB)
        (d/'zcl_include.h').write_text('')
        (d/'firmware_test.c').write_text('#include "zb_common.h"\n#include "bg_pir.h"\n'+constants+battery+lux+'\n#include "pir.c"\n'+test)
        subprocess.run(['cc','-std=gnu99','-fpack-struct','-Wall','-Wextra','-Werror',f'-I{d}',f'-I{ROOT/"src"}',f'-I{ROOT/"src/include"}',str(d/'firmware_test.c'),'-o',str(d/'test')],check=True)
        subprocess.run([str(d/'test')],check=True)

if __name__=='__main__':main()
