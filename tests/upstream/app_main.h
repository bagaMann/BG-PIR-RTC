#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <stdlib.h>
typedef uint8_t u8, status_t, addrExt_t[8],extAddr_t[8],nv_sts_t;
typedef uint16_t u16;
typedef int32_t s32;
typedef struct {int32_t (*cb)(void*); void *arg; unsigned delay;} ev_timer_event_t;
typedef struct {int used,clusterId,srcEp,dstAddrMode;union {uint16_t groupAddr;struct {extAddr_t extAddr;uint8_t dstEp;}dstExtAddrInfo;};} aps_binding_entry_t;
typedef struct {int profileId,dstAddrMode,dstEp; union{uint16_t shortAddr; extAddr_t extAddr;}dstAddr;}epInfo_t;
typedef struct {int n_endpoints,group_addr;}aps_group_tbl_ent_t;
typedef struct {void *zpdu;} zdo_zdpDataInd_t;
typedef struct {int status;extAddr_t ieee_addr_remote;} zdo_ieee_addr_resp_t;
typedef struct {int nwk_addr_interest,req_type,start_index;} zdo_ieee_addr_req_t;
typedef int zcl_specClusterInfo_t,af_simple_descriptor_t;
#define ZCL_BASIC_MAX_LENGTH 32
#define APS_BINDING_TABLE_NUM 16
#define APS_GROUP_TABLE_NUM 8
#define ZCL_CLUSTER_GEN_ON_OFF 6
#define APS_SHORT_GROUPADDR_NOEP 1
#define APS_LONG_DSTADDR_WITHEP 3
#define ZCL_CMD_ONOFF_OFF 0
#define ZCL_CMD_ONOFF_ON 1
#define ZCL_CMD_ONOFF_TOGGLE 2
#define ONOFFCFG_AMT 2
#define TIMEOUT_250MS 250
#define ZCL_SWITCH_ACTION_ON_OFF 0
#define ZCL_SWITCH_ACTION_OFF_ON 1
#define ZDO_ADDR_REQ_SINGLE_RESP 0
#define ZDO_SUCCESS 0
#define ON 1
#define OFF 0
#define FALSE 0
#define HA_PROFILE_ID 0x104
#define APP_DEBUG(...)
#define ZB_IEEE_ADDR_CMP(a,b) (!memcmp(a,b,8))
#define ZB_IEEE_ADDR_COPY(a,b) memcpy(a,b,8)
#define TL_SETSTRUCTCONTENT(a,b) memset(&(a),b,sizeof(a))
#define TL_ZB_TIMER_CANCEL(x) (*(x)=NULL)
#define TL_SCHEDULE_TASK(fn,arg) fn(arg)
#define zb_zdoIeeeAddrReq(...)
#define zb_isDeviceJoinedNwk() 1
#include "app_endpoint_cfg.h"
#include "app_binding.h"
#include "app_config.h"
struct {ev_timer_event_t *timerAppBindEvt,*timerSetPollRateEvt; uint32_t read_sensor_period,read_sensor_period95p;}g_appCtx;
static ev_timer_event_t timer[32];
static int tid;
static ev_timer_event_t *schedule(int32_t (*cb)(void*),void *arg,unsigned delay){
 timer[tid]=(ev_timer_event_t){cb,arg,delay};return &timer[tid++];}
#define TL_ZB_TIMER_SCHEDULE schedule
static aps_binding_entry_t tbl[16];
#define bindTblEntryGet() tbl
static aps_group_tbl_ent_t member;
static void aps_group_list_get(uint8_t *count, uint16_t *list){*count=!!member.group_addr;list[0]=member.group_addr;}
static aps_group_tbl_ent_t *aps_group_search(int id,int ep){return ep==1&&id==member.group_addr?&member:NULL;}
static int sent[256][3];
static int send_cmd(int ep,epInfo_t *dst,int cmd){
 unsigned id=dst->dstAddr.shortAddr;assert(id<256);sent[id][cmd]++;printf(" EP%d->G%u:%s",ep,id,cmd?"ON":"OFF");return 0;}
#define zcl_onOff_offCmd(ep,dst,x) send_cmd(ep,dst,0)
#define zcl_onOff_onCmd(ep,dst,x) send_cmd(ep,dst,1)
#define zcl_onOff_toggleCmd(ep,dst,x) send_cmd(ep,dst,2)
