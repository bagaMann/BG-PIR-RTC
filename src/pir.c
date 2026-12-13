#include "zb_common.h"
#include "zcl_include.h"
#include "bg_pir.h"

#define QUEUE_RETRIES 2
#define QUEUE_RETRY_US 80000
#if APS_BINDING_TABLE_NUM > 32
#error Too many APS binding entries for the pending mask
#endif

u8 bg_occupancy;
static bool was_joined;
static u32 retry_at;
static u32 edge_tick;
static u8 retries_left;
static u32 pending;
u8 bg_pir_pin;
static u8 detections;
static u32 window_start, last_fall;

/* Separate NV item in the SDK application module, cleared by factory reset. */
#define PIR_CONFIG_NV_ITEM 0x70

u16 bg_pir_clear_delay;
u16 bg_pir_confirm_delay;
u8 bg_pir_threshold = 1;

static u8 saved_config[5] = {0, 0, 0, 0, 1};

void bg_pir_load_config(void)
{
    u8 data[5];
    if (nv_flashReadNew(1, NV_MODULE_APP, PIR_CONFIG_NV_ITEM, sizeof(data), data) != NV_SUCC)
        return;
    u16 clear_delay = (u16)data[0] | ((u16)data[1] << 8);
    u16 confirm_delay = (u16)data[2] | ((u16)data[3] << 8);
    if (clear_delay == 0xffff || confirm_delay == 0xffff || !data[4] || data[4] == 0xff)
        return;
    bg_pir_clear_delay = clear_delay;
    bg_pir_confirm_delay = confirm_delay;
    bg_pir_threshold = data[4];
    memcpy(saved_config, data, sizeof(data));
}

void bg_pir_save_config(void)
{
    u8 data[5] = {
        (u8)bg_pir_clear_delay, (u8)(bg_pir_clear_delay >> 8),
        (u8)bg_pir_confirm_delay, (u8)(bg_pir_confirm_delay >> 8), bg_pir_threshold,
    };
    if (!memcmp(saved_config, data, sizeof(data)))
        return;
    nv_sts_t status = nv_flashWriteNew(1, NV_MODULE_APP, PIR_CONFIG_NV_ITEM, sizeof(data), data);
    if (status == NV_SUCC)
        memcpy(saved_config, data, sizeof(data));
    else
        printf("[PIR] config save failed st=%02x\r\n", status);
}

static u8 filter_pir(u8 pin, u32 now)
{
    static u8 last_pin;
    static u8 last_threshold = 1;
    static u16 last_confirm_delay;

    bool rising = pin && !last_pin;
    if (!pin && last_pin)
        last_fall = now;
    last_pin = pin;

    if (last_threshold != bg_pir_threshold || last_confirm_delay != bg_pir_confirm_delay) {
        detections = 0;
        rising = pin;
        last_threshold = bg_pir_threshold;
        last_confirm_delay = bg_pir_confirm_delay;
    }

    if (bg_occupancy)
        return pin || now - last_fall < (u32)bg_pir_clear_delay * 1000u;

    if (!bg_pir_confirm_delay)
        return pin && bg_pir_threshold == 1;

    if (detections && now - window_start >= (u32)bg_pir_confirm_delay * 1000u) {
        bool confirmed = detections >= bg_pir_threshold;
        detections = 0;
        if (confirmed)
            return 1;
    }

    if (rising) {
        if (!detections)
            window_start = now;
        if (detections < bg_pir_threshold)
            ++detections;
    }
    return 0;
}

static bool occupancy_binding(const aps_binding_entry_t *entry)
{
    return entry->used && entry->srcEp == BG_EP &&
           entry->clusterId == ZCL_CLUSTER_MS_OCCUPANCY_SENSING &&
           entry->dstAddrMode == APS_LONG_DSTADDR_WITHEP &&
           entry->dstExtAddrInfo.dstEp >= 1 && entry->dstExtAddrInfo.dstEp <= 240;
}

