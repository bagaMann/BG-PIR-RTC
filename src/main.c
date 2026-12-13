#include "zb_common.h"
#include "zcl_include.h"
#include "bdb.h"
#include "ota.h"
#include "bg_pir.h"
#include "climate.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define READ ACCESS_CONTROL_READ
#define RW (ACCESS_CONTROL_READ | ACCESS_CONTROL_WRITE)
#define OTA_QUERY_SECONDS 21600
#define SENSOR_SAMPLE_MS 10000
#define BATTERY_SAMPLE_MS (2u * 60u * 60u * 1000u)
#define REJOIN_RETRY_MS 15000
#define BUTTON_DEBOUNCE_US 20000
#define BUTTON_RESET_US 5000000

static u8 zcl_version = 3;
static u8 application_version = APP_RELEASE;
static u8 hardware_version = RTC_BOARD;
static u8 manufacturer[] = {8, 'b','a','g','a','M','a','n','n'};
static u8 model[] = {10, 'B','G','-','P','I','R','-','R','T','C'};
static u8 build_id[] = {6, '1','.','0','.','0','1'};
static u8 power_source = 3;
static u16 identify_time;
static u16 battery_mv;
static u32 voltage_tick;
static u8 battery_voltage = 0xff;
static u8 battery_percent = 0xff;
static u16 illuminance = 0xffff;
static u16 illuminance_lux = 0xffff;
static bool illuminance_sample_ready;
static u16 illuminance_min = 1;
static u16 illuminance_max = 36991;
static u8 occupancy_type; /* Retain the BG-PIRV1 PIR timing interface. */
static u16 revision = 1;

