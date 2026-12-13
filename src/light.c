#include "zb_common.h"
#include "zcl_include.h"
#include "bg_pir.h"

#define LIGHT_CONFIG_NV_ITEM 0x71
#define SCENE_CONFIG_NV_ITEM 0x72
#define LUX_CONFIG_NV_ITEM 0x73
#define GROUP_REPEAT_US 400000
#define LIGHT_TRANSITION_DS 30 /* ZCL unit is 100 ms. */
#define LIGHT_QUEUE_RETRIES 2
#define LIGHT_QUEUE_RETRY_US 80000
#if APS_BINDING_TABLE_NUM > 32
#error Too many APS binding entries for the light pending mask
#endif

bg_light_config_t bg_light_config = {255, 0, 1, 1};
static bg_light_config_t saved_config = {255, 0, 1, 1};
bg_scene_config_t bg_scene_config = {0, 1, 2};
static bg_scene_config_t saved_scene_config = {0, 1, 2};
/* Keep the on-flash layout of 0x71 and 0x72 for upgrades from 1.0.16. */
#define LUX_DEFAULTS {0, 65534, 30, 0, 3, 1}
bg_lux_config_t bg_lux_config = LUX_DEFAULTS;
static bg_lux_config_t saved_lux_config = LUX_DEFAULTS;
u8 bg_light_on;
u8 bg_light_level = 0xff;

static u32 pending;
static u32 retry_at;
static u8 retries_left;
static u8 target_level;
static u8 target_scene;
static bool scene_mode;
static bool target_on;
static bool lux_blocked;

/* A PIR transition may arrive while the parent link is recovering. Keep only
 * the latest state in retained RAM and consume it once when joined again. */
static bool deferred_pir;
static u8 deferred_occupancy;

typedef enum {
    CTRL_NONE, CTRL_NETWORK_WAIT, CTRL_CONTROL_OFF, CTRL_LUX_BLOCKED,
    CTRL_STATE_DISABLED, CTRL_NO_BINDING, CTRL_QUEUE_WAIT, CTRL_QUEUED, CTRL_QUEUE_FAILED,
} control_reason_t;
static struct {
    u32 events, deferred, actions, queued_batches;
    u32 event_ms, decision_ms;
    u8 occupancy;
    control_reason_t reason;
} control_stats;

static const char *control_reason(control_reason_t reason)
{
    switch (reason) {
    case CTRL_NETWORK_WAIT: return "network_wait";
    case CTRL_CONTROL_OFF: return "control_off";
    case CTRL_LUX_BLOCKED: return "lux_blocked";
    case CTRL_STATE_DISABLED: return "state_disabled";
    case CTRL_NO_BINDING: return "no_binding";
    case CTRL_QUEUE_WAIT: return "queue_wait";
    case CTRL_QUEUED: return "queued";
    case CTRL_QUEUE_FAILED: return "queue_failed";
    default: return "none";
    }
}

static void control_decision(control_reason_t reason)
{
    control_stats.reason = reason;
    control_stats.decision_ms = bg_clock_ms(clock_time());
    if (reason == CTRL_QUEUED) ++control_stats.queued_batches;
    printf("[CTRL] occ=%d reason=%s deferred=%d\r\n",
           bg_occupancy, control_reason(reason), deferred_pir);
}

/* Read only when SWS already blocks sleep. Retain the latest decision so a
 * reader can inspect the morning event without staying connected overnight. */
void bg_light_log_stats(void)
{
    printf("[CTRLSTAT] events=%d deferred=%d actions=%d queued_batches=%d\r\n",
           (int)control_stats.events, (int)control_stats.deferred,
           (int)control_stats.actions, (int)control_stats.queued_batches);
    printf("[CTRLSTAT] event_ms=%d occ=%d decision_ms=%d reason=%s waiting=%d\r\n",
           (int)control_stats.event_ms, control_stats.occupancy,
           (int)control_stats.decision_ms, control_reason(control_stats.reason), deferred_pir);
    printf("[CTRLSTAT] joined=%d control=%d enable_occ=%d enable_unocc=%d lux_enabled=%d lux_blocked=%d scene=%d\r\n",
           zb_isDeviceJoinedNwk(), bg_lux_config.occupancy_control,
           bg_light_config.enable_occupied, bg_light_config.enable_unoccupied,
           bg_lux_config.enabled, lux_blocked, bg_scene_config.on);
}