static void send_pending(void)
{
    const aps_binding_entry_t *table = aps_bindingTblEntryGet();
    u8 attempt = QUEUE_RETRIES + 1 - retries_left;

    for (u8 slot = 0; slot < APS_BINDING_TABLE_NUM; ++slot) {
        u32 bit = 1u << slot;
        if (!(pending & bit))
            continue;
        const aps_binding_entry_t *entry = &table[slot];
        if (!occupancy_binding(entry)) {
            pending &= ~bit;
            continue;
        }

        epInfo_t dst;
        TL_SETSTRUCTCONTENT(dst, 0);
        dst.profileId = HA_PROFILE_ID;
        dst.dstAddrMode = APS_LONG_DSTADDR_WITHEP;
        dst.dstEp = entry->dstExtAddrInfo.dstEp;
        memcpy(dst.dstAddr.extAddr, entry->dstExtAddrInfo.extAddr, sizeof(extAddr_t));
        dst.txOptions = APS_TX_OPT_ACK_TX;
        status_t status = zcl_sendReportCmd(BG_EP, &dst, TRUE, ZCL_FRAME_SERVER_CLIENT_DIR,
                ZCL_CLUSTER_MS_OCCUPANCY_SENSING, ZCL_ATTRID_OCCUPANCY,
                ZCL_DATA_TYPE_BITMAP8, &bg_occupancy);
        if (status == ZCL_STA_SUCCESS || !retries_left)
            pending &= ~bit;
        const u8 *ieee = dst.dstAddr.extAddr;
        printf("[PIR] queue slot=%d dst=%02x%02x%02x%02x%02x%02x%02x%02x/%d occ=%d try=%d dt_us=%d st=%02x\r\n",
               slot, ieee[7], ieee[6], ieee[5], ieee[4], ieee[3], ieee[2], ieee[1], ieee[0],
               dst.dstEp, bg_occupancy, attempt,
               (int)((clock_time() - edge_tick) / CLOCK_16M_SYS_TIMER_CLK_1US), status);
    }
    retry_at = clock_time();
}

void bg_pir_poll(void)
{
    bool joined = zb_isDeviceJoinedNwk();
    u8 pin = gpio_read(PIR_PIN) != 0;
    bg_pir_pin = pin;
    u32 tick = clock_time();
    u8 occupancy = filter_pir(pin, bg_clock_ms(tick));
    bool changed = occupancy != bg_occupancy;
    if (changed || (joined && !was_joined)) {
        edge_tick = tick;
        bg_occupancy = occupancy;
        pending = 0;
        if (joined) {
            const aps_binding_entry_t *table = aps_bindingTblEntryGet();
            for (u8 i = 0; i < APS_BINDING_TABLE_NUM; ++i)
                if (occupancy_binding(&table[i]))
                    pending |= 1u << i;
            if (pending) {
                retries_left = QUEUE_RETRIES;
                send_pending();
            } else {
                printf("[PIR] no 0406 unicast binding\r\n");
            }
        }
        printf("[PIR] pin=%d occ=%d edge=%d\r\n", pin, bg_occupancy, changed);
    } else if (joined && pending && clock_time_exceed(retry_at, QUEUE_RETRY_US)) {
        --retries_left;
        send_pending();
    }
    was_joined = joined;
}

u32 bg_pir_sleep_ms(void)
{
    if (pending)
        return 0; /* Finish the short 80 ms queue retry before sleeping. */
    u32 now = bg_clock_ms(clock_time());
    u32 elapsed;
    u32 limit;
    if (bg_occupancy && !bg_pir_pin && bg_pir_clear_delay) {
        elapsed = now - last_fall;
        limit = (u32)bg_pir_clear_delay * 1000u;
    } else if (!bg_occupancy && detections && bg_pir_confirm_delay) {
        elapsed = now - window_start;
        limit = (u32)bg_pir_confirm_delay * 1000u;
    } else {
        return 60000;
    }
    return elapsed >= limit ? 0 : (limit - elapsed < 60000 ? limit - elapsed : 60000);
}

void bg_pir_confirm(void *arg)
{
    const apsdeDataConf_t *conf = arg;
    if (!conf || conf->dstAddrMode == APS_SHORT_GROUPADDR_NOEP)
        return;
    if (conf->clusterId == ZCL_CLUSTER_MS_OCCUPANCY_SENSING ||
        conf->clusterId == ZCL_CLUSTER_GEN_POWER_CFG ||
        conf->clusterId == 0x0402 || conf->clusterId == 0x0405 ||
        conf->clusterId == ZCL_CLUSTER_GEN_ON_OFF ||
        conf->clusterId == ZCL_CLUSTER_GEN_LEVEL_CONTROL ||
        conf->clusterId == ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT)
        printf("[APS] cluster=%04x ep=%d seq=%d st=%02x\r\n",
               conf->clusterId, conf->dstEndpoint, conf->apsCnt, conf->status);
}

