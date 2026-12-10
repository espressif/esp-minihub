/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Matter Bridge role: commissionable Matter server + Aggregator. MiniHub
 * catalog types become bridged endpoints via model/matter_bridge_*.csv
 * (generated matter_bridge_map.gen.h) + codec table below.
 * Mutually exclusive with CONFIG_MINIHUB_MATTER_ROLE_COMMISSIONER.
 */

#include "sdkconfig.h"

#if CONFIG_MINIHUB_MATTER_ROLE_BRIDGE

#include "minihub_matter.h"

#include <cmath>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "minihub_core.h"

#include <app-common/zap-generated/ids/Attributes.h>
#include <app-common/zap-generated/ids/Clusters.h>
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <esp_matter.h>
#include <esp_matter_bridge.h>
#include <platform/CHIPDeviceLayer.h>
#include <setup_payload/OnboardingCodesUtil.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>

#include "matter_bridge_map.gen.h"

using namespace esp_matter;
using namespace esp_matter::attribute;
using namespace esp_matter::endpoint;
using namespace chip::app::Clusters;

static const char *TAG = "matter_bridge";

/* One slot per MiniHub point; dynamic EP budget checked below. */
#if CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT < \
    (MINIHUB_MAX_POINTS + CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT + 1)
#error "CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT must be >= MINIHUB_MAX_POINTS + AGGREGATOR + 1"
#endif

typedef struct {
    char point_id[MINIHUB_POINT_ID_MAX];
    char type[MINIHUB_TYPE_MAX];
    uint16_t endpoint_id;
    uint32_t device_type_id;
    uint8_t create_kind;
    esp_matter_bridge::device_t *dev;
    bool in_use;
    /* Last Matter→Hub OnOff we applied. Level while off must NOT call
     * set_brightness — miot treats that as power-on and the lamp jumps.
     * power_settle_start: ignore conflicting Hub→Matter power echoes.
     * power_hub_matched: Hub has confirmed desired power once; until then
     * never adopt Hub "off" after a Matter On (miot poll flakes). */
    bool power_on;
    bool power_known;
    bool power_hub_matched;
    TickType_t power_settle_start; /* 0 = inactive */
} bridge_slot_t;

typedef esp_err_t (*codec_report_fn)(uint16_t endpoint_id, const char *str_val);
typedef esp_err_t (*codec_apply_fn)(const char *point_id, const char *param, const esp_matter_attr_val_t *val);

typedef struct {
    uint32_t cluster_id;
    uint32_t attribute_id; /* Matter→Hub listens here; 0 = report-only / no write path */
    codec_report_fn report;
    codec_apply_fn apply;
} codec_ops_t;

static bool s_started;
static bool s_ready;
static char s_last_error[96];
static node_t *s_node;
static uint16_t s_aggregator_ep = chip::kInvalidEndpointId;
static bridge_slot_t s_slots[MINIHUB_MAX_POINTS];
static size_t s_slot_count;
static SemaphoreHandle_t s_mu;
static bool s_updating_from_matter;
/* Extra settle after OnOff→Off (cloud miot is slow; Google may write Level later).
 * Primary guard is slot.power_on — see codec_level_apply. 0 = inactive. */
static TickType_t s_suppress_level_start;
static const TickType_t k_suppress_level_ticks = pdMS_TO_TICKS(3000);
static const TickType_t k_power_settle_ticks = pdMS_TO_TICKS(5000);

static bool slot_power_settling(const bridge_slot_t *slot)
{
    if (!slot || slot->power_settle_start == 0) {
        return false;
    }
    TickType_t elapsed = xTaskGetTickCount() - slot->power_settle_start;
    return elapsed < k_power_settle_ticks;
}

/* Persist point_id ↔ Matter endpoint so Google Home keeps the same parts
 * across Hub reboot (boot-time factory_reset was wiping ids → "offline"). */
typedef struct {
    uint16_t endpoint_id;
    char point_id[MINIHUB_POINT_ID_MAX];
} bridge_pmap_entry_t;

#define MH_BRIDGE_NVS_NS "mh_mtr_br"
#define MH_BRIDGE_NVS_KEY "pmap"

static bridge_pmap_entry_t s_pmap[MINIHUB_MAX_POINTS];
static size_t s_pmap_count;

static bridge_slot_t *find_slot_by_point(const char *point_id);

static void set_error(const char *msg)
{
    if (!msg) {
        s_last_error[0] = '\0';
        return;
    }
    strncpy(s_last_error, msg, sizeof(s_last_error) - 1);
    s_last_error[sizeof(s_last_error) - 1] = '\0';
}

/* HTTP / event paths must not wait on ChipStackLock: if the CHIP task hangs
 * mid-commissioning (e.g. AttestationRequest), any waiter freezes the Hub Web
 * UI. Non-blocking TryLock — busy ⇒ return immediately. */
class TryChipStackLock {
public:
    TryChipStackLock() : locked_(chip::DeviceLayer::PlatformMgr().TryLockChipStack()) {}
    ~TryChipStackLock()
    {
        if (locked_) {
            chip::DeviceLayer::PlatformMgr().UnlockChipStack();
        }
    }
    bool locked() const
    {
        return locked_;
    }
    TryChipStackLock(const TryChipStackLock &) = delete;
    TryChipStackLock &operator=(const TryChipStackLock &) = delete;

private:
    bool locked_;
};

/* ChipStack busy: defer Matter-side cleanup / open-window to the next poll that
 * can Take the lock (status_json is polled by the Web UI). */
#define PENDING_REMOVE_MAX 16
static esp_matter_bridge::device_t *s_pending_remove[PENDING_REMOVE_MAX];
static size_t s_pending_remove_n;
static bool s_pending_open_window;

static int s_cached_fabric_count;
static bool s_cached_window_open;
static char s_cached_qr[chip::QRCodeBasicSetupPayloadGenerator::kMaxQRCodeBase38RepresentationLength + 1];
static char s_cached_manual[32];
static bool s_status_cache_valid;

static void pending_remove_enqueue(esp_matter_bridge::device_t *dev)
{
    if (!dev) {
        return;
    }
    for (size_t i = 0; i < s_pending_remove_n; i++) {
        if (s_pending_remove[i] == dev) {
            return;
        }
    }
    if (s_pending_remove_n >= PENDING_REMOVE_MAX) {
        ESP_LOGE(TAG, "pending remove overflow — Matter endpoint may linger until reboot");
        return;
    }
    s_pending_remove[s_pending_remove_n++] = dev;
    ESP_LOGW(TAG, "remove_device deferred (pending=%u)", (unsigned)s_pending_remove_n);
}

/* Caller must hold ChipStackLock. */
static void deferred_chip_work_locked(void)
{
    while (s_pending_remove_n > 0) {
        esp_matter_bridge::device_t *dev = s_pending_remove[0];
        for (size_t i = 0; i + 1 < s_pending_remove_n; i++) {
            s_pending_remove[i] = s_pending_remove[i + 1];
        }
        s_pending_remove_n--;
        if (!dev) {
            continue;
        }
        esp_err_t err = esp_matter_bridge::remove_device(dev);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "deferred remove_device: %s", esp_err_to_name(err));
        } else {
            ESP_LOGI(TAG, "deferred remove_device ok (remaining=%u)", (unsigned)s_pending_remove_n);
        }
    }
    if (s_pending_open_window) {
        auto &mgr = chip::Server::GetInstance().GetCommissioningWindowManager();
        if (mgr.IsCommissioningWindowOpen()) {
            s_pending_open_window = false;
            set_error(nullptr);
        } else {
            CHIP_ERROR cerr = mgr.OpenBasicCommissioningWindow();
            if (cerr != CHIP_NO_ERROR) {
                ESP_LOGE(TAG, "deferred OpenBasicCommissioningWindow: %" CHIP_ERROR_FORMAT, cerr.Format());
                /* Keep pending so the next poll retries. */
            } else {
                s_pending_open_window = false;
                set_error(nullptr);
                ESP_LOGI(TAG, "deferred commissioning window opened");
            }
        }
    }
}


static const mh_bridge_type_row_t *type_row(const char *type)
{
    if (!type) {
        return nullptr;
    }
    for (size_t i = 0; i < MH_BRIDGE_TYPE_COUNT; i++) {
        if (strcmp(k_mh_bridge_types[i].type, type) == 0) {
            return &k_mh_bridge_types[i];
        }
    }
    return nullptr;
}

static bool type_supported(const char *type)
{
    return type_row(type) != nullptr;
}

static bool value_is_on(const char *value)
{
    if (!value || !value[0]) {
        return false;
    }
    if (strcmp(value, "on") == 0 || strcmp(value, "true") == 0 || strcmp(value, "1") == 0) {
        return true;
    }
    return atoi(value) > 0;
}