typedef enum {
    LIGHT_IDLE,
    LIGHT_PIR,
    LIGHT_LUX_LOW,
    LIGHT_LUX_HIGH,
} light_action_t;

static light_action_t current_action;

static const char *light_reason(void)
{
    if (current_action == LIGHT_LUX_LOW)
        return "lux_low";
    if (current_action == LIGHT_LUX_HIGH)
        return "lux_high";
    return "pir";
}

typedef struct {
    u16 group;
    u16 cluster;
} group_target_t;

static group_target_t group_targets[APS_BINDING_TABLE_NUM];
static u8 group_count;
static u32 group_sent_at;

void bg_light_load_config(void)
{
    bg_light_config_t data;
    if (nv_flashReadNew(1, NV_MODULE_APP, LIGHT_CONFIG_NV_ITEM, sizeof(data), (u8 *)&data) == NV_SUCC &&
        data.enable_occupied <= 1 && data.enable_unoccupied <= 1) {
        bg_light_config = data;
        saved_config = data;
    }

    bg_scene_config_t scene;
    if (nv_flashReadNew(1, NV_MODULE_APP, SCENE_CONFIG_NV_ITEM, sizeof(scene), (u8 *)&scene) == NV_SUCC &&
        scene.on <= 1) {
        bg_scene_config = scene;
        saved_scene_config = scene;
    }

    bg_lux_config_t lux;
    if (nv_flashReadNew(1, NV_MODULE_APP, LUX_CONFIG_NV_ITEM, sizeof(lux), (u8 *)&lux) == NV_SUCC &&
        lux.min_lux < lux.max_lux && lux.max_lux != 0xffff &&
        lux.enabled <= 1 && lux.occupancy_control <= 1) {
        bg_lux_config = lux;
        saved_lux_config = lux;
    }
}

void bg_light_save_config(void)
{
    if (memcmp(&saved_config, &bg_light_config, sizeof(saved_config))) {
        nv_sts_t status = nv_flashWriteNew(1, NV_MODULE_APP, LIGHT_CONFIG_NV_ITEM,
                sizeof(bg_light_config), (u8 *)&bg_light_config);
        if (status == NV_SUCC)
            saved_config = bg_light_config;
        else
            printf("[LIGHT] config save failed st=%02x\r\n", status);
    }

    if (memcmp(&saved_scene_config, &bg_scene_config, sizeof(saved_scene_config))) {
        nv_sts_t status = nv_flashWriteNew(1, NV_MODULE_APP, SCENE_CONFIG_NV_ITEM,
                sizeof(bg_scene_config), (u8 *)&bg_scene_config);
        if (status == NV_SUCC)
            saved_scene_config = bg_scene_config;
        else
            printf("[SCENE] config save failed st=%02x\r\n", status);
    }

    if (memcmp(&saved_lux_config, &bg_lux_config, sizeof(saved_lux_config))) {
        nv_sts_t status = nv_flashWriteNew(1, NV_MODULE_APP, LUX_CONFIG_NV_ITEM,
                sizeof(bg_lux_config), (u8 *)&bg_lux_config);
        if (status == NV_SUCC)
            saved_lux_config = bg_lux_config;
        else
            printf("[LUX_CTRL] config save failed st=%02x\r\n", status);
    }
}

static bool light_cluster(u16 cluster)
{
    return cluster == ZCL_CLUSTER_GEN_LEVEL_CONTROL ||
           (cluster == ZCL_CLUSTER_GEN_ON_OFF && current_action != LIGHT_LUX_LOW);
}

static bool light_binding(const aps_binding_entry_t *entry)
{
    return entry->used && entry->srcEp == LIGHT_EP &&
           entry->dstAddrMode == APS_LONG_DSTADDR_WITHEP &&
           entry->dstExtAddrInfo.dstEp >= 1 && entry->dstExtAddrInfo.dstEp <= 240 &&
           light_cluster(entry->clusterId);
}