static const zclAttrInfo_t basic_attrs[] = {
    {ZCL_ATTRID_BASIC_ZCL_VER, ZCL_DATA_TYPE_UINT8, READ, &zcl_version},
    {ZCL_ATTRID_BASIC_APP_VER, ZCL_DATA_TYPE_UINT8, READ, &application_version},
    {ZCL_ATTRID_BASIC_HW_VER, ZCL_DATA_TYPE_UINT8, READ, &hardware_version},
    {ZCL_ATTRID_BASIC_MFR_NAME, ZCL_DATA_TYPE_CHAR_STR, READ, manufacturer},
    {ZCL_ATTRID_BASIC_MODEL_ID, ZCL_DATA_TYPE_CHAR_STR, READ, model},
    {ZCL_ATTRID_BASIC_POWER_SOURCE, ZCL_DATA_TYPE_ENUM8, READ, &power_source},
    {ZCL_ATTRID_BASIC_SW_BUILD_ID, ZCL_DATA_TYPE_CHAR_STR, READ, build_id},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&revision},
};
static const zclAttrInfo_t identify_attrs[] = {
    {ZCL_ATTRID_IDENTIFY_TIME, ZCL_DATA_TYPE_UINT16, READ | ACCESS_CONTROL_WRITE,
        (u8 *)&identify_time},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&revision},
};
static const zclAttrInfo_t power_attrs[] = {
    {ZCL_ATTRID_BATTERY_VOLTAGE, ZCL_DATA_TYPE_UINT8, READ, &battery_voltage},
    {ZCL_ATTRID_BATTERY_PERCENTAGE_REMAINING, ZCL_DATA_TYPE_UINT8,
        READ | ACCESS_CONTROL_REPORTABLE, &battery_percent},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&revision},
};
static const zclAttrInfo_t illuminance_attrs[] = {
    {ZCL_ATTRID_MEASURED_VALUE, ZCL_DATA_TYPE_UINT16,
        READ | ACCESS_CONTROL_REPORTABLE, (u8 *)&illuminance},
    {ZCL_ATTRID_MIN_MEASURED_VALUE, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&illuminance_min},
    {ZCL_ATTRID_MAX_MEASURED_VALUE, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&illuminance_max},
    {BG_ATTR_MIN_MEASURED, ZCL_DATA_TYPE_UINT16, RW, (u8 *)&bg_lux_config.min_lux},
    {BG_ATTR_MAX_MEASURED, ZCL_DATA_TYPE_UINT16, RW, (u8 *)&bg_lux_config.max_lux},
    {BG_ATTR_DELAY_MEASURED, ZCL_DATA_TYPE_UINT8, RW, &bg_lux_config.delay_seconds},
    {BG_ATTR_MEASURED_CONTROL, ZCL_DATA_TYPE_BOOLEAN, RW, &bg_lux_config.enabled},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&revision},
};
static const zclAttrInfo_t occupancy_attrs[] = {
    /* Only the direct sender may report this attribute. */
    {ZCL_ATTRID_OCCUPANCY, ZCL_DATA_TYPE_BITMAP8, READ, &bg_occupancy},
    {ZCL_ATTRID_PIR_OCCU2UNOCCU_DELAY, ZCL_DATA_TYPE_UINT16,
        READ | ACCESS_CONTROL_WRITE, (u8 *)&bg_pir_clear_delay},
    {ZCL_ATTRID_PIR_UNOCCU2OCCU_DELAY, ZCL_DATA_TYPE_UINT16,
        READ | ACCESS_CONTROL_WRITE, (u8 *)&bg_pir_confirm_delay},
    {ZCL_ATTRID_PIR_UNOCCU2OCCU_THRES, ZCL_DATA_TYPE_UINT8,
        READ | ACCESS_CONTROL_WRITE, &bg_pir_threshold},
    {ZCL_ATTRID_OCCUPANCY_SENSOR_TYPE, ZCL_DATA_TYPE_ENUM8, READ, &occupancy_type},
    {BG_ATTR_LIGHT_LEVEL_OCCUPIED, ZCL_DATA_TYPE_UINT8,
        READ | ACCESS_CONTROL_WRITE, &bg_light_config.level_occupied},
    {BG_ATTR_LIGHT_LEVEL_UNOCCUPIED, ZCL_DATA_TYPE_UINT8,
        READ | ACCESS_CONTROL_WRITE, &bg_light_config.level_unoccupied},
    {BG_ATTR_ENABLE_OCCUPIED, ZCL_DATA_TYPE_BOOLEAN,
        READ | ACCESS_CONTROL_WRITE, &bg_light_config.enable_occupied},
    {BG_ATTR_ENABLE_UNOCCUPIED, ZCL_DATA_TYPE_BOOLEAN,
        READ | ACCESS_CONTROL_WRITE, &bg_light_config.enable_unoccupied},
    {BG_ATTR_OCCUPANCY_CONTROL, ZCL_DATA_TYPE_BOOLEAN,
        READ | ACCESS_CONTROL_WRITE, &bg_lux_config.occupancy_control},
    {BG_ATTR_SCENE_ON, ZCL_DATA_TYPE_BOOLEAN, READ | ACCESS_CONTROL_WRITE, &bg_scene_config.on},
    {BG_ATTR_SCENE_OCCUPIED, ZCL_DATA_TYPE_UINT8, READ | ACCESS_CONTROL_WRITE, &bg_scene_config.occupied},
    {BG_ATTR_SCENE_UNOCCUPIED, ZCL_DATA_TYPE_UINT8, RW, &bg_scene_config.unoccupied},
    {BG_ATTR_SCENE_OFF_LIGHT, ZCL_DATA_TYPE_UINT8, RW, &bg_lux_config.off_scene},
    {ZCL_ATTRID_GLOBAL_CLUSTER_REVISION, ZCL_DATA_TYPE_UINT16, READ, (u8 *)&revision},
};

