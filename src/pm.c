#include "zb_common.h"
#include "bdb.h"
#include "bg_pir.h"

extern void drv_pm_sleepTime_get(u32 *sleep_ms, u32 *remainder_ticks);
/* Captured in the build-time SDK patch if cpu_sleep_wakeup RETURNS. A real
 * deep-retention wake restarts main with SYSTEM_DEEP_RETENTION instead. */
volatile int bg_pm_hw_status;

#define BLOCK_APP 0x01
#define BLOCK_BDB 0x02
#define BLOCK_LIGHT 0x04
#define BLOCK_SWS 0x08
#define BLOCK_STACK 0x10
#define BLOCK_TASK 0x20
#define BLOCK_DEADLINE 0x40
#define BLOCK_GPIO 0x80
#define PM_MAGIC 0x504d3238u

static volatile struct {
    u32 magic;
    u32 attempts;
    u32 deep_wakes;
    u32 sleep_ms;
    u32 last_ms;
    u32 request_ms;
    u32 returned;
    u32 gpio_errors;
    u32 last_return;
    u16 last_block;
    u16 seen_blocks;
    u8 wake_source;
    bool armed;
} stats;

static void blocked(u16 mask)
{
    stats.last_block = mask;
    stats.seen_blocks |= mask;
}

void bg_pm_wake(bool retained)
{
    if (!retained) {
        stats.magic = PM_MAGIC;
        printf("[PM] enabled=1 mode=deep_retention_32k uart=off sws=0x847f00 poll_ms=5000 sample_default_ms=10000 battery_s=7200\r\n");
        return;
    }
    /* Hardware's startup state, retained magic and an armed request must all
     * agree. Merely calling the sleep API never increments deep_wakes. */
    if (stats.magic == PM_MAGIC && stats.armed) {
        u32 elapsed, remainder;
        drv_pm_sleepTime_get(&elapsed, &remainder);
        ++stats.deep_wakes;
        stats.last_ms = elapsed;
        stats.sleep_ms += elapsed;
        stats.wake_source = pm_get_wakeup_src();
        stats.armed = false;
    }
    bg_clock_ms(clock_time());
}

void bg_pm_log_stats(void)
{
    /* Called only while a reader already prevents sleep. Nothing is printed
     * before sleeping or at each wake, so diagnostics do not create work. */
    printf("[PMSTAT] uptime_ms=%d deep_wakes=%d sleep_ms=%d attempts=%d returned=%d\r\n",
           (int)bg_clock_ms(clock_time()), (int)stats.deep_wakes,
           (int)stats.sleep_ms, (int)stats.attempts, (int)stats.returned);
    printf("[PMSTAT] req_ms=%d last_ms=%d wake_src=%02x last_ret=%08x gpio_errors=%d\r\n",
           (int)stats.request_ms, (int)stats.last_ms, stats.wake_source,
           stats.last_return, (int)stats.gpio_errors);
    printf("[PMSTAT] last_block=%02x seen=%02x sws_active=%d uart=off mode=deep_retention_32k\r\n",
           stats.last_block, stats.seen_blocks, bg_log_busy());
    bg_light_log_stats();
    extern void rtc_stats(void);
    rtc_stats();
}

void bg_pm_idle(bool app_busy)
{
    u16 mask = (app_busy ? BLOCK_APP : 0) |
        (!bdb_isIdle() ? BLOCK_BDB : 0) |
        (bg_light_busy() ? BLOCK_LIGHT : 0) |
        (bg_log_busy() ? BLOCK_SWS : 0) |
        (tl_stackBusy() ? BLOCK_STACK : 0) |
        (!zb_isTaskDone() ? BLOCK_TASK : 0);
    if (mask) { blocked(mask); return; }

    /* Same SDK task gate, timer maintenance and deep-retention mode as
     * slacky1965 app_pm_lowPowerEnter, bounded by application PIR deadlines. */
    apsCleanToStopSecondClock();
    u32 irq = drv_disable_irq();
    ev_timer_event_t *timer = ev_timer_nearestGet();
    u32 duration = bg_pir_sleep_ms();
    extern u32 rtc_sleep_ms(void);
    u32 th_limit = rtc_sleep_ms();
    if (th_limit < duration) duration = th_limit;
    if (timer && timer->timeout < duration)
        duration = timer->timeout;
    if (!timer || duration < 5) mask |= BLOCK_DEADLINE;
    if (tl_stackBusy()) mask |= BLOCK_STACK;
    if (!zb_isTaskDone()) mask |= BLOCK_TASK;
    if (bg_log_busy()) mask |= BLOCK_SWS;

    /* PAD wake is level triggered. Arm the opposite PIR level, then reject
     * an edge between the last poll and this check. Both PIR edges wake CPU. */
    drv_pm_pinCfg_t pins[] = {
        {PIR_PIN, bg_pir_pin ? PM_WAKEUP_LEVEL_LOW : PM_WAKEUP_LEVEL_HIGH},
        {BUTTON1, PM_WAKEUP_LEVEL_LOW},
    };
    drv_pm_wakeupPinConfig(pins, 2);
    if ((gpio_read(PIR_PIN) != 0) != (bg_pir_pin != 0) || !gpio_read(BUTTON1))
        mask |= BLOCK_GPIO;
    if (mask) {
        blocked(mask);
        drv_restore_irq(irq);
        return;
    }

    stats.last_block = 0;
    stats.request_ms = duration;
    ++stats.attempts;
    stats.armed = true;
    bg_pm_hw_status = -1;
    bg_clock_ms(clock_time());
    drv_adc_enable(0);
    wd_stop();
    rf_paShutDown();
    drv_pm_sleep(PM_SLEEP_MODE_DEEP_WITH_RETENTION,
                 PM_WAKEUP_SRC_PAD | PM_WAKEUP_SRC_TIMER, duration);

    /* Reached only if the deep-retention entry did not restart via main.
     * Count as a returned attempt, never as a confirmed sleep. */
    stats.armed = false;
    ++stats.returned;
    stats.last_return = (u32)bg_pm_hw_status;
    if (bg_pm_hw_status & STATUS_GPIO_ERR_NO_ENTER_PM)
        ++stats.gpio_errors;
    drv_adc_enable(1);
    sleep_us(100);
    drv_wd_clear();
    drv_wd_start();
    bg_clock_ms(clock_time());
    drv_restore_irq(irq);
}
