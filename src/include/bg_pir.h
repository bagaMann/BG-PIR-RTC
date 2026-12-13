#pragma once

#define BG_EP 1
#define CLIMATE_EP 2
#define LIGHT_EP 3
#define TEMP_EP 4
#define HUM_EP 5
#define HUM_CONFIG_EP 6
#define BG_ATTR_LIGHT_LEVEL_OCCUPIED 0xF140
#define BG_ATTR_LIGHT_LEVEL_UNOCCUPIED 0xF141
#define BG_ATTR_ENABLE_OCCUPIED 0xF142
#define BG_ATTR_ENABLE_UNOCCUPIED 0xF143
#define BG_ATTR_OCCUPANCY_CONTROL 0xF144
#define BG_ATTR_SCENE_ON 0xF145
#define BG_ATTR_SCENE_OCCUPIED 0xF146
#define BG_ATTR_SCENE_UNOCCUPIED 0xF147
#define BG_ATTR_SCENE_OFF_LIGHT 0xF148
#define BG_ATTR_MIN_MEASURED 0xF149
#define BG_ATTR_MAX_MEASURED 0xF14A
#define BG_ATTR_DELAY_MEASURED 0xF14B
#define BG_ATTR_MEASURED_CONTROL 0xF14C

typedef struct {
    u16 min_lux;
    u16 max_lux;
    u8 delay_seconds;
    u8 enabled;
    u8 off_scene;
    u8 occupancy_control;
} bg_lux_config_t;

extern bg_lux_config_t bg_lux_config;

typedef struct {
    u8 level_occupied;
    u8 level_unoccupied;
    u8 enable_occupied;
    u8 enable_unoccupied;
} bg_light_config_t;

extern bg_light_config_t bg_light_config;
typedef struct {
    u8 on;
    u8 occupied;
    u8 unoccupied;
} bg_scene_config_t;

extern bg_scene_config_t bg_scene_config;
extern u8 bg_light_on;
extern u8 bg_light_level;

void bg_light_load_config(void);
void bg_light_save_config(void);
bool bg_light_poll(bool occupancy_changed, bool joined, bool new_sample, u16 lux);

extern u8 bg_occupancy;
extern u16 bg_pir_clear_delay;
extern u16 bg_pir_confirm_delay;
extern u8 bg_pir_threshold;

void bg_pir_load_config(void);
void bg_pir_save_config(void);

void bg_pir_poll(void);
void bg_pir_confirm(void *arg);
u32 bg_clock_ms(u32 tick);
void bg_log_init(void);
void bg_log_poll(void);


/* Power saving and passive diagnostics; counters live in retained RAM. */
void bg_pm_idle(bool app_busy);
void bg_pm_wake(bool retained);
void bg_pm_log_stats(void);
bool bg_log_busy(void);
u32 bg_pir_sleep_ms(void);
extern u8 bg_pir_pin;

bool bg_light_busy(void);

void bg_light_log_stats(void);
