#!/usr/bin/env python3
"""Host regression tests for deep retention and ZG-204ZV ADC polarity."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUB = r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
#define PIR_PIN 14
#define BUTTON1 13
#define PM_WAKEUP_LEVEL_LOW 0
#define PM_WAKEUP_LEVEL_HIGH 1
#define PM_SLEEP_MODE_DEEP_WITH_RETENTION 2
#define PM_WAKEUP_SRC_PAD 1
#define PM_WAKEUP_SRC_TIMER 2
#define STATUS_GPIO_ERR_NO_ENTER_PM 256
typedef struct {u32 timeout;} ev_timer_event_t;
typedef struct {u32 wakeupPin;u8 wakeupLevel;} drv_pm_pinCfg_t;
bool bdb_isIdle(void);bool tl_stackBusy(void);bool zb_isTaskDone(void);
void apsCleanToStopSecondClock(void);u32 drv_disable_irq(void);void drv_restore_irq(u32);
ev_timer_event_t *ev_timer_nearestGet(void);u32 clock_time(void);int gpio_read(int);
void drv_pm_wakeupPinConfig(drv_pm_pinCfg_t*,u32);void drv_adc_enable(int);
void wd_stop(void);void rf_paShutDown(void);void sleep_us(u32);
void drv_wd_clear(void);void drv_wd_start(void);u8 pm_get_wakeup_src(void);
void drv_pm_sleep(int,int,u32);
'''


def main():
    new = (ROOT / 'src/main.c').read_text()
    assert "GPIO_PB5" in new and "GPIO_PB6" in new and "battery_mv - light_mv" in new
    assert 'os_init(retained)' in new and 'mac_phyReconfig();' in new
    assert new.index('bg_pm_wake(true)') < new.index('} else {\n        bg_log_init();')
    log = (ROOT / 'src/log.c').read_text()
    assert not re.search(r'\buart_\w+\s*\(', log)
    build = (ROOT / 'build.sh').read_text()
    assert 'DEBUG=-DUART_PRINTF_MODE=0' in build and 'sws_address=00847f00' in build
    with tempfile.TemporaryDirectory() as directory:
        directory = Path(directory)
        (directory / 'zb_common.h').write_text(STUB)
        (directory / 'bdb.h').write_text('')
        binary = directory / 'pm'
        subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                        f'-I{directory}', f'-I{ROOT / "src"}',
                        f'-I{ROOT / "src/include"}', str(ROOT / 'tests/test_pm.c'),
                        '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    print('PASS baseline: ZG-204ZV ADC pins and polarity; UART disabled')


if __name__ == '__main__':
    main()