static bool json_to_str(const cJSON *item, char *buf, size_t buf_sz)
{
    if (!item || !buf || buf_sz == 0) {
        return false;
    }
    if (cJSON_IsString(item) && item->valuestring) {
        strncpy(buf, item->valuestring, buf_sz - 1);
        buf[buf_sz - 1] = '\0';
        return true;
    }
    if (cJSON_IsBool(item)) {
        snprintf(buf, buf_sz, "%s", cJSON_IsTrue(item) ? "true" : "false");
        return true;
    }
    if (cJSON_IsNumber(item)) {
        double d = cJSON_GetNumberValue(item);
        if (fabs(d - (double)(int)d) < 1e-6) {
            snprintf(buf, buf_sz, "%d", (int)d);
        } else {
            snprintf(buf, buf_sz, "%g", d);
        }
        return true;
    }
    return false;
}

/* Read props.params.<param>.value; for power also fall back to point->value. */
static bool point_param_str(const minihub_point_t *point, const char *param, char *buf, size_t buf_sz)
{
    if (!point || !param || !buf || buf_sz == 0) {
        return false;
    }
    if (point->props) {
        const cJSON *params = cJSON_GetObjectItemCaseSensitive(point->props, "params");
        const cJSON *entry = params ? cJSON_GetObjectItemCaseSensitive(params, param) : nullptr;
        if (entry) {
            const cJSON *v = cJSON_GetObjectItemCaseSensitive(entry, "value");
            if (v && json_to_str(v, buf, buf_sz)) {
                return true;
            }
            if (json_to_str(entry, buf, buf_sz)) {
                return true;
            }
        }
    }
    if (strcmp(param, "power") == 0 && point->value[0]) {
        strncpy(buf, point->value, buf_sz - 1);
        buf[buf_sz - 1] = '\0';
        return true;
    }
    return false;
}

/* Matter attribute callbacks must not block on miot cloud (~seconds). Queue
 * Hub commands; point.updated on the bus reconciles Matter display state. */
typedef enum {
    HUB_JOB_POWER = 0,
    HUB_JOB_NAMED,
    HUB_JOB_GENERIC,
} hub_job_kind_t;

typedef struct {
    hub_job_kind_t kind;
    char point_id[MINIHUB_POINT_ID_MAX];
    char cmd[32];
    char key[32];
    double num;
    bool on; /* HUB_JOB_POWER */
    uint32_t seq;
} hub_job_t;

#define HUB_CMD_QUEUE_LEN 16
static QueueHandle_t s_hub_cmd_q;
static uint32_t s_hub_cmd_seq;

