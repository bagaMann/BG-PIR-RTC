#include "app_main.h"
#define ZCL_REPORTING_TABLE_NUM 8
#define ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT 0x0402
#define ZCL_CLUSTER_MS_RELATIVE_HUMIDITY 0x0405
#define zb_bindingTblSearched(cl, ep) 1
#define zcl_reportingEntryActiveNumGet() 1
#define app_setPollRate(x) ((void)0)
typedef struct {
    uint16_t used,clusterID,attrID,minInterval,maxInterval,endPoint;
} reportCfgInfo_t;
static struct { reportCfgInfo_t reportCfgInfo[8]; } reportingTab;
config_t config={.read_sensors_period=10};
#include "period.inc"
static void check(const char *test, uint16_t expected){
    uint16_t period=app_sensor_get_period();
    printf("%s -> %u s, threshold %u ms\n",test,period,g_appCtx.read_sensor_period95p);
    assert(period==expected);
}
int main(void){
    reportCfgInfo_t *cfg=reportingTab.reportCfgInfo;
    cfg[0]=(reportCfgInfo_t){1,0x0402,0,60,3600,1};
    check("T only, min 60",10);
    cfg[1]=(reportCfgInfo_t){1,0x0405,0,120,3600,1};
    check("T 60 and RH 120",60);
    cfg[2]=(reportCfgInfo_t){1,0x0402,0xf001,2,3600,1};
    check("adding offset 2",2);
    cfg[0]=(reportCfgInfo_t){1,0x0402,0,60,3600,1};
    cfg[2].used=0;
    cfg[1]=(reportCfgInfo_t){1,0x0405,0,0,65535,1};
    check("T 60 and RH disabled",60);
}