static const zcl_specClusterInfo_t clusters[] = {
    {ZCL_CLUSTER_GEN_BASIC, MANUFACTURER_CODE_NONE, COUNT(basic_attrs),
        basic_attrs, zcl_basic_register, NULL},
    {ZCL_CLUSTER_GEN_IDENTIFY, MANUFACTURER_CODE_NONE, COUNT(identify_attrs),
        identify_attrs, zcl_identify_register, NULL},
    {ZCL_CLUSTER_GEN_POWER_CFG, MANUFACTURER_CODE_NONE, COUNT(power_attrs),
        power_attrs, zcl_powerCfg_register, NULL},
    {ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT, MANUFACTURER_CODE_NONE, COUNT(illuminance_attrs),
        illuminance_attrs, zcl_illuminanceMeasure_register, NULL},
    {ZCL_CLUSTER_MS_OCCUPANCY_SENSING, MANUFACTURER_CODE_NONE, COUNT(occupancy_attrs),
        occupancy_attrs, zcl_occupancySensing_register, NULL},
};
#if ZCL_CLUSTER_NUM_MAX < 20 || MAX_ACTIVE_EP_NUMBER < 6
#error Increase SDK endpoint and cluster capacity
#endif

static status_t unsupported(zclIncoming_t *msg)
{
    (void)msg;
    return ZCL_STA_UNSUP_CLUSTER_COMMAND;
}

static u16 sensors[] = {0, 1, 3, 0x0406, 0x0400};
static u16 environment[] = {0x0402, 0x0405, 0x0007};
static u16 lighting[] = {4, 5, 6, 8, 0x0019};
static u16 controls[] = {4, 5, 6};
static u16 humidity_cfg[] = {7};
#define SERVER(ep, list) {HA_PROFILE_ID, HA_DEV_SIMPLE_SENSOR, ep, 1, 0, COUNT(list), 0, list, NULL}
#define CLIENT(ep, list) {HA_PROFILE_ID, 0x0000, ep, 1, 0, 0, COUNT(list), NULL, list}
static af_simple_descriptor_t endpoints[] = {
    SERVER(BG_EP, sensors), SERVER(CLIMATE_EP, environment), CLIENT(LIGHT_EP, lighting),
    CLIENT(TEMP_EP, controls), CLIENT(HUM_EP, controls), SERVER(HUM_CONFIG_EP, humidity_cfg)
};

static bool commissioning_ready;
static bool network_active;
static bool app_awake;
static bool last_button;
static bool stable_button;
static bool reset_sent;
static u32 button_edge;
static u32 button_press;

static u16 sample_battery(void)
{
    u16 mv = drv_get_adc_data();
    battery_mv = mv;
    battery_voltage = mv / 100;
    if (mv <= 2200)
        battery_percent = 0;
    else if (mv >= 3100)
        battery_percent = 200;
    else
        battery_percent = ((u32)(mv - 2200) * 200) / 900;
    return mv;
}

/* ZCL MeasuredValue = round(10000 * log10(lux) + 1).
 * Extract the fractional binary logarithm with Q15 mantissa and Q12 output.
 */
static u16 encode_illuminance(u32 lux)
{
    if (!lux)
        return 0;
    u32 mantissa = lux << 15;
    u32 log2_q12 = 0;
    while (mantissa >= 65536u) {
        mantissa >>= 1;
        log2_q12 += 4096u;
    }
    for (u32 bit = 2048u; bit; bit >>= 1) {
        mantissa = (mantissa * mantissa) >> 15;
        if (mantissa >= 65536u) {
            mantissa >>= 1;
            log2_q12 += bit;
        }
    }
    return 1 + (log2_q12 * 30103u + 20480u) / 40960u;
}

