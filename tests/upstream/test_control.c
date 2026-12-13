#include "app_main.h"
#include "app_binding.c"
#include "app_on_off.c"
config_t config={.read_sensors_period=10,.temperature_onoff=1,.humidity_onoff=1};
zcl_temperatureAttr_t g_zcl_temperatureAttrs={.value=1800,.temperature_onoff_low=2000,.temperature_onoff_high=2200};
zcl_humidityAttr_t g_zcl_humidityAttrs={.value=3500,.humidity_onoff_low=4000,.humidity_onoff_high=5000};
zcl_onOffSwitchCfgAttr_t g_zcl_onOffSwitchCfgAttrs[2]={0};
static void bind_group(int idx,int ep,int id){tbl[idx]=(aps_binding_entry_t){.used=1,.clusterId=6,.srcEp=ep,.dstAddrMode=1,.groupAddr=id};}
static void run(void){app_bind_tbl.addrCrdnrSet=1;app_update_bind_tbl(NULL);proc_temp_hum_onoff();puts("");}
int main(int argc,char **argv){
 int test=atoi(argv[1]);printf("case %u:",test);
 bind_group(0,1,10);bind_group(1,2,20);
 if(test==1){run();assert(sent[10][1]==1 && sent[20][1]==1);}
 if(test==2){g_zcl_temperatureAttrs.value=INT16_MIN;g_zcl_humidityAttrs.value=UINT16_MAX;g_zcl_onOffSwitchCfgAttrs[1].switchActions=1;run();assert(sent[10][1]&&sent[20][1]);}
 if(test==3){bind_group(2,1,30);bind_group(3,2,30);run();assert(sent[30][1]==2);printf("then T=23, RH=35:");g_zcl_temperatureAttrs.value=2300;run();assert(!sent[10][0]);printf("then RH=55:");g_zcl_humidityAttrs.value=5500;run();assert(!sent[10][0]);}
 if(test==4){member.group_addr=10;run();assert(sent[10][1]==2);}
 if(test==5){g_zcl_temperatureAttrs.value=2100;g_zcl_humidityAttrs.value=4500;run();assert(sent[10][1]&&sent[20][1]);}
 if(test==6){config.repeat_cmd=1; bind_group(1,2,10);run();assert(timerHumEvt);g_zcl_humidityAttrs.value=5500;printf("then RH=55, T=18:");run();printf("timer fired:");assert(timerHumEvt);timerHumEvt->cb(timerHumEvt->arg);puts("");assert(sent[10][0]);}
 if(test==7){config.repeat_cmd=1;g_zcl_temperatureAttrs.value=2300;run();assert(timerTempEvt);g_zcl_onOffSwitchCfgAttrs[0].switchActions=1;reset_control_temp();reset_control_hum();printf("first timer before next sample:");timerTempEvt->cb(timerTempEvt->arg);puts("");assert(sent[10][1]);}
}
