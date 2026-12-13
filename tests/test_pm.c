#include "pm.c"
#include <setjmp.h>

static bool bdb_idle=true, stack_busy, task_done=true, light_busy, sws_busy;
static bool irq_off, adc_on=true, wd_on=true, simulate_retention;
static bool late_stack, late_sws;
static int pir, button=1, flip;
static u32 tick, elapsed_ms, deadline=1000;
static unsigned calls;
static ev_timer_event_t timer={1000};
static jmp_buf restarted;
u8 bg_pir_pin;
bool bdb_isIdle(void){return bdb_idle;}
bool tl_stackBusy(void){return stack_busy;}
bool zb_isTaskDone(void){return task_done;}
void bg_light_log_stats(void){}
u32 rtc_sleep_ms(void){return 60000;}
void rtc_stats(void){}
bool bg_light_busy(void){return light_busy;}
bool bg_log_busy(void){return sws_busy;}
void apsCleanToStopSecondClock(void){if(late_stack)stack_busy=true;if(late_sws)sws_busy=true;}
u32 drv_disable_irq(void){assert(!irq_off);irq_off=true;return 7;}
void drv_restore_irq(u32 value){assert(value==7 && irq_off);irq_off=false;}
ev_timer_event_t *ev_timer_nearestGet(void){return &timer;}
u32 bg_pir_sleep_ms(void){return deadline;}
u32 clock_time(void){return tick;}
u32 bg_clock_ms(u32 value){return value/16000u;}
int gpio_read(int pin){return pin==PIR_PIN?pir:button;}
void drv_pm_wakeupPinConfig(drv_pm_pinCfg_t *pins,u32 count){
    assert(count==2 && pins[0].wakeupPin==PIR_PIN && pins[1].wakeupPin==BUTTON1);
    assert(pins[0].wakeupLevel==!bg_pir_pin && pins[1].wakeupLevel==0);
    if(flip)pir=!pir;
}
void drv_adc_enable(int on){adc_on=on;}
void wd_stop(void){wd_on=false;}
void rf_paShutDown(void){assert(irq_off);}
void sleep_us(u32 us){assert(us==100 && adc_on);}
void drv_wd_clear(void){}
void drv_wd_start(void){wd_on=true;}
u8 pm_get_wakeup_src(void){return 2;}
void drv_pm_sleepTime_get(u32 *ms,u32 *rem){*ms=elapsed_ms;*rem=0;}
void drv_pm_sleep(int mode,int sources,u32 ms){
    assert(mode==PM_SLEEP_MODE_DEEP_WITH_RETENTION);
    assert(sources==(PM_WAKEUP_SRC_PAD|PM_WAKEUP_SRC_TIMER));
    assert(!adc_on && !wd_on && irq_off && ms<=timer.timeout && ms<=deadline);
    assert(stats.armed);++calls;
    if(simulate_retention)longjmp(restarted,1); /* Successful entry abandons this C stack. */
    bg_pm_hw_status=STATUS_GPIO_ERR_NO_ENTER_PM;
}
static void reset(void){
    memset((void*)&stats,0,sizeof(stats));
    bdb_idle=task_done=adc_on=wd_on=true;
    stack_busy=light_busy=sws_busy=irq_off=simulate_retention=late_stack=late_sws=false;
    pir=bg_pir_pin=flip=0;button=1;calls=0;deadline=timer.timeout=1000;
    bg_pm_wake(false);
}
static void rejected(void){bg_pm_idle(false);assert(!calls && !irq_off && stats.deep_wakes==0);}
int main(void){
    reset();bg_pm_idle(false);
    assert(calls==1 && stats.attempts==1 && stats.returned==1 && !stats.deep_wakes);
    assert(stats.gpio_errors==1 && !stats.armed && adc_on && wd_on && !irq_off);
    bg_pm_wake(true);assert(!stats.deep_wakes); /* Unarmed wake cannot claim success. */
    reset();simulate_retention=true;timer.timeout=321;
    if(!setjmp(restarted))bg_pm_idle(false);
    assert(calls==1 && stats.attempts==1 && !stats.deep_wakes && stats.armed);
    /* main's verified SYSTEM_DEEP_RETENTION path, with recovered SDK timer. */
    irq_off=false;adc_on=wd_on=true;elapsed_ms=317;tick+=317*16000u;
    bg_pm_wake(true);
    assert(stats.deep_wakes==1 && stats.sleep_ms==317 && stats.last_ms==317 && !stats.returned);
    assert(!stats.armed && stats.request_ms==321 && stats.wake_source==2);
    bg_pm_wake(true);assert(stats.deep_wakes==1); /* Never double count. */
    reset();deadline=60000;timer.timeout=5000;bg_pm_idle(false);
    assert(calls==1&&stats.request_ms==5000); /* no artificial 1-second ceiling */
    reset();sws_busy=true;rejected();assert(stats.last_block&BLOCK_SWS);
    reset();light_busy=true;rejected();
    reset();bdb_idle=false;rejected();
    reset();stack_busy=true;rejected();
    reset();task_done=false;rejected();
    reset();late_stack=true;rejected();
    reset();late_sws=true;rejected();
    reset();timer.timeout=4;rejected();assert(stats.last_block&BLOCK_DEADLINE);
    reset();deadline=0;rejected();
    reset();pir=1;rejected();assert(stats.last_block&BLOCK_GPIO);
    reset();button=0;rejected();
    reset();flip=1;rejected();
    reset();bg_pm_idle(true);assert(!calls && (stats.last_block&BLOCK_APP));
    puts("PASS PM: real-wake-only confirmation, rejected attempts, retained counters, SWS gate, deadlines, PAD races, ADC/watchdog recovery");
}