static void sample_illuminance(u16 battery_mv)
{
    gpio_write(GPIO_PB6, 0);
    gpio_set_output_en(GPIO_PB6, 1);
    drv_adc_mode_pin_set(DRV_ADC_BASE_MODE, GPIO_PB5);
    gpio_setup_up_down_resistor(GPIO_PB5, PM_PIN_PULLUP_10K);
    u32 light_mv = drv_get_adc_data();
    gpio_write(GPIO_PB6, 0);
    gpio_set_output_en(GPIO_PB6, 0);
    gpio_setup_up_down_resistor(GPIO_PB5, PM_PIN_UP_DOWN_FLOAT);
    drv_adc_mode_pin_set(DRV_ADC_VBAT_MODE, VOLTAGE_DETECT_ADC_PIN);

    if (!battery_mv) {
        illuminance_lux = 0xffff;
        illuminance = 0xffff;
    } else if (!light_mv) {
        illuminance_lux = 5000;
        illuminance = illuminance_max;
    } else {
        /* ZV photoresistor senses Us. Convert to Ur before the fourth power. */
        light_mv = light_mv < battery_mv ? battery_mv - light_mv : 0;
        u32 ratio = (light_mv << 16) / battery_mv;
        ratio = (ratio * ratio) >> 16;
        ratio = (ratio * ratio) >> 16;
        illuminance_lux = (ratio * 5000u) >> 16;
        illuminance = encode_illuminance(illuminance_lux);
    }
}

static bool send_illuminance_report(u16 profile, int last, u16 delta, const char *reason)
{
    struct {
        u8 numAttr;
        zclReport_t attr[1];
    } report = {1, {{ZCL_ATTRID_MEASURED_VALUE, ZCL_DATA_TYPE_UINT16, (u8 *)&illuminance}}};
    bool queued = false;
    const aps_binding_entry_t *table = aps_bindingTblEntryGet();
    for (u8 i = 0; i < APS_BINDING_TABLE_NUM; ++i) {
        const aps_binding_entry_t *entry = &table[i];
        if (!entry->used || entry->srcEp != BG_EP ||
            entry->clusterId != ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT ||
            entry->dstAddrMode != APS_LONG_DSTADDR_WITHEP ||
            entry->dstExtAddrInfo.dstEp < 1 || entry->dstExtAddrInfo.dstEp > 240)
            continue;

        epInfo_t dst;
        TL_SETSTRUCTCONTENT(dst, 0);
        dst.profileId = profile;
        dst.dstAddrMode = APS_LONG_DSTADDR_WITHEP;
        dst.dstEp = entry->dstExtAddrInfo.dstEp;
        memcpy(dst.dstAddr.extAddr, entry->dstExtAddrInfo.extAddr, sizeof(extAddr_t));
        dst.txOptions = APS_TX_OPT_ACK_TX;
        status_t status = zcl_sendReportAttrsCmd(BG_EP, &dst, TRUE,
                ZCL_FRAME_SERVER_CLIENT_DIR, ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT,
                (zclReportCmd_t *)&report);
        queued |= status == ZCL_STA_SUCCESS;
        const u8 *ieee = dst.dstAddr.extAddr;
        printf("[LUX] queue slot=%d dst=%02x%02x%02x%02x%02x%02x%02x%02x/%d measured=%d last=%d delta=%d reason=%s st=%02x\r\n",
               i, ieee[7], ieee[6], ieee[5], ieee[4], ieee[3], ieee[2], ieee[1], ieee[0],
               dst.dstEp, illuminance, last, delta, reason, status);
    }
    return queued;
}

static bool reported;
static u16 last_value;
static u32 last_time;
static ev_timer_event_t *sensor_timer;
static bool lux_cfg_present;
static reportCfgInfo_t lux_cfg;
static bool lux_sampled;
static u32 lux_sample_time;

/* SDK voltage protection calls this after its ADC reading on each startup
 * (including retention), active-loop checks and flash-write checks. This
 * refreshes the reference voltage without publishing a new battery percent. */
void bg_battery_voltage_sampled(u16 mv)
{
    battery_mv = mv;
}

static const reportCfgInfo_t *illuminance_config(void)
{
    const reportCfgInfo_t *cfg = zcl_reportCfgInfoEntryFind(BG_EP,
        ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT, ZCL_ATTRID_MEASURED_VALUE);
    return cfg && cfg->used && cfg->maxInterval != 0xffff ? cfg : NULL;
}