static bool shadowed_by_level(const aps_binding_entry_t *table, const aps_binding_entry_t *entry)
{
    if (entry->clusterId != ZCL_CLUSTER_GEN_ON_OFF)
        return false;

    for (u8 i = 0; i < APS_BINDING_TABLE_NUM; ++i) {
        const aps_binding_entry_t *other = &table[i];
        if (other->clusterId == ZCL_CLUSTER_GEN_LEVEL_CONTROL && light_binding(other) &&
            other->dstExtAddrInfo.dstEp == entry->dstExtAddrInfo.dstEp &&
            !memcmp(other->dstExtAddrInfo.extAddr, entry->dstExtAddrInfo.extAddr, sizeof(extAddr_t)))
            return true;
    }
    return false;
}

static void collect_groups(const aps_binding_entry_t *table)
{
    for (u8 slot = 0; slot < APS_BINDING_TABLE_NUM; ++slot) {
        const aps_binding_entry_t *entry = &table[slot];
        if (!entry->used || entry->srcEp != LIGHT_EP || entry->dstAddrMode != APS_SHORT_GROUPADDR_NOEP ||
            !entry->groupAddr || entry->groupAddr > 0xfff7)
            continue;

        u16 cluster = entry->clusterId;
        if (scene_mode ? cluster != ZCL_CLUSTER_GEN_SCENES :
                !light_cluster(cluster))
            continue;

        u8 index = 0;
        while (index < group_count && group_targets[index].group != entry->groupAddr)
            ++index;

        if (index == group_count) {
            group_targets[index] = (group_target_t){entry->groupAddr, cluster};
            ++group_count;
        } else if (cluster == ZCL_CLUSTER_GEN_LEVEL_CONTROL) {
            group_targets[index].cluster = cluster;
        }
    }
}

static bool send_groups(u8 attempt)
{
    bool queued = false;
    for (u8 i = 0; i < group_count; ++i) {
        const group_target_t *target = &group_targets[i];
        epInfo_t dst;
        TL_SETSTRUCTCONTENT(dst, 0);
        dst.profileId = HA_PROFILE_ID;
        dst.dstAddrMode = APS_SHORT_GROUPADDR_NOEP;
        dst.dstAddr.shortAddr = target->group;

        bool level = target->cluster == ZCL_CLUSTER_GEN_LEVEL_CONTROL;
        u8 payload[3] = {target_level, LO_UINT16(LIGHT_TRANSITION_DS), HI_UINT16(LIGHT_TRANSITION_DS)};
        u8 command = level ? ZCL_CMD_LEVEL_MOVE_TO_LEVEL_WITH_ON_OFF :
            (target_on ? ZCL_CMD_ONOFF_ON : ZCL_CMD_ONOFF_OFF);
        if (scene_mode) {
            payload[0] = LO_UINT16(target->group);
            payload[1] = HI_UINT16(target->group);
            payload[2] = target_scene;
            command = ZCL_CMD_SCENE_RECALL_SCENE;
        }

        status_t status = zcl_sendCmd(LIGHT_EP, &dst, target->cluster, command, TRUE,
                ZCL_FRAME_CLIENT_SERVER_DIR, TRUE, MANUFACTURER_CODE_NONE, ZCL_SEQ_NUM,
                level || scene_mode ? sizeof(payload) : 0, payload);
        queued |= status == ZCL_STA_SUCCESS;

        if (scene_mode) {
            printf("[SCENE] group=%04x scene=%d occ=%d tx=%d/2 reason=%s st=%02x\r\n",
                   target->group, target_scene, bg_occupancy, attempt, light_reason(), status);
        } else {
            if (status == ZCL_STA_SUCCESS) {
                if (level)
                    bg_light_level = target_level;
                bg_light_on = level ? target_level != 0 : target_on;
            }
            printf("[GROUP] group=%04x cluster=%04x cmd=%02x value=%d tx=%d/2 reason=%s st=%02x\r\n",
                   target->group, target->cluster, command, level ? target_level : target_on,
                   attempt, light_reason(), status);
        }
    }
    return queued;
}