static void hub_cmd_worker(void *arg)
{
    (void)arg;
    hub_job_t job;
    for (;;) {
        if (xQueueReceive(s_hub_cmd_q, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        cJSON *params = nullptr;
        minihub_command_t c = {};
        strncpy(c.point_id, job.point_id, sizeof(c.point_id) - 1);
        if (job.kind == HUB_JOB_POWER) {
            strncpy(c.cmd, job.on ? "turn_on" : "turn_off", sizeof(c.cmd) - 1);
        } else if (job.kind == HUB_JOB_NAMED) {
            strncpy(c.cmd, job.cmd, sizeof(c.cmd) - 1);
            params = cJSON_CreateObject();
            if (!params) {
                ESP_LOGW(TAG, "hub cmd drop %s (no mem)", job.point_id);
                continue;
            }
            cJSON_AddNumberToObject(params, job.key, job.num);
            c.params = params;
        } else {
            strncpy(c.cmd, "set", sizeof(c.cmd) - 1);
            params = cJSON_CreateObject();
            if (!params) {
                ESP_LOGW(TAG, "hub cmd drop %s (no mem)", job.point_id);
                continue;
            }
            cJSON_AddStringToObject(params, "parameter", job.key);
            cJSON_AddNumberToObject(params, "value", job.num);
            c.params = params;
        }
        esp_err_t err = minihub_command_invoke(&c);
        if (params) {
            cJSON_Delete(params);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "hub cmd %s %s: %s", c.point_id, c.cmd, esp_err_to_name(err));
        }
    }
}

static esp_err_t hub_cmd_queue_ensure(void)
{
    if (s_hub_cmd_q) {
        return ESP_OK;
    }
    s_hub_cmd_q = xQueueCreate(HUB_CMD_QUEUE_LEN, sizeof(hub_job_t));
    if (!s_hub_cmd_q) {
        return ESP_ERR_NO_MEM;
    }
    BaseType_t ok = xTaskCreate(hub_cmd_worker, "mh_mtr_hub", 6144, nullptr, 5, nullptr);
    if (ok != pdPASS) {
        vQueueDelete(s_hub_cmd_q);
        s_hub_cmd_q = nullptr;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t enqueue_hub_job(const hub_job_t *job)
{
    if (!job || !job->point_id[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = hub_cmd_queue_ensure();
    if (err != ESP_OK) {
        return err;
    }
    if (xQueueSend(s_hub_cmd_q, job, 0) != pdTRUE) {
        ESP_LOGW(TAG, "hub cmd queue full; drop %s", job->point_id);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t invoke_power(const char *point_id, bool on)
{
    hub_job_t job = {};
    job.kind = HUB_JOB_POWER;
    job.on = on;
    job.seq = ++s_hub_cmd_seq;
    strncpy(job.point_id, point_id, sizeof(job.point_id) - 1);
    return enqueue_hub_job(&job);
}

static esp_err_t invoke_set_named(const char *point_id, const char *cmd, const char *key, double num)
{
    if (!cmd || !key) {
        return ESP_ERR_INVALID_ARG;
    }
    hub_job_t job = {};
    job.kind = HUB_JOB_NAMED;
    job.num = num;
    job.seq = ++s_hub_cmd_seq;
    strncpy(job.point_id, point_id, sizeof(job.point_id) - 1);
    strncpy(job.cmd, cmd, sizeof(job.cmd) - 1);
    strncpy(job.key, key, sizeof(job.key) - 1);
    return enqueue_hub_job(&job);
}

static esp_err_t invoke_set_generic(const char *point_id, const char *param, double num)
{
    if (!param) {
        return ESP_ERR_INVALID_ARG;
    }
    hub_job_t job = {};
    job.kind = HUB_JOB_GENERIC;
    job.num = num;
    job.seq = ++s_hub_cmd_seq;
    strncpy(job.point_id, point_id, sizeof(job.point_id) - 1);
    strncpy(job.key, param, sizeof(job.key) - 1);
    return enqueue_hub_job(&job);
}

static uint8_t attr_as_u8(const esp_matter_attr_val_t *val)
{
    if (!val || val->is_null()) {
        return 0;
    }
    switch (val->type) {
    case ESP_MATTER_VAL_TYPE_BOOLEAN:
    case ESP_MATTER_VAL_TYPE_NULLABLE_BOOLEAN:
        return val->val.b ? 1 : 0;
    case ESP_MATTER_VAL_TYPE_UINT8:
    case ESP_MATTER_VAL_TYPE_NULLABLE_UINT8:
    case ESP_MATTER_VAL_TYPE_ENUM8:
    case ESP_MATTER_VAL_TYPE_BITMAP8:
        return val->val.u8;
    case ESP_MATTER_VAL_TYPE_INT8:
    case ESP_MATTER_VAL_TYPE_NULLABLE_INT8:
        return (uint8_t)val->val.i8;
    case ESP_MATTER_VAL_TYPE_UINT16:
    case ESP_MATTER_VAL_TYPE_NULLABLE_UINT16:
        return (uint8_t)val->val.u16;
    case ESP_MATTER_VAL_TYPE_INT16:
    case ESP_MATTER_VAL_TYPE_NULLABLE_INT16:
        return (uint8_t)val->val.i16;
    case ESP_MATTER_VAL_TYPE_INT32:
        return (uint8_t)val->val.i32;
    default:
        return 0;
    }
}

static uint16_t attr_as_u16(const esp_matter_attr_val_t *val)
{
    if (!val || val->is_null()) {
        return 0;
    }
    switch (val->type) {
    case ESP_MATTER_VAL_TYPE_UINT16:
    case ESP_MATTER_VAL_TYPE_NULLABLE_UINT16:
    case ESP_MATTER_VAL_TYPE_ENUM16:
    case ESP_MATTER_VAL_TYPE_BITMAP16:
        return val->val.u16;
    case ESP_MATTER_VAL_TYPE_UINT8:
    case ESP_MATTER_VAL_TYPE_NULLABLE_UINT8:
        return val->val.u8;
    case ESP_MATTER_VAL_TYPE_INT16:
    case ESP_MATTER_VAL_TYPE_NULLABLE_INT16:
        return (uint16_t)val->val.i16;
    case ESP_MATTER_VAL_TYPE_INT32:
        return (uint16_t)val->val.i32;
    case ESP_MATTER_VAL_TYPE_UINT32:
        return (uint16_t)val->val.u32;
    default:
        return attr_as_u8(val);
    }
}

/* ---- codecs ---- */

static esp_err_t codec_onoff_report(uint16_t endpoint_id, const char *str_val)
{
    esp_matter_attr_val_t val = esp_matter_bool(value_is_on(str_val));
    return attribute::report(endpoint_id, OnOff::Id, OnOff::Attributes::OnOff::Id, &val);
}

static void slot_note_matter_power(bridge_slot_t *slot, bool on)
{
    if (!slot) {
        return;
    }
    slot->power_on = on;
    slot->power_known = true;
    slot->power_hub_matched = false;
    slot->power_settle_start = xTaskGetTickCount();
    if (slot->power_settle_start == 0) {
        slot->power_settle_start = 1;
    }
    if (!on) {
        s_suppress_level_start = xTaskGetTickCount();
        if (s_suppress_level_start == 0) {
            s_suppress_level_start = 1;
        }
    } else {
        s_suppress_level_start = 0;
    }
}

static esp_err_t codec_onoff_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)param;
    bool on = false;
    if (val->type == ESP_MATTER_VAL_TYPE_BOOLEAN ||
        val->type == ESP_MATTER_VAL_TYPE_NULLABLE_BOOLEAN) {
        on = !val->is_null() && val->val.b;
    } else {
        on = attr_as_u8(val) != 0;
    }
    bridge_slot_t *slot = find_slot_by_point(point_id);
    if (slot && slot->power_known && slot->power_on == on) {
        ESP_LOGD(TAG, "skip duplicate OnOff %s → %s", point_id ? point_id : "?", on ? "on" : "off");
        return ESP_OK;
    }
    slot_note_matter_power(slot, on);
    ESP_LOGI(TAG, "Matter→Hub OnOff %s → %s", point_id ? point_id : "?", on ? "on" : "off");
    return invoke_power(point_id, on);
}

static esp_err_t codec_level_report(uint16_t endpoint_id, const char *str_val)
{
    int pct = str_val ? atoi(str_val) : 0;
    if (pct < 0) {
        pct = 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    /* Matter CurrentLevel is nullable uint8: 1..254 ≈ 0..100% */
    uint8_t level = (pct <= 0) ? 1 : (uint8_t)((pct * 254 + 50) / 100);
    if (level < 1) {
        level = 1;
    }
    esp_matter_attr_val_t val = esp_matter_nullable_uint8(nullable<uint8_t>(level));
    return attribute::report(endpoint_id, LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id, &val);
}

static bool level_apply_suppressed(void)
{
    if (s_suppress_level_start == 0) {
        return false;
    }
    TickType_t elapsed = xTaskGetTickCount() - s_suppress_level_start;
    if (elapsed < k_suppress_level_ticks) {
        return true;
    }
    s_suppress_level_start = 0;
    return false;
}

static esp_err_t codec_level_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)param;
    bridge_slot_t *slot = find_slot_by_point(point_id);
    /* Matter may update CurrentLevel while Off (level for next On). miot
     * set_brightness turns the bulb on — that is the Off→On bounce in logs. */
    if (slot && slot->power_known && !slot->power_on) {
        ESP_LOGI(TAG, "skip level apply for %s (Matter Off; level kept for next On)",
                 point_id ? point_id : "?");
        return ESP_OK;
    }
    if (level_apply_suppressed()) {
        ESP_LOGI(TAG, "skip level apply for %s (OnOff Off settle)", point_id ? point_id : "?");
        return ESP_OK;
    }
    uint8_t level = attr_as_u8(val);
    int pct = (level <= 1) ? 0 : (int)(((unsigned)level * 100 + 127) / 254);
    if (pct > 100) {
        pct = 100;
    }
    /* Power is owned by OnOff only. CHIP On EffectCallback first writes
     * CurrentLevel=minLevel (1) before ramping to OnLevel; mapping that to
     * Hub Off undoes Matter On (shadow cleared + queued Off). MoveToLevelWithOnOff
     * to min still turns Hub Off via OnOff::Set → codec_onoff_apply.
     * Also never set_brightness(0): miot often treats that as power-on. */
    if (pct <= 0) {
        ESP_LOGI(TAG, "skip level apply for %s (level min; power owned by OnOff)",
                 point_id ? point_id : "?");
        return ESP_OK;
    }
    return invoke_set_named(point_id, "set_brightness", "brightness", (double)pct);
}

static esp_err_t codec_cct_report(uint16_t endpoint_id, const char *str_val)
{
    int kelvin = str_val ? atoi(str_val) : 0;
    if (kelvin < 1000) {
        kelvin = 1000;
    }
    uint16_t mireds = (uint16_t)(1000000 / kelvin);
    esp_matter_attr_val_t val = esp_matter_uint16(mireds);
    return attribute::report(endpoint_id, ColorControl::Id, ColorControl::Attributes::ColorTemperatureMireds::Id, &val);
}

static esp_err_t codec_cct_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)param;
    uint16_t mireds = attr_as_u16(val);
    if (mireds == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    int kelvin = (int)(1000000 / mireds);
    return invoke_set_named(point_id, "set_color_temp", "cct", (double)kelvin);
}

static esp_err_t codec_hue_report(uint16_t endpoint_id, const char *str_val)
{
    int deg = str_val ? atoi(str_val) : 0;
    while (deg < 0) {
        deg += 360;
    }
    deg %= 360;
    uint8_t hue = (uint8_t)((deg * 254 + 180) / 360);
    esp_matter_attr_val_t val = esp_matter_uint8(hue);
    return attribute::report(endpoint_id, ColorControl::Id, ColorControl::Attributes::CurrentHue::Id, &val);
}

static esp_err_t codec_hue_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    uint8_t hue = attr_as_u8(val);
    int deg = (int)(((unsigned)hue * 360 + 127) / 254);
    if (deg > 360) {
        deg = 360;
    }
    return invoke_set_generic(point_id, param, (double)deg);
}

static esp_err_t codec_sat_report(uint16_t endpoint_id, const char *str_val)
{
    int pct = str_val ? atoi(str_val) : 0;
    if (pct < 0) {
        pct = 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    uint8_t sat = (uint8_t)((pct * 254 + 50) / 100);
    esp_matter_attr_val_t val = esp_matter_uint8(sat);
    return attribute::report(endpoint_id, ColorControl::Id, ColorControl::Attributes::CurrentSaturation::Id, &val);
}

static esp_err_t codec_sat_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    uint8_t sat = attr_as_u8(val);
    int pct = (int)(((unsigned)sat * 100 + 127) / 254);
    if (pct > 100) {
        pct = 100;
    }
    return invoke_set_generic(point_id, param, (double)pct);
}

static esp_err_t codec_bool_state_report(uint16_t endpoint_id, const char *str_val)
{
    esp_matter_attr_val_t val = esp_matter_bool(value_is_on(str_val));
    return attribute::report(endpoint_id, BooleanState::Id, BooleanState::Attributes::StateValue::Id, &val);
}

static esp_err_t codec_bool_state_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)point_id;
    (void)param;
    (void)val;
    return ESP_OK; /* sensors are report-only */
}

static esp_err_t codec_occupancy_report(uint16_t endpoint_id, const char *str_val)
{
    uint8_t bits = value_is_on(str_val) ? 0x01 : 0x00;
    esp_matter_attr_val_t val = esp_matter_bitmap8(bits);
    return attribute::report(endpoint_id, OccupancySensing::Id, OccupancySensing::Attributes::Occupancy::Id, &val);
}

static esp_err_t codec_occupancy_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)point_id;
    (void)param;
    (void)val;
    return ESP_OK;
}

static esp_err_t codec_temp_report(uint16_t endpoint_id, const char *str_val)
{
    double c = str_val ? atof(str_val) : 0.0;
    int16_t x100 = (int16_t)lround(c * 100.0);
    esp_matter_attr_val_t val = esp_matter_int16(x100);
    return attribute::report(endpoint_id, TemperatureMeasurement::Id,
                             TemperatureMeasurement::Attributes::MeasuredValue::Id, &val);
}

static esp_err_t codec_temp_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)point_id;
    (void)param;
    (void)val;
    return ESP_OK;
}