static u32 illuminance_period_ms(const reportCfgInfo_t *cfg)
{
    if (!cfg || cfg->minInterval == 0xffff)
        return SENSOR_SAMPLE_MS;
    if (cfg->minInterval)
        return (u32)cfg->minInterval * 1000u;
    /* Min=0 allows reports immediately; it cannot mean continuous ADC.
     * Check at 10 s, or sooner for a shorter periodic maximum. */
    return cfg->maxInterval && cfg->maxInterval < SENSOR_SAMPLE_MS / 1000u ?
        (u32)cfg->maxInterval * 1000u : SENSOR_SAMPLE_MS;
}

static void illuminance_reporting_tick(void)
{
    const reportCfgInfo_t *cfg = zcl_reportCfgInfoEntryFind(BG_EP,
        ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT, ZCL_ATTRID_MEASURED_VALUE);
    if (!cfg || cfg->maxInterval == 0xffff) {
        reported = false;
        return;
    }
    if (!zb_isDeviceJoinedNwk())
        return;

    u32 now = bg_clock_ms(clock_time());
    u32 elapsed = now - last_time;
    u16 delta = reported ?
        (illuminance >= last_value ? illuminance - last_value : last_value - illuminance) : 0;
    u16 threshold = BUILD_U16(cfg->reportableChange[0], cfg->reportableChange[1]);

    const char *reason;
    if (!reported)
        reason = "first";
    else if (cfg->maxInterval && elapsed >= (u32)cfg->maxInterval * 1000u)
        reason = "max";
    else if (elapsed >= (u32)cfg->minInterval * 1000u && delta && delta >= threshold)
        reason = "change";
    else
        return;

    if (send_illuminance_report(cfg->profileID, reported ? (int)last_value : -1, delta, reason)) {
        reported = true;
        last_value = illuminance;
        last_time = now;
    }
}

static u32 illuminance_next_ms(void)
{
    const reportCfgInfo_t *cfg = illuminance_config();
    u32 now = bg_clock_ms(clock_time());
    u32 period = illuminance_period_ms(cfg);
    u32 elapsed = now - lux_sample_time;
    u32 next = elapsed >= period ? 1 : period - elapsed;
    if (cfg && reported && zb_isDeviceJoinedNwk()) {
        elapsed = now - last_time;
        if (cfg->maxInterval) {
            u32 max = (u32)cfg->maxInterval * 1000u;
            u32 wait = elapsed >= max ? 500u : max - elapsed;
            if (wait < next) next = wait;
        }
        u16 delta = illuminance >= last_value ? illuminance - last_value : last_value - illuminance;
        u16 threshold = BUILD_U16(cfg->reportableChange[0], cfg->reportableChange[1]);
        if (delta && delta >= threshold) {
            u32 min = (u32)cfg->minInterval * 1000u;
            u32 wait = elapsed >= min ? 500u : min - elapsed;
            if (wait < next) next = wait;
        }
    }
    return next;
}

static void illuminance_measure(void)
{
    sample_illuminance(battery_mv);
    lux_sampled = true;
    lux_sample_time = bg_clock_ms(clock_time());
    illuminance_sample_ready = true;
    if (bdb_isIdle())
        illuminance_reporting_tick();
}

static s32 sensor_tick(void *arg)
{
    (void)arg;
    illuminance_measure();
    return illuminance_next_ms();
}

static void sensor_reschedule(void)
{
    if (sensor_timer) TL_ZB_TIMER_CANCEL(&sensor_timer);
    sensor_timer = TL_ZB_TIMER_SCHEDULE(sensor_tick, NULL, illuminance_next_ms());
}