static bool send_pending(const aps_binding_entry_t *table)
{
    bool queued = false;
    for (u8 slot = 0; slot < APS_BINDING_TABLE_NUM; ++slot) {
        u32 bit = 1u << slot;
        if (!(pending & bit))
            continue;

        const aps_binding_entry_t *entry = &table[slot];
        if (!light_binding(entry) || shadowed_by_level(table, entry)) {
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

        bool level = entry->clusterId == ZCL_CLUSTER_GEN_LEVEL_CONTROL;
        u8 payload[] = {target_level, LO_UINT16(LIGHT_TRANSITION_DS), HI_UINT16(LIGHT_TRANSITION_DS)};
        u8 command = level ? ZCL_CMD_LEVEL_MOVE_TO_LEVEL_WITH_ON_OFF :
            (target_on ? ZCL_CMD_ONOFF_ON : ZCL_CMD_ONOFF_OFF);
        status_t status = zcl_sendCmd(LIGHT_EP, &dst, entry->clusterId, command, TRUE,
                ZCL_FRAME_CLIENT_SERVER_DIR, TRUE, MANUFACTURER_CODE_NONE, ZCL_SEQ_NUM,
                level ? sizeof(payload) : 0, payload);
        if (status == ZCL_STA_SUCCESS) {
            queued = true;
            if (level)
                bg_light_level = target_level;
            bg_light_on = level ? target_level != 0 : target_on;
        }
        if (status == ZCL_STA_SUCCESS || !retries_left)
            pending &= ~bit;

        const u8 *ieee = dst.dstAddr.extAddr;
        printf("[LIGHT] queue slot=%d dst=%02x%02x%02x%02x%02x%02x%02x%02x/%d cluster=%04x cmd=%02x value=%d try=%d reason=%s st=%02x\r\n",
               slot, ieee[7], ieee[6], ieee[5], ieee[4], ieee[3], ieee[2], ieee[1], ieee[0],
               dst.dstEp, entry->clusterId, command, level ? target_level : target_on,
               LIGHT_QUEUE_RETRIES + 1 - retries_left, light_reason(), status);
    }
    retry_at = clock_time();
    return queued;
}

static light_action_t poll_lux(bool joined, bool new_sample, u16 lux)
{
    static bool waiting;
    static bool below_min;
    static u32 started_ms;
    /* A changed threshold or duration starts a new measurement window. */
    static u16 wait_max;
    static u8 wait_delay;

    const bg_lux_config_t *cfg = &bg_lux_config;
    bool active = joined && cfg->enabled && cfg->occupancy_control;
    if (waiting && (!active || bg_occupancy || (new_sample && (lux == 0xffff || lux < cfg->max_lux)) ||
                    wait_max != cfg->max_lux || wait_delay != cfg->delay_seconds)) {
        const char *reason = !active ? "disabled" : bg_occupancy ? "occupied" :
            ((new_sample && lux == 0xffff) ? "invalid" :
             (wait_max != cfg->max_lux || wait_delay != cfg->delay_seconds) ? "config" : "below_max");
        printf("[LUX_CTRL] timer_cancel lux=%d reason=%s\r\n", lux, reason);
        waiting = false;
    }

    if (!cfg->enabled) {
        lux_blocked = false;
        below_min = false;
    }
    if (!active || !new_sample || lux == 0xffff)
        return LIGHT_IDLE;

    if (lux < cfg->min_lux) {
        if (!below_min) {
            below_min = true;
            lux_blocked = false;
            printf("[LUX_CTRL] unlock lux=%d min=%d action=unoccupied\r\n", lux, cfg->min_lux);
            /* Unlock while occupied, but never replace its PIR ON with an
             * unoccupied target just because this sample crossed Min. */
            return bg_occupancy ? LIGHT_IDLE : LIGHT_LUX_LOW;
        }
        return LIGHT_IDLE;
    }
    below_min = false;

    if (lux_blocked || bg_occupancy)
        return LIGHT_IDLE;

    if (!waiting && lux <= cfg->max_lux)
        return LIGHT_IDLE;

    u32 now = bg_clock_ms(clock_time());
    if (!waiting) {
        waiting = true;
        wait_max = cfg->max_lux;
        wait_delay = cfg->delay_seconds;
        started_ms = now;
        printf("[LUX_CTRL] timer_start lux=%d max=%d delay_s=%d\r\n", lux, wait_max, wait_delay);
    }
    if (now - started_ms < (u32)wait_delay * 1000u)
        return LIGHT_IDLE;

    waiting = false;
    lux_blocked = true;
    printf("[LUX_CTRL] lock lux=%d max=%d action=off\r\n", lux, wait_max);
    return LIGHT_LUX_HIGH;
}

static bool start_light_action(light_action_t action)
{
    ++control_stats.actions;
    current_action = action;
    pending = 0;
    group_count = 0;
    scene_mode = bg_scene_config.on;
    target_on = action == LIGHT_PIR && bg_occupancy;
    target_scene = action == LIGHT_LUX_HIGH ? bg_lux_config.off_scene :
        (target_on ? bg_scene_config.occupied : bg_scene_config.unoccupied);
    target_level = action == LIGHT_LUX_HIGH ? 0 :
        (target_on ? bg_light_config.level_occupied : bg_light_config.level_unoccupied);
    if (target_level == 255)
        target_level = 254;

    const aps_binding_entry_t *table = aps_bindingTblEntryGet();
    collect_groups(table);
    bool queued = send_groups(1);
    group_sent_at = clock_time();

    if (!scene_mode) {
        for (u8 slot = 0; slot < APS_BINDING_TABLE_NUM; ++slot)
            if (light_binding(&table[slot]) && !shadowed_by_level(table, &table[slot]))
                pending |= 1u << slot;

        retries_left = LIGHT_QUEUE_RETRIES;
        if (pending)
            queued |= send_pending(table);
    }
    if (!group_count && !pending && action != LIGHT_PIR && !queued)
        printf("[LUX_CTRL] no_binding reason=%s\r\n", light_reason());
    control_decision(queued ? CTRL_QUEUED :
        (pending || group_count ? CTRL_QUEUE_WAIT : CTRL_NO_BINDING));
    return queued;
}

bool bg_light_poll(bool occupancy_changed, bool joined, bool new_sample, u16 lux)
{
    if (occupancy_changed) {
        ++control_stats.events;
        control_stats.event_ms = bg_clock_ms(clock_time());
        control_stats.occupancy = bg_occupancy;
    }
    light_action_t action = poll_lux(joined, new_sample, lux);
    bool pir_allowed = !lux_blocked &&
        (bg_occupancy ? bg_light_config.enable_occupied : bg_light_config.enable_unoccupied);

    if (!bg_lux_config.occupancy_control) {
        bool had_event = occupancy_changed || deferred_pir;
        deferred_pir = false;
        pending = 0;
        group_count = 0;
        if (had_event) control_decision(CTRL_CONTROL_OFF);
        return false;
    }
    if (!joined) {
        if (occupancy_changed) {
            deferred_pir = true;
            deferred_occupancy = bg_occupancy;
            ++control_stats.deferred;
            control_decision(CTRL_NETWORK_WAIT);
        }
        pending = 0;
        group_count = 0;
        return false;
    }
    if (deferred_pir) {
        /* A later OFF supersedes a stored ON. Never send an obsolete target. */
        occupancy_changed |= deferred_occupancy == bg_occupancy;
        deferred_pir = false;
    }
    if (occupancy_changed && !pir_allowed)
        control_decision(lux_blocked ? CTRL_LUX_BLOCKED : CTRL_STATE_DISABLED);
    if (action != LIGHT_IDLE)
        return start_light_action(action);
    if (occupancy_changed && pir_allowed)
        return start_light_action(LIGHT_PIR);

    if (scene_mode != (bg_scene_config.on != 0) ||
        (current_action == LIGHT_PIR ? !pir_allowed : !bg_lux_config.enabled)) {
        pending = 0;
        group_count = 0;
        return false;
    }

    bool queued = false;
    bool tried = false;
    if (pending && clock_time_exceed(retry_at, LIGHT_QUEUE_RETRY_US)) {
        tried = true;
        --retries_left;
        queued = send_pending(aps_bindingTblEntryGet());
    }
    if (group_count && clock_time_exceed(group_sent_at, GROUP_REPEAT_US)) {
        tried = true;
        queued |= send_groups(2);
        group_count = 0;
    }
    if (queued) control_decision(CTRL_QUEUED);
    else if (tried && !pending && !group_count) control_decision(CTRL_QUEUE_FAILED);
    return queued;
}


bool bg_light_busy(void)
{
    return pending || group_count;
}