static esp_err_t codec_illum_report(uint16_t endpoint_id, const char *str_val)
{
    double lux = str_val ? atof(str_val) : 0.0;
    uint16_t measured = 0;
    if (lux > 0.0) {
        double v = 10000.0 * log10(lux) + 1.0;
        if (v < 1.0) {
            v = 1.0;
        }
        if (v > 65534.0) {
            v = 65534.0;
        }
        measured = (uint16_t)lround(v);
    }
    esp_matter_attr_val_t val = esp_matter_uint16(measured);
    return attribute::report(endpoint_id, IlluminanceMeasurement::Id,
                             IlluminanceMeasurement::Attributes::MeasuredValue::Id, &val);
}

static esp_err_t codec_illum_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)point_id;
    (void)param;
    (void)val;
    return ESP_OK;
}

/* MiniHub position: 0 closed … 100 open.
 * Matter LiftPercent100ths: 0 fully open … 10000 fully closed. */
static uint16_t hub_pct_to_matter_lift(int pct)
{
    if (pct < 0) {
        pct = 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    return (uint16_t)((100 - pct) * 100);
}

static int matter_lift_to_hub_pct(uint16_t lift100ths)
{
    if (lift100ths > 10000) {
        lift100ths = 10000;
    }
    return (int)((10000 - lift100ths) / 100);
}

static esp_err_t codec_window_report(uint16_t endpoint_id, const char *str_val)
{
    int pct = str_val ? atoi(str_val) : 0;
    uint16_t lift = hub_pct_to_matter_lift(pct);
    esp_matter_attr_val_t cur = esp_matter_nullable_uint16(nullable<uint16_t>(lift));
    esp_err_t err = attribute::report(endpoint_id, WindowCovering::Id,
                                      WindowCovering::Attributes::CurrentPositionLiftPercent100ths::Id, &cur);
    if (err != ESP_OK) {
        return err;
    }
    esp_matter_attr_val_t tgt = esp_matter_nullable_uint16(nullable<uint16_t>(lift));
    return attribute::report(endpoint_id, WindowCovering::Id,
                             WindowCovering::Attributes::TargetPositionLiftPercent100ths::Id, &tgt);
}

static esp_err_t codec_window_apply(const char *point_id, const char *param, const esp_matter_attr_val_t *val)
{
    (void)param;
    uint16_t lift = attr_as_u16(val);
    int pct = matter_lift_to_hub_pct(lift);
    return invoke_set_named(point_id, "set_position", "position", (double)pct);
}

/* Indexed by mh_bridge_codec_id_t — keep order in sync with gen_matter_bridge_map.py */
static const codec_ops_t k_codecs[MH_BRIDGE_CODEC_COUNT] = {
    /* ONOFF */
    { OnOff::Id, OnOff::Attributes::OnOff::Id, codec_onoff_report, codec_onoff_apply },
    /* LEVEL_PCT */
    { LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id, codec_level_report, codec_level_apply },
    /* COLOR_TEMP_KELVIN */
    { ColorControl::Id, ColorControl::Attributes::ColorTemperatureMireds::Id, codec_cct_report, codec_cct_apply },
    /* COLOR_HUE */
    { ColorControl::Id, ColorControl::Attributes::CurrentHue::Id, codec_hue_report, codec_hue_apply },
    /* COLOR_SAT */
    { ColorControl::Id, ColorControl::Attributes::CurrentSaturation::Id, codec_sat_report, codec_sat_apply },
    /* BOOL_STATE */
    { BooleanState::Id, BooleanState::Attributes::StateValue::Id, codec_bool_state_report, codec_bool_state_apply },
    /* OCCUPANCY */
    { OccupancySensing::Id, OccupancySensing::Attributes::Occupancy::Id, codec_occupancy_report, codec_occupancy_apply },
    /* TEMP_C_X100 */
    { TemperatureMeasurement::Id, TemperatureMeasurement::Attributes::MeasuredValue::Id, codec_temp_report,
      codec_temp_apply },
    /* ILLUMINANCE_LUX */
    { IlluminanceMeasurement::Id, IlluminanceMeasurement::Attributes::MeasuredValue::Id, codec_illum_report,
      codec_illum_apply },
    /* WINDOW_LIFT_PCT — listen on TargetPosition writes from commissioner */
    { WindowCovering::Id, WindowCovering::Attributes::TargetPositionLiftPercent100ths::Id, codec_window_report,
      codec_window_apply },
};

static esp_err_t pmap_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(MH_BRIDGE_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    if (s_pmap_count == 0) {
        err = nvs_erase_key(h, MH_BRIDGE_NVS_KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    } else {
        err = nvs_set_blob(h, MH_BRIDGE_NVS_KEY, s_pmap, s_pmap_count * sizeof(s_pmap[0]));
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void pmap_load(void)
{
    memset(s_pmap, 0, sizeof(s_pmap));
    s_pmap_count = 0;
    nvs_handle_t h;
    if (nvs_open(MH_BRIDGE_NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = sizeof(s_pmap);
    if (nvs_get_blob(h, MH_BRIDGE_NVS_KEY, s_pmap, &len) == ESP_OK && len > 0) {
        s_pmap_count = len / sizeof(s_pmap[0]);
        if (s_pmap_count > MINIHUB_MAX_POINTS) {
            s_pmap_count = MINIHUB_MAX_POINTS;
        }
    }
    nvs_close(h);
}

static int pmap_find_point(const char *point_id)
{
    if (!point_id) {
        return -1;
    }
    for (size_t i = 0; i < s_pmap_count; i++) {
        if (s_pmap[i].endpoint_id != chip::kInvalidEndpointId &&
            strcmp(s_pmap[i].point_id, point_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int pmap_find_ep(uint16_t endpoint_id)
{
    for (size_t i = 0; i < s_pmap_count; i++) {
        if (s_pmap[i].endpoint_id == endpoint_id) {
            return (int)i;
        }
    }
    return -1;
}

static void pmap_upsert(const char *point_id, uint16_t endpoint_id)
{
    if (!point_id || !point_id[0] || endpoint_id == chip::kInvalidEndpointId) {
        return;
    }
    int idx = pmap_find_point(point_id);
    if (idx < 0) {
        idx = pmap_find_ep(endpoint_id);
    }
    if (idx < 0) {
        if (s_pmap_count >= MINIHUB_MAX_POINTS) {
            ESP_LOGW(TAG, "pmap full; drop %s", point_id);
            return;
        }
        idx = (int)s_pmap_count++;
        memset(&s_pmap[idx], 0, sizeof(s_pmap[idx]));
    }
    s_pmap[idx].endpoint_id = endpoint_id;
    strncpy(s_pmap[idx].point_id, point_id, sizeof(s_pmap[idx].point_id) - 1);
    (void)pmap_save();
}

static void pmap_erase_point(const char *point_id)
{
    int idx = pmap_find_point(point_id);
    if (idx < 0) {
        return;
    }
    for (size_t j = (size_t)idx; j + 1 < s_pmap_count; j++) {
        s_pmap[j] = s_pmap[j + 1];
    }
    memset(&s_pmap[s_pmap_count - 1], 0, sizeof(s_pmap[0]));
    s_pmap_count--;
    (void)pmap_save();
}

static void pmap_erase_ep(uint16_t endpoint_id)
{
    int idx = pmap_find_ep(endpoint_id);
    if (idx < 0) {
        return;
    }
    for (size_t j = (size_t)idx; j + 1 < s_pmap_count; j++) {
        s_pmap[j] = s_pmap[j + 1];
    }
    memset(&s_pmap[s_pmap_count - 1], 0, sizeof(s_pmap[0]));
    s_pmap_count--;
    (void)pmap_save();
}

/* Drop Matter NVS endpoints with no MiniHub pmap entry (crash leftovers).
 * Do NOT delete pmap rows whose Hub points are not loaded yet — miot registers
 * after Matter init; wiping them on boot made every reboot look "offline". */
static void reclaim_unmapped_bridge_eps_locked(void)
{
    uint16_t ids[MAX_BRIDGED_DEVICE_COUNT];
    if (esp_matter_bridge::get_bridged_endpoint_ids(ids) != ESP_OK) {
        return;
    }
    for (size_t i = 0; i < MAX_BRIDGED_DEVICE_COUNT; i++) {
        uint16_t ep = ids[i];
        if (ep == chip::kInvalidEndpointId) {
            continue;
        }
        if (pmap_find_ep(ep) >= 0) {
            continue;
        }
        ESP_LOGI(TAG, "reclaim unmapped bridged ep %u", (unsigned)ep);
        esp_matter_bridge::device_t *dev = esp_matter_bridge::resume_device(s_node, ep, nullptr);
        if (dev) {
            (void)esp_matter_bridge::remove_device(dev);
        } else {
            (void)esp_matter_bridge::erase_bridged_device_info(ep);
        }
    }
}

static bridge_slot_t *find_slot_by_point(const char *point_id)
{
    for (size_t i = 0; i < s_slot_count; i++) {
        if (s_slots[i].in_use && strcmp(s_slots[i].point_id, point_id) == 0) {
            return &s_slots[i];
        }
    }
    return nullptr;
}

static bridge_slot_t *find_slot_by_endpoint(uint16_t endpoint_id)
{
    for (size_t i = 0; i < s_slot_count; i++) {
        if (s_slots[i].in_use && s_slots[i].endpoint_id == endpoint_id) {
            return &s_slots[i];
        }
    }
    return nullptr;
}

static void report_point_params(bridge_slot_t *slot, const minihub_point_t *point)
{
    if (!slot || !point) {
        return;
    }
    char buf[64];
    for (size_t i = 0; i < MH_BRIDGE_PARAM_COUNT; i++) {
        const mh_bridge_param_row_t *row = &k_mh_bridge_params[i];
        if (strcmp(row->type, slot->type) != 0) {
            continue;
        }
        if ((row->dir & MH_BRIDGE_DIR_R) == 0) {
            continue;
        }
        if (row->codec >= MH_BRIDGE_CODEC_COUNT) {
            continue;
        }
        if (!point_param_str(point, row->param, buf, sizeof(buf))) {
            continue;
        }
        /* Hub power is source of truth only after it has matched the last
         * Matter command once. Until then, conflicting Hub values (common with
         * miot cloud/poll) must not overwrite Matter OnOff. */
        if (!s_updating_from_matter && strcmp(row->param, "power") == 0) {
            bool hub_on = value_is_on(buf);
            if (slot->power_known && hub_on == slot->power_on) {
                slot->power_hub_matched = true;
                slot->power_settle_start = 0;
            } else if (slot->power_known &&
                       (!slot->power_hub_matched || slot_power_settling(slot))) {
                ESP_LOGI(TAG, "suppress Hub power echo %s (Matter %s, Hub %s%s)",
                         slot->point_id, slot->power_on ? "on" : "off",
                         hub_on ? "on" : "off",
                         slot->power_hub_matched ? "" : ", awaiting match");
                continue;
            } else {
                slot->power_settle_start = 0;
                slot->power_on = hub_on;
                slot->power_known = true;
                slot->power_hub_matched = true;
            }
        }
        const codec_ops_t *ops = &k_codecs[row->codec];
        if (!ops->report) {
            continue;
        }
        esp_err_t err = ops->report(slot->endpoint_id, buf);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "report %s.%s: %s", slot->point_id, row->param, esp_err_to_name(err));
        }
    }
}

static esp_err_t create_bridge_devices(endpoint_t *ep, uint32_t device_type_id, void *priv_data)
{
    (void)priv_data;
    esp_err_t err = ESP_OK;
    switch (device_type_id) {
    case ESP_MATTER_EXTENDED_COLOR_LIGHT_DEVICE_TYPE_ID: {
        extended_color_light::config_t cfg;
        err = extended_color_light::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_ON_OFF_PLUG_IN_UNIT_DEVICE_TYPE_ID: {
        on_off_plug_in_unit::config_t cfg;
        err = on_off_plug_in_unit::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_CONTACT_SENSOR_DEVICE_TYPE_ID: {
        contact_sensor::config_t cfg;
        err = contact_sensor::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_OCCUPANCY_SENSOR_DEVICE_TYPE_ID: {
        occupancy_sensor::config_t cfg;
        err = occupancy_sensor::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_TEMPERATURE_SENSOR_DEVICE_TYPE_ID: {
        temperature_sensor::config_t cfg;
        err = temperature_sensor::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_LIGHT_SENSOR_DEVICE_TYPE_ID: {
        light_sensor::config_t cfg;
        err = light_sensor::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_WATER_LEAK_DETECTOR_DEVICE_TYPE_ID: {
        water_leak_detector::config_t cfg;
        err = water_leak_detector::add(ep, &cfg);
        break;
    }
    case ESP_MATTER_WINDOW_COVERING_DEVICE_TYPE_ID: {
        /* Default feature_flags=0 aborts: "At least one of Lift,Tilt". */
        window_covering::config_t cfg;
        cfg.window_covering.feature_flags =
            cluster::window_covering::feature::lift::get_id() |
            cluster::window_covering::feature::position_aware_lift::get_id();
        err = window_covering::add(ep, &cfg);
        break;
    }
    default:
        ESP_LOGE(TAG, "unsupported bridged device type 0x%" PRIx32, device_type_id);
        return ESP_ERR_INVALID_ARG;
    }
    return err;
}

static void app_event_cb(const ChipDeviceEvent *event, intptr_t arg)
{
    (void)arg;
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "commissioning complete (fabric joined)");
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowOpened:
        ESP_LOGI(TAG, "commissioning window open — add this Hub with a Matter commissioner app");
        break;
    case chip::DeviceLayer::DeviceEventType::kFailSafeTimerExpired:
        ESP_LOGW(TAG, "commissioning fail-safe expired");
        break;
    default:
        break;
    }
}

static esp_err_t app_attribute_update_cb(callback_type_t type, uint16_t endpoint_id, uint32_t cluster_id,
                                         uint32_t attribute_id, esp_matter_attr_val_t *val, void *priv_data)
{
    (void)priv_data;
    if (type != PRE_UPDATE || !val) {
        return ESP_OK;
    }
    bridge_slot_t *slot = find_slot_by_endpoint(endpoint_id);
    if (!slot) {
        return ESP_OK;
    }

    for (size_t i = 0; i < MH_BRIDGE_PARAM_COUNT; i++) {
        const mh_bridge_param_row_t *row = &k_mh_bridge_params[i];
        if (strcmp(row->type, slot->type) != 0) {
            continue;
        }
        if ((row->dir & MH_BRIDGE_DIR_W) == 0) {
            continue;
        }
        if (row->codec >= MH_BRIDGE_CODEC_COUNT) {
            continue;
        }
        const codec_ops_t *ops = &k_codecs[row->codec];
        if (ops->cluster_id != cluster_id || ops->attribute_id != attribute_id || !ops->apply) {
            continue;
        }
        s_updating_from_matter = true;
        esp_err_t err = ops->apply(slot->point_id, row->param, val);
        s_updating_from_matter = false;
        /* Keep endpoint-slot power shadow aligned even if apply's point lookup missed. */
        if (cluster_id == OnOff::Id && attribute_id == OnOff::Attributes::OnOff::Id) {
            bool on = false;
            if (val->type == ESP_MATTER_VAL_TYPE_BOOLEAN ||
                val->type == ESP_MATTER_VAL_TYPE_NULLABLE_BOOLEAN) {
                on = !val->is_null() && val->val.b;
            } else {
                on = attr_as_u8(val) != 0;
            }
            if (!slot->power_known || slot->power_on != on) {
                slot_note_matter_power(slot, on);
            } else {
                slot->power_on = on;
                slot->power_known = true;
            }
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Matter→Hub %s.%s: %s", slot->point_id, row->param, esp_err_to_name(err));
        }
        return ESP_OK;
    }
    return ESP_OK;
}

/* Prefer props.name (console / miot display name); else point_id suffix. */
static void bridged_display_name(const minihub_point_t *point, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (!point || !point->point_id[0]) {
        return;
    }
    if (point->props) {
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(point->props, "name");
        if (cJSON_IsString(n) && n->valuestring && n->valuestring[0]) {
            /* Trim leading/trailing spaces for Matter NodeLabel. */
            const char *s = n->valuestring;
            while (*s == ' ' || *s == '\t') {
                s++;
            }
            size_t len = strlen(s);
            while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) {
                len--;
            }
            if (len > 0) {
                if (len >= out_len) {
                    len = out_len - 1;
                }
                memcpy(out, s, len);
                out[len] = '\0';
                return;
            }
        }
    }
    const char *name = point->point_id;
    const char *dot = strrchr(point->point_id, '.');
    if (dot && dot[1]) {
        name = dot + 1;
    }
    size_t len = strlen(name);
    if (len >= out_len) {
        len = out_len - 1;
    }
    memcpy(out, name, len);
    out[len] = '\0';
}

/* Google Home / Apple Home read BridgedDeviceBasicInformation for the tile
 * name. esp-matter's default bridged_node create() only adds Reachable. */
static void set_bridged_identity(endpoint_t *ep, const minihub_point_t *point)
{
    if (!ep || !point) {
        return;
    }
    cluster_t *cl = cluster::get(ep, BridgedDeviceBasicInformation::Id);
    if (!cl) {
        return;
    }
    char label[cluster::bridged_device_basic_information::k_max_node_label_length + 1];
    bridged_display_name(point, label, sizeof(label));
    if (!label[0]) {
        return;
    }

    namespace bdb_attr = cluster::bridged_device_basic_information::attribute;
    uint16_t ep_id = endpoint::get_id(ep);
    if (!attribute::get(ep_id, BridgedDeviceBasicInformation::Id,
                        BridgedDeviceBasicInformation::Attributes::NodeLabel::Id)) {
        (void)bdb_attr::create_node_label(cl, label, (uint16_t)strlen(label));
    } else {
        esp_matter_attr_val_t v = esp_matter_char_str(label, (uint16_t)strlen(label));
        (void)attribute::report(ep_id, BridgedDeviceBasicInformation::Id,
                                BridgedDeviceBasicInformation::Attributes::NodeLabel::Id, &v);
    }
    if (!attribute::get(ep_id, BridgedDeviceBasicInformation::Id,
                        BridgedDeviceBasicInformation::Attributes::ProductName::Id)) {
        (void)bdb_attr::create_product_name(cl, label, (uint16_t)strlen(label));
    } else {
        esp_matter_attr_val_t v = esp_matter_char_str(label, (uint16_t)strlen(label));
        (void)attribute::report(ep_id, BridgedDeviceBasicInformation::Id,
                                BridgedDeviceBasicInformation::Attributes::ProductName::Id, &v);
    }
}

static esp_err_t add_point_locked(const minihub_point_t *point)
{
    const mh_bridge_type_row_t *tr = point ? type_row(point->type) : nullptr;
    if (!tr) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (find_slot_by_point(point->point_id)) {
        return ESP_OK;
    }
    if (s_slot_count >= MINIHUB_MAX_POINTS) {
        ESP_LOGW(TAG, "bridge full; skip %s", point->point_id);
        return ESP_ERR_NO_MEM;
    }
    if (!s_node || s_aggregator_ep == chip::kInvalidEndpointId) {
        return ESP_ERR_INVALID_STATE;
    }

    bridge_slot_t *slot = &s_slots[s_slot_count];
    memset(slot, 0, sizeof(*slot));
    strncpy(slot->point_id, point->point_id, sizeof(slot->point_id) - 1);
    strncpy(slot->type, point->type, sizeof(slot->type) - 1);
    slot->device_type_id = tr->device_type_id;
    slot->create_kind = tr->create_kind;

    esp_matter_bridge::device_t *dev = nullptr;
    int pidx = pmap_find_point(point->point_id);
    if (pidx >= 0) {
        uint16_t ep = s_pmap[pidx].endpoint_id;
        dev = esp_matter_bridge::resume_device(s_node, ep, slot->point_id);
        if (dev && dev->persistent_info.device_type_id != tr->device_type_id) {
            ESP_LOGW(TAG, "resume ep %u type mismatch for %s — recreate", (unsigned)ep, point->point_id);
            (void)esp_matter_bridge::remove_device(dev);
            dev = nullptr;
            pmap_erase_point(point->point_id);
        } else if (!dev) {
            ESP_LOGW(TAG, "resume ep %u failed for %s — create", (unsigned)ep, point->point_id);
            (void)esp_matter_bridge::erase_bridged_device_info(ep);
            pmap_erase_point(point->point_id);
        }
    }
    if (!dev) {
        dev = esp_matter_bridge::create_device(s_node, s_aggregator_ep, tr->device_type_id, slot->point_id);
    }
    if (!dev || !dev->endpoint) {
        ESP_LOGE(TAG, "create/resume device failed for %s", point->point_id);
        memset(slot, 0, sizeof(*slot));
        return ESP_FAIL;
    }
    slot->dev = dev;
    slot->endpoint_id = endpoint::get_id(dev->endpoint);
    slot->in_use = true;
    s_slot_count++;
    pmap_upsert(point->point_id, slot->endpoint_id);

    /* NodeLabel/ProductName before enable so BridgedDeviceBasicInformation init
     * sees them. create_device() only runs plugin_server_init; Descriptor /
     * Identify ServerCluster registration happens in endpoint::enable() via
     * invoke_init_callbacks_internal — required after esp_matter::start().
     * Without enable(), Descriptor reads hit get_val_internal → Failure (501)
     * and Google Home aborts with ArmFailSafe(1s). */
    set_bridged_identity(dev->endpoint, point);
    esp_err_t en_err = endpoint::enable(dev->endpoint);
    if (en_err != ESP_OK) {
        ESP_LOGE(TAG, "endpoint::enable failed for %s: %s", point->point_id, esp_err_to_name(en_err));
        (void)esp_matter_bridge::remove_device(dev);
        pmap_erase_point(point->point_id);
        slot->dev = nullptr;
        slot->in_use = false;
        s_slot_count--;
        memset(slot, 0, sizeof(*slot));
        return en_err;
    }
    report_point_params(slot, point);
    ESP_LOGI(TAG, "bridged %s (%s) → ep %u type=0x%" PRIx32, point->point_id, point->type,
             (unsigned)slot->endpoint_id, tr->device_type_id);
    return ESP_OK;
}

static void bridge_point_by_id(const char *point_id, bool report)
{
    if (!point_id || !point_id[0] || !s_ready) {
        return;
    }
    minihub_point_t snap = {};
    if (minihub_point_get_snapshot(point_id, &snap) != ESP_OK) {
        return;
    }
    if (!type_supported(snap.type)) {
        if (snap.props) {
            cJSON_Delete(snap.props);
        }
        return;
    }
    if (s_mu && xSemaphoreTake(s_mu, pdMS_TO_TICKS(2000)) == pdTRUE) {
        bridge_slot_t *slot = find_slot_by_point(snap.point_id);
        if (!slot) {
            (void)add_point_locked(&snap);
            slot = find_slot_by_point(snap.point_id);
        }
        if (slot) {
            if (slot->dev && slot->dev->endpoint) {
                set_bridged_identity(slot->dev->endpoint, &snap);
            }
            if (report) {
                report_point_params(slot, &snap);
            }
        }
        xSemaphoreGive(s_mu);
    }
    if (snap.props) {
        cJSON_Delete(snap.props);
    }
}

static void on_point_updated(const minihub_event_t *event, void *user_data)
{
    (void)user_data;
    if (!event || s_updating_from_matter || !s_ready) {
        return;
    }
    minihub_point_t *point = minihub_point_get_by_index(event->point_index);
    if (!point) {
        return;
    }
    bridge_point_by_id(point->point_id, true);
}

/* miot/modules register after Matter starts; sync_all at init sees 0 points. */
static void on_point_registered(const minihub_event_t *event, void *user_data)
{
    (void)user_data;
    if (!event || !event->data || !s_ready) {
        return;
    }
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(event->data, "point_id");
    if (!cJSON_IsString(id) || !id->valuestring) {
        return;
    }
    bridge_point_by_id(id->valuestring, true);
}

/* miot logout / sync-drop → point.unregistered; drop Matter bridged endpoint.
 * Detach under s_mu, then destroy on Chip stack without holding s_mu (avoids
 * deadlock with attribute callbacks that run under the Chip lock). */
static esp_err_t remove_bridged_point(const char *point_id)
{
    if (!point_id || !point_id[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_matter_bridge::device_t *dev = nullptr;
    if (!s_mu || xSemaphoreTake(s_mu, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    bridge_slot_t *slot = find_slot_by_point(point_id);
    if (!slot) {
        xSemaphoreGive(s_mu);
        return ESP_ERR_NOT_FOUND;
    }
    size_t idx = (size_t)(slot - s_slots);
    dev = slot->dev;
    slot->dev = nullptr;
    for (size_t j = idx; j + 1 < s_slot_count; j++) {
        s_slots[j] = s_slots[j + 1];
    }
    memset(&s_slots[s_slot_count - 1], 0, sizeof(bridge_slot_t));
    s_slot_count--;
    xSemaphoreGive(s_mu);

    if (dev) {
        TryChipStackLock lock;
        if (!lock.locked()) {
            pending_remove_enqueue(dev);
        } else {
            /* Opportunistically flush any earlier deferred removes too. */
            deferred_chip_work_locked();
            esp_err_t err = esp_matter_bridge::remove_device(dev);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "remove_device %s: %s", point_id, esp_err_to_name(err));
                pending_remove_enqueue(dev);
            }
        }
    }
    pmap_erase_point(point_id);
    ESP_LOGI(TAG, "unbridged %s (slots=%u)", point_id, (unsigned)s_slot_count);
    return ESP_OK;
}

static void on_point_unregistered(const minihub_event_t *event, void *user_data)
{
    (void)user_data;
    if (!event || !event->data || !s_ready) {
        return;
    }
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(event->data, "point_id");
    if (!cJSON_IsString(id) || !id->valuestring) {
        return;
    }
    (void)remove_bridged_point(id->valuestring);
}

static esp_err_t sync_all_points(void)
{
    minihub_point_t *list = nullptr;
    size_t count = 0;
    esp_err_t err = minihub_point_list(&list, &count);
    if (err != ESP_OK) {
        return err;
    }
    for (size_t i = 0; i < count; i++) {
        if (type_supported(list[i].type)) {
            (void)add_point_locked(&list[i]);
        }
    }
    minihub_point_list_free(list, count);
    return ESP_OK;
}

extern "C" esp_err_t minihub_matter_bridge_sync_points(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_mu || xSemaphoreTake(s_mu, pdMS_TO_TICKS(5000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = sync_all_points();
    xSemaphoreGive(s_mu);
    return err;
}

extern "C" esp_err_t minihub_matter_init(void)
{
    if (s_started) {
        return s_ready ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    s_started = true;
    set_error(nullptr);

    if (!s_mu) {
        s_mu = xSemaphoreCreateMutex();
        if (!s_mu) {
            set_error("bridge mutex alloc failed");
            return ESP_ERR_NO_MEM;
        }
    }
    if (hub_cmd_queue_ensure() != ESP_OK) {
        set_error("hub cmd queue alloc failed");
        return ESP_ERR_NO_MEM;
    }

    node::config_t node_config;
    s_node = node::create(&node_config, app_attribute_update_cb, nullptr);
    if (!s_node) {
        set_error("node::create failed");
        ESP_LOGE(TAG, "%s", s_last_error);
        return ESP_FAIL;
    }

    aggregator::config_t aggregator_config;
    endpoint_t *aggregator =
        endpoint::aggregator::create(s_node, &aggregator_config, ENDPOINT_FLAG_NONE, nullptr);
    if (!aggregator) {
        set_error("aggregator::create failed");
        ESP_LOGE(TAG, "%s", s_last_error);
        return ESP_FAIL;
    }
    s_aggregator_ep = endpoint::get_id(aggregator);

    esp_err_t err = esp_matter::start(app_event_cb);
    if (err != ESP_OK) {
        set_error("esp_matter::start failed");
        ESP_LOGE(TAG, "%s: %s", s_last_error, esp_err_to_name(err));
        return err;
    }

    err = esp_matter_bridge::initialize(s_node, create_bridge_devices);
    if (err != ESP_OK) {
        set_error("esp_matter_bridge::initialize failed");
        ESP_LOGE(TAG, "%s: %s", s_last_error, esp_err_to_name(err));
        return err;
    }
    /* Keep Matter endpoint ids stable across reboot (Google Home otherwise
     * shows bridged parts offline). pmap + resume; reclaim orphans only. */
    pmap_load();

    err = minihub_event_bus_subscribe("point.updated", on_point_updated, nullptr);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "event subscribe point.updated: %s", esp_err_to_name(err));
    }
    err = minihub_event_bus_subscribe("point.registered", on_point_registered, nullptr);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "event subscribe point.registered: %s", esp_err_to_name(err));
    }
    err = minihub_event_bus_subscribe("point.unregistered", on_point_unregistered, nullptr);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "event subscribe point.unregistered: %s", esp_err_to_name(err));
    }

    /* Modules (e.g. miot_js) may still be loading — also sync whatever exists. */
    if (xSemaphoreTake(s_mu, pdMS_TO_TICKS(5000)) == pdTRUE) {
        reclaim_unmapped_bridge_eps_locked();
        (void)sync_all_points();
        xSemaphoreGive(s_mu);
    }

    s_ready = true;
    ESP_LOGI(TAG, "Matter bridge ready (aggregator ep=%u, devices=%u, map types=%u params=%u)",
             (unsigned)s_aggregator_ep, (unsigned)s_slot_count, (unsigned)MH_BRIDGE_TYPE_COUNT,
             (unsigned)MH_BRIDGE_PARAM_COUNT);
    return ESP_OK;
}

extern "C" bool minihub_matter_ready(void)
{
    return s_ready;
}

extern "C" esp_err_t minihub_matter_attach_thread(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

/* BLE + on-network: matches OpenBasicCommissioningWindow advertising.
 * Caller holds ChipStackLock. Updates s_cached_* for busy-poll fallback. */
static void add_onboarding_codes_locked(cJSON *root)
{
    memset(s_cached_qr, 0, sizeof(s_cached_qr));
    memset(s_cached_manual, 0, sizeof(s_cached_manual));
    chip::MutableCharSpan qr(s_cached_qr);
    auto flags = chip::RendezvousInformationFlags(chip::RendezvousInformationFlag::kBLE)
                     .Set(chip::RendezvousInformationFlag::kOnNetwork);
    if (GetQRCode(qr, flags) == CHIP_NO_ERROR && qr.data() && qr.size() > 0) {
        size_t n = qr.size();
        if (n >= sizeof(s_cached_qr)) {
            n = sizeof(s_cached_qr) - 1;
        }
        s_cached_qr[n] = '\0';
    }
    chip::MutableCharSpan manual(s_cached_manual);
    if (GetManualPairingCode(manual, flags) == CHIP_NO_ERROR && manual.data() && manual.size() > 0) {
        size_t n = manual.size();
        if (n >= sizeof(s_cached_manual)) {
            n = sizeof(s_cached_manual) - 1;
        }
        s_cached_manual[n] = '\0';
    }
    if (root) {
        if (s_cached_qr[0]) {
            cJSON_AddStringToObject(root, "qr_code", s_cached_qr);
        }
        if (s_cached_manual[0]) {
            cJSON_AddStringToObject(root, "manual_pairing_code", s_cached_manual);
        }
    }
}

static void add_cached_onboarding_codes(cJSON *root)
{
    if (!root || !s_status_cache_valid) {
        return;
    }
    if (s_cached_qr[0]) {
        cJSON_AddStringToObject(root, "qr_code", s_cached_qr);
    }
    if (s_cached_manual[0]) {
        cJSON_AddStringToObject(root, "manual_pairing_code", s_cached_manual);
    }
}

extern "C" cJSON *minihub_matter_status_json(void)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return nullptr;
    }
    cJSON_AddBoolToObject(root, "ready", s_ready);
    cJSON_AddStringToObject(root, "mode", "bridge");
    cJSON_AddNumberToObject(root, "bridged_devices", (double)s_slot_count);
    cJSON_AddNumberToObject(root, "aggregator_endpoint", (double)s_aggregator_ep);
    cJSON_AddNumberToObject(root, "map_types", (double)MH_BRIDGE_TYPE_COUNT);
    cJSON_AddNumberToObject(root, "map_params", (double)MH_BRIDGE_PARAM_COUNT);

    int fabric_count = s_status_cache_valid ? s_cached_fabric_count : 0;
    bool window_open = s_status_cache_valid ? s_cached_window_open : false;
    bool chip_busy = false;
    if (s_ready && esp_matter::is_started()) {
        TryChipStackLock lock;
        if (!lock.locked()) {
            chip_busy = true;
            ESP_LOGW(TAG, "status_json: ChipStack busy (serving cache=%d pending_rm=%u pending_win=%d)",
                     s_status_cache_valid ? 1 : 0, (unsigned)s_pending_remove_n,
                     s_pending_open_window ? 1 : 0);
            add_cached_onboarding_codes(root);
        } else {
            deferred_chip_work_locked();
            fabric_count = chip::Server::GetInstance().GetFabricTable().FabricCount();
            window_open = chip::Server::GetInstance().GetCommissioningWindowManager().IsCommissioningWindowOpen();
            s_cached_fabric_count = fabric_count;
            s_cached_window_open = window_open;
            add_onboarding_codes_locked(root);
            s_status_cache_valid = true;
        }
    }
    cJSON_AddNumberToObject(root, "fabric_count", (double)fabric_count);
    cJSON_AddBoolToObject(root, "commissioning_window_open", window_open);
    if (chip_busy) {
        cJSON_AddBoolToObject(root, "chip_stack_busy", true);
    }
    if (s_pending_remove_n > 0 || s_pending_open_window) {
        cJSON_AddBoolToObject(root, "chip_work_pending", true);
    }

    if (chip_busy && !s_last_error[0]) {
        cJSON_AddStringToObject(root, "last_error", "Matter CHIP stack busy (commissioning in progress or stuck)");
    } else if (s_last_error[0]) {
        cJSON_AddStringToObject(root, "last_error", s_last_error);
    }
    cJSON *devs = cJSON_AddArrayToObject(root, "devices");
    if (devs) {
        for (size_t i = 0; i < s_slot_count; i++) {
            if (!s_slots[i].in_use) {
                continue;
            }
            cJSON *row = cJSON_CreateObject();
            if (!row) {
                continue;
            }
            cJSON_AddStringToObject(row, "point_id", s_slots[i].point_id);
            cJSON_AddStringToObject(row, "type", s_slots[i].type);
            cJSON_AddNumberToObject(row, "endpoint_id", s_slots[i].endpoint_id);
            cJSON_AddNumberToObject(row, "device_type_id", (double)s_slots[i].device_type_id);
            cJSON_AddItemToArray(devs, row);
        }
    }
    return root;
}

extern "C" const char *minihub_matter_last_error(void)
{
    return s_last_error;
}

static void fabric_reset_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(300));
    ESP_LOGW(TAG, "Matter fabric reset: clearing bridge NVS then ScheduleFactoryReset");
    memset(s_pmap, 0, sizeof(s_pmap));
    s_pmap_count = 0;
    (void)pmap_save();
    (void)esp_matter_bridge::factory_reset();
    (void)esp_matter::factory_reset();
    /* ScheduleFactoryReset reboots; if it did not, delete this task. */
    vTaskDelete(nullptr);
}

extern "C" esp_err_t minihub_matter_fabric_reset(void)
{
    if (!s_ready) {
        set_error("Matter bridge not ready");
        return ESP_ERR_INVALID_STATE;
    }
    BaseType_t ok = xTaskCreate(fabric_reset_task, "matter_fab_rst", 4096, nullptr, 5, nullptr);
    if (ok != pdPASS) {
        set_error("fabric reset task create failed");
        return ESP_ERR_NO_MEM;
    }
    set_error(nullptr);
    return ESP_OK;
}

extern "C" esp_err_t minihub_matter_open_commissioning_window(void)
{
    if (!s_ready || !esp_matter::is_started()) {
        set_error("Matter bridge not ready");
        return ESP_ERR_INVALID_STATE;
    }
    TryChipStackLock lock;
    if (!lock.locked()) {
        s_pending_open_window = true;
        set_error(nullptr);
        ESP_LOGW(TAG, "open_commissioning_window: ChipStack busy — queued for next status poll");
        return ESP_ERR_NOT_FINISHED;
    }
    deferred_chip_work_locked();
    auto &mgr = chip::Server::GetInstance().GetCommissioningWindowManager();
    if (mgr.IsCommissioningWindowOpen()) {
        s_pending_open_window = false;
        set_error(nullptr);
        return ESP_OK;
    }
    CHIP_ERROR cerr = mgr.OpenBasicCommissioningWindow();
    if (cerr != CHIP_NO_ERROR) {
        s_pending_open_window = true;
        set_error("OpenBasicCommissioningWindow failed");
        ESP_LOGE(TAG, "OpenBasicCommissioningWindow: %" CHIP_ERROR_FORMAT, cerr.Format());
        return ESP_FAIL;
    }
    s_pending_open_window = false;
    set_error(nullptr);
    ESP_LOGI(TAG, "commissioning window opened — add this Hub with a Matter commissioner app");
    return ESP_OK;
}

extern "C" esp_err_t minihub_matter_close_commissioning_window(void)
{
    if (!s_ready || !esp_matter::is_started()) {
        set_error("Matter bridge not ready");
        return ESP_ERR_INVALID_STATE;
    }
    s_pending_open_window = false;
    TryChipStackLock lock;
    if (!lock.locked()) {
        set_error("Chip stack busy (try again)");
        ESP_LOGW(TAG, "close_commissioning_window: ChipStack busy");
        return ESP_ERR_TIMEOUT;
    }
    auto &mgr = chip::Server::GetInstance().GetCommissioningWindowManager();
    if (!mgr.IsCommissioningWindowOpen()) {
        set_error(nullptr);
        return ESP_OK;
    }
    mgr.CloseCommissioningWindow();
    s_cached_window_open = false;
    set_error(nullptr);
    ESP_LOGI(TAG, "commissioning window closed");
    return ESP_OK;
}

/* ---- Commissioner-only APIs: not available in bridge builds ---- */

#define BRIDGE_UNSUPPORTED()                                                                                           \
    do {                                                                                                               \
        set_error("Matter bridge role: commissioner API not available");                                               \
        return ESP_ERR_NOT_SUPPORTED;                                                                                  \
    } while (0)

extern "C" esp_err_t minihub_matter_commission_code_ex(uint64_t node_id, const char *pairing_code,
                                                       minihub_matter_discovery_t discovery, const char *wifi_ssid,
                                                       const char *wifi_password)
{
    (void)node_id;
    (void)pairing_code;
    (void)discovery;
    (void)wifi_ssid;
    (void)wifi_password;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_commission_preflight(minihub_matter_discovery_t discovery, const char *wifi_ssid)
{
    (void)discovery;
    (void)wifi_ssid;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_commission_wait(uint32_t timeout_ms)
{
    (void)timeout_ms;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_commission_cancel(uint64_t node_id)
{
    (void)node_id;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_commission_cancel_all(void)
{
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_forget_node(uint64_t node_id)
{
    (void)node_id;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_set_pending_device(uint64_t node_id, const uint16_t *endpoints,
                                                       size_t endpoint_count, bool merge_existing, bool do_reload,
                                                       const char *transport)
{
    (void)node_id;
    (void)endpoints;
    (void)endpoint_count;
    (void)merge_existing;
    (void)do_reload;
    (void)transport;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_commission_code(uint64_t node_id, const char *pairing_code)
{
    (void)node_id;
    (void)pairing_code;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_commission_pin(uint64_t node_id, uint32_t setup_pin)
{
    (void)node_id;
    (void)setup_pin;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_onoff(uint64_t node_id, uint16_t endpoint_id, bool on)
{
    (void)node_id;
    (void)endpoint_id;
    (void)on;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_level_set(uint64_t node_id, uint16_t endpoint_id, uint8_t level)
{
    (void)node_id;
    (void)endpoint_id;
    (void)level;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_color_temp_set(uint64_t node_id, uint16_t endpoint_id, uint16_t mireds)
{
    (void)node_id;
    (void)endpoint_id;
    (void)mireds;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_color_xy_set(uint64_t node_id, uint16_t endpoint_id, uint8_t hue,
                                                 uint8_t saturation)
{
    (void)node_id;
    (void)endpoint_id;
    (void)hue;
    (void)saturation;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_read_onoff(uint64_t node_id, uint16_t endpoint_id, bool *out_on)
{
    (void)node_id;
    (void)endpoint_id;
    (void)out_on;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_read_attrs(uint64_t node_id, const uint16_t *endpoint_ids, size_t ep_count,
                                               const minihub_matter_attr_path_t *attrs, size_t attr_count)
{
    (void)node_id;
    (void)endpoint_ids;
    (void)ep_count;
    (void)attrs;
    (void)attr_count;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_subscribe_node_attrs(uint64_t node_id, const uint16_t *endpoint_ids,
                                                         size_t ep_count, const minihub_matter_attr_path_t *attrs,
                                                         size_t attr_count)
{
    (void)node_id;
    (void)endpoint_ids;
    (void)ep_count;
    (void)attrs;
    (void)attr_count;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_subscribe_node(uint64_t node_id, const uint16_t *endpoint_ids, size_t count)
{
    (void)node_id;
    (void)endpoint_ids;
    (void)count;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_drop_node(uint64_t node_id)
{
    (void)node_id;
    BRIDGE_UNSUPPORTED();
}

extern "C" cJSON *minihub_matter_subscriptions_json(void)
{
    return cJSON_CreateArray();
}

/* devices_upsert / point_id / next_node_id / commission_phase / fail_* /
 * device_remove live in matter_sync.c (always built with minihub_matter).
 * Do not stub them here — same rule as matter_stub.c. */

extern "C" esp_err_t minihub_matter_set_identity_cb(minihub_matter_identity_cb_t cb, void *ctx)
{
    (void)cb;
    (void)ctx;
    return ESP_OK;
}

extern "C" esp_err_t minihub_matter_set_attr_cb(minihub_matter_attr_bool_cb_t cb, void *ctx)
{
    (void)cb;
    (void)ctx;
    return ESP_OK;
}

extern "C" esp_err_t minihub_matter_set_attr_typed_cb(minihub_matter_attr_typed_cb_t cb, void *ctx)
{
    (void)cb;
    (void)ctx;
    return ESP_OK;
}

extern "C" esp_err_t minihub_matter_interview_identity(uint64_t node_id)
{
    (void)node_id;
    BRIDGE_UNSUPPORTED();
}

extern "C" esp_err_t minihub_matter_ota_offer(const char *point_id, const char *file_path)
{
    (void)point_id;
    (void)file_path;
    BRIDGE_UNSUPPORTED();
}

#endif /* CONFIG_MINIHUB_MATTER_ROLE_BRIDGE */