static void sensors_poll(bool pir_changed)
{
    const reportCfgInfo_t *cfg = illuminance_config();
    bool changed = (cfg != NULL) != lux_cfg_present;
    if (cfg && (!lux_cfg_present || cfg->minInterval != lux_cfg.minInterval ||
        cfg->maxInterval != lux_cfg.maxInterval || cfg->profileID != lux_cfg.profileID ||
        memcmp(cfg->reportableChange, lux_cfg.reportableChange, sizeof(cfg->reportableChange))))
        changed = true;
    if (changed) {
        lux_cfg_present = cfg != NULL;
        if (cfg) memcpy(&lux_cfg, cfg, sizeof(lux_cfg));
        printf("[LUX] sample_ms=%d reporting=%d\r\n", (int)illuminance_period_ms(cfg), cfg != NULL);
    }
    if (pir_changed || !lux_sampled || changed) {
        illuminance_measure();
        sensor_reschedule();
    }
    if (bdb_isIdle()) report_handler();
}

static s32 battery_tick(void *arg)
{
    (void)arg;
    sample_battery();
    printf("[BAT] mv=%d percent_half=%d next_s=7200\r\n", battery_mv, battery_percent);
    return 0;
}

static void init_reporting(void)
{
    zcl_reportingTabInit();
    /* Ignore report settings carried over from firmware with other attributes. */
    reportingTab.reportNum = 0;
    for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; ++i) {
        reportCfgInfo_t *entry = &reportingTab.reportCfgInfo[i];
        if (!entry->used)
            continue;
        const zclAttrInfo_t *attr = zcl_findAttribute(entry->endPoint, entry->clusterID, entry->attrID);
        if ((entry->endPoint == BG_EP || entry->endPoint == CLIMATE_EP || entry->endPoint == HUM_CONFIG_EP) && entry->profileID == HA_PROFILE_ID &&
            attr && (attr->access & ACCESS_CONTROL_REPORTABLE) &&
            entry->dataType == attr->type) {
            ++reportingTab.reportNum;
        } else {
            zcl_reportCfgInfoEntryClear(entry);
        }
    }
}

static void ota_event(u8 event, u8 status)
{
    printf("[OTA] event=%d st=%02x\r\n", event, status);
    if (event == OTA_EVT_START && status == ZCL_STA_SUCCESS)
        zb_setPollRate(QUEUE_POLL_RATE);
    if (event == OTA_EVT_COMPLETE) {
        zb_setPollRate(BG_PARENT_POLL_MS);
        if (status == ZCL_STA_SUCCESS)
            ota_mcuReboot();
        else
            ota_queryStart(OTA_QUERY_SECONDS);
    }
}
static ota_callBack_t ota_callbacks = {ota_event};
static ota_preamble_t ota_info = {
    .fileVer = FILE_VERSION,
    .imageType = IMAGE_TYPE,
    .manufacturerCode = MANUFACTURER_CODE_TELINK,
};

static void bdb_initialized(u8 status, u8 joined)
{
    printf("[NET] init st=%02x joined=%d\r\n", status, joined);
    commissioning_ready = true;
}

static ev_timer_event_t *rejoin_timer;

static s32 retry_rejoin(void *arg)
{
    (void)arg;
    if (zb_isDeviceFactoryNew()) {
        rejoin_timer = NULL;
        return -1;
    }
    if (bdb_isIdle()) {
        zb_rejoinSecModeSet(REJOIN_SECURITY);
        u8 status = zb_rejoinReq(g_bdbAttrs.primaryChannelSet | g_bdbAttrs.secondaryChannelSet,
                                g_bdbAttrs.scanDuration);
        printf("[NET] rejoin request st=%02x\r\n", status);
    }
    return REJOIN_RETRY_MS;
}

static void bdb_commissioned(u8 status, void *arg)
{
    (void)arg;
    printf("[NET] commission st=%02x\r\n", status);
    if (status == BDB_COMMISSION_STA_SUCCESS && rejoin_timer) {
        TL_ZB_TIMER_CANCEL(&rejoin_timer);
        rejoin_timer = NULL;
        network_active = false;
    } else if ((status == BDB_COMMISSION_STA_PARENT_LOST ||
                status == BDB_COMMISSION_STA_REJOIN_FAILURE) &&
               !rejoin_timer && !zb_isDeviceFactoryNew()) {
        rejoin_timer = TL_ZB_TIMER_SCHEDULE(retry_rejoin, NULL, 1000);
    }
}

