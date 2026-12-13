#pragma once
void board_init(void);
bool wht_trigger(void);
bool wht_read(s16 *temperature, u16 *humidity);
void rtc_register(void);
void rtc_start(void);
void rtc_poll(bool joined);
void rtc_written(void);
void rtc_stats(void);
u32 rtc_sleep_ms(void);
void board_stats(void);
void rtc_refresh(void);