static void identify(u8 endpoint_id, u16 source, u16 seconds)
{
    (void)endpoint_id;
    (void)source;
    gpio_write(LED_PIN, seconds == 0);
}

static bdb_appCb_t bdb_callbacks = {bdb_initialized, bdb_commissioned, identify, NULL};
static zdo_appIndCb_t zdo_callbacks = {bdb_zdoStartDevCnf};
static bdb_commissionSetting_t commission = {
    .linkKey.tcLinkKey.keyType = SS_GLOBAL_LINK_KEY,
    .linkKey.tcLinkKey.key = (u8 *)tcLinkKeyCentralDefault,
    .linkKey.distributeLinkKey.keyType = MASTER_KEY,
    .linkKey.distributeLinkKey.key = (u8 *)linkKeyDistributedMaster,
};

static void poll_button(void)
{
    bool pressed = !gpio_read(BUTTON1);
    if (pressed != last_button) {
        last_button = pressed;
        button_edge = clock_time();
    }
    if (pressed != stable_button && clock_time_exceed(button_edge, BUTTON_DEBOUNCE_US)) {
        stable_button = pressed;
        gpio_write(LED_PIN, !pressed);
        printf("[BTN] pressed=%d ready=%d joined=%d idle=%d\r\n",
               pressed, commissioning_ready, zb_isDeviceJoinedNwk(), bdb_isIdle());
        if (pressed) {
            button_press = clock_time();
            reset_sent = false;
        } else if (!reset_sent && commissioning_ready &&
                   !zb_isDeviceJoinedNwk() && bdb_isIdle()) {
            gpio_write(LED_PIN, 0);
            bdb_networkSteerStart();
        } else if (!reset_sent && zb_isDeviceJoinedNwk()) {
            rtc_refresh();
        }
    }
    if (stable_button && !reset_sent && clock_time_exceed(button_press, BUTTON_RESET_US)) {
        reset_sent = true;
        printf("[NET] factory reset\r\n");
        zb_factoryReset();
    }
}

static void app_poll(void)
{
    static bool motion_led;
    static u32 motion_tick;
    bool was_occupied = bg_occupancy != 0;
    u8 was_pir = bg_pir_pin;
    bg_pir_poll();
    sensors_poll(was_pir != bg_pir_pin || was_occupied != (bg_occupancy != 0));
    bool joined = zb_isDeviceJoinedNwk();
    rtc_poll(joined);
    bool light_queued = bg_light_poll(was_occupied != (bg_occupancy != 0), joined,
                                      illuminance_sample_ready, illuminance_lux);
    illuminance_sample_ready = false;
    if (light_queued || (!was_occupied && bg_occupancy)) {
        motion_tick = clock_time();
        motion_led = true;
    }
    poll_button();
    if (joined && !network_active) {
        zb_setPollRate(BG_PARENT_POLL_MS);
        ota_queryStart(OTA_QUERY_SECONDS);
        gpio_write(LED_PIN, 1);
    }
    network_active = joined;
    if (!joined && commissioning_ready && bdb_isIdle() && !identify_time &&
        !stable_button && !motion_led)
        gpio_write(LED_PIN, 1);
    if (motion_led && clock_time_exceed(motion_tick, 120000)) {
        motion_led = false;
        if (!stable_button && bdb_isIdle() && !identify_time)
            gpio_write(LED_PIN, 1);
    }
    if (stable_button || motion_led)
        gpio_write(LED_PIN, 0);
    app_awake = stable_button || last_button || motion_led || identify_time;
    bg_log_poll();
}

/* This SDK frees parsed foundation commands only after calling a hook. */
static void zcl_foundation_received(zclIncoming_t *msg)
{
    if (msg->hdr.cmd != ZCL_CMD_WRITE && msg->hdr.cmd != ZCL_CMD_WRITE_UNDIVIDED &&
         msg->hdr.cmd != ZCL_CMD_WRITE_NO_RSP)
        return;

    u16 cluster = msg->msg->indInfo.cluster_id;
    u8 ep = msg->msg->indInfo.dst_ep;
    if (ep == CLIMATE_EP || ep == HUM_CONFIG_EP) {
        rtc_written();
        return;
    }
    if (ep != BG_EP) return;
    if (cluster == ZCL_CLUSTER_MS_OCCUPANCY_SENSING)
        bg_pir_save_config();
    if (cluster == ZCL_CLUSTER_MS_OCCUPANCY_SENSING ||
        cluster == ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT)
        bg_light_save_config();
}

int main(void)
{
    startup_state_e startup = drv_platform_init();
    bool retained = startup == SYSTEM_DEEP_RETENTION;
    reg_clk_en0 &= ~FLD_CLK0_UART_EN; /* No UART clock in either boot path. */
    os_init(retained);
    if (retained) {
        /* Same retention recovery sequence as slacky1965 user_init(true).
         * All endpoint, NV, binding, timer and app state remains in low 32K. */
        mac_phyReconfig();
        bg_pm_wake(true);
    } else {
        bg_log_init();
        bg_pm_wake(false);
        gpio_write(LED_PIN, 0);
        sleep_us(150000);
        gpio_write(LED_PIN, 1);
        printf("[BOOT] BG-PIR-RTC 1.0.01 board=%d vbat_mv=%d\r\n", RTC_BOARD, drv_get_adc_data());
        bg_log_poll();

        board_init();
        zb_init();
        bg_pir_load_config();
        bg_light_load_config();
        printf("[NET] APS retries=%d ack_expiry_s=%d\r\n", APS_MAX_FRAME_RETRIES, APS_ACK_EXPIRY);
        zb_zdoCbRegister(&zdo_callbacks);
        zcl_init(zcl_foundation_received);
        for (u8 i = 0; i < COUNT(endpoints); ++i) {
            af_simple_descriptor_t *d = &endpoints[i];
            if (!af_endpointRegister(d->endpoint, d, zcl_rx_handler, bg_pir_confirm))
                printf("[EP] register failed ep=%d\r\n", d->endpoint);
            for (u8 j = 0; j < d->app_out_cluster_count; ++j) {
                u16 cl = d->app_out_cluster_lst[j];
                if (cl != ZCL_CLUSTER_OTA)
                    zcl_registerCluster(d->endpoint, cl, MANUFACTURER_CODE_NONE, 0, NULL, unsupported, NULL);
            }
        }
        zcl_register(BG_EP, COUNT(clusters), (zcl_specClusterInfo_t *)clusters);
        rtc_register();
        ota_init(OTA_TYPE_CLIENT, &endpoints[LIGHT_EP - 1], &ota_info, &ota_callbacks);
        sample_battery();
        init_reporting();
        rtc_start();
        sensors_poll(false);
        ev_on_poll(EV_POLL_IDLE, app_poll);
        TL_ZB_TIMER_SCHEDULE(battery_tick, NULL, BATTERY_SAMPLE_MS);
        printf("[BOOT] entering bdb_init\r\n");
        bg_log_poll();
        bdb_init(&endpoints[0], &commission, &bdb_callbacks, 1);
        printf("[BOOT] bdb_init returned\r\n");

    }
    voltage_tick = clock_time();
    drv_enable_irq();
    drv_wd_setInterval(600);
    drv_wd_start();
    for (;;) {
        bg_log_poll();
        if (clock_time_exceed(voltage_tick, 200000u)) {
            voltage_detect(false);
            voltage_tick = clock_time();
        }
        ev_main();
        drv_wd_clear();
        tl_zbTaskProcedure();
        drv_wd_clear();
        bg_pm_idle(app_awake);
    }
}

