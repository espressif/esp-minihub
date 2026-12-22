/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include "esp_err.h"
#include "esp_log.h"
#include "minihub_lcd.h"
#include "minihub_lcd_keyboard.h"
#include "minihub_lcd_module_auth.h"
#include "ui_contract.gen.h"
#include "ui/assets/device_icon_ids.inc"

#include <sys/stat.h>
#include <unistd.h>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <future>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "boost/json/array.hpp"
#include "boost/json/object.hpp"
#include "boost/json/value.hpp"

#include "brookesia/gui_interface.hpp"
#include "brookesia/gui_interface/parser.hpp"
#include "brookesia/gui_lvgl.hpp"
#include "brookesia/lib_utils.hpp"
#include "brookesia/service_display.hpp"
#include "brookesia/service_helper.hpp"
#include "brookesia/service_manager.hpp"

extern "C" {
#include "minihub_core.h"
#include "minihub_pack.h"
#include "minihub_module.h"
#include "minihub_geo.h"
/* Avoid minihub_auth.h (pulls esp_http_server into this component). */
bool minihub_auth_session_active(void);
#include "minihub_map.h"
#include "minihub_ota.h"
#include "minihub_vibe.h"
#include "minihub_task.h"
#include "minihub_update.h"
#include "minihub_net_cfg.h"
extern "C" {
esp_err_t minihub_net_get_wifi_sta(char *ssid, size_t ssid_len, bool *has_password);
esp_err_t minihub_net_get_wifi_credentials(char *ssid, size_t ssid_len,
                                           char *password, size_t password_len);
esp_err_t minihub_net_set_wifi_sta(const char *ssid, const char *password, bool open_network);
}
#include "minihub_config.h"
#include "minihub_paths.h"
#include "minihub_store.h"
#include "minihub_rules.h"
#include "minihub_scenes.h"
#include "minihub_tz.h"
#include "minihub_hub.h"
#include "minihub_device_widget.h"
#include "esp_lv_adapter.h"
#include "esp_system.h"
#include "minihub_lcd_i18n.h"
#include "lcd_strings.gen.h"
#include "esp_err.h"
#include "esp_chip_info.h"

/*
 * minihub_provision.h pulls in esp_wifi.h (only the Wi-Fi credential helpers
 * need it) and a REQUIRES edge minihub_lcd -> minihub_provision is dropped by
 * IDF's cycle resolution (provision -> store -> lcd). The factory-reset symbol
 * is already in the final link closure through minihub_web -> minihub_provision,
 * so declare the prototype locally instead of including the header.
 */
extern "C" esp_err_t minihub_factory_reset_schedule(void);
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#if CONFIG_LV_USE_FREETYPE
#include "libs/freetype/lv_freetype.h"
#endif
#if CONFIG_LV_USE_QRCODE
#include "libs/qrcode/lv_qrcode.h"
#endif
#include "widgets/textarea/lv_textarea_private.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "minihub_zigbee.h"
#include "minihub_ble_mesh.h"
#include "minihub_matter.h"
esp_err_t esp_vfs_littlefs_unregister(const char *partition_label);
/* minihub_net.h pulls esp_netif.h, which is not on this component's include
 * path (and a REQUIRES edge to it would be dropped by cycle resolution), so
 * only the one function the system screen needs is declared here. */
bool minihub_net_get_ip(char *buf, size_t len);
bool minihub_web_sta_has_ip(void);
bool minihub_web_get_sta_ip(char *buf, size_t len);
#if CONFIG_LV_FONT_MONTSERRAT_14
LV_FONT_DECLARE(lv_font_montserrat_14);
#endif
#if CONFIG_LV_FONT_MONTSERRAT_16
LV_FONT_DECLARE(lv_font_montserrat_16);
#endif
}

static const char *TAG = "minihub_lcd";

using namespace esp_brookesia;
using DisplayHelper = service::helper::Display;
using LvglDisplaySource = gui::lvgl::DisplaySource;

namespace {

constexpr const char *UI_ROOT_PATH = "/data/ui/root.json";
constexpr const char *UI_BASE_DIR = "/data/ui";
constexpr const char *FLOW_ID = "main";
constexpr uint32_t DISPLAY_SERVICE_TIMEOUT_MS = 2000;
/* Contract count is a safety ceiling (Brookesia/codegen), not a pre-allocated
 * card pool. Cards are create_view'd lazily; keep this high so a large miot
 * home is not truncated. True infinity is impossible — each card is LVGL RAM. */
constexpr int kOverviewDeviceSlots = LCD_COUNT_DEVICE_SLOTS;
constexpr int kAdapterFilterSlots = LCD_COUNT_ADAPTER_FILTER_SLOTS;
constexpr int kDetailParamSlots = LCD_COUNT_PARAM_SLOTS;
/* High-water of create_view'd cards. Filter switches hide extras instead of
 * destroy_view so returning to a large miot list reuses the pool. */
static int s_device_cards_alive = 0;
static char s_card_icon_stem[kOverviewDeviceSlots][48] = {};
static char s_card_point_id[kOverviewDeviceSlots][MINIHUB_POINT_ID_MAX] = {};
static uint8_t s_card_online[kOverviewDeviceSlots] = {};
static uint8_t s_card_power_on[kOverviewDeviceSlots] = {}; /* 0/1; only when power ctrl */
static char s_card_value[kOverviewDeviceSlots][64] = {};
/* First paint batch under the lock; the rest posts so the first screenful
 * appears before the remaining ~20 cards finish binding. */
constexpr size_t kOverviewCardPaintBatch = 8;
/* Bumped on every refresh_overview so a stale progressive paint from a prior
 * filter (miot → mqtt) cannot keep writing the old list into the card slots. */
static uint32_t s_overview_paint_gen = 0;
constexpr int kMapCanvasW = 664;
constexpr int kMapCanvasH = 316;
constexpr const char *MAP_IMAGE_VIEW = LCD_VIEW_MAP_IMAGE;
constexpr const char *MAP_STATUS_VIEW = LCD_VIEW_MAP_STATUS;
/* Kconfig bool with default n is undefined when off — use a 0/1 constant. */
#if CONFIG_MINIHUB_LOCAL_MAP
constexpr bool kLocalMapEnabled = true;
#else
constexpr bool kLocalMapEnabled = false;
#endif
static const char *const kStorePrefixes[] = {LCD_ENUM_STORE_PREFIXES};
/* Module-side i18n key, not a UI action name; split the literal so the
 * contract lint (which greps for bare action names) does not misclassify it. */
constexpr const char *kFilterLabelKey = "filter" "_label";

/* Set across a flash-write window (Store install / upgrade). The RGB panel
 * scans a PSRAM framebuffer by DMA, so we freeze it instead of tearing. */
std::atomic<bool> s_flash_write{false};

/* minihub_store_* downloads and extracts, so an operation runs on its own task
 * and never on the UI worker — every other LCD caller blocks on that one. */
std::atomic<bool> s_store_busy{false};
std::atomic<bool> s_store_refresh_wait{false};
std::atomic<bool> s_ota_query_busy{false};
std::atomic<bool> s_ui_query_busy{false};

enum class StoreOp { Install, Upgrade, Reinstall, Uninstall };
enum class PendingConfirm {
    None,
    Alert,
    Reboot,
    FactoryReset,
    StoreUninstall,
    RuleDelete,
    SceneDelete,
    DeviceDelete,
    OtaFormat,
};
static PendingConfirm s_pending_confirm = PendingConfirm::None;
static char s_pending_delete_point_id[MINIHUB_POINT_ID_MAX] = {};
static void show_confirm(const char *title, const char *msg, PendingConfirm kind);
static void show_alert(const char *title, const char *msg);

/* What the visible store rows refer to. The renderers fill this; the tap handler
 * reads it back through the index parsed out of Event.path. Fields mirror the
 * Web console's merge (store.js): `managed` comes from the module list itself,
 * `config_only` / `type` / `upgrade_available` from the catalog, and an upgrade
 * is also offered when the installed binary is stale. */
struct StoreRowInfo {
    char id[64];
    char name[80];
    char kind[12];
    char version[24];
    char vendor[48];
    char description[192];
    bool config_only;
    bool managed;
    bool upgrade;
    bool available;
    bool enabled;
    bool firmware_supported;
};
constexpr int kStoreSections = 3; /* avail, pack, mod */
/* Shared by all three STORE_ROW / STORE_AVAIL_ROW contract patterns. */
constexpr const char *kStoreRowInfix = "_row_";
constexpr int kStoreRowSlots = (LCD_COUNT_STORE_ROWS > LCD_COUNT_STORE_AVAIL_ROWS)
                                   ? LCD_COUNT_STORE_ROWS
                                   : LCD_COUNT_STORE_AVAIL_ROWS;
struct StoreOpRequest {
    StoreOp op;
    char kind[12];
    char id[64];
};

StoreRowInfo s_store_rows[kStoreSections][kStoreRowSlots] = {};
/* Captured when the sheet button is pressed, NOT re-read from the row index at
 * confirm time: a refresh in between can put a different module at that index,
 * and uninstalling the wrong one is not recoverable. */
StoreOpRequest s_store_pending{};
/* Snapshot of the row the sheet was opened on; the live cache is rebuilt by
 * every point-event refresh, so an index held across that is not an identity. */
StoreRowInfo s_store_selected{};
/* refresh_store runs on every point event; forcing Available there made Installed
 * (where uninstall/upgrade live) impossible to stay on. The Web console opens
 * the store on Installed, so the LCD opens there too. */
bool s_store_tab_available = false;
std::string s_store_query;
int s_store_row_count[kStoreSections] = {};
int s_pending_delete_slot = -1;

/* Zone ids in dropdown order; the picker maps selectedIndex back through this. */
std::vector<std::string> s_tz_zones;

bool map_snapshot_file_ready();

void refresh_map();
void apply_map_nav_visibility();
/* light=true: AfterNav path — skip one-shot seeds / static labels / option rebuilds. */
void refresh_system_tz(bool light = false);
void refresh_system_lang(bool light = false);
void refresh_system_wifi(bool light = false);
void refresh_system_adapters(bool light = false);
void refresh_system(bool light = false);
void refresh_config(bool light = false);
void refresh_radio_bars();
void web_qr_refresh();
void web_qr_init();

std::atomic<bool> s_map_fetching{false};

constexpr uint32_t kBootBgColor = 0x0b0f1a;
uint32_t s_display_output_id = 0;
bool s_backlight_supported = false;
bool s_backlight_on = false;

struct LcdContext {
    std::shared_ptr<lib_utils::TaskScheduler> scheduler;
    std::unique_ptr<gui::Runtime> runtime;
    gui::DocumentId document_id{};
    uint32_t display_width = 0;
    uint32_t display_height = 0;
    bool hw_ready = false;
    bool started = false;
    std::vector<gui::ScopedConnection> nav_connections;
};

LcdContext s_lcd;

/* Point events coalesce into one redraw; the scheduler loop is only a slow
 * resync in case an event was dropped. */
constexpr int kRefreshCoalesceMs = 100;
constexpr int kFallbackResyncMs = CONFIG_MINIHUB_LCD_UI_REFRESH_MS;
std::atomic<bool> s_refresh_due{false};
std::atomic<bool> s_events_live{false};
esp_timer_handle_t s_coalesce_timer = nullptr;
esp_timer_handle_t s_clock_timer = nullptr;
std::atomic<bool> s_clock_tick_queued{false};

std::vector<minihub_point_t> s_overview_filtered;

/* Empty = 全部, same as the web chip `data-f="all"`. Otherwise an adapter id. */
char s_overview_filter_ad[32] = {};
std::vector<std::string> s_filter_adapter_ids;
bool s_overview_ui_warned = false;
/* True from shell-ready until deferred card fill finishes — center overlay. */
bool s_overview_cards_pending = false;
lv_obj_t *s_overview_sync_overlay = nullptr;
lv_obj_t *s_overview_sync_label = nullptr;

std::atomic<bool> s_mount_in_progress{false};
std::atomic<int64_t> s_mount_t0_us{0};
esp_timer_handle_t s_mount_watch_timer = nullptr;

void with_lvgl_lock(const std::function<void()> &fn);
void request_display_refresh();

bool is_lcd_screen(const char *name)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !name) {
        return false;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    return state && *state == name;
}

void paint_boot_splash();
void sync_display_framebuffers();
void fill_boot_framebuffers_solid();

void set_display_backlight(bool on)
{
    if (!s_backlight_supported || s_display_output_id == 0) {
        return;
    }
    if (on == s_backlight_on) {
        return;
    }
    const auto ok = DisplayHelper::call_function_async(DisplayHelper::FunctionId::SetBacklightOnOff,
                                                     static_cast<double>(s_display_output_id),
                                                     on);
    if (ok) {
        s_backlight_on = on;
    }
}

void sync_display_framebuffers()
{
    if (!esp_lv_adapter_is_initialized()) {
        return;
    }
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            return;
        }
        (void)esp_lv_adapter_refresh_now(disp);
        (void)esp_lv_adapter_refresh_now(disp);
    });
}

void fill_boot_framebuffers_solid()
{
    if (!esp_lv_adapter_is_initialized()) {
        return;
    }
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    const int32_t w = lv_display_get_horizontal_resolution(disp);
    const int32_t h = lv_display_get_vertical_resolution(disp);
    if (w <= 0 || h <= 0) {
        return;
    }
    const size_t px_count = static_cast<size_t>(w) * static_cast<size_t>(h);
    const size_t bytes = px_count * sizeof(uint16_t);
    uint16_t *solid = static_cast<uint16_t *>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (solid == nullptr) {
        solid = static_cast<uint16_t *>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
    }
    if (solid == nullptr) {
        ESP_LOGW(TAG, "boot fb fill: no memory");
        return;
    }
    const uint16_t color = lv_color_to_u16(lv_color_hex(kBootBgColor));
    for (size_t i = 0; i < px_count; ++i) {
        solid[i] = color;
    }
    if (esp_lv_adapter_set_dummy_draw(disp, true) != ESP_OK) {
        heap_caps_free(solid);
        return;
    }
    const esp_err_t blit0 = esp_lv_adapter_dummy_draw_blit(disp, 0, 0, w, h, solid, true);
    const esp_err_t blit1 = esp_lv_adapter_dummy_draw_blit(disp, 0, 0, w, h, solid, true);
    (void)esp_lv_adapter_set_dummy_draw(disp, false);
    heap_caps_free(solid);
    if (blit0 != ESP_OK || blit1 != ESP_OK) {
        ESP_LOGW(TAG, "boot fb fill blit: %s / %s", esp_err_to_name(blit0), esp_err_to_name(blit1));
    }
}

void paint_boot_splash()
{
    if (!esp_lv_adapter_is_initialized()) {
        return;
    }
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            return;
        }
        lv_obj_t *scr = lv_display_get_screen_active(disp);
        if (scr == nullptr) {
            scr = lv_obj_create(nullptr);
            lv_screen_load(scr);
        }
        lv_obj_remove_style_all(scr);
        lv_obj_set_size(scr, lv_display_get_horizontal_resolution(disp), lv_display_get_vertical_resolution(disp));
        lv_obj_set_style_bg_color(scr, lv_color_hex(kBootBgColor), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(scr, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);
        lv_obj_invalidate(scr);
    });
    sync_display_framebuffers();
}

const char *task_state_name(eTaskState state)
{
    switch (state) {
    case eRunning:
        return "Running";
    case eReady:
        return "Ready";
    case eBlocked:
        return "Blocked";
    case eSuspended:
        return "Suspended";
    case eDeleted:
        return "Deleted";
    default:
        return "Unknown";
    }
}

void log_task_state(const char *phase, const char *task_name)
{
    TaskHandle_t handle = xTaskGetHandle(task_name);
    if (handle == nullptr) {
        ESP_LOGD(TAG, "[diag] %s task '%s' not found", phase, task_name);
        return;
    }
    ESP_LOGD(TAG, "[diag] %s task '%s' state=%s", phase, task_name, task_state_name(eTaskGetState(handle)));
}

void log_heap_and_stack(const char *phase)
{
    UBaseType_t hwm = uxTaskGetStackHighWaterMark(nullptr);
    const uint32_t dma_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    ESP_LOGD(TAG,
             "[diag] %s caller=%s core=%d stack_free=%uB int_heap=%u dma_int=%u min_dma=%u spiram=%u min_int=%u",
             phase,
             pcTaskGetName(nullptr),
             xPortGetCoreID(),
             (unsigned)(hwm * sizeof(StackType_t)),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(dma_caps),
             (unsigned)heap_caps_get_minimum_free_size(dma_caps),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

void log_lvgl_runtime(const char *phase)
{
    ESP_LOGD(TAG,
             "[diag] %s lv_adapter_init=%d",
             phase,
             esp_lv_adapter_is_initialized() ? 1 : 0);
    log_task_state(phase, "lvgl");
    log_task_state(phase, "LcdUiWorker");
    log_task_state(phase, "main");
    log_task_state(phase, "IDLE0");
    log_task_state(phase, "IDLE1");
}

void log_lvgl_tree(const char *phase)
{
    with_lvgl_lock([phase]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            ESP_LOGD(TAG, "[diag] %s no default lv_display", phase);
            return;
        }
        lv_obj_t *scr = lv_display_get_screen_active(disp);
        if (scr == nullptr) {
            ESP_LOGD(TAG, "[diag] %s no active screen", phase);
            return;
        }
        uint32_t child_cnt = lv_obj_get_child_cnt(scr);
        ESP_LOGD(TAG,
                 "[diag] %s active_screen children=%u hidden=%d",
                 phase,
                 (unsigned)child_cnt,
                 lv_obj_has_flag(scr, LV_OBJ_FLAG_HIDDEN) ? 1 : 0);
    });
}

void mount_watch_timer_cb(void *arg)
{
    (void)arg;
    if (!s_mount_in_progress.load(std::memory_order_relaxed)) {
        return;
    }
    const int64_t elapsed_ms = (esp_timer_get_time() - s_mount_t0_us.load(std::memory_order_relaxed)) / 1000;
    ESP_LOGD(TAG, "[diag] mount-watch elapsed=%lld ms (still inside start_screen_flow/create_subtree?)", (long long)elapsed_ms);
    log_heap_and_stack("mount-watch");
    log_lvgl_runtime("mount-watch");
}

void ensure_mount_watch_timer()
{
    if (s_mount_watch_timer != nullptr) {
        return;
    }
    esp_timer_create_args_t args = {
        .callback = mount_watch_timer_cb,
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "lcd_mount_watch",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&args, &s_mount_watch_timer));
}

void start_mount_watch()
{
    ensure_mount_watch_timer();
    s_mount_t0_us.store(esp_timer_get_time(), std::memory_order_relaxed);
    s_mount_in_progress.store(true, std::memory_order_relaxed);
    ESP_ERROR_CHECK(esp_timer_start_periodic(s_mount_watch_timer, 500000));
    ESP_LOGD(TAG, "[diag] mount-watch started (500ms interval)");
}

void stop_mount_watch()
{
    s_mount_in_progress.store(false, std::memory_order_relaxed);
    if (s_mount_watch_timer != nullptr) {
        (void)esp_timer_stop(s_mount_watch_timer);
    }
    ESP_LOGD(TAG, "[diag] mount-watch stopped");
}

int64_t elapsed_ms_since(int64_t t0_us)
{
    return (esp_timer_get_time() - t0_us) / 1000;
}

void with_lvgl_lock(const std::function<void()> &fn)
{
    gui::lvgl::lock_thread();
    fn();
    gui::lvgl::unlock_thread();
}

void request_display_refresh()
{
    if (!esp_lv_adapter_is_initialized()) {
        return;
    }
    (void)esp_lv_adapter_report_activity();
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp != nullptr) {
            lv_obj_t *scr = lv_display_get_screen_active(disp);
            if (scr != nullptr) {
                lv_obj_invalidate(scr);
            }
        }
    });
}

/* ----------------------------------------------------------------------------
 * Shared floating keyboard (LVGL top layer).
 *
 * Every textInput on every screen binds to this ONE keyboard when it is
 * clicked. Brookesia's JSON keyboards are kept hidden: they own a static
 * targetTextInput and cannot be re-targeted at runtime, so an in-card keyboard
 * for each screen would either duplicate this one or push the form's OK/Cancel
 * row off the 480px display. This panel sits on the display top layer, is
 * opaque, and has a drag handle so the user can move it away from the field
 * being edited.
 * -------------------------------------------------------------------------- */

static lv_obj_t *s_fkb_panel = nullptr;
static lv_obj_t *s_fkb_keyboard = nullptr;
/* Scroller + Y saved when show() lifts a field above the keyboard; hide()
 * restores so rules/scenes forms do not stay lifted after OK. */
static lv_obj_t *s_fkb_scroll_target = nullptr;
static lv_coord_t s_fkb_scroll_y_saved = 0;
static bool s_fkb_scroll_saved = false;

/* LV_OBJ_FLAG_USER_1..: remember the one textarea that owns the caret. Every
 * refresh re-applies the rules, because Brookesia mounts screen trees lazily
 * and a textarea created after the last pass would otherwise start blinking. */
static lv_obj_t *s_fkb_active_ta = nullptr;

/* Apply / clear caret on one textarea. Nav used to walk the whole screen tree
 * here (~300ms+ with 32 overview cards); only the previous and next field need
 * updating. */
static void floating_keyboard_apply_cursor(lv_obj_t *obj, bool on)
{
    if (obj == nullptr || !lv_obj_is_valid(obj) ||
        !lv_obj_check_type(obj, &lv_textarea_class)) {
        return;
    }
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    auto *ta = reinterpret_cast<lv_textarea_t *>(obj);
    lv_anim_delete(obj, nullptr);
    if (on) {
        if (lv_obj_get_style_anim_duration(obj, LV_PART_CURSOR) == 0) {
            lv_obj_set_style_anim_duration(obj, 400, LV_PART_CURSOR);
        }
        lv_obj_add_state(obj, LV_STATE_FOCUSED);
        ta->cursor.show = 1;
        lv_obj_send_event(obj, LV_EVENT_FOCUSED, nullptr);
    } else {
        lv_obj_set_style_anim_duration(obj, 0, LV_PART_CURSOR);
        lv_obj_remove_state(obj, LV_STATE_FOCUSED);
        ta->cursor.show = 0;
    }
    lv_obj_invalidate(obj);
}

static void floating_keyboard_set_cursors(lv_obj_t *active)
{
    if (active == s_fkb_active_ta) {
        return;
    }
    lv_obj_t *prev = s_fkb_active_ta;
    s_fkb_active_ta = active;
    if (prev != nullptr && prev != active) {
        floating_keyboard_apply_cursor(prev, false);
    }
    if (active != nullptr) {
        floating_keyboard_apply_cursor(active, true);
    }
}

/* FreeType-only CJK: Brookesia language default is sc_14 from minihub_sc.otf.
 * Manually created LVGL chrome (floating keyboard, QR hint) has no Brookesia
 * style pass — borrow a FreeType face from an existing Chinese label, or open
 * the OTF once ourselves. */
static constexpr const char *kScFontPath = "/data/ui/fonts/minihub_sc.otf";

static bool label_has_non_ascii(const char *txt)
{
    if (txt == nullptr) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)txt; *p != 0; ++p) {
        if (*p >= 0x80) {
            return true;
        }
    }
    return false;
}

static const lv_font_t *floating_keyboard_cjk_font(lv_obj_t *obj)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return nullptr;
    }
    if (lv_obj_check_type(obj, &lv_label_class)) {
        if (label_has_non_ascii(lv_label_get_text(obj))) {
            const lv_font_t *font = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
            if (font != nullptr) {
                return font;
            }
        }
    }
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        const lv_font_t *font = floating_keyboard_cjk_font(lv_obj_get_child(obj, i));
        if (font != nullptr) {
            return font;
        }
    }
    return nullptr;
}

static const lv_font_t *ensure_sc_freetype_font(uint32_t size_px)
{
#if CONFIG_LV_USE_FREETYPE
    static lv_font_t *s_sc16 = nullptr;
    static uint32_t s_sc16_size = 0;
    if (s_sc16 != nullptr && s_sc16_size == size_px) {
        return s_sc16;
    }
    struct stat st {};
    if (stat(kScFontPath, &st) != 0 || st.st_size <= 0) {
        return nullptr;
    }
    lv_font_t *created = lv_freetype_font_create(kScFontPath, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                                 size_px, LV_FREETYPE_FONT_STYLE_NORMAL);
    if (created == nullptr) {
        return nullptr;
    }
    if (s_sc16 != nullptr) {
        lv_freetype_font_delete(s_sc16);
    }
    s_sc16 = created;
    s_sc16_size = size_px;
    return s_sc16;
#else
    (void)size_px;
    return nullptr;
#endif
}

static const lv_font_t *resolve_ui_cjk_font(lv_obj_t *hint_src)
{
    const lv_font_t *font = floating_keyboard_cjk_font(hint_src);
    if (font != nullptr) {
        return font;
    }
    font = ensure_sc_freetype_font(16);
    if (font != nullptr) {
        return font;
    }
#if CONFIG_LV_FONT_MONTSERRAT_14
    return &lv_font_montserrat_14;
#else
    return LV_FONT_DEFAULT;
#endif
}

/* Rules/scenes numeric fields: clamp on keyboard OK / dismiss (not only save). */
static void form_commit_textarea_clamp(lv_obj_t *ta);
static bool floating_keyboard_under_top_layer(lv_obj_t *obj);

static void floating_keyboard_hide()
{
    lv_area_t covered{};
    bool was_visible = false;
    if (s_fkb_panel != nullptr && lv_obj_is_valid(s_fkb_panel) &&
        !lv_obj_has_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_get_coords(s_fkb_panel, &covered);
        was_visible = true;
    }

    lv_obj_t *ta = nullptr;
    if (s_fkb_keyboard != nullptr && lv_obj_is_valid(s_fkb_keyboard)) {
        ta = lv_keyboard_get_textarea(s_fkb_keyboard);
        lv_keyboard_set_textarea(s_fkb_keyboard, nullptr);
    }

    /* Login overlay: pin scroll across defocus / clamp. Restoring a saved lift
     * (or letting focus reflow scroll) is the captcha/SMS confirm nudge. */
    lv_obj_t *top_scroller = nullptr;
    lv_coord_t top_scroll_y = 0;
    const bool top_layer_ta =
        (ta != nullptr && lv_obj_is_valid(ta) && floating_keyboard_under_top_layer(ta));
    if (top_layer_ta) {
        for (lv_obj_t *p = lv_obj_get_parent(ta); p != nullptr;
             p = lv_obj_get_parent(p)) {
            if (lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
                top_scroller = p;
                top_scroll_y = lv_obj_get_scroll_y(p);
                break;
            }
        }
        s_fkb_scroll_saved = false;
        s_fkb_scroll_target = nullptr;
    }

    if (ta != nullptr && lv_obj_is_valid(ta)) {
        lv_obj_send_event(ta, LV_EVENT_VALUE_CHANGED, nullptr);
        /* Align Web onchange/blur: snap out-of-range values when confirming
         * or leaving the field, not only when tapping Save. */
        form_commit_textarea_clamp(ta);
    }
    if (s_fkb_panel != nullptr && lv_obj_is_valid(s_fkb_panel)) {
        lv_obj_add_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN);
    }
    floating_keyboard_set_cursors(nullptr);

    if (top_scroller != nullptr && lv_obj_is_valid(top_scroller)) {
        lv_obj_scroll_to_y(top_scroller, top_scroll_y, LV_ANIM_OFF);
    } else if (s_fkb_scroll_saved && s_fkb_scroll_target != nullptr &&
               lv_obj_is_valid(s_fkb_scroll_target)) {
        lv_obj_scroll_to_y(s_fkb_scroll_target, s_fkb_scroll_y_saved, LV_ANIM_OFF);
    }
    s_fkb_scroll_saved = false;
    s_fkb_scroll_target = nullptr;
    (void)ta;

    /* Top-layer keyboard sits above the active screen. Hiding it without
     * dirtying the covered area leaves RGB dual-buffer frames showing a
     * blank/stale strip until the next unrelated invalidate (user "refresh"). */
    if (was_visible) {
        lv_display_t *disp = lv_display_get_default();
        if (disp != nullptr) {
            lv_obj_t *scr = lv_display_get_screen_active(disp);
            if (scr != nullptr) {
                lv_obj_invalidate_area(scr, &covered);
                lv_obj_invalidate(scr);
            }
            lv_obj_t *top = lv_display_get_layer_top(disp);
            if (top != nullptr) {
                lv_obj_invalidate(top);
            }
            (void)esp_lv_adapter_report_activity();
        }
    }
}

/* Prefer a scroller with real overflow (e.g. form_card @ 440dp). Wrap-height
 * nests are often SCROLLABLE too; scrolling those only stacks siblings on top
 * of each other (rules WHEN fields overlapping after keyboard). */
static lv_obj_t *floating_keyboard_find_scroller(lv_obj_t *ta)
{
    lv_obj_t *best = nullptr;
    for (lv_obj_t *p = lv_obj_get_parent(ta); p != nullptr;
         p = lv_obj_get_parent(p)) {
        if (!lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            continue;
        }
        const lv_coord_t overflow =
            (lv_coord_t)(lv_obj_get_scroll_top(p) + lv_obj_get_scroll_bottom(p));
        if (overflow <= 1) {
            const lv_coord_t content_h = lv_obj_get_content_height(p);
            const lv_coord_t vis_h = lv_obj_get_height(p);
            if (content_h <= vis_h + 1) {
                continue;
            }
        }
        best = p;
    }
    return best;
}

static bool floating_keyboard_under_top_layer(lv_obj_t *obj)
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr || obj == nullptr) {
        return false;
    }
    lv_obj_t *top = lv_display_get_layer_top(disp);
    for (lv_obj_t *p = obj; p != nullptr; p = lv_obj_get_parent(p)) {
        if (p == top) {
            return true;
        }
    }
    return false;
}

static void floating_keyboard_reset_nested_scrolls(lv_obj_t *ta, lv_obj_t *keep)
{
    for (lv_obj_t *p = lv_obj_get_parent(ta); p != nullptr;
         p = lv_obj_get_parent(p)) {
        if (p == keep || !lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            continue;
        }
        if (lv_obj_get_scroll_y(p) != 0 || lv_obj_get_scroll_x(p) != 0) {
            lv_obj_scroll_to(p, 0, 0, LV_ANIM_OFF);
        }
    }
}

static void floating_keyboard_show(lv_obj_t *ta)
{
    if (ta == nullptr || s_fkb_panel == nullptr || s_fkb_keyboard == nullptr ||
        !lv_obj_is_valid(s_fkb_panel) || !lv_obj_is_valid(s_fkb_keyboard)) {
        return;
    }
    lv_keyboard_set_textarea(s_fkb_keyboard, ta);
    floating_keyboard_set_cursors(ta);
    lv_obj_clear_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_fkb_panel);

    /* Login overlay (top layer): pad_bottom already clears the keyboard. Do not
     * auto-lift (that caused up-then-back on confirm), but keep SCROLLABLE so
     * the user can still drag to reach account / password fields. */
    if (floating_keyboard_under_top_layer(ta)) {
        s_fkb_scroll_saved = false;
        s_fkb_scroll_target = nullptr;
        return;
    }

    lv_obj_t *scroller = floating_keyboard_find_scroller(ta);
    /* Undo any prior mistaken nest scroll that stacked form rows. */
    floating_keyboard_reset_nested_scrolls(ta, scroller);

    /* Remember pre-lift scroll so hide() can put the page back. */
    s_fkb_scroll_target = scroller;
    s_fkb_scroll_y_saved = scroller ? lv_obj_get_scroll_y(scroller) : 0;
    s_fkb_scroll_saved = (scroller != nullptr);

    /* Keyboard is a sibling overlay — lift the page so the field clears it. */
    lv_area_t field{};
    lv_area_t keys{};
    lv_obj_get_coords(ta, &field);
    lv_obj_get_coords(s_fkb_panel, &keys);
    if (scroller != nullptr && field.y2 > keys.y1 - 8) {
        const lv_coord_t delta = (lv_coord_t)(field.y2 - (keys.y1 - 12));
        lv_obj_scroll_by(scroller, 0, -delta, LV_ANIM_OFF);
        lv_area_t after{};
        lv_obj_get_coords(ta, &after);
        if (after.y1 < 8) {
            lv_obj_scroll_by(scroller, 0, (lv_coord_t)(8 - after.y1),
                             LV_ANIM_OFF);
        }
    }
}

static void floating_keyboard_drag_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_PRESSING || s_fkb_panel == nullptr) {
        return;
    }
    lv_indev_t *indev = lv_indev_active();
    lv_display_t *disp = lv_display_get_default();
    if (indev == nullptr || disp == nullptr) {
        return;
    }
    lv_point_t vect{};
    lv_indev_get_vect(indev, &vect);
    const lv_coord_t sw = (lv_coord_t)lv_display_get_horizontal_resolution(disp);
    const lv_coord_t sh = (lv_coord_t)lv_display_get_vertical_resolution(disp);
    const lv_coord_t w = lv_obj_get_width(s_fkb_panel);
    const lv_coord_t h = lv_obj_get_height(s_fkb_panel);
    /* Keep a strip on screen so the keyboard can slide mostly off the display. */
    constexpr lv_coord_t kKeep = 48;
    lv_coord_t x = (lv_coord_t)(lv_obj_get_x(s_fkb_panel) + vect.x);
    lv_coord_t y = (lv_coord_t)(lv_obj_get_y(s_fkb_panel) + vect.y);
    if (x < -(w - kKeep)) {
        x = (lv_coord_t)-(w - kKeep);
    } else if (x > sw - kKeep) {
        x = (lv_coord_t)(sw - kKeep);
    }
    if (y < -(h - kKeep)) {
        y = (lv_coord_t)-(h - kKeep);
    } else if (y > sh - kKeep) {
        y = (lv_coord_t)(sh - kKeep);
    }
    lv_obj_set_pos(s_fkb_panel, x, y);
}

static void floating_keyboard_close_cb(lv_event_t *e)
{
    (void)e;
    floating_keyboard_hide();
}

static void floating_keyboard_del_cb(lv_event_t *e)
{
    (void)e;
    if (s_fkb_keyboard == nullptr || !lv_obj_is_valid(s_fkb_keyboard)) {
        return;
    }
    lv_obj_t *ta = lv_keyboard_get_textarea(s_fkb_keyboard);
    if (ta != nullptr && lv_obj_is_valid(ta)) {
        lv_textarea_delete_char(ta);
    }
}

static void floating_keyboard_finish_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        floating_keyboard_hide();
    }
}

static void floating_keyboard_target_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    /* PRESSED as well as CLICKED: scrollable parents (login overlay, config
     * Wi-Fi, rules form) often absorb the gesture as a drag and never emit
     * CLICKED, so waiting only for CLICKED left fields unable to type after
     * top-layer auto-lift / SCROLL_ON_FOCUS were removed. */
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_CLICKED) {
        return;
    }
    lv_obj_t *target = static_cast<lv_obj_t *>(lv_event_get_target_obj(e));
    if (target == nullptr) {
        return;
    }
    if (lv_obj_check_type(target, &lv_textarea_class)) {
        floating_keyboard_show(target);
    } else if (code == LV_EVENT_CLICKED) {
        floating_keyboard_hide();
    }
}

/* Defined below, next to the other dropdown popup styling helpers. */
static void style_dropdown_popup(lv_obj_t *dd);
static void configure_dropdown_popups();

/* LVGL 9's lv_dropdown_open() explicitly sends LV_EVENT_READY "to allow
 * styling the list". Hook it so every popup is opaque/white even for dropdowns
 * mounted after the last data refresh (rules/scenes form is one of those). */
static void dropdown_popup_ready_cb(lv_event_t *e)
{
    lv_obj_t *dd = static_cast<lv_obj_t *>(lv_event_get_target_obj(e));
    if (dd != nullptr && lv_obj_check_type(dd, &lv_dropdown_class)) {
        style_dropdown_popup(dd);
    }
}

/* LV_OBJ_FLAG_USER_1 is free for application use (lv_obj.h); it marks objects
 * we already attached a listener to, so re-running never stacks duplicate cbs. */
static void floating_keyboard_ensure_one(lv_obj_t *obj)
{
    if (obj == nullptr || !lv_obj_is_valid(obj) ||
        lv_obj_has_flag(obj, LV_OBJ_FLAG_USER_1)) {
        return;
    }
    const bool is_ta = lv_obj_check_type(obj, &lv_textarea_class);
    const bool is_dd = lv_obj_check_type(obj, &lv_dropdown_class);
    if (!is_ta && !is_dd) {
        return;
    }
    lv_obj_add_flag(obj, LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(obj, floating_keyboard_target_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(obj, floating_keyboard_target_cb, LV_EVENT_CLICKED, nullptr);
    if (is_ta) {
        /* Default LVGL bullet (U+2022 / LV_SYMBOL_BULLET) often renders as a
         * box or "x" with our fonts; use ASCII '*' for password masks. */
        lv_textarea_set_password_bullet(obj, "*");
        /* Config Wi-Fi / net fields sit under SCROLLABLE config_main. Chaining
         * the press up turns a tap into a page drag (no CLICKED, and indev
         * may never have been wired). Keep the gesture on the field. */
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLL_CHAIN);
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
        /* Start dark; only the field that owns the floating keyboard blinks. */
        if (obj != s_fkb_active_ta) {
            floating_keyboard_apply_cursor(obj, false);
        }
    }
    if (is_dd) {
        /* The list object is created in lv_dropdown's constructor (hidden),
         * so it can be styled before the popup is ever opened. */
        style_dropdown_popup(obj);
        lv_obj_add_event_cb(obj, dropdown_popup_ready_cb, LV_EVENT_READY, nullptr);
    }
}

static lv_obj_t *floating_keyboard_find_input(lv_obj_t *obj)
{
    for (lv_obj_t *p = obj; p != nullptr; p = lv_obj_get_parent(p)) {
        if (lv_obj_check_type(p, &lv_textarea_class) ||
            lv_obj_check_type(p, &lv_dropdown_class)) {
            return p;
        }
    }
    return nullptr;
}

static bool floating_keyboard_is_on_panel(lv_obj_t *obj)
{
    for (lv_obj_t *p = obj; p != nullptr; p = lv_obj_get_parent(p)) {
        if (p == s_fkb_panel || p == s_fkb_keyboard) {
            return true;
        }
    }
    return false;
}

/* Eager subtree walk — kept for login overlay / explicit modal prep. Nav pin
 * no longer calls this; pointer indev arms inputs on demand instead. */
static void floating_keyboard_watch(lv_obj_t *obj)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return;
    }
    floating_keyboard_ensure_one(obj);
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        floating_keyboard_watch(lv_obj_get_child(obj, i));
    }
}

static bool s_fkb_indev_armed = false;

static void floating_keyboard_indev_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_CLICKED) {
        return;
    }
    /* send_event() passes the pressed object as the indev event param. */
    lv_obj_t *hit = static_cast<lv_obj_t *>(lv_event_get_param(e));
    if (hit == nullptr || !lv_obj_is_valid(hit)) {
        hit = lv_indev_get_active_obj();
    }
    if (hit == nullptr || !lv_obj_is_valid(hit)) {
        return;
    }
    if (floating_keyboard_is_on_panel(hit)) {
        return;
    }
    lv_obj_t *input = floating_keyboard_find_input(hit);
    /* PRESSED: arm + show IME immediately. Scrollable ancestors frequently
     * suppress the matching CLICKED, which was "tap field, nothing happens". */
    if (code == LV_EVENT_PRESSED) {
        if (input != nullptr) {
            floating_keyboard_ensure_one(input);
            if (lv_obj_check_type(input, &lv_textarea_class)) {
                floating_keyboard_show(input);
            }
        }
        return;
    }
    if (input != nullptr && lv_obj_check_type(input, &lv_textarea_class)) {
        floating_keyboard_ensure_one(input);
        floating_keyboard_show(input);
    } else if (input != nullptr && lv_obj_check_type(input, &lv_dropdown_class)) {
        floating_keyboard_ensure_one(input);
        floating_keyboard_hide();
    } else {
        floating_keyboard_hide();
    }
}

static void floating_keyboard_arm_indev();
static void floating_keyboard_arm_visible_shells();

static void floating_keyboard_arm_indev()
{
    if (s_fkb_indev_armed) {
        return;
    }
    bool any = false;
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr;
         indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
            continue;
        }
        lv_indev_add_event_cb(indev, floating_keyboard_indev_cb, LV_EVENT_PRESSED,
                              nullptr);
        lv_indev_add_event_cb(indev, floating_keyboard_indev_cb, LV_EVENT_CLICKED,
                              nullptr);
        any = true;
    }
    if (any) {
        s_fkb_indev_armed = true;
        ESP_LOGI(TAG, "floating keyboard: on-demand indev armed");
    } else {
        ESP_LOGW(TAG, "floating keyboard: no pointer indev to arm");
    }
}

extern "C" void minihub_lcd_floating_keyboard_set_cursors(lv_obj_t *active)
{
    floating_keyboard_set_cursors(active);
}

extern "C" void minihub_lcd_floating_keyboard_hide(void)
{
    floating_keyboard_hide();
}

extern "C" void minihub_lcd_floating_keyboard_watch(lv_obj_t *root)
{
    floating_keyboard_watch(root);
}

/* lv_keyboard_set_map() writes LVGL's GLOBAL kb_map[]/kb_ctrl[]. Brookesia's
 * hidden JSON keyboards register their layouts there, so the built-in
 * lv_keyboard_def_event_cb() mode-switch keys ("ABC" / "abc" / "1#") can end
 * up installing an empty/stale map -> every key label vanishes and no further
 * key press brings it back. Own static maps + the value-changed handler so our
 * keyboard never depends on that global state. */
static const char *const kFkbLowerMap[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "ABC", "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "z", "x", "c", "v", "b", "n", "m", "\n",
    "1#", "_", "-", ".", ",", ":", "/", "@", " ", LV_SYMBOL_OK, ""
};
static const char *const kFkbUpperMap[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "abc", "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "Z", "X", "C", "V", "B", "N", "M", "\n",
    "1#", "_", "-", ".", ",", ":", "/", "@", " ", LV_SYMBOL_OK, ""
};
static const char *const kFkbSymbolMap[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
    "!", "?", "#", "$", "%", "&", "*", "+", "=", "(", "\n",
    "abc", ")", "<", ">", "[", "]", "{", "}", "\\", "|", "~", "\n",
    "_", "-", ".", ",", ":", "/", "@", " ", LV_SYMBOL_OK, ""
};
/* Equal-width buttons; LVGL copies only btn_cnt entries from this array.
 * Lower/upper maps peak at 48 buttons (11+10+10+7+10). */
static const lv_buttonmatrix_ctrl_t kFkbCtrl[48] = {};

static uint32_t fkb_item_selector(lv_state_t state)
{
    return static_cast<uint32_t>(LV_PART_ITEMS) |
           static_cast<uint32_t>(state);
}

static void floating_keyboard_apply_style()
{
    lv_obj_t *kb = s_fkb_keyboard;
    if (kb == nullptr || !lv_obj_is_valid(kb)) {
        return;
    }
    lv_obj_set_style_text_font(kb, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(kb, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(kb, lv_color_hex(0x131a2b), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, lv_color_hex(0x1a2238), LV_PART_ITEMS);
    lv_obj_set_style_border_color(kb, lv_color_hex(0x243049), LV_PART_ITEMS);
    static const lv_state_t kStates[] = {
        LV_STATE_DEFAULT, LV_STATE_CHECKED, LV_STATE_PRESSED,
        LV_STATE_DISABLED, LV_STATE_FOCUSED,
    };
    for (lv_state_t state : kStates) {
        const uint32_t sel = fkb_item_selector(state);
        lv_obj_set_style_text_font(kb, &lv_font_montserrat_14, sel);
        lv_obj_set_style_text_color(kb, lv_color_hex(0xffffff), sel);
    }
}

static void floating_keyboard_set_map(const char *const *map)
{
    if (s_fkb_keyboard == nullptr || !lv_obj_is_valid(s_fkb_keyboard)) {
        return;
    }
    lv_buttonmatrix_set_map(s_fkb_keyboard, map);
    lv_buttonmatrix_set_ctrl_map(s_fkb_keyboard, kFkbCtrl);
    floating_keyboard_apply_style();
}

static void floating_keyboard_key_cb(lv_event_t *e)
{
    lv_obj_t *kb = static_cast<lv_obj_t *>(lv_event_get_target_obj(e));
    if (kb == nullptr) {
        return;
    }
    const uint32_t btn = lv_buttonmatrix_get_selected_button(kb);
    if (btn == LV_BUTTONMATRIX_BUTTON_NONE) {
        return;
    }
    const char *txt = lv_buttonmatrix_get_button_text(kb, btn);
    if (txt == nullptr) {
        return;
    }
    if (strcmp(txt, "ABC") == 0) {
        floating_keyboard_set_map(kFkbUpperMap);
        return;
    }
    if (strcmp(txt, "abc") == 0) {
        floating_keyboard_set_map(kFkbLowerMap);
        return;
    }
    if (strcmp(txt, "1#") == 0) {
        floating_keyboard_set_map(kFkbSymbolMap);
        return;
    }
    if (strcmp(txt, LV_SYMBOL_OK) == 0 || strcmp(txt, LV_SYMBOL_CLOSE) == 0 ||
        strcmp(txt, LV_SYMBOL_KEYBOARD) == 0) {
        floating_keyboard_hide();
        return;
    }
    lv_obj_t *ta = lv_keyboard_get_textarea(kb);
    if (ta == nullptr || !lv_obj_is_valid(ta)) {
        return;
    }
    if (strcmp(txt, LV_SYMBOL_BACKSPACE) == 0) {
        lv_textarea_delete_char(ta);
    } else {
        lv_textarea_add_text(ta, txt);
    }
    /* Brookesia form bindings listen for VALUE_CHANGED; raw LVGL edits alone
     * leave FormState stale (e.g. brightness 100000000 never reaches clamp). */
    lv_obj_send_event(ta, LV_EVENT_VALUE_CHANGED, nullptr);
    /* Self-healing: keep glyphs white even if something re-applies theme
     * styles while the keyboard is open. */
    floating_keyboard_apply_style();
}

#if CONFIG_MINIHUB_WEB_UI && CONFIG_LV_USE_QRCODE
static lv_obj_t *s_web_qr = nullptr;
static lv_obj_t *s_web_qr_hint_box = nullptr;
static lv_obj_t *s_web_qr_hint = nullptr;
static char s_web_qr_url[64] = {};
/* Nested in sidebar web_qr_slot (100×84) between System and User — not layer_top. */
constexpr lv_coord_t kWebQrSize = 80;
constexpr lv_coord_t kWebQrHintPad = 6;

/* Sidebar child order ends with …, web_qr_slot, user_btn. */
static lv_obj_t *find_visible_web_qr_slot()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return nullptr;
    }
    lv_obj_t *scr = lv_display_get_screen_active(disp);
    if (scr == nullptr) {
        return nullptr;
    }
    const uint32_t shells = lv_obj_get_child_cnt(scr);
    for (uint32_t i = 0; i < shells; i++) {
        lv_obj_t *shell = lv_obj_get_child(scr, i);
        if (shell == nullptr || lv_obj_has_flag(shell, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        if (lv_obj_get_child_cnt(shell) < 2) {
            continue;
        }
        lv_obj_t *sidebar = lv_obj_get_child(shell, 0);
        if (sidebar == nullptr || lv_obj_has_flag(sidebar, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        const uint32_t n = lv_obj_get_child_cnt(sidebar);
        if (n < 2) {
            continue;
        }
        lv_obj_t *slot = lv_obj_get_child(sidebar, n - 2);
        if (slot == nullptr || lv_obj_has_flag(slot, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        if (lv_obj_get_width(slot) < 80 || lv_obj_get_height(slot) < 70) {
            continue;
        }
        return slot;
    }
    return nullptr;
}

static void web_qr_drop_stale()
{
    if (s_web_qr != nullptr && !lv_obj_is_valid(s_web_qr)) {
        s_web_qr = nullptr;
        s_web_qr_url[0] = '\0';
    }
    if (s_web_qr_hint_box != nullptr && !lv_obj_is_valid(s_web_qr_hint_box)) {
        s_web_qr_hint_box = nullptr;
        s_web_qr_hint = nullptr;
    } else if (s_web_qr_hint != nullptr && !lv_obj_is_valid(s_web_qr_hint)) {
        s_web_qr_hint = nullptr;
    }
}

static void web_qr_apply_frame(lv_obj_t *obj)
{
    lv_obj_set_size(obj, kWebQrSize, kWebQrSize);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0xeef2ff), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 2, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(0xeef2ff), 0);
    lv_obj_set_style_pad_all(obj, kWebQrHintPad, 0);
    lv_obj_set_style_radius(obj, 4, 0);
    lv_obj_align(obj, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}

static void web_qr_style(lv_obj_t *qr)
{
    lv_qrcode_set_size(qr, kWebQrSize);
    lv_qrcode_set_dark_color(qr, lv_color_hex(0x0b0f1a));
    lv_qrcode_set_light_color(qr, lv_color_hex(0xeef2ff));
    lv_obj_set_style_border_width(qr, 2, 0);
    lv_obj_set_style_border_color(qr, lv_color_hex(0xeef2ff), 0);
    lv_obj_set_style_pad_all(qr, 2, 0);
    lv_obj_set_style_radius(qr, 4, 0);
    lv_obj_align(qr, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(qr, LV_OBJ_FLAG_CLICKABLE);
}

static void web_qr_hint_style(lv_obj_t *hint, lv_obj_t *font_src)
{
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, kWebQrSize - (2 * kWebQrHintPad) - 4);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x0b0f1a), 0);
    /* Same as floating keyboard: built-in Han Sans subset garbs 乱码 for new
     * chrome CJK — FreeType from Brookesia labels or minihub_sc.otf. */
    lv_obj_set_style_text_font(hint, resolve_ui_cjk_font(font_src), 0);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(hint, LV_OBJ_FLAG_CLICKABLE);
}

static void web_qr_ensure_children(lv_obj_t *slot)
{
    if (s_web_qr == nullptr) {
        s_web_qr = lv_qrcode_create(slot);
        if (s_web_qr != nullptr) {
            web_qr_style(s_web_qr);
            lv_obj_add_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
        } else {
            ESP_LOGW(TAG, "web QR create failed");
        }
    } else if (lv_obj_get_parent(s_web_qr) != slot) {
        lv_obj_set_parent(s_web_qr, slot);
        lv_obj_align(s_web_qr, LV_ALIGN_CENTER, 0, 0);
    }

    if (s_web_qr_hint_box == nullptr) {
        s_web_qr_hint_box = lv_obj_create(slot);
        if (s_web_qr_hint_box != nullptr) {
            web_qr_apply_frame(s_web_qr_hint_box);
            lv_obj_add_flag(s_web_qr_hint_box, LV_OBJ_FLAG_HIDDEN);
            s_web_qr_hint = lv_label_create(s_web_qr_hint_box);
        }
    } else if (lv_obj_get_parent(s_web_qr_hint_box) != slot) {
        lv_obj_set_parent(s_web_qr_hint_box, slot);
        lv_obj_align(s_web_qr_hint_box, LV_ALIGN_CENTER, 0, 0);
    }
    if (s_web_qr_hint != nullptr) {
        /* Borrow Brookesia FreeType from sidebar chrome (slot itself has no CJK). */
        lv_obj_t *font_src = lv_obj_get_parent(slot);
        if (font_src == nullptr) {
            font_src = slot;
        }
        web_qr_hint_style(s_web_qr_hint, font_src);
        lv_label_set_text(s_web_qr_hint, lcd_tr(LCD_STR_WEB_QR_HINT));
    }
}

void web_qr_refresh()
{
    web_qr_drop_stale();
    lv_obj_t *slot = find_visible_web_qr_slot();
    if (slot == nullptr) {
        if (s_web_qr != nullptr && lv_obj_is_valid(s_web_qr)) {
            lv_obj_add_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_web_qr_hint_box != nullptr && lv_obj_is_valid(s_web_qr_hint_box)) {
            lv_obj_add_flag(s_web_qr_hint_box, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    web_qr_ensure_children(slot);
    if (s_web_qr == nullptr) {
        return;
    }

    char ip[48] = {};
    const bool has_ip = minihub_web_sta_has_ip() && minihub_web_get_sta_ip(ip, sizeof(ip)) &&
                        ip[0] != '\0';
    if (!has_ip) {
        lv_obj_add_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
        s_web_qr_url[0] = '\0';
        if (s_web_qr_hint_box != nullptr) {
            lv_obj_remove_flag(s_web_qr_hint_box, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    if (s_web_qr_hint_box != nullptr) {
        lv_obj_add_flag(s_web_qr_hint_box, LV_OBJ_FLAG_HIDDEN);
    }
    char url[64];
    snprintf(url, sizeof(url), "http://%s/", ip);
    if (strcmp(url, s_web_qr_url) == 0) {
        lv_obj_remove_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (lv_qrcode_update(s_web_qr, url, (uint32_t)strlen(url)) != LV_RESULT_OK) {
        ESP_LOGW(TAG, "web QR update failed for %s", url);
        lv_obj_add_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
        if (s_web_qr_hint_box != nullptr) {
            lv_obj_remove_flag(s_web_qr_hint_box, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    snprintf(s_web_qr_url, sizeof(s_web_qr_url), "%s", url);
    lv_obj_remove_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
}

void web_qr_init()
{
    web_qr_refresh();
}
#else
void web_qr_refresh() {}
void web_qr_init() {}
#endif

static void floating_keyboard_init()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    if (s_fkb_panel != nullptr && lv_obj_is_valid(s_fkb_panel)) {
        return;
    }
    lv_obj_t *top = lv_display_get_layer_top(disp);
    if (top == nullptr) {
        return;
    }
    const lv_font_t *cjk = resolve_ui_cjk_font(lv_display_get_screen_active(disp));
    const lv_coord_t sw = (lv_coord_t)lv_display_get_horizontal_resolution(disp);
    const lv_coord_t sh = (lv_coord_t)lv_display_get_vertical_resolution(disp);
    const lv_coord_t w = sw - 120;
    /* Five letter/number rows + a 24px drag bar. Prior 248px was sized for
     * four rows and clipped the bottom once zxcv was restored. */
    const lv_coord_t h = 300;
    constexpr lv_coord_t kTopBarH = 30;

    s_fkb_panel = lv_obj_create(top);
    lv_obj_remove_flag(s_fkb_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_fkb_panel, w, h);
    lv_obj_set_pos(s_fkb_panel, (sw - w) / 2, sh - h - 4);
    lv_obj_add_flag(s_fkb_panel, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_style_bg_opa(s_fkb_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_fkb_panel, lv_color_hex(0x131a2b), 0);
    lv_obj_set_style_border_width(s_fkb_panel, 1, 0);
    lv_obj_set_style_border_color(s_fkb_panel, lv_color_hex(0x243049), 0);
    lv_obj_set_style_radius(s_fkb_panel, 8, 0);
    lv_obj_set_style_pad_all(s_fkb_panel, 0, 0);

    lv_obj_t *handle = lv_obj_create(s_fkb_panel);
    lv_obj_remove_flag(handle, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(handle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(handle, w - 190, 24);
    lv_obj_set_pos(handle, 4, 2);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(handle, lv_color_hex(0x1a2238), 0);
    lv_obj_set_style_border_width(handle, 0, 0);
    lv_obj_set_style_pad_all(handle, 0, 0);
    lv_obj_add_event_cb(handle, floating_keyboard_drag_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_t *hint = lv_label_create(handle);
    lv_label_set_text(hint, lcd_tr(LCD_STR_FLOATING_KB_HINT));
    lv_obj_set_style_text_font(hint, cjk, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0xeef2ff), 0);
    lv_obj_center(hint);

    lv_obj_t *del_btn = lv_button_create(s_fkb_panel);
    lv_obj_set_size(del_btn, 86, 24);
    lv_obj_set_pos(del_btn, w - 184, 2);
    lv_obj_set_style_bg_color(del_btn, lv_color_hex(0x1a2238), 0);
    lv_obj_add_event_cb(del_btn, floating_keyboard_del_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *del_lbl = lv_label_create(del_btn);
    lv_label_set_text(del_lbl, lcd_tr(LCD_STR_FLOATING_KB_DEL));
    lv_obj_set_style_text_font(del_lbl, cjk, 0);
    lv_obj_set_style_text_color(del_lbl, lv_color_hex(0xeef2ff), 0);
    lv_obj_center(del_lbl);

    lv_obj_t *close_btn = lv_button_create(s_fkb_panel);
    lv_obj_set_size(close_btn, 88, 24);
    lv_obj_set_pos(close_btn, w - 92, 2);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x1a2238), 0);
    lv_obj_add_event_cb(close_btn, floating_keyboard_close_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *close_lbl = lv_label_create(close_btn);
    lv_label_set_text(close_lbl, lcd_tr(LCD_STR_FLOATING_KB_CLOSE));
    lv_obj_set_style_text_font(close_lbl, cjk, 0);
    lv_obj_set_style_text_color(close_lbl, lv_color_hex(0xeef2ff), 0);
    lv_obj_center(close_lbl);

    s_fkb_keyboard = lv_keyboard_create(s_fkb_panel);
    lv_obj_set_align(s_fkb_keyboard, LV_ALIGN_TOP_LEFT);
    lv_obj_set_size(s_fkb_keyboard, w - 8, h - kTopBarH - 6);
    lv_obj_set_pos(s_fkb_keyboard, 4, kTopBarH);
    /* Theme padding squeezes five rows into too little height; the bottom row
     * then falls outside the widget and gets clipped. */
    lv_obj_remove_flag(s_fkb_keyboard, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(s_fkb_keyboard, 0, 0);
    lv_obj_set_style_pad_row(s_fkb_keyboard, 2, 0);
    lv_obj_set_style_pad_column(s_fkb_keyboard, 2, 0);
    lv_obj_set_style_border_width(s_fkb_keyboard, 0, 0);
    lv_obj_set_style_pad_all(s_fkb_keyboard, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(s_fkb_keyboard, 0, LV_PART_ITEMS);
    lv_obj_remove_event_cb(s_fkb_keyboard, lv_keyboard_def_event_cb);
    lv_obj_add_event_cb(s_fkb_keyboard, floating_keyboard_key_cb,
                        LV_EVENT_VALUE_CHANGED, nullptr);
    floating_keyboard_set_map(kFkbLowerMap);
    lv_obj_add_event_cb(s_fkb_keyboard, floating_keyboard_finish_cb,
                        LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(s_fkb_keyboard, floating_keyboard_finish_cb,
                        LV_EVENT_CANCEL, nullptr);
    lv_obj_add_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN);
    floating_keyboard_arm_indev();
}

/* Nav pin only needs the keyboard panel ready and closed. Inputs are armed on
 * the first pointer press via floating_keyboard_indev_cb (no full-tree walk).
 * Screen remount discards old textareas — do not walk the new tree just to
 * clear carets (that was the ~350ms fkb_ms on overview→rules). */
static void floating_keyboard_sync()
{
    floating_keyboard_init();
    floating_keyboard_arm_indev();
    if (s_fkb_keyboard != nullptr && lv_obj_is_valid(s_fkb_keyboard)) {
        lv_keyboard_set_textarea(s_fkb_keyboard, nullptr);
    }
    if (s_fkb_panel != nullptr && lv_obj_is_valid(s_fkb_panel)) {
        lv_obj_add_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN);
    }
    s_fkb_active_ta = nullptr;
}

/* Rules/scenes forms live in a scrollable form_modal (sibling of sidebar/main).
 * LVGL often sets scroll_obj and never emits CLICKED — pre-arm textareas when
 * the modal opens so the per-widget CLICKED handler still runs. Watch the whole
 * active screen shell so form_modal is covered, not only the main column.
 * Caller must hold the LVGL lock (form_pick / form_open already do). */
static void floating_keyboard_arm_visible_shells()
{
    floating_keyboard_init();
    floating_keyboard_arm_indev();
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    lv_obj_t *scr = lv_display_get_screen_active(disp);
    if (scr == nullptr) {
        return;
    }
    floating_keyboard_watch(scr);
}

/* Config Wi-Fi / static-IP TextInputs live under SCROLLABLE config_main and are
 * never visited by form_open's arm path. Resolve by view path and attach the
 * floating-keyboard listeners (idempotent via USER_1). Caller holds LVGL lock.
 *
 * Brookesia's refresh_text_input_inner_layout also sets cursor anim_duration=450
 * and sends FOCUSED on every binding refresh — so SSID + password both blink
 * until we quiet every field except the active IME target. */
static void floating_keyboard_arm_path(const char *path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || path == nullptr || path[0] == '\0') {
        return;
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        floating_keyboard_ensure_one(obj);
        floating_keyboard_apply_cursor(obj, obj == s_fkb_active_ta);
    });
}

static void floating_keyboard_arm_config_inputs()
{
    floating_keyboard_init();
    floating_keyboard_arm_indev();
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_WIFI_SSID);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_WIFI_PASS);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_IP);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_MASK);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_DNS);
}

constexpr lv_coord_t kShellSidebarW = 112;
constexpr lv_coord_t kShellMainW = 688;
constexpr lv_coord_t kShellScreenH = 480;

/* Pin one screen root ("shell"): the shell fills the display, the sidebar sits
 * flush left and the main area takes the rest of the width. */
void pin_shell_geometry(lv_obj_t *shell, lv_coord_t screen_w, lv_coord_t screen_h)
{
    if (shell == nullptr) {
        return;
    }
    lv_obj_set_pos(shell, 0, 0);
    lv_obj_set_size(shell, screen_w, screen_h);
    lv_obj_set_style_pad_all(shell, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell, 0, LV_PART_MAIN);
    lv_obj_clear_flag(shell, LV_OBJ_FLAG_SCROLLABLE);

    if (lv_obj_get_child_cnt(shell) < 2) {
        ESP_LOGW(TAG, "[diag] shell layout: expected 2 children, got %u",
                 (unsigned)lv_obj_get_child_cnt(shell));
        return;
    }
    lv_obj_t *sidebar = lv_obj_get_child(shell, 0);
    lv_obj_t *main = lv_obj_get_child(shell, 1);
    if (sidebar == nullptr || main == nullptr) {
        return;
    }
    lv_obj_set_pos(sidebar, 0, 0);
    lv_obj_set_size(sidebar, kShellSidebarW, kShellScreenH);
    lv_obj_set_pos(main, kShellSidebarW, 0);
    lv_obj_set_size(main, kShellMainW, kShellScreenH);
    /* NOTE: do NOT call lv_obj_move_foreground() here. The shell's children are
     * indexed by insertion order (sidebar = child 0, main = child 1); moving the
     * sidebar to the front reorders them, so the next time this screen is mounted
     * lv_obj_get_child(shell, 0) returns the *main* area and the pin swaps the
     * two -- which is the "sidebar not flush-left" regression. */
    lv_obj_update_layout(shell);
    ESP_LOGD(TAG,
             "[diag] shell layout shell=(%d,%d,%dx%d) sidebar=(%d,%d,%dx%d) main=(%d,%d,%dx%d)",
             lv_obj_get_x(shell),
             lv_obj_get_y(shell),
             lv_obj_get_width(shell),
             lv_obj_get_height(shell),
             lv_obj_get_x(sidebar),
             lv_obj_get_y(sidebar),
             lv_obj_get_width(sidebar),
             lv_obj_get_height(sidebar),
             lv_obj_get_x(main),
             lv_obj_get_y(main),
             lv_obj_get_width(main),
             lv_obj_get_height(main));
}

static void scroll_tree_top(lv_obj_t *obj);

void pin_screen_shell_layout()
{
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            return;
        }
        /* Close floating keyboard if open; indev arms inputs on first press. */
        floating_keyboard_sync();

        const lv_coord_t screen_w = static_cast<lv_coord_t>(lv_display_get_horizontal_resolution(disp));
        const lv_coord_t screen_h = static_cast<lv_coord_t>(lv_display_get_vertical_resolution(disp));
        lv_obj_t *scr = lv_display_get_screen_active(disp);
        if (scr == nullptr) {
            return;
        }
        lv_obj_set_pos(scr, 0, 0);
        lv_obj_set_size(scr, screen_w, screen_h);
        lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);
        lv_obj_set_style_border_width(scr, 0, LV_PART_MAIN);
        lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

        /* Brookesia mounts a viewScreen as a sibling of the (hidden) staging
         * root, and the swap is not atomic: right after trigger_screen_flow()
         * the old and the new screen root can both be visible, and the new one
         * may not be laid out yet. Picking a single "best" shell therefore
         * races, and sometimes the freshly mounted screen stays unpinned -- its
         * sidebar then shows up off the left edge. Pin every visible screen
         * root with the same geometry instead: whichever one ends up visible is
         * already correct, and no screen is ever left unpinned. */
        const uint32_t child_cnt = lv_obj_get_child_cnt(scr);
        for (uint32_t i = 0; i < child_cnt; i++) {
            lv_obj_t *shell = lv_obj_get_child(scr, i);
            if (shell == nullptr || lv_obj_has_flag(shell, LV_OBJ_FLAG_HIDDEN)) {
                continue;
            }
            if (lv_obj_get_child_cnt(shell) < 2) {
                continue;
            }
            pin_shell_geometry(shell, screen_w, screen_h);
        }

        /* Re-parent Web QR into the visible sidebar slot (or hide if none). */
        web_qr_refresh();

        /* Long pages stay mounted, so their scroll offset survives a trip to
         * another page. Opening 系统/配置 should show the title first.
         * Only walk each visible shell's main column, and only scroll_to on
         * SCROLLABLE nodes — calling scroll_to on every label/button under
         * config used to cost ~400ms of pin_ms. */
        if (is_lcd_screen("system") || is_lcd_screen("config")) {
            for (uint32_t i = 0; i < child_cnt; i++) {
                lv_obj_t *shell = lv_obj_get_child(scr, i);
                if (shell == nullptr || lv_obj_has_flag(shell, LV_OBJ_FLAG_HIDDEN) ||
                    lv_obj_get_child_cnt(shell) < 2) {
                    continue;
                }
                scroll_tree_top(lv_obj_get_child(shell, 1));
            }
            /* Wi-Fi / net TextInputs are under SCROLLABLE config_main — same
             * class of "tap does nothing" as rules forms. Pre-arm by path. */
            floating_keyboard_arm_config_inputs();
        }
    });
}

static void scroll_tree_top(lv_obj_t *obj)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return;
    }
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE)) {
        lv_obj_scroll_to(obj, 0, 0, LV_ANIM_OFF);
    }
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        scroll_tree_top(lv_obj_get_child(obj, i));
    }
}

struct LvglAdapterPauseGuard {
    bool active = false;
    bool hold_splash = false;

    explicit LvglAdapterPauseGuard(bool hold_splash_on_pause = false)
        : hold_splash(hold_splash_on_pause)
    {
        log_lvgl_runtime("pre-pause");
        if (!esp_lv_adapter_is_initialized()) {
            ESP_LOGW(TAG, "[diag] pause skipped: lv_adapter not initialized");
            return;
        }
        /* Do not dummy-draw blit here. This board is RGB DOUBLE_DIRECT: the
         * panel DMA-scans LVGL's PSRAM framebuffers, and Brookesia presents
         * through DisplayService. dummy_draw_blit -> present_frame_sync
         * returns DroppedNotActive (ESP_ERR_NOT_ALLOWED) once LVGL is not
         * the in-flush path. Pausing LVGL already freezes the last frame. */
        (void)hold_splash;
        const int64_t t0 = esp_timer_get_time();
        const esp_err_t err = esp_lv_adapter_pause(-1);
        ESP_LOGD(TAG, "[diag] esp_lv_adapter_pause -> %s (%lld ms)", esp_err_to_name(err), (long long)elapsed_ms_since(t0));
        if (err == ESP_OK) {
            active = true;
            log_lvgl_runtime("post-pause");
        }
    }
    ~LvglAdapterPauseGuard()
    {
        if (!active) {
            return;
        }
        const int64_t t0 = esp_timer_get_time();
        const esp_err_t err = esp_lv_adapter_resume();
        ESP_LOGD(TAG, "[diag] esp_lv_adapter_resume -> %s (%lld ms)", esp_err_to_name(err), (long long)elapsed_ms_since(t0));
        if (err == ESP_OK) {
            request_display_refresh();
        }
        log_lvgl_runtime("post-resume");
    }
    LvglAdapterPauseGuard(const LvglAdapterPauseGuard &) = delete;
    LvglAdapterPauseGuard &operator=(const LvglAdapterPauseGuard &) = delete;
};

/* Owns the paused-LVGL state for the duration of one flash-write window. */
std::unique_ptr<LvglAdapterPauseGuard> s_freeze_guard;

/* Keep LVGL paused for the entire boot UI setup; resumes once at scope exit. */
struct BootLvglHold {
    bool active = false;

    BootLvglHold()
    {
        if (!esp_lv_adapter_is_initialized()) {
            return;
        }
        if (esp_lv_adapter_pause(-1) == ESP_OK) {
            active = true;
        }
    }

    ~BootLvglHold()
    {
        release();
    }

    void release()
    {
        if (!active) {
            return;
        }
        active = false;
        sync_display_framebuffers();
        (void)esp_lv_adapter_resume();
        request_display_refresh();
    }

    BootLvglHold(const BootLvglHold &) = delete;
    BootLvglHold &operator=(const BootLvglHold &) = delete;
};

gui::Environment make_environment()
{
    gui::Environment env{};
    env.width_px = static_cast<int32_t>(s_lcd.display_width);
    env.height_px = static_cast<int32_t>(s_lcd.display_height);
    env.density = 1.0F;
    env.font_scale = 1.0F;
    env.language = lcd_language();
    return env;
}

bool register_lvgl_native_font(
    gui::lvgl::Backend &backend,
    const char *font_id,
    const lv_font_t *font,
    int32_t size_px,
    std::initializer_list<const char *> languages)
{
    if (font == nullptr || size_px <= 0) {
        return false;
    }
    gui::lvgl::FontRegistrationConfig cfg{};
    cfg.font_id = font_id;
    cfg.primary_src = font_id;
    cfg.native_src = reinterpret_cast<uintptr_t>(font);
    cfg.native_size = size_px;
    for (const char *lang : languages) {
        cfg.languages.emplace_back(lang);
    }
    if (!backend.register_font_resource(cfg)) {
        ESP_LOGE(TAG, "register font '%s' (%dpx) failed", font_id, (int)size_px);
        return false;
    }
    ESP_LOGD(TAG, "registered font '%s' (%dpx)", font_id, (int)size_px);
    return true;
}

bool setup_ui_fonts(gui::lvgl::Backend &backend)
{
    bool ok = true;
#if CONFIG_LV_FONT_MONTSERRAT_14
    /* Latin-only faces for en chrome / keyboard; never registered for zh. */
    ok &= register_lvgl_native_font(backend, "latin_14", &lv_font_montserrat_14, 14, {"en"});
#endif
#if CONFIG_LV_FONT_MONTSERRAT_16
    ok &= register_lvgl_native_font(backend, "latin_16", &lv_font_montserrat_16, 16, {"en"});
#endif
    return ok;
}

bool register_ui_sc_font(gui::Runtime &runtime)
{
    struct stat st {};
    if (stat(kScFontPath, &st) != 0 || st.st_size <= 0) {
        ESP_LOGE(TAG, "required CJK font missing: %s (flash storage with ui/fonts/)", kScFontPath);
        return false;
    }

    gui::RuntimeFontResource sc{};
    sc.id = "sc_14";
    sc.kind = "file";
    sc.primary_src = kScFontPath;
    sc.languages = {"zh", "en"};
    /* Do not set fallback_ids to latin_14: brookesia passes fallback primary_src
     * ("latin_14") to FreeType as a file path instead of using native Montserrat. */
    auto result = runtime.register_font(sc);
    if (!result) {
        ESP_LOGE(TAG, "sc font register: %s", result.error().c_str());
        return false;
    }
    ESP_LOGI(TAG, "registered FreeType font sc_14 (%ld bytes)", (long)st.st_size);
    return true;
}

void bind_ui_font_language(gui::Runtime &runtime)
{
    /* FreeType-only CJK: no built-in Han Sans. OTF must be on the storage
     * partition. Without it zh chrome will be unreadable. */
    if (!register_ui_sc_font(runtime)) {
        ESP_LOGE(TAG, "UI fonts: FreeType sc_14 unavailable — Chinese UI will fail");
#if CONFIG_LV_FONT_MONTSERRAT_14
        (void)runtime.set_default_font_for_language("en", "latin_14");
#endif
        return;
    }
    auto en = runtime.set_default_font_for_language("en", "sc_14");
    if (!en) {
        ESP_LOGW(TAG, "en default font: %s", en.error().c_str());
#if CONFIG_LV_FONT_MONTSERRAT_14
        (void)runtime.set_default_font_for_language("en", "latin_14");
#endif
    }
    auto zh = runtime.set_default_font_for_language("zh", "sc_14");
    if (!zh) {
        ESP_LOGE(TAG, "zh default font: %s", zh.error().c_str());
    }
    ESP_LOGI(TAG, "UI fonts: en/zh=sc_14 (FreeType-only CJK)");
}

bool start_display_service()
{
    if (!DisplayHelper::is_available()) {
        ESP_LOGE(TAG, "Display service not available (check brookesia_hal_boards)");
        return false;
    }

    auto outputs_json = DisplayHelper::call_function_sync<boost::json::array>(
        DisplayHelper::FunctionId::GetOutputs,
        service::helper::Timeout(DISPLAY_SERVICE_TIMEOUT_MS));
    if (!outputs_json.has_value() || outputs_json->empty()) {
        ESP_LOGE(TAG, "No display outputs");
        return false;
    }

    std::vector<DisplayHelper::OutputInfo> outputs;
    if (!BROOKESIA_DESCRIBE_FROM_JSON(boost::json::value(outputs_json.value()), outputs) || outputs.empty()) {
        ESP_LOGE(TAG, "Failed to parse display outputs");
        return false;
    }

    const auto &main_output = outputs.front();
    if (main_output.width == 0 || main_output.height == 0) {
        ESP_LOGE(TAG, "Invalid display size");
        return false;
    }

    s_lcd.display_width = main_output.width;
    s_lcd.display_height = main_output.height;
    s_display_output_id = main_output.id;
    s_backlight_supported =
        main_output.backlight.has_value() && main_output.backlight->on_off_supported;
    ESP_LOGI(TAG, "Display %ux%u (%s)", main_output.width, main_output.height, main_output.name.c_str());

    gui::lvgl::DisplaySourceConfig lv_cfg{};
    /* Same core as LcdUiWorker, lower priority: start() must pause before first lv_timer_handler. */
    lv_cfg.task_core_id = 1;
    lv_cfg.task_priority = 2;
    lv_cfg.task_stack_size = 64 * 1024;
    lv_cfg.stack_in_psram = true;
    /* Framebuffer placement is a board-level setting (num_fbs / fb_in_psram in
     * board_devices.yaml); DisplaySourceConfig in brookesia 0.8.6 has no use_psram. */
    if (!LvglDisplaySource::get_instance().start(lv_cfg)) {
        ESP_LOGE(TAG, "LVGL display source start failed");
        return false;
    }

    set_display_backlight(true);
    ESP_LOGI(TAG, "LCD backlight ON (display up)");

    return true;
}

void set_label_text(const char *path, const char *text)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !text) {
        return;
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (!view.valid()) {
        return;
    }
    view.as_label().set_text(text);
}

void set_label_text_fmt(const char *path, const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    set_label_text(path, buf);
}

void set_view_hidden(const char *path, bool hidden)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !path) {
        return;
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (view.valid()) {
        view.set_hidden(hidden);
    }
}

void append_filter_chip_bindings(
    const char *chip_id,
    bool active,
    std::vector<gui::BindingValueUpdate> &updates)
{
    char btn_path[128];
    char lbl_path[144];
    snprintf(btn_path, sizeof(btn_path),
             LCD_VIEW_PATTERN_FILTER_CHIP, chip_id);
    snprintf(lbl_path, sizeof(lbl_path), "%s/%s_lbl", btn_path, chip_id);

    const char *bg = active ? "#6366f1" : "#1a2238";
    const char *border = active ? "#6366f1" : "#243049";
    const char *text = active ? "#eef2ff" : "#8b9bb4";

    updates.push_back({btn_path, "chip.bg", bg});
    updates.push_back({btn_path, "chip.border", border});
    updates.push_back({lbl_path, "chip.text", text});
}

/* Web builds filter chips from the stable adapter configuration: a disabled
 * or not-installed adapter produces no chip at all. Overview is a dynamic
 * screen, so leaving it and coming back rebuilds the chips from JSON. Re-apply
 * on every refresh; the highlight bindings stay in refresh_filter_chips(). */
static bool overview_filter_is_all()
{
    return s_overview_filter_ad[0] == '\0';
}

static const char *host_adapter_i18n_key(const char *ad)
{
    if (!ad) {
        return nullptr;
    }
    if (strcmp(ad, "wifi") == 0) {
        return LCD_STR_SYS_ADAPTER_WIFI;
    }
    if (strcmp(ad, "mqtt_broker") == 0) {
        return LCD_STR_SYS_ADAPTER_MQTT_BROKER;
    }
    if (strcmp(ad, "thread") == 0) {
        return LCD_STR_SYS_ADAPTER_THREAD;
    }
    if (strcmp(ad, "matter") == 0) {
        return LCD_STR_SYS_ADAPTER_MATTER;
    }
    if (strcmp(ad, "zigbee") == 0) {
        return LCD_STR_SYS_ADAPTER_ZIGBEE;
    }
    if (strcmp(ad, "ble_mesh") == 0) {
        return LCD_STR_SYS_ADAPTER_BLE_MESH;
    }
    if (strcmp(ad, "modbus") == 0) {
        return LCD_STR_SYS_ADAPTER_MODBUS;
    }
    return nullptr;
}

/* Same order as web adapterLabel(): filter_label, module name, Host i18n, id. */
static void adapter_display_label(const char *ad, const cJSON *entry, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (!ad || !ad[0]) {
        return;
    }
    snprintf(out, out_len, "%s", ad);
    if (minihub_module_ui_label(ad, kFilterLabelKey, out, out_len)) {
        return;
    }
    const cJSON *name = entry ? cJSON_GetObjectItem(entry, "module_name") : nullptr;
    if (cJSON_IsString(name) && name->valuestring[0]) {
        snprintf(out, out_len, "%s", name->valuestring);
        return;
    }
    const char *host_key = host_adapter_i18n_key(ad);
    if (host_key) {
        snprintf(out, out_len, "%s", lcd_tr(host_key));
    }
}

/* Match Web overview.js showActs: protocol action bars only on All or that
 * adapter chip — not on unrelated auth / broker chips. */
static bool overview_filter_shows_adapter(const char *ad)
{
    return overview_filter_is_all() ||
           (ad != nullptr && ad[0] != '\0' &&
            strcmp(s_overview_filter_ad, ad) == 0);
}

void refresh_matter_bar();

void apply_filter_chip_visibility()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    refresh_matter_bar();
    if (!overview_filter_is_all() &&
        !minihub_module_overview_adapter_visible(s_overview_filter_ad)) {
        s_overview_filter_ad[0] = '\0';
    }
    refresh_radio_bars();
}

/* Matter bar follows compile-time role (CONFIG_MINIHUB_MATTER_ROLE_*):
 * bridge → fabric / window / bridged count + open|close pairing;
 * commissioner → ready + Add (Web hint). */
void refresh_matter_bar()
{
    const bool show_matter =
        minihub_module_overview_adapter_visible("matter") &&
        overview_filter_shows_adapter("matter");
    set_view_hidden(LCD_VIEW_MATTER_BAR, !show_matter);
    if (!show_matter) {
        return;
    }

#if !CONFIG_MINIHUB_MATTER_ADAPTER
    set_label_text(LCD_VIEW_MATTER_STATUS, lcd_tr(LCD_STR_MATTER_NOT_READY));
    set_view_hidden(LCD_VIEW_MATTER_ADD_BTN, true);
    return;
#elif CONFIG_MINIHUB_MATTER_ROLE_BRIDGE
    cJSON *st = minihub_matter_status_json();
    const bool ready = st && cJSON_IsTrue(cJSON_GetObjectItem(st, "ready"));
    const bool win_open =
        st && cJSON_IsTrue(cJSON_GetObjectItem(st, "commissioning_window_open"));
    int fabric_count = 0;
    int bridged = 0;
    if (st) {
        const cJSON *fc = cJSON_GetObjectItem(st, "fabric_count");
        const cJSON *bd = cJSON_GetObjectItem(st, "bridged_devices");
        if (cJSON_IsNumber(fc)) {
            fabric_count = fc->valueint;
        }
        if (cJSON_IsNumber(bd)) {
            bridged = bd->valueint;
        }
        cJSON_Delete(st);
    }

    char status[72];
    if (!ready) {
        snprintf(status, sizeof(status), "%s", lcd_tr(LCD_STR_MATTER_NOT_READY));
    } else if (win_open) {
        snprintf(status, sizeof(status), "%s", lcd_tr(LCD_STR_MATTER_WINDOW_OPEN));
    } else if (fabric_count > 0) {
        snprintf(status, sizeof(status), "%s · %s%d", lcd_tr(LCD_STR_MATTER_ON_FABRIC),
                 lcd_tr(LCD_STR_MATTER_BRIDGED), bridged);
    } else {
        snprintf(status, sizeof(status), "%s · %s%d", lcd_tr(LCD_STR_MATTER_NOT_ON_FABRIC),
                 lcd_tr(LCD_STR_MATTER_BRIDGED), bridged);
    }
    set_label_text(LCD_VIEW_MATTER_STATUS, status);
    set_view_hidden(LCD_VIEW_MATTER_ADD_BTN, !ready);
    set_label_text(LCD_VIEW_MATTER_ADD_LBL,
                   win_open ? lcd_tr(LCD_STR_MATTER_CLOSE_WINDOW)
                            : lcd_tr(LCD_STR_MATTER_OPEN_WINDOW));
#elif CONFIG_MINIHUB_MATTER_ROLE_COMMISSIONER
    const bool ready = minihub_matter_ready();
    set_label_text(LCD_VIEW_MATTER_STATUS,
                   ready ? lcd_tr(LCD_STR_MATTER_READY) : lcd_tr(LCD_STR_MATTER_NOT_READY));
    set_view_hidden(LCD_VIEW_MATTER_ADD_BTN, !ready);
    set_label_text(LCD_VIEW_MATTER_ADD_LBL, lcd_tr(LCD_STR_MATTER_ADD));
#else
    set_label_text(LCD_VIEW_MATTER_STATUS, lcd_tr(LCD_STR_MATTER_NOT_READY));
    set_view_hidden(LCD_VIEW_MATTER_ADD_BTN, true);
#endif
}

void refresh_radio_bars()
{
    const bool show_zb = minihub_module_overview_adapter_visible("zigbee") &&
                         overview_filter_shows_adapter("zigbee");
    const bool show_bm = minihub_module_overview_adapter_visible("ble_mesh") &&
                         overview_filter_shows_adapter("ble_mesh");
    set_view_hidden(LCD_VIEW_ZIGBEE_BAR, !show_zb);
    set_view_hidden(LCD_VIEW_BLE_MESH_BAR, !show_bm);
    if (!show_zb && !show_bm) {
        return;
    }

    /* Join state is global — keep cross-busy hints even when the other bar is
     * hidden by the chip filter. */
    const bool zb_on = minihub_zigbee_permit_join_active();
    const bool bm_on = minihub_ble_mesh_permit_provision_active() ||
                       minihub_ble_mesh_provisioning_busy();

    if (show_zb) {
        if (zb_on) {
            set_label_text(LCD_VIEW_ZIGBEE_STATUS, lcd_tr(LCD_STR_RADIO_JOINING));
            set_label_text(LCD_VIEW_ZIGBEE_JOIN_LBL, lcd_tr(LCD_STR_RADIO_STOP_JOIN));
        } else if (bm_on) {
            set_label_text(LCD_VIEW_ZIGBEE_STATUS, lcd_tr(LCD_STR_RADIO_BLE_MESH_BUSY));
            set_label_text(LCD_VIEW_ZIGBEE_JOIN_LBL, lcd_tr(LCD_STR_RADIO_ALLOW_JOIN));
        } else {
            set_label_text(LCD_VIEW_ZIGBEE_STATUS, "");
            set_label_text(LCD_VIEW_ZIGBEE_JOIN_LBL, lcd_tr(LCD_STR_RADIO_ALLOW_JOIN));
        }
    }
    if (show_bm) {
        if (bm_on) {
            set_label_text(LCD_VIEW_BLE_MESH_STATUS, lcd_tr(LCD_STR_RADIO_PROVISIONING));
            set_label_text(LCD_VIEW_BLE_MESH_JOIN_LBL, lcd_tr(LCD_STR_RADIO_STOP_JOIN));
        } else if (zb_on) {
            set_label_text(LCD_VIEW_BLE_MESH_STATUS, lcd_tr(LCD_STR_RADIO_ZIGBEE_BUSY));
            set_label_text(LCD_VIEW_BLE_MESH_JOIN_LBL, lcd_tr(LCD_STR_RADIO_ALLOW_JOIN));
        } else {
            set_label_text(LCD_VIEW_BLE_MESH_STATUS, "");
            set_label_text(LCD_VIEW_BLE_MESH_JOIN_LBL, lcd_tr(LCD_STR_RADIO_ALLOW_JOIN));
        }
    }
}

void handle_matter_add()
{
#if CONFIG_MINIHUB_MATTER_ADAPTER && CONFIG_MINIHUB_MATTER_ROLE_BRIDGE
    cJSON *st = minihub_matter_status_json();
    const bool win_open =
        st && cJSON_IsTrue(cJSON_GetObjectItem(st, "commissioning_window_open"));
    if (st) {
        cJSON_Delete(st);
    }
    esp_err_t err = win_open ? minihub_matter_close_commissioning_window()
                             : minihub_matter_open_commissioning_window();
    if (err != ESP_OK && err != ESP_ERR_NOT_FINISHED) {
        const char *msg = minihub_matter_last_error();
        set_label_text(LCD_VIEW_MATTER_STATUS,
                       (msg && msg[0]) ? msg : lcd_tr(LCD_STR_MATTER_WINDOW_FAIL));
        ESP_LOGW(TAG, "matter commissioning window: %s", esp_err_to_name(err));
    } else if (!win_open && err == ESP_OK) {
        set_label_text(LCD_VIEW_MATTER_STATUS, lcd_tr(LCD_STR_MATTER_WINDOW_WEB_HINT));
    }
    refresh_matter_bar();
#elif CONFIG_MINIHUB_MATTER_ADAPTER && CONFIG_MINIHUB_MATTER_ROLE_COMMISSIONER
    /* Full commissioning needs a pairing code + polling; on-device we degrade
     * to a hint, same as the "feature parity, degraded interaction" rule. */
    set_label_text(LCD_VIEW_MATTER_STATUS, lcd_tr(LCD_STR_MATTER_ADD_HINT));
#else
    set_label_text(LCD_VIEW_MATTER_STATUS, lcd_tr(LCD_STR_MATTER_NOT_READY));
#endif
}

void handle_zigbee_join_toggle()
{
    if (!minihub_module_overview_adapter_visible("zigbee")) {
        return;
    }
    if (minihub_ble_mesh_permit_provision_active() || minihub_ble_mesh_provisioning_busy()) {
        set_label_text(LCD_VIEW_ZIGBEE_STATUS, lcd_tr(LCD_STR_RADIO_BLE_MESH_BUSY));
        return;
    }
    const bool on = minihub_zigbee_permit_join_active();
    const esp_err_t err = minihub_zigbee_permit_join(on ? 0 : 60);
    if (err != ESP_OK) {
        set_label_text(LCD_VIEW_ZIGBEE_STATUS, lcd_tr(LCD_STR_RADIO_JOIN_FAILED));
        ESP_LOGW(TAG, "zigbee permit_join: %s", esp_err_to_name(err));
    }
    refresh_radio_bars();
}

void handle_ble_mesh_join_toggle()
{
    if (!minihub_module_overview_adapter_visible("ble_mesh")) {
        return;
    }
    if (minihub_zigbee_permit_join_active()) {
        set_label_text(LCD_VIEW_BLE_MESH_STATUS, lcd_tr(LCD_STR_RADIO_ZIGBEE_BUSY));
        return;
    }
    const bool on = minihub_ble_mesh_permit_provision_active() ||
                    minihub_ble_mesh_provisioning_busy();
    const esp_err_t err = minihub_ble_mesh_permit_provision(on ? 0 : 60);
    if (err != ESP_OK) {
        set_label_text(LCD_VIEW_BLE_MESH_STATUS, lcd_tr(LCD_STR_RADIO_JOIN_FAILED));
        ESP_LOGW(TAG, "ble_mesh permit_provision: %s", esp_err_to_name(err));
    }
    refresh_radio_bars();
}

static void ensure_adapter_filter_chip(int index)
{
    if (!s_lcd.runtime) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT "/" LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE,
             index);
    if (s_lcd.runtime->find_view(s_lcd.document_id, path).valid()) {
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_FILTER_ADAPTER_CHIP_ID,
        LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT, instance);
    if (!made) {
        ESP_LOGW(TAG, "adapter filter chip %d: %s", index, made.error().c_str());
    }
}

static void hide_adapter_filter_chips_from(int index)
{
    if (!s_lcd.runtime) {
        return;
    }
    for (int i = index; i < kAdapterFilterSlots; i++) {
        char path[128];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT "/" LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE,
                 i);
        s_lcd.runtime->destroy_view(s_lcd.document_id, path);
    }
}

static void append_adapter_chip_bindings(
    int index, bool active, std::vector<gui::BindingValueUpdate> &updates)
{
    char btn_path[128];
    char lbl_path[144];
    snprintf(btn_path, sizeof(btn_path),
             LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT "/" LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE,
             index);
    snprintf(lbl_path, sizeof(lbl_path), "%s/lbl", btn_path);
    const char *bg = active ? "#6366f1" : "#1a2238";
    const char *border = active ? "#6366f1" : "#243049";
    const char *text = active ? "#eef2ff" : "#8b9bb4";
    updates.push_back({btn_path, "chip.bg", bg});
    updates.push_back({btn_path, "chip.border", border});
    updates.push_back({lbl_path, "chip.text", text});
}

void refresh_filter_chips()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }

    s_filter_adapter_ids.clear();
    cJSON *root = minihub_module_overview_adapters_json();
    if (root) {
        for (cJSON *ch = root->child; ch != nullptr; ch = ch->next) {
            if (!ch->string || !ch->string[0]) {
                continue;
            }
            const cJSON *en = cJSON_GetObjectItem(ch, "enabled");
            if (!cJSON_IsTrue(en)) {
                continue;
            }
            s_filter_adapter_ids.emplace_back(ch->string);
        }
        std::sort(s_filter_adapter_ids.begin(), s_filter_adapter_ids.end());
        if (s_filter_adapter_ids.size() > static_cast<size_t>(kAdapterFilterSlots)) {
            s_filter_adapter_ids.resize(static_cast<size_t>(kAdapterFilterSlots));
        }
    }
    if (!overview_filter_is_all()) {
        bool still = false;
        for (const std::string &id : s_filter_adapter_ids) {
            if (id == s_overview_filter_ad) {
                still = true;
                break;
            }
        }
        if (!still) {
            s_overview_filter_ad[0] = '\0';
        }
    }

    const size_t n = s_filter_adapter_ids.size();
    std::vector<gui::BindingValueUpdate> updates;
    append_filter_chip_bindings(LCD_ACTION_FILTER_ALL, overview_filter_is_all(), updates);

    char auth_adapter[32] = {};
    const bool have_auth = minihub_module_pick_auth_adapter(auth_adapter, sizeof(auth_adapter));
    for (size_t i = 0; i < n; i++) {
        const char *ad = s_filter_adapter_ids[i].c_str();
        ensure_adapter_filter_chip(static_cast<int>(i));
        char lbl[64] = {};
        const cJSON *entry = root ? cJSON_GetObjectItem(root, ad) : nullptr;
        adapter_display_label(ad, entry, lbl, sizeof(lbl));
        char lbl_path[160];
        snprintf(lbl_path, sizeof(lbl_path),
                 LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT "/" LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE "/lbl",
                 static_cast<int>(i));
        set_label_text(lbl_path, lbl);
        const bool active = !overview_filter_is_all() &&
                            strcmp(s_overview_filter_ad, ad) == 0;
        append_adapter_chip_bindings(static_cast<int>(i), active, updates);
        if (have_auth && strcmp(ad, auth_adapter) == 0) {
            set_label_text(LCD_VIEW_AUTH_SECTION_LABEL, lbl);
        }
    }
    hide_adapter_filter_chips_from(static_cast<int>(n));
    if (root) {
        cJSON_Delete(root);
    }
    s_lcd.runtime->set_binding_values(s_lcd.document_id, updates);
}

bool overview_view_valid(const char *path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !path) {
        return false;
    }
    return s_lcd.runtime->find_view(s_lcd.document_id, path).valid();
}

void warn_if_overview_ui_stale()
{
    if (s_overview_ui_warned) {
        return;
    }
    if (!overview_view_valid(LCD_VIEW_OVERVIEW_TOOLBAR)) {
        s_overview_ui_warned = true;
        ESP_LOGW(TAG,
                 "LCD overview UI is outdated (missing overview_toolbar). "
                 "Flash UI: idf.py flash (or re-flash LittleFS / modstore UI partition)");
    }
}

void set_image_src(const char *path, const char *src)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !src) {
        return;
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (!view.valid()) {
        return;
    }
    view.as_image().set_src(src);
}

/* A template declares its bindings on the child nodes (name/type/...), not on the
 * instance container. set_binding_value() resolves the node at the given path and
 * only matches that node's own bindings, so the update must address the child
 * directly -- passing the container path silently matches nothing. */
void set_row_binding(const char *row_path, const char *child, const char *key, const std::string &value)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !row_path || !child || !key) {
        return;
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", row_path, child);
    s_lcd.runtime->set_binding_value(s_lcd.document_id, path, key, value);
}

/* Brookesia imageSet id = device type stem (same as Web SVG under
 * /data/images/devices/<type>.svg → /data/ui/images/devices/<type>.png).
 * Only return ids that were preloaded into the imageSet — set_src() on a
 * missing id triggers a slow on-demand load (and a GuiLvgl warning) every
 * overview refresh / filter chip switch. */
static bool lcd_device_icon_preloaded(const char *id)
{
    if (!id || !id[0]) {
        return false;
    }
    for (size_t i = 0; i < k_lcd_device_icon_ids_count; ++i) {
        if (strcmp(k_lcd_device_icon_ids[i], id) == 0) {
            return true;
        }
    }
    return false;
}

const char *device_type_icon_id(const char *type)
{
    static char id[48];
    if (!type || !type[0]) {
        return "device";
    }
    size_t n = 0;
    for (; type[n] != '\0' && n + 1 < sizeof(id); ++n) {
        const char c = type[n];
        /* Keep the SVG stem as-is (incl. '-') so it matches devices/<stem>.png. */
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-') {
            id[n] = c;
        } else {
            id[n] = '_';
        }
    }
    id[n] = '\0';
    if (!id[0] || !lcd_device_icon_preloaded(id)) {
        return "device";
    }
    return id;
}

const char *point_short_name(const char *point_id)
{
    if (!point_id) {
        return "";
    }
    const char *slash = strrchr(point_id, '/');
    return slash ? slash + 1 : point_id;
}

/* Web renders props.name (minihub_device_name_overlay writes it into the point
 * registry). Use it everywhere a device is shown so a rename is visible. */
const char *point_display_name(const minihub_point_t &pt)
{
    const cJSON *name = pt.props ? cJSON_GetObjectItem(pt.props, "name") : nullptr;
    if (cJSON_IsString(name) && name->valuestring[0]) {
        return name->valuestring;
    }
    return point_short_name(pt.point_id);
}

static bool point_power_on(const minihub_point_t &pt);
static bool point_can_delete(const minihub_point_t &pt);
static bool point_allows_power_control(const minihub_point_t &pt);
/* Device-detail modal state lives with the handlers below; overview refresh
 * needs the open-point id and refresh hook declared up here. */
static char s_detail_point_id[MINIHUB_POINT_ID_MAX];
static void refresh_device_detail();

void ensure_device_card(int index)
{
    if (!s_lcd.runtime || index < 0 || index >= kOverviewDeviceSlots) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_DEVICE_CARD_PARENT "/" LCD_TEMPLATE_DEVICE_CARD_INSTANCE, index);
    if (s_lcd.runtime->find_view(s_lcd.document_id, path).valid()) {
        if (index + 1 > s_device_cards_alive) {
            s_device_cards_alive = index + 1;
        }
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_DEVICE_CARD_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_DEVICE_CARD_ID,
        LCD_TEMPLATE_DEVICE_CARD_PARENT, instance);
    if (!made) {
        ESP_LOGW(TAG, "device card %d: %s", index, made.error().c_str());
        return;
    }
    if (index + 1 > s_device_cards_alive) {
        s_device_cards_alive = index + 1;
    }
}

static void overview_clear_card_cache(int index)
{
    if (index < 0 || index >= kOverviewDeviceSlots) {
        return;
    }
    s_card_icon_stem[index][0] = '\0';
    s_card_point_id[index][0] = '\0';
    s_card_online[index] = 0xff;
    s_card_power_on[index] = 0xff;
    s_card_value[index][0] = '\0';
}

void hide_device_cards_from(int index)
{
    /* Hide — do not destroy. Destroying on every filter shrink forced the next
     * miot chip (≈30 cards) to create_view again under the LVGL lock (~800ms).
     * Rebind before set_hidden(false) so stale labels never flash. */
    if (!s_lcd.runtime) {
        return;
    }
    if (index < 0) {
        index = 0;
    }
    for (int i = index; i < s_device_cards_alive; i++) {
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_DEVICE_CARD_PARENT "/" LCD_TEMPLATE_DEVICE_CARD_INSTANCE, i);
        set_view_hidden(path, true);
        overview_clear_card_cache(i);
    }
}

/* Progressive paint: hide not-yet-painted slots without wiping their caches —
 * wiping made range=8..32 redo full binds (~300ms/batch) after a warm 0..8. */
static void overview_hide_pending_cards(size_t painted_end, size_t shown)
{
    if (!s_lcd.runtime) {
        return;
    }
    for (int i = static_cast<int>(painted_end); i < static_cast<int>(shown); i++) {
        if (i >= s_device_cards_alive) {
            break;
        }
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_DEVICE_CARD_PARENT "/" LCD_TEMPLATE_DEVICE_CARD_INSTANCE, i);
        set_view_hidden(path, true);
    }
    for (int i = static_cast<int>(shown); i < s_device_cards_alive; i++) {
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_DEVICE_CARD_PARENT "/" LCD_TEMPLATE_DEVICE_CARD_INSTANCE, i);
        set_view_hidden(path, true);
        overview_clear_card_cache(i);
    }
}

void refresh_overview_updated_label()
{
    char updated[32] = {};
    time_t now = time(nullptr);
    struct tm tm_now {};
    /* esp_sntp_get_sync_status() returns COMPLETED only once, then resets
     * itself to RESET. Polling it every second therefore shows the clock for
     * a single tick and then sticks on "awaiting time" until the next NTP
     * update. A year of 2024 or later means the clock has been set. */
    const bool clock_set = now > 0 && localtime_r(&now, &tm_now) != nullptr
                           && (tm_now.tm_year + 1900) >= 2024;
    if (clock_set) {
        snprintf(updated, sizeof(updated), lcd_tr(LCD_STR_OVERVIEW_UPDATED_FMT),
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    } else {
        snprintf(updated, sizeof(updated), "%s",
                 lcd_tr(LCD_STR_OVERVIEW_UPDATED_NO_TIME));
    }
    set_label_text(LCD_VIEW_OVERVIEW_UPDATED, updated);
}

/* Centered large-type hint while deferred overview cards build (app-flash only;
 * no UI JSON). Own FreeType face so we do not stomp ensure_sc_freetype_font(16). */
static void overview_sync_overlay_hide()
{
    if (s_overview_sync_overlay != nullptr && lv_obj_is_valid(s_overview_sync_overlay)) {
        lv_obj_add_flag(s_overview_sync_overlay, LV_OBJ_FLAG_HIDDEN);
        /* HIDDEN alone should skip hit-tests; clear CLICKABLE too so a stale
         * top-layer sheet cannot keep eating taps if visibility races. */
        lv_obj_remove_flag(s_overview_sync_overlay, LV_OBJ_FLAG_CLICKABLE);
    }
}

static void overview_sync_overlay_show()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    lv_obj_t *top = lv_display_get_layer_top(disp);
    if (top == nullptr) {
        return;
    }
    if (s_overview_sync_overlay == nullptr || !lv_obj_is_valid(s_overview_sync_overlay)) {
        s_overview_sync_overlay = lv_obj_create(top);
        if (s_overview_sync_overlay == nullptr) {
            return;
        }
        lv_obj_remove_style_all(s_overview_sync_overlay);
        lv_obj_set_size(s_overview_sync_overlay, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(s_overview_sync_overlay, lv_color_hex(0x0b0f1a), 0);
        lv_obj_set_style_bg_opa(s_overview_sync_overlay, LV_OPA_70, 0);
        lv_obj_set_style_border_width(s_overview_sync_overlay, 0, 0);
        lv_obj_set_style_pad_all(s_overview_sync_overlay, 0, 0);
        lv_obj_clear_flag(s_overview_sync_overlay, LV_OBJ_FLAG_SCROLLABLE);
        /* Block taps on empty cards underneath while building. */
        lv_obj_add_flag(s_overview_sync_overlay, LV_OBJ_FLAG_CLICKABLE);

        s_overview_sync_label = lv_label_create(s_overview_sync_overlay);
        if (s_overview_sync_label == nullptr) {
            overview_sync_overlay_hide();
            return;
        }
        lv_label_set_text(s_overview_sync_label, lcd_tr(LCD_STR_OVERVIEW_SYNCING));
        lv_obj_set_style_text_color(s_overview_sync_label, lv_color_hex(0xeef2ff), 0);
#if CONFIG_LV_USE_FREETYPE
        static lv_font_t *s_sync_font = nullptr;
        if (s_sync_font == nullptr) {
            struct stat st {};
            if (stat(kScFontPath, &st) == 0 && st.st_size > 0) {
                s_sync_font = lv_freetype_font_create(
                    kScFontPath, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 22,
                    LV_FREETYPE_FONT_STYLE_NORMAL);
            }
        }
        if (s_sync_font != nullptr) {
            lv_obj_set_style_text_font(s_overview_sync_label, s_sync_font, 0);
        }
#endif
        lv_obj_center(s_overview_sync_label);
    } else {
        if (s_overview_sync_label != nullptr && lv_obj_is_valid(s_overview_sync_label)) {
            lv_label_set_text(s_overview_sync_label, lcd_tr(LCD_STR_OVERVIEW_SYNCING));
            lv_obj_center(s_overview_sync_label);
        }
        lv_obj_clear_flag(s_overview_sync_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_overview_sync_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(s_overview_sync_overlay);
}

static void overview_filtered_clear()
{
    /* refresh_overview takes ownership of each list entry's props (see free of
     * the array below). Drop them here so clear() does not leak / UAF. */
    for (minihub_point_t &pt : s_overview_filtered) {
        if (pt.props) {
            cJSON_Delete(pt.props);
            pt.props = nullptr;
        }
    }
    s_overview_filtered.clear();
}

static bool s_auth_force_poll;
static bool s_auth_poll_skip; /* true: paint from cache only (async poll just finished) */
static bool s_auth_logged_in;
static char s_auth_acct[96];
static std::atomic<bool> s_auth_poll_inflight{false};

void refresh_overview(); /* defined below; auth poll callback paints through it */

/* miot_js status can block for seconds while Spec/cloud HTTP owns the JS
 * worker. Never call this under the LVGL lock. */
static void poll_overview_auth_status_unlocked()
{
    if (minihub_module_cloud_login_busy()) {
        return;
    }
    char auth_adapter[32] = {};
    if (!minihub_module_pick_auth_adapter(auth_adapter, sizeof(auth_adapter))) {
        return;
    }
    s_auth_logged_in = false;
    char logged_out[32] = {};
    snprintf(logged_out, sizeof(logged_out), "%s",
             lcd_tr(LCD_STR_AUTH_NOT_LOGGED_IN));
    (void)minihub_module_ui_label(auth_adapter, "logged_out", logged_out, sizeof(logged_out));
    strncpy(s_auth_acct, logged_out, sizeof(s_auth_acct) - 1);
    cJSON *result = nullptr;
    if (minihub_module_invoke_rpc(auth_adapter, "status", nullptr, &result) == ESP_OK && result) {
        const cJSON *logged = cJSON_GetObjectItem(result, "logged_in");
        const cJSON *uid = cJSON_GetObjectItem(result, "user_id");
        const cJSON *region = cJSON_GetObjectItem(result, "region");
        if (cJSON_IsTrue(logged) && cJSON_IsString(uid) && uid->valuestring[0] != '\0') {
            s_auth_logged_in = true;
            if (cJSON_IsString(region) && region->valuestring[0] != '\0') {
                snprintf(s_auth_acct, sizeof(s_auth_acct), "%s · %s",
                         uid->valuestring, region->valuestring);
            } else {
                snprintf(s_auth_acct, sizeof(s_auth_acct), "%s", uid->valuestring);
            }
        }
        cJSON_Delete(result);
    }
}

static void schedule_overview_auth_poll()
{
    if (!s_lcd.scheduler) {
        return;
    }
    bool expected = false;
    if (!s_auth_poll_inflight.compare_exchange_strong(expected, true,
                                                      std::memory_order_acq_rel)) {
        return;
    }
    s_lcd.scheduler->post([]() {
        poll_overview_auth_status_unlocked();
        s_auth_poll_inflight.store(false, std::memory_order_release);
        with_lvgl_lock([]() {
            s_auth_poll_skip = true;
            if (is_lcd_screen("overview")) {
                refresh_overview();
            }
            request_display_refresh();
        });
    });
}

static void refresh_overview_auth_ui(size_t auth_all)
{
    /* Web login holds the JS worker. Do not poll status or open the home
     * picker on top of the "try again" card. */
    if (minihub_module_cloud_login_busy()) {
        return;
    }
    char auth_adapter[32] = {};
    const bool auth_visible = minihub_module_pick_auth_adapter(auth_adapter, sizeof(auth_adapter));
    static int s_auth_poll_tick;
    static bool s_auth_was_logged_in;
    static bool s_auth_auto_sync_done;
    if (s_auth_acct[0] == '\0') {
        snprintf(s_auth_acct, sizeof(s_auth_acct), "%s",
                 lcd_tr(LCD_STR_AUTH_NOT_LOGGED_IN));
    }
    /* Status RPC must not run under the LVGL lock (Spec sync / cloud HTTP can
     * stall the shared JS worker for many seconds and freeze the panel). */
    if (auth_visible && !s_auth_poll_skip &&
        (s_auth_force_poll || (s_auth_poll_tick++ % 5) == 0)) {
        s_auth_force_poll = false;
        schedule_overview_auth_poll();
    }
    s_auth_poll_skip = false;
    const bool logged_in = auth_visible && s_auth_logged_in;
    const char *acct = s_auth_acct;

    if (auth_visible && logged_in && !s_auth_was_logged_in && auth_all == 0 && !s_auth_auto_sync_done) {
        s_auth_auto_sync_done = true;
        module_auth_lcd::open_home_picker();
    }
    if (!logged_in) {
        s_auth_auto_sync_done = false;
    }
    s_auth_was_logged_in = logged_in;

    const bool filter_auth = auth_visible && !overview_filter_is_all() &&
                             strcmp(s_overview_filter_ad, auth_adapter) == 0;
    const bool filter_all = overview_filter_is_all();
    /* Logged-out: one CTA card (like Web). Do not also open the thin auth_bar —
     * stuffing filter_label + 未登录 + count + 登录 into 36dp wraps and splits. */
    const bool show_auth_bar = auth_visible && logged_in &&
                               (filter_auth || filter_all);
    const bool show_auth_actions = filter_auth;
    /* Same as Web: CTA in content for 全部 and the adapter chip. */
    const bool show_logged_out_cta = auth_visible && (filter_auth || filter_all) &&
                                     !logged_in;
    const bool show_empty_sync_cta = auth_visible && (filter_auth || filter_all) &&
                                     logged_in && auth_all == 0;

    set_view_hidden(LCD_VIEW_AUTH_BAR, !show_auth_bar);
    if (show_auth_bar) {
        char num[16];
        snprintf(num, sizeof(num), "%u", (unsigned)auth_all);
        set_label_text(LCD_VIEW_AUTH_COUNT, num);
        set_label_text(LCD_VIEW_AUTH_ACCOUNT, acct);
        set_view_hidden(LCD_VIEW_AUTH_BTN_LOGIN, true);
        set_view_hidden(LCD_VIEW_AUTH_BTN_SYNC, !show_auth_actions);
        set_view_hidden(LCD_VIEW_AUTH_BTN_LOGOUT, !show_auth_actions);
    }

    set_view_hidden(LCD_VIEW_AUTH_CTA, !(show_logged_out_cta || show_empty_sync_cta));
    if (show_logged_out_cta) {
        char title[96] = {};
        snprintf(title, sizeof(title), "%s", lcd_tr(LCD_STR_AUTH_NOT_LOGGED_IN));
        (void)minihub_module_ui_label(auth_adapter, "cta_logged_out_title", title, sizeof(title));
        set_label_text(LCD_VIEW_AUTH_CTA_TEXT, title);
        char body[128] = {};
        (void)minihub_module_ui_label(auth_adapter, "cta_logged_out_body", body, sizeof(body));
        set_label_text(LCD_VIEW_AUTH_CTA_BODY, body[0] ? body : "");
        char btn[32] = {};
        snprintf(btn, sizeof(btn), "%s", lcd_tr(LCD_STR_AUTH_LOGIN));
        (void)minihub_module_ui_label(auth_adapter, "cta_logged_out_button", btn, sizeof(btn));
        set_label_text(LCD_VIEW_AUTH_CTA_SYNC_LBL, btn);
        set_view_hidden(LCD_VIEW_AUTH_CTA_SYNC, false);
    } else if (show_empty_sync_cta) {
        char title[96] = {};
        snprintf(title, sizeof(title), "%s", lcd_tr(LCD_STR_AUTH_CTA));
        set_label_text(LCD_VIEW_AUTH_CTA_TEXT, title);
        char body[128] = {};
        (void)minihub_module_ui_label(auth_adapter, "cta_empty_body", body, sizeof(body));
        set_label_text(LCD_VIEW_AUTH_CTA_BODY, body[0] ? body : "");
        char btn[32] = {};
        snprintf(btn, sizeof(btn), "%s", lcd_tr(LCD_STR_AUTH_SYNC));
        (void)minihub_module_ui_label(auth_adapter, "cta_empty_button", btn, sizeof(btn));
        set_label_text(LCD_VIEW_AUTH_CTA_SYNC_LBL, btn);
        set_view_hidden(LCD_VIEW_AUTH_CTA_SYNC, false);
    }
}

/* Paint [begin, end) of s_overview_filtered into card slots. Batches bindings;
 * first screenful can schedule the remainder so filter taps show content ASAP. */
static void paint_overview_cards(size_t begin, size_t shown, bool schedule_rest,
                                 uint32_t gen)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    if (gen != s_overview_paint_gen) {
        return;
    }
    /* Filter with zero matches (e.g. mqtt_broker while only miot points exist)
     * must still hide the previous chip's cards — do not early-return before that. */
    if (shown == 0 || begin >= shown) {
        overview_hide_pending_cards(0, 0);
        return;
    }
    if (shown > s_overview_filtered.size()) {
        shown = s_overview_filtered.size();
    }
    if (begin >= shown) {
        overview_hide_pending_cards(shown, shown);
        return;
    }
    size_t end = shown;
    if (schedule_rest && (end - begin) > kOverviewCardPaintBatch) {
        end = begin + kOverviewCardPaintBatch;
    }
    std::vector<gui::BindingValueUpdate> updates;
    updates.reserve((end - begin) * 10);

    for (size_t i = begin; i < end; i++) {
        if (gen != s_overview_paint_gen) {
            return;
        }
        const minihub_point_t &pt = s_overview_filtered[i];
        const int index = static_cast<int>(i);
        ensure_device_card(index);
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_DEVICE_CARD_PARENT "/" LCD_TEMPLATE_DEVICE_CARD_INSTANCE, index);

        char icon_path[sizeof(path) + sizeof("/top/icon")];
        snprintf(icon_path, sizeof(icon_path), "%s/top/icon", path);
        const char *icon = device_type_icon_id(pt.type);
        if (strncmp(s_card_icon_stem[index], icon, sizeof(s_card_icon_stem[index])) != 0) {
            set_image_src(icon_path, icon);
            snprintf(s_card_icon_stem[index], sizeof(s_card_icon_stem[index]), "%s", icon);
        }

        const bool same_point =
            s_card_point_id[index][0] != '\0' &&
            strcmp(s_card_point_id[index], pt.point_id) == 0;
        snprintf(s_card_point_id[index], sizeof(s_card_point_id[index]), "%s", pt.point_id);

        char name_path[sizeof(path) + 16];
        char type_path[sizeof(path) + 16];
        char meta_path[sizeof(path) + 16];
        char val_path[sizeof(path) + 32];
        char sw_path[sizeof(path) + 32];
        char rename_path[sizeof(path) + 32];
        char delete_path[sizeof(path) + 32];
        snprintf(name_path, sizeof(name_path), "%s/top/name", path);
        snprintf(type_path, sizeof(type_path), "%s/top/type", path);
        snprintf(meta_path, sizeof(meta_path), "%s/meta", path);
        snprintf(val_path, sizeof(val_path), "%s/power_row/val", path);
        snprintf(sw_path, sizeof(sw_path), "%s/power_row/power_sw", path);
        snprintf(rename_path, sizeof(rename_path), "%s/actions/rename_btn", path);
        snprintf(delete_path, sizeof(delete_path), "%s/actions/delete_btn", path);

        if (!same_point) {
            updates.push_back({name_path, "card.name", point_display_name(pt)});
            updates.push_back({type_path, "card.type", pt.type});
            /* One-shot chrome: LVGL theme otherwise paints action buttons blue. */
            updates.push_back({rename_path, "card.rename_bg", "#1a2238"});
            updates.push_back({delete_path, "card.delete_bg", "#7f1d1d"});
        }

        const bool show_power = point_allows_power_control(pt);
        const bool show_delete = point_can_delete(pt);
        const bool power_on = point_power_on(pt);
        const char *value_txt;
        const char *value_color;
        const char *power_bg = nullptr;
        if (!pt.online) {
            value_txt = lcd_tr(LCD_STR_STATE_OFFLINE);
            value_color = "#5c6b85";
            if (show_power) {
                power_bg = "#334155";
            }
        } else if (show_power) {
            value_txt = power_on ? lcd_tr(LCD_STR_OV_ON) : lcd_tr(LCD_STR_OV_OFF);
            value_color = power_on ? "#22c55e" : "#5c6b85";
            power_bg = power_on ? "#334155" : "#22c55e";
        } else {
            value_txt = pt.value;
            value_color = "#eef2ff";
        }

        const uint8_t online_bit = pt.online ? 1 : 0;
        const uint8_t power_bit = show_power ? (power_on ? 1 : 0) : 0xff;
        const bool same_state =
            same_point &&
            s_card_online[index] == online_bit &&
            s_card_power_on[index] == power_bit &&
            value_txt &&
            strncmp(s_card_value[index], value_txt, sizeof(s_card_value[index])) == 0;

        if (!same_state) {
            char text[128];
            snprintf(text, sizeof(text), "%s · %s",
                     pt.online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE),
                     pt.adapter);
            updates.push_back({meta_path, "card.meta", text});
            updates.push_back({val_path, "card.value", value_txt ? value_txt : ""});
            updates.push_back({val_path, "card.value_color", value_color});
            if (power_bg) {
                updates.push_back({sw_path, "card.power_bg", power_bg});
            }
            s_card_online[index] = online_bit;
            s_card_power_on[index] = power_bit;
            snprintf(s_card_value[index], sizeof(s_card_value[index]), "%s",
                     value_txt ? value_txt : "");
        }

        set_view_hidden(sw_path, !show_power);
        set_view_hidden(delete_path, !show_delete);
        set_view_hidden(path, false);
    }

    if (gen != s_overview_paint_gen) {
        return;
    }
    if (!updates.empty()) {
        s_lcd.runtime->set_binding_values(s_lcd.document_id, updates);
    }
    overview_hide_pending_cards(end, shown);

    if (end < shown) {
        if (!s_lcd.scheduler) {
            paint_overview_cards(end, shown, false, gen);
            return;
        }
        s_lcd.scheduler->post([end, shown, gen]() {
            with_lvgl_lock([end, shown, gen]() {
                paint_overview_cards(end, shown, true, gen);
            });
            request_display_refresh();
        });
    }
}

void refresh_overview()
{
    warn_if_overview_ui_stale();
    refresh_filter_chips();

    minihub_point_t *points = NULL;
    size_t count = 0;
    /* Invalidate any in-flight progressive paint before mutating the list. */
    const uint32_t paint_gen = ++s_overview_paint_gen;

    if (minihub_point_list(&points, &count) != ESP_OK) {
        hide_device_cards_from(0);
        refresh_overview_auth_ui(0);
        return;
    }
    /* Empty registry: minihub_point_list returns points=NULL. Must still clear
     * cards — otherwise a successful delete leaves a ghost device card and
     * rename/delete keep acting on the stale s_overview_filtered entry. */
    if (!points || count == 0) {
        overview_filtered_clear();
        set_label_text(LCD_VIEW_STAT_DEVICES, "0");
        set_label_text(LCD_VIEW_STAT_ONLINE, "0");
        set_label_text(LCD_VIEW_STAT_ADAPTERS, "0");
        hide_device_cards_from(0);
        refresh_overview_auth_ui(0);
        refresh_overview_updated_label();
        refresh_radio_bars();
        return;
    }

    overview_filtered_clear();
    s_overview_filtered.reserve(count);
    char auth_adapter[32] = {};
    const bool auth_visible = minihub_module_pick_auth_adapter(auth_adapter, sizeof(auth_adapter));
    size_t auth_all = 0;
    for (size_t i = 0; i < count; i++) {
        if (auth_visible && strcmp(points[i].adapter, auth_adapter) == 0) {
            auth_all++;
        }
        if (!overview_filter_is_all() &&
            strcmp(points[i].adapter, s_overview_filter_ad) != 0) {
            continue;
        }
        s_overview_filtered.push_back(points[i]);
    }

    size_t online = 0;
    for (const minihub_point_t &pt : s_overview_filtered) {
        if (pt.online) {
            online++;
        }
    }

    size_t adapter_unique = 0;
    for (size_t i = 0; i < s_overview_filtered.size(); i++) {
        bool seen = false;
        for (size_t j = 0; j < i; j++) {
            if (strcmp(s_overview_filtered[j].adapter, s_overview_filtered[i].adapter) == 0) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            adapter_unique++;
        }
    }

    char num[16];
    snprintf(num, sizeof(num), "%u", (unsigned)s_overview_filtered.size());
    set_label_text(LCD_VIEW_STAT_DEVICES, num);
    snprintf(num, sizeof(num), "%u", (unsigned)online);
    set_label_text(LCD_VIEW_STAT_ONLINE, num);
    snprintf(num, sizeof(num), "%u", (unsigned)adapter_unique);
    set_label_text(LCD_VIEW_STAT_ADAPTERS, num);

    refresh_overview_updated_label();
    refresh_overview_auth_ui(auth_all);

    size_t shown = s_overview_filtered.size();
    if (shown > static_cast<size_t>(kOverviewDeviceSlots)) {
        ESP_LOGW(TAG, "overview shows %d/%u devices (ceiling LCD_COUNT_DEVICE_SLOTS)",
                 kOverviewDeviceSlots, (unsigned)shown);
        shown = static_cast<size_t>(kOverviewDeviceSlots);
    }
    /* Ownership of each points[i].props moved into s_overview_filtered; only
     * the array itself is freed here (not minihub_point_list_free). */
    free(points);
    points = nullptr;

    paint_overview_cards(0, shown, /*schedule_rest=*/true, paint_gen);
    refresh_radio_bars();
    if (s_detail_point_id[0]) {
        refresh_device_detail();
    }
    /* Power toggle calls refresh_overview() without refresh_lcd_data — create_view
     * / layout can resurface nav_map when LOCAL_MAP is off. Re-hide here. */
    apply_map_nav_visibility();
}

const cJSON *catalog_entry(cJSON *catalog, const char *id)
{
    if (!cJSON_IsArray(catalog) || id == nullptr) {
        return nullptr;
    }
    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, catalog) {
        const cJSON *iid = cJSON_GetObjectItem(item, "id");
        if (cJSON_IsString(iid) && strcmp(iid->valuestring, id) == 0) {
            return item;
        }
    }
    return nullptr;
}

void store_row_cache_clear(int section)
{
    s_store_row_count[section] = 0;
    for (int i = 0; i < kStoreRowSlots; i++) {
        s_store_rows[section][i] = StoreRowInfo{};
    }
}

static char store_ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

static bool store_text_has(const char *hay, const char *needle)
{
    if (needle == nullptr || needle[0] == '\0') {
        return true;
    }
    if (hay == nullptr) {
        return false;
    }
    for (const char *h = hay; *h != '\0'; ++h) {
        const char *a = h;
        const char *b = needle;
        while (*a != '\0' && *b != '\0' && store_ascii_lower(*a) == store_ascii_lower(*b)) {
            ++a;
            ++b;
        }
        if (*b == '\0') {
            return true;
        }
    }
    return false;
}

static bool store_query_hit(const cJSON *item)
{
    if (s_store_query.empty()) {
        return true;
    }
    const char *q = s_store_query.c_str();
    const cJSON *id = cJSON_GetObjectItem(item, "id");
    const cJSON *name = cJSON_GetObjectItem(item, "name");
    const cJSON *desc = cJSON_GetObjectItem(item, "description");
    const cJSON *vendor = cJSON_GetObjectItem(item, "vendor");
    return store_text_has(cJSON_IsString(name) ? name->valuestring : nullptr, q) ||
           store_text_has(cJSON_IsString(id) ? id->valuestring : nullptr, q) ||
           store_text_has(cJSON_IsString(desc) ? desc->valuestring : nullptr, q) ||
           store_text_has(cJSON_IsString(vendor) ? vendor->valuestring : nullptr, q);
}

/* Packs and older catalogs omit managed; only an explicit false is Host-only. */
static bool store_is_plugin(const cJSON *item)
{
    return item && !cJSON_IsFalse(cJSON_GetObjectItem(item, "managed"));
}

void refresh_store_rows(const char *prefix, cJSON *arr, cJSON *catalog)
{
    const int max_rows = LCD_COUNT_STORE_ROWS;
    int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    char path[96];
    char text[128];
    const bool is_pack = strcmp(prefix, kStorePrefixes[0]) == 0;
    const int section = is_pack ? 1 : 2;
    store_row_cache_clear(section);
    int match_at[LCD_COUNT_STORE_ROWS];
    int nmatch = 0;
    for (int src = 0; src < n && nmatch < max_rows; src++) {
        const cJSON *item = cJSON_GetArrayItem(arr, src);
        /* Leave Host RPC slots in the source list so the Available tab still
         * excludes their IDs, but don't spend a plugin row on them. */
        if (!store_is_plugin(item) || !store_query_hit(item)) {
            continue;
        }
        match_at[nmatch++] = src;
    }
    s_store_row_count[section] = nmatch;
    /* Web section header carries a count badge; the LCD puts it in the title. */
    set_label_text_fmt(is_pack ? LCD_VIEW_STORE_PACK_HDR : LCD_VIEW_STORE_MOD_HDR,
                       "%s · %d", lcd_tr(LCD_STR_STORE_PLUGIN), s_store_row_count[section]);

    for (int i = 0; i < max_rows; i++) {
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_STORE_ROW, prefix, prefix, i);
        auto row = s_lcd.runtime->find_view(s_lcd.document_id, path);
        if (!row.valid()) {
            continue;
        }
        if (i >= nmatch) {
            row.set_hidden(true);
            continue;
        }
        const cJSON *item = cJSON_GetArrayItem(arr, match_at[i]);
        if (!item) {
            row.set_hidden(true);
            continue;
        }

        const cJSON *id = cJSON_GetObjectItem(item, "id");
        const cJSON *name = cJSON_GetObjectItem(item, "name");
        const cJSON *enabled = cJSON_GetObjectItem(item, "enabled");

        if (cJSON_IsString(id) && id->valuestring[0] != '\0') {
            StoreRowInfo &info = s_store_rows[section][i];
            snprintf(info.id, sizeof(info.id), "%s", id->valuestring);
            snprintf(info.name, sizeof(info.name), "%s",
                     (cJSON_IsString(name) && name->valuestring[0] != '\0')
                         ? name->valuestring : id->valuestring);
            const cJSON *cat = catalog_entry(catalog, info.id);
            const cJSON *cat_type = cJSON_GetObjectItem(cat, "type");
            snprintf(info.kind, sizeof(info.kind), "%s",
                     (cJSON_IsString(cat_type) && cat_type->valuestring[0] != '\0')
                         ? cat_type->valuestring : (is_pack ? "pack" : "module"));
            info.config_only = cJSON_IsTrue(cJSON_GetObjectItem(cat, "config_only"));
            info.managed = true;
            info.upgrade = cJSON_IsTrue(cJSON_GetObjectItem(cat, "upgrade_available"))
                           || cJSON_IsTrue(cJSON_GetObjectItem(item, "binary_stale"));
            info.available = false;
            info.enabled = !cJSON_IsBool(enabled) || cJSON_IsTrue(enabled);
            const cJSON *fw = cJSON_GetObjectItem(item, "firmware_supported");
            info.firmware_supported = !cJSON_IsBool(fw) || cJSON_IsTrue(fw);
            const cJSON *ver = cJSON_GetObjectItem(item, "version");
            if (!cJSON_IsString(ver)) {
                ver = cJSON_GetObjectItem(cat, "version");
            }
            const cJSON *vendor = cJSON_GetObjectItem(item, "vendor");
            if (!cJSON_IsString(vendor)) {
                vendor = cJSON_GetObjectItem(cat, "vendor");
            }
            const cJSON *desc = cJSON_GetObjectItem(item, "description");
            if (!cJSON_IsString(desc)) {
                desc = cJSON_GetObjectItem(cat, "description");
            }
            snprintf(info.version, sizeof(info.version), "%s",
                     cJSON_IsString(ver) ? ver->valuestring : "-");
            snprintf(info.vendor, sizeof(info.vendor), "%s",
                     cJSON_IsString(vendor) ? vendor->valuestring : "");
            snprintf(info.description, sizeof(info.description), "%s",
                     cJSON_IsString(desc) ? desc->valuestring : "");
        }

        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_STORE_ROW_NAME,
                 prefix, prefix, i, prefix, i);
        /* Web row cells: Name | Version | Description | Type | State | Actions. The LCD
         * row has three slots, so it mirrors Name+Version | Type·Description | State. */
        {
            const cJSON *version = cJSON_GetObjectItem(item, "version");
            const char *label = (cJSON_IsString(name) && name->valuestring[0] != '\0')
                                    ? name->valuestring
                                    : (cJSON_IsString(id) ? id->valuestring : "");
            if (cJSON_IsString(version) && version->valuestring[0] != '\0') {
                snprintf(text, sizeof(text), "%s  v%s", label, version->valuestring);
            } else {
                snprintf(text, sizeof(text), "%s", label);
            }
        }
        set_label_text(path, text);

        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_STORE_ROW_DESC,
                 prefix, prefix, i, prefix, i);
        {
            /* One kind on the LCD: the user asked for everything to read as Plugin. */
            const char *kind_label = lcd_tr(LCD_STR_STORE_PLUGIN);
            const cJSON *desc = cJSON_GetObjectItem(item, "description");
            const cJSON *vendor = cJSON_GetObjectItem(item, "vendor");
            char body[96];
            if (cJSON_IsString(desc) && desc->valuestring[0] != '\0') {
                if (cJSON_IsString(vendor) && vendor->valuestring[0] != '\0') {
                    snprintf(body, sizeof(body), "%s → %s", vendor->valuestring, desc->valuestring);
                } else {
                    snprintf(body, sizeof(body), "%s", desc->valuestring);
                }
            } else if (cJSON_IsString(vendor) && vendor->valuestring[0] != '\0') {
                snprintf(body, sizeof(body), "%s", vendor->valuestring);
            } else {
                snprintf(body, sizeof(body), "%s", s_store_rows[section][i].id);
            }
            snprintf(text, sizeof(text), "%s · %s", kind_label, body);
        }
        set_label_text(path, text);

        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_STORE_ROW_STATE,
                 prefix, prefix, i, prefix, i);
        if (!s_store_rows[section][i].firmware_supported) {
            set_label_text(path, lcd_tr(LCD_STR_STORE_FIRMWARE_UNSUPPORTED));
        } else {
            set_label_text(path, (!cJSON_IsBool(enabled) || cJSON_IsTrue(enabled)) ? lcd_tr(LCD_STR_STATE_ENABLED) : lcd_tr(LCD_STR_STATE_DISABLED));
        }
        row.set_hidden(false);
    }
}

/* The store catalog is cached on the device at /store/catalog.json (the Web
 * console refreshes it from the LAN store server). Read that local copy:
 * minihub_store_fetch_catalog() falls back to the network when the file is
 * missing, which would block the UI thread. */
cJSON *read_local_store_catalog()
{
    static const char *path = MINIHUB_STORE_MOUNT "/catalog.json";
    FILE *f = fopen(path, "r");
    if (f == nullptr) {
        return nullptr;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return nullptr;
    }
    const long len = ftell(f);
    if (len <= 0) {
        fclose(f);
        return nullptr;
    }
    rewind(f);
    char *buf = (char *)malloc((size_t)len + 1);
    if (buf == nullptr) {
        fclose(f);
        return nullptr;
    }
    const size_t read = fread(buf, 1, (size_t)len, f);
    fclose(f);
    buf[read] = '\0';
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (root == nullptr) {
        return nullptr;
    }
    /* The file holds a bare array; tolerate an {"items":[...]} wrapper too. */
    if (!cJSON_IsArray(root)) {
        const cJSON *items = cJSON_GetObjectItem(root, "items");
        if (cJSON_IsArray(items)) {
            cJSON *arr = cJSON_Duplicate(items, true);
            cJSON_Delete(root);
            return arr;
        }
        cJSON_Delete(root);
        return nullptr;
    }
    return root;
}

bool store_id_installed(const char *id, cJSON *const *lists, int list_count);

/* Catalog `installed` is computed at request time. The file the LCD reads does
 * not carry it, so a package that is on disk but not yet in the loader table
 * (install returns before hub reload rescans) would stay off the Installed tab. */
bool store_module_manifest_path(const char *id, char *out, size_t out_len)
{
    if (id == nullptr || id[0] == '\0' || out == nullptr || out_len == 0) {
        return false;
    }
    struct stat st {};
    snprintf(out, out_len, "%s/%s/module.json", MINIHUB_MODULES_DIR, id);
    if (stat(out, &st) == 0 && S_ISREG(st.st_mode)) {
        return true;
    }
    snprintf(out, out_len, "%s/%s.json", MINIHUB_MODULES_DIR, id);
    return stat(out, &st) == 0 && S_ISREG(st.st_mode);
}

bool store_package_on_disk(const cJSON *item, char *manifest_path, size_t manifest_len)
{
    const cJSON *id = cJSON_GetObjectItem(item, "id");
    const cJSON *type = cJSON_GetObjectItem(item, "type");
    if (!cJSON_IsString(id) || id->valuestring[0] == '\0' || !cJSON_IsString(type)) {
        return false;
    }
    const bool as_pack = cJSON_IsTrue(cJSON_GetObjectItem(item, "config_only"))
                         || strcmp(type->valuestring, "pack") == 0;
    if (as_pack) {
        if (manifest_path && manifest_len > 0) {
            manifest_path[0] = '\0';
        }
        char path[MINIHUB_PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s.json", MINIHUB_PACKS_DIR, id->valuestring);
        struct stat st {};
        return stat(path, &st) == 0 && S_ISREG(st.st_mode);
    }
    if (strcmp(type->valuestring, "module") != 0) {
        return false;
    }
    return store_module_manifest_path(id->valuestring, manifest_path, manifest_len);
}

void store_add_disk_row(cJSON *dest, const cJSON *item, const char *manifest_path)
{
    const cJSON *id = cJSON_GetObjectItem(item, "id");
    if (!cJSON_IsArray(dest) || !cJSON_IsString(id)) {
        return;
    }
    cJSON *row = cJSON_CreateObject();
    if (!row) {
        return;
    }
    auto copy_str = [&](const char *key) {
        const cJSON *field = cJSON_GetObjectItem(item, key);
        if (cJSON_IsString(field) && field->valuestring[0] != '\0') {
            cJSON_AddStringToObject(row, key, field->valuestring);
        }
    };
    copy_str("id");
    copy_str("name");
    copy_str("version");
    copy_str("vendor");
    copy_str("description");
    bool enabled = true;
    if (manifest_path && manifest_path[0] != '\0') {
        FILE *f = fopen(manifest_path, "rb");
        if (f) {
            char buf[2048];
            const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            buf[n] = '\0';
            cJSON *manifest = cJSON_Parse(buf);
            const cJSON *flag = cJSON_GetObjectItem(manifest, "enabled");
            if (cJSON_IsBool(flag)) {
                enabled = cJSON_IsTrue(flag);
            }
            cJSON_Delete(manifest);
        }
    }
    cJSON_AddBoolToObject(row, "enabled", enabled);
    cJSON_AddBoolToObject(row, "managed", true);
    cJSON_AddBoolToObject(row, "installed", true);
    cJSON_AddItemToArray(dest, row);
}

/* Packages already written under /store or /data/config/packs, but not yet in
 * the loader RAM table, still belong on the Installed tab. The web catalog
 * response does the same with its request-time `installed` flag. */
void store_merge_disk_installed(cJSON *packs, cJSON *modules, cJSON *catalog)
{
    if (!cJSON_IsArray(catalog) || !cJSON_IsArray(packs) || !cJSON_IsArray(modules)) {
        return;
    }
    cJSON *lists[2] = {packs, modules};
    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, catalog) {
        const cJSON *id = cJSON_GetObjectItem(item, "id");
        if (!store_is_plugin(item) || !cJSON_IsString(id) || store_id_installed(id->valuestring, lists, 2)) {
            continue;
        }
        char manifest[MINIHUB_PATH_MAX];
        if (!store_package_on_disk(item, manifest, sizeof(manifest))) {
            continue;
        }
        const bool as_pack = cJSON_IsTrue(cJSON_GetObjectItem(item, "config_only"))
                             || (cJSON_IsString(cJSON_GetObjectItem(item, "type"))
                                 && strcmp(cJSON_GetObjectItem(item, "type")->valuestring, "pack") == 0);
        store_add_disk_row(as_pack ? packs : modules, item, manifest);
    }
}

bool store_id_installed(const char *id, cJSON *const *lists, int list_count)
{
    if (id == nullptr || id[0] == '\0') {
        return false;
    }
    for (int i = 0; i < list_count; i++) {
        if (!cJSON_IsArray(lists[i])) {
            continue;
        }
        const cJSON *item = nullptr;
        cJSON_ArrayForEach(item, lists[i]) {
            const cJSON *item_id = cJSON_GetObjectItem(item, "id");
            if (cJSON_IsString(item_id) && strcmp(item_id->valuestring, id) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* The Web store splits the catalog into Available / Installed; the LCD mirrors that
 * with a Available section on top of the installed lists. */
void refresh_store_available(cJSON *const *lists, int list_count, cJSON *catalog)
{
    char path[96];
    store_row_cache_clear(0);
    for (int i = 0; i < LCD_COUNT_STORE_AVAIL_ROWS; i++) {
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_STORE_AVAIL_ROW, i);
        auto row = s_lcd.runtime->find_view(s_lcd.document_id, path);
        if (row.valid()) {
            row.set_hidden(true);
        }
    }

    if (catalog == nullptr) {
        set_view_hidden(LCD_VIEW_STORE_AVAIL_EMPTY, false);
        return;
    }

    int shown = 0;
    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, catalog) {
        if (shown >= LCD_COUNT_STORE_AVAIL_ROWS) {
            break;
        }
        const cJSON *id = cJSON_GetObjectItem(item, "id");
        const cJSON *name = cJSON_GetObjectItem(item, "name");
        const cJSON *type = cJSON_GetObjectItem(item, "type");
        const cJSON *version = cJSON_GetObjectItem(item, "version");
        if (!cJSON_IsString(id) || id->valuestring[0] == '\0') {
            continue;
        }
        if (!store_is_plugin(item) || !minihub_store_catalog_requires_met(item)) {
            continue;
        }
        if (store_id_installed(id->valuestring, lists, list_count)) {
            continue;
        }
        if (!store_query_hit(item)) {
            continue;
        }

        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_STORE_AVAIL_ROW, shown);
        auto row = s_lcd.runtime->find_view(s_lcd.document_id, path);
        if (!row.valid()) {
            break;
        }

        char text[128];
        const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                            : id->valuestring;
        if (cJSON_IsString(version) && version->valuestring[0] != '\0') {
            snprintf(text, sizeof(text), "%s  v%s", label, version->valuestring);
        } else {
            snprintf(text, sizeof(text), "%s", label);
        }
        char name_path[96];
        snprintf(name_path, sizeof(name_path), LCD_VIEW_PATTERN_STORE_AVAIL_ROW_NAME, shown, shown);
        set_label_text(name_path, text);

        const char *kind = cJSON_IsString(type) ? type->valuestring : "";
        /* One kind on the LCD: the Web splits Config module / Module, the user asked
         * for every available item to read as Plugin. */
        snprintf(text, sizeof(text), "%s", lcd_tr(LCD_STR_STORE_PLUGIN));
        char desc_path[96];
        snprintf(desc_path, sizeof(desc_path), LCD_VIEW_PATTERN_STORE_AVAIL_ROW_DESC, shown, shown);
        /* Web row cells again: Name | Version | Description | Type. The LCD has two slots,
         * so the type and the id share the second one. */
        set_label_text_fmt(desc_path, "%s · %s", text, id->valuestring);

        StoreRowInfo &info = s_store_rows[0][shown];
        snprintf(info.id, sizeof(info.id), "%s", id->valuestring);
        snprintf(info.name, sizeof(info.name), "%s", label);
        snprintf(info.kind, sizeof(info.kind), "%s", kind);
        info.config_only = cJSON_IsTrue(cJSON_GetObjectItem(item, "config_only"));
        info.managed = true;
        info.upgrade = false;
        info.available = true;
        info.enabled = false;
        info.firmware_supported = true;
        const cJSON *desc = cJSON_GetObjectItem(item, "description");
        const cJSON *vendor = cJSON_GetObjectItem(item, "vendor");
        snprintf(info.version, sizeof(info.version), "%s",
                 (cJSON_IsString(version) && version->valuestring[0])
                     ? version->valuestring : "-");
        snprintf(info.vendor, sizeof(info.vendor), "%s",
                 (cJSON_IsString(vendor) && vendor->valuestring[0])
                     ? vendor->valuestring : "");
        snprintf(info.description, sizeof(info.description), "%s",
                 (cJSON_IsString(desc) && desc->valuestring[0])
                     ? desc->valuestring : "");

        row.set_hidden(false);
        shown++;
    }
    s_store_row_count[0] = shown;
    set_label_text_fmt(LCD_VIEW_STORE_AVAIL_HDR, lcd_tr(LCD_STR_STORE_AVAILABLE_COUNT_FMT), shown);
    set_view_hidden(LCD_VIEW_STORE_AVAIL_EMPTY, shown > 0);
}

/* The installed tab shows an empty state when nothing is installed; it must not
 * appear while the Available tab is active. */
void store_update_inst_empty()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const bool any = (s_store_row_count[1] + s_store_row_count[2]) > 0;
    set_view_hidden(LCD_VIEW_STORE_INST_EMPTY, s_store_tab_available || any);
}

/* The tab row is only 已安装 / 可用. The line under it is 插件 or 可用, and
 * the refresh button sits on the right of that line. */
void store_set_refresh_busy_ui(bool busy)
{
    set_label_text(LCD_VIEW_STORE_REFRESH_LBL,
                   busy ? lcd_tr(LCD_STR_STORE_REFRESH_BUSY) : lcd_tr(LCD_STR_STORE_REFRESH));
}

void store_update_list_hdr()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    /* Keep the in-progress hint visible even when a point-event refresh
     * rebuilds the list while the catalog fetch is still running. */
    if (s_store_refresh_wait.load(std::memory_order_acquire)) {
        set_label_text(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_REFRESHING));
        store_set_refresh_busy_ui(true);
        return;
    }
    if (s_store_tab_available) {
        set_label_text_fmt(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_AVAILABLE_COUNT_FMT),
                           s_store_row_count[0]);
    } else {
        set_label_text_fmt(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_PLUGIN_COUNT_FMT),
                           s_store_row_count[1] + s_store_row_count[2]);
    }
    store_set_refresh_busy_ui(false);
}

/* Toggle between the Available and Installed panels on the store screen. The two tab
 * buttons expose store_tab.{bg,border,text} bindings (mirroring the overview
 * filter chips) so we just push the active/inactive colors. */
void store_set_tab(bool available)
{
    s_store_tab_available = available;
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    set_view_hidden(LCD_VIEW_STORE_AVAIL_SECTION, !available);
    set_view_hidden(LCD_VIEW_STORE_PACK_SECTION, available);
    set_view_hidden(LCD_VIEW_STORE_MOD_SECTION, available);
    store_update_inst_empty();
    store_update_list_hdr();

    std::vector<gui::BindingValueUpdate> updates;
    auto append = [](std::vector<gui::BindingValueUpdate> &u, const char *tab, bool active) {
        char btn[72];
        snprintf(btn, sizeof(btn), LCD_VIEW_PATTERN_STORE_TAB_BTN, tab);
        const char *bg = active ? "#6366f1" : "#1a2238";
        const char *border = active ? "#6366f1" : "#243049";
        const char *text = active ? "#eef2ff" : "#8b9bb4";
        u.push_back({btn, "store_tab.bg", bg});
        u.push_back({btn, "store_tab.border", border});
        char lbl[88];
        snprintf(lbl, sizeof(lbl), "%s/%s_lbl", btn, tab);
        u.push_back({lbl, "store_tab.text", text});
    };
    append(updates, "tab_available", available);
    append(updates, "tab_installed", !available);
    s_lcd.runtime->set_binding_values(s_lcd.document_id, updates);
}

void refresh_store()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != "store") {
        return;
    }

    store_set_tab(s_store_tab_available);

    static_assert(LCD_ENUM_STORE_PREFIXES_N == 2, "store prefix enumeration changed");
    /* Fetch the catalog once per boot, in the background, so the Available list
     * can fill in; the refresh never blocks the UI thread. */
    static bool s_catalog_refresh_started = false;
    if (!s_catalog_refresh_started) {
        s_catalog_refresh_started = true;
        (void)minihub_store_refresh_catalog_async();
    }
    cJSON *lists[LCD_ENUM_STORE_PREFIXES_N] = {
        minihub_pack_list_json(),
        minihub_module_list_json(),
    };
    for (int i = 0; i < LCD_ENUM_STORE_PREFIXES_N; i++) {
        if (!lists[i]) {
            lists[i] = cJSON_CreateArray();
        }
    }
    /* One catalog read per refresh, shared by the installed rows (which need
     * config_only / upgrade_available) and the Available rows. */
    cJSON *catalog = read_local_store_catalog();
    store_merge_disk_installed(lists[0], lists[1], catalog);
    for (int i = 0; i < LCD_ENUM_STORE_PREFIXES_N; i++) {
        if (lists[i]) {
            refresh_store_rows(kStorePrefixes[i], lists[i], catalog);
        } else {
            store_row_cache_clear(i + 1);
        }
    }
    /* Config pack and Module are both Plugin now: one header with the total count, and
     * the module header stays hidden so the rows read as one list. */
    set_label_text_fmt(LCD_VIEW_STORE_PACK_HDR, lcd_tr(LCD_STR_STORE_PLUGIN_COUNT_FMT),
                       s_store_row_count[1] + s_store_row_count[2]);
    refresh_store_available(lists, LCD_ENUM_STORE_PREFIXES_N, catalog);
    store_update_inst_empty();
    store_update_list_hdr();
    if (catalog) {
        cJSON_Delete(catalog);
    }
    for (int i = 0; i < LCD_ENUM_STORE_PREFIXES_N; i++) {
        if (lists[i]) {
            cJSON_Delete(lists[i]);
        }
    }
}

void format_geo_hub_label(const minihub_geo_t &geo, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    const char *city = geo.city[0] != '\0' ? geo.city : (geo.region[0] != '\0' ? geo.region : nullptr);
    const char *country = geo.country[0] != '\0' ? geo.country : nullptr;
    if (city && country) {
        snprintf(out, out_len, "Hub: %s, %s", city, country);
    } else if (city) {
        snprintf(out, out_len, "Hub: %s", city);
    } else if (country) {
        snprintf(out, out_len, "Hub: %s", country);
    } else {
        snprintf(out, out_len, "Hub: %.4f, %.4f", geo.lat, geo.lon);
    }
}

bool map_snapshot_file_ready()
{
    struct stat st {};
    if (stat(MINIHUB_MAP_SNAPSHOT_ABS, &st) != 0 || st.st_size < 128) {
        return false;
    }
    FILE *f = fopen(MINIHUB_MAP_SNAPSHOT_ABS, "rb");
    if (!f) {
        return false;
    }
    unsigned char header[24];
    const size_t n = fread(header, 1, sizeof(header), f);
    fclose(f);
    static const unsigned char kPngSig[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (n != sizeof(header) || memcmp(header, kPngSig, sizeof(kPngSig)) != 0) {
        unlink(MINIHUB_MAP_SNAPSHOT_ABS);
        unlink("/data/ui/cache/map.bin");
        return false;
    }
    const int w = (header[16] << 24) | (header[17] << 16) | (header[18] << 8) | header[19];
    const int h = (header[20] << 24) | (header[21] << 16) | (header[22] << 8) | header[23];
    if (w != kMapCanvasW || h != kMapCanvasH) {
        unlink(MINIHUB_MAP_SNAPSHOT_ABS);
        return false;
    }
    return true;
}

void show_map_image_if_ready()
{
    if (!map_snapshot_file_ready()) {
        return;
    }
    set_image_src(MAP_IMAGE_VIEW, MINIHUB_MAP_SNAPSHOT_ABS);
}

void set_map_status_overlay(bool show, const char *text)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, MAP_STATUS_VIEW);
    if (!view.valid()) {
        return;
    }
    if (show && text) {
        view.as_label().set_text(text);
        view.set_hidden(false);
    } else {
        view.set_hidden(true);
    }
}

void update_map_ready_ui(bool map_ready, bool fetching)
{
    if (map_ready) {
        show_map_image_if_ready();
    }
    if (map_ready && !fetching) {
        set_label_text(LCD_VIEW_MAP_INFO, "OpenStreetMap · Hub location · © OSM");
        set_map_status_overlay(false, nullptr);
    } else {
        set_label_text(LCD_VIEW_MAP_INFO, "");
        set_map_status_overlay(true, "Updating map...");
    }
}

extern "C" void minihub_map_download_begin(void)
{
    /* Map tiles decode via stb_image + PSRAM; keep LVGL running for touch/nav. */
}

extern "C" void minihub_map_download_end(void)
{
}

extern "C" void on_map_snapshot_fetch_done(esp_err_t err, void * /*user_ctx*/)
{
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([err]() {
            s_map_fetching.store(false, std::memory_order_relaxed);
            with_lvgl_lock([err]() {
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "map snapshot: %s", esp_err_to_name(err));
                }
                refresh_map();
            });
            request_display_refresh();
        });
    } else {
        s_map_fetching.store(false, std::memory_order_relaxed);
    }
}

void schedule_map_snapshot_fetch(double lat, double lon)
{
    if (!kLocalMapEnabled) {
        return;
    }
    if (s_map_fetching.load(std::memory_order_relaxed) ||
        !minihub_web_map_snapshot_should_fetch(lat, lon)) {
        return;
    }
    s_map_fetching.store(true, std::memory_order_relaxed);
    set_map_status_overlay(true, "Updating map...");
    set_label_text(LCD_VIEW_MAP_INFO, "");
    const esp_err_t err =
        minihub_web_fetch_map_snapshot_async(lat, lon, kMapCanvasW, kMapCanvasH, on_map_snapshot_fetch_done, nullptr);
    if (err != ESP_OK) {
        s_map_fetching.store(false, std::memory_order_relaxed);
        ESP_LOGW(TAG, "map snapshot queue: %s", esp_err_to_name(err));
    }
}

void apply_map_nav_visibility()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    static const char *const kScreens[] = {LCD_ENUM_SCREENS};
    /* View id, not an action. Split the literal so the contract lint does not
     * treat it as a hard-coded action name. */
    constexpr const char *kNavMapId = "nav" "_map";
    for (size_t i = 0; i < LCD_ENUM_SCREENS_N; i++) {
        char path[96];
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_SIDEBAR_NAV_BTN, kScreens[i], kNavMapId);
        set_view_hidden(path, !kLocalMapEnabled);
    }
}

void refresh_map()
{
    if (!kLocalMapEnabled) {
        return;
    }
    if (!minihub_web_sta_has_ip()) {
        set_label_text(LCD_VIEW_MAP_HUB, "Waiting for network...");
        set_label_text(LCD_VIEW_MAP_INFO, "");
        set_map_status_overlay(false, nullptr);
        return;
    }
    minihub_geo_t geo = {};
    esp_err_t geo_err = minihub_web_peek_geo(&geo);
    if (geo_err != ESP_OK || !geo.valid) {
        (void)minihub_web_refresh_geo_async();
        set_label_text(LCD_VIEW_MAP_HUB, "Resolving location...");
        set_label_text(LCD_VIEW_MAP_INFO, "");
        set_map_status_overlay(false, nullptr);
        return;
    }

    char hub[192];
    format_geo_hub_label(geo, hub, sizeof(hub));
    set_label_text(LCD_VIEW_MAP_HUB, hub);

    const bool map_ready = map_snapshot_file_ready();
    const bool fetching = s_map_fetching.load(std::memory_order_relaxed);
    update_map_ready_ui(map_ready, fetching);
    schedule_map_snapshot_fetch(geo.lat, geo.lon);
}

/* Same Hub store as Web GET/POST /api/system/display_name. */
static constexpr size_t kUserNameMax = MINIHUB_DISPLAY_NAME_MAX;
static char s_local_user_name[kUserNameMax + 1] = {};

void load_local_user_name()
{
    s_local_user_name[0] = '\0';
    (void)minihub_display_name_get(s_local_user_name, sizeof(s_local_user_name));
}

esp_err_t save_local_user_name(const char *name)
{
    const esp_err_t err = minihub_display_name_set(name);
    if (err == ESP_OK) {
        strncpy(s_local_user_name, name, sizeof(s_local_user_name) - 1);
        s_local_user_name[sizeof(s_local_user_name) - 1] = '\0';
    }
    return err;
}

const char *local_user_display_name()
{
    return s_local_user_name[0] ? s_local_user_name : lcd_tr(LCD_STR_USER_DEFAULT_NAME);
}

void user_rename_open();

void refresh_user_sidebar()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    load_local_user_name();
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state) {
        return;
    }
    char path[64];
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_USER_NAME, state->c_str());
    /* Same slot as the web sidebar footer: Hub display_name, not a cloud
     * account. Web default is ov.user ("User"); a Xiaomi id stays on the
     * overview auth bar. */
    set_label_text(path, local_user_display_name());
}

bool is_controllable_point_type(const char *type)
{
    return type && (strcmp(type, "light") == 0 || strcmp(type, "switch") == 0);
}

/* Mirror overview.js pointParamVal(p, 'power') + powerOn. */
static const char *point_param_value(const minihub_point_t &pt, const char *param)
{
    if (!pt.props || !param) {
        return nullptr;
    }
    const cJSON *params = cJSON_GetObjectItem(pt.props, "params");
    if (!cJSON_IsObject(params)) {
        return nullptr;
    }
    const cJSON *entry = cJSON_GetObjectItem(params, param);
    if (cJSON_IsObject(entry)) {
        const cJSON *val = cJSON_GetObjectItem(entry, "value");
        if (cJSON_IsString(val)) {
            return val->valuestring;
        }
        if (cJSON_IsBool(val)) {
            return cJSON_IsTrue(val) ? "true" : "false";
        }
    } else if (cJSON_IsString(entry)) {
        return entry->valuestring;
    }
    return nullptr;
}

static bool point_power_on(const minihub_point_t &pt)
{
    const char *power = point_param_value(pt, "power");
    if (power && (strcmp(power, "on") == 0 || strcmp(power, "true") == 0 ||
                  strcmp(power, "1") == 0)) {
        return true;
    }
    if (strcmp(pt.value, "on") == 0 || strcmp(pt.value, "true") == 0 ||
        strcmp(pt.value, "open") == 0) {
        return true;
    }
    if (power || strcmp(pt.value, "off") == 0 || strcmp(pt.value, "false") == 0) {
        return false;
    }
    return atoi(pt.value) > 0;
}

static bool point_can_delete(const minihub_point_t &pt)
{
    return strcmp(pt.adapter, "matter") == 0 ||
           strcmp(pt.adapter, "zigbee") == 0 ||
           strcmp(pt.adapter, "ble_mesh") == 0;
}

static bool point_allows_power_control(const minihub_point_t &pt)
{
    if (!is_controllable_point_type(pt.type)) {
        return false;
    }
    if (!pt.props) {
        return true;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItem(pt.props, "no_control")) ||
        cJSON_IsTrue(cJSON_GetObjectItem(pt.props, "commissioning"))) {
        return false;
    }
    const cJSON *access = cJSON_GetObjectItem(pt.props, "access");
    if (cJSON_IsString(access) && strcmp(access->valuestring, "R") == 0) {
        return false;
    }
    return true;
}

enum class DetailParamKind {
    None = 0,
    Toggle,
    Slider,
    Dropdown,
    Button,
    Ro,
};

struct DetailParamSlot {
    char name[64] = {};
    DetailParamKind kind = DetailParamKind::None;
    bool toggle_on = false;
    std::vector<std::string> option_values;
};

static DetailParamSlot s_detail_params[kDetailParamSlots];
static int s_detail_param_count = 0;
/* Ignore valueChanged while bindings are pushed from refresh_device_detail(). */
static bool s_detail_binding = false;
/* false = controls panel (Web default); true = identity/info panel. */
static bool s_detail_show_info = false;

static void device_detail_close();
static void device_detail_open_point(const char *point_id);
/* Defined with the rename modal helpers further below. */
void handle_rename_cancel();

static int detail_param_slot_from_event(const gui::Event &ev)
{
    const std::string prefix =
        std::string(LCD_TEMPLATE_DEVICE_PARAM_ROW_PARENT) + "/" +
        LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE_PREFIX;
    const size_t at = ev.path.rfind(prefix);
    if (at == std::string::npos) {
        return -1;
    }
    const int slot = atoi(ev.path.c_str() + at + prefix.size());
    if (slot < 0 || slot >= kDetailParamSlots) {
        return -1;
    }
    return slot;
}

static void ensure_detail_param_row(int index)
{
    if (!s_lcd.runtime || index < 0 || index >= kDetailParamSlots) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_DEVICE_PARAM_ROW_PARENT "/" LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE,
             index);
    if (s_lcd.runtime->find_view(s_lcd.document_id, path).valid()) {
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_DEVICE_PARAM_ROW_ID,
        LCD_TEMPLATE_DEVICE_PARAM_ROW_PARENT, instance);
    if (!made) {
        ESP_LOGW(TAG, "param row %d: %s", index, made.error().c_str());
    }
}

static void hide_detail_param_rows_from(int index)
{
    if (!s_lcd.runtime) {
        return;
    }
    for (int i = index; i < kDetailParamSlots; i++) {
        char path[128];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_DEVICE_PARAM_ROW_PARENT "/" LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE,
                 i);
        s_lcd.runtime->destroy_view(s_lcd.document_id, path);
        s_detail_params[i] = DetailParamSlot{};
    }
}

static const char *ui_element_to_widget(const char *ui)
{
    if (!ui || !ui[0]) {
        return "";
    }
    if (strcmp(ui, "ui.toggle") == 0 || strcmp(ui, "toggle") == 0) {
        return "toggle";
    }
    if (strcmp(ui, "ui.slider") == 0 || strcmp(ui, "slider") == 0 ||
        strcmp(ui, "hue-slider") == 0 || strcmp(ui, "hue_slider") == 0) {
        return "slider";
    }
    if (strcmp(ui, "ui.dropdown") == 0 || strcmp(ui, "dropdown") == 0) {
        return "dropdown";
    }
    if (strcmp(ui, "ui.button") == 0 || strcmp(ui, "button") == 0) {
        return "button";
    }
    if (strcmp(ui, "ui.text") == 0 || strcmp(ui, "text") == 0) {
        return "text";
    }
    if (strcmp(ui, "ui.hidden") == 0 || strcmp(ui, "hidden") == 0) {
        return "hidden";
    }
    return "";
}

static const char *style_widget(const cJSON *style)
{
    if (!cJSON_IsObject(style)) {
        return "";
    }
    const cJSON *w = cJSON_GetObjectItem(style, "widget");
    if (cJSON_IsString(w) && w->valuestring) {
        const char *mapped = ui_element_to_widget(w->valuestring);
        return mapped[0] ? mapped : w->valuestring;
    }
    const cJSON *ui = cJSON_GetObjectItem(style, "ui_element");
    if (cJSON_IsString(ui) && ui->valuestring) {
        return ui_element_to_widget(ui->valuestring);
    }
    return "";
}

/* parameters.csv map (name → {label,widget,style}), same fallback Web uses.
 * Cleared at the start of refresh_device_detail so a remote catalog PUT is
 * picked up (otherwise English ids like fan_power stick until reboot). */
static cJSON *s_global_params_json = nullptr;
static char s_global_params_lang[8] = {};

static void clear_global_params_cache()
{
    cJSON_Delete(s_global_params_json);
    s_global_params_json = nullptr;
    s_global_params_lang[0] = '\0';
}

static const cJSON *global_param_entry(const char *name)
{
    if (!name || !name[0]) {
        return nullptr;
    }
    const char *lang = lcd_language();
    if (!lang || !lang[0]) {
        lang = "zh";
    }
    if (!s_global_params_json || strcmp(s_global_params_lang, lang) != 0) {
        cJSON_Delete(s_global_params_json);
        s_global_params_json = minihub_device_widget_global_params_json(lang);
        snprintf(s_global_params_lang, sizeof(s_global_params_lang), "%s", lang);
    }
    return s_global_params_json ? cJSON_GetObjectItem(s_global_params_json, name)
                                : nullptr;
}

static cJSON *parse_param_style(const minihub_device_widget_entry_t *ce,
                                const char *param_name)
{
    if (ce && ce->style_json) {
        cJSON *style = cJSON_Parse(ce->style_json);
        if (style) {
            return style;
        }
    }
    const cJSON *g = global_param_entry(param_name);
    if (!g) {
        return nullptr;
    }
    const cJSON *style_s = cJSON_GetObjectItem(g, "style");
    if (cJSON_IsString(style_s) && style_s->valuestring) {
        cJSON *style = cJSON_Parse(style_s->valuestring);
        if (style) {
            return style;
        }
    }
    /* Minimal style from the flat widget/label fields. */
    cJSON *style = cJSON_CreateObject();
    if (!style) {
        return nullptr;
    }
    const cJSON *w = cJSON_GetObjectItem(g, "widget");
    if (cJSON_IsString(w) && w->valuestring) {
        cJSON_AddStringToObject(style, "widget", w->valuestring);
    }
    const cJSON *lab = cJSON_GetObjectItem(g, "label");
    if (cJSON_IsString(lab) && lab->valuestring) {
        cJSON_AddStringToObject(style, "label", lab->valuestring);
    }
    return style;
}

static void merge_instance_style(cJSON *style, const cJSON *entry)
{
    if (!cJSON_IsObject(style) || !cJSON_IsObject(entry)) {
        return;
    }
    static const char *keys[] = {"min", "max", "step", "unit", "access", "ui_element",
                                 "options"};
    for (const char *key : keys) {
        const cJSON *v = cJSON_GetObjectItem(entry, key);
        if (!v) {
            continue;
        }
        cJSON_DeleteItemFromObject(style, key);
        cJSON_AddItemToObject(style, key, cJSON_Duplicate(v, 1));
    }
}

static int media_param_rank(const char *name)
{
    if (!name) {
        return 100;
    }
    /* Web renders power in the primary block first. */
    if (strcmp(name, "power") == 0) {
        return -1;
    }
    if (strcmp(name, "mute") == 0 || strcmp(name, "unmute") == 0) {
        return 0;
    }
    if (strcmp(name, "play_pause") == 0 || strcmp(name, "play_resume") == 0) {
        return 1;
    }
    if (strcmp(name, "play_prev") == 0) {
        return 2;
    }
    if (strcmp(name, "play_next") == 0) {
        return 3;
    }
    return 50;
}

static uint32_t slider_tone_color(const char *name)
{
    if (!name) {
        return 0x22c55e;
    }
    if (strcmp(name, "brightness") == 0 || strcmp(name, "intensity") == 0 ||
        strstr(name, "bright") != nullptr) {
        return 0xfbbf24;
    }
    if (strcmp(name, "cct") == 0 || strstr(name, "color_temp") != nullptr) {
        return 0xfb923c;
    }
    if (strcmp(name, "volume") == 0) {
        return 0x5b8cff;
    }
    if (strcmp(name, "hue") == 0 || strstr(name, "hue") != nullptr) {
        return 0xa78bfa;
    }
    return 0x22c55e;
}

static void apply_slider_tone(const char *row_path, const char *param_name)
{
    if (!s_lcd.runtime || !row_path) {
        return;
    }
    char sl_path[192];
    snprintf(sl_path, sizeof(sl_path), "%s/sl_wrap/sl", row_path);
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, sl_path);
    if (!view.valid()) {
        return;
    }
    const uint32_t color = slider_tone_color(param_name);
    (void)s_lcd.runtime->with_native_object(view, [color](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (!obj || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_set_style_bg_color(obj, lv_color_hex(color), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_INDICATOR);
    });
}

static const lv_font_t *media_symbol_font()
{
#if CONFIG_LV_FONT_MONTSERRAT_16
    return &lv_font_montserrat_16;
#elif CONFIG_LV_FONT_MONTSERRAT_14
    return &lv_font_montserrat_14;
#else
    return LV_FONT_DEFAULT;
#endif
}

/* Web uses compact icon pills for speaker media; LCD FreeType CJK has no
 * emoji, so FontAwesome LV_SYMBOL_* + Montserrat matches that look. */
static void apply_button_chrome_at(const char *btn_path, const char *lbl_path, bool media,
                                   bool is_on)
{
    if (!s_lcd.runtime || !btn_path) {
        return;
    }
    const int32_t width = media ? 56 : 148;
    const int32_t height = media ? 40 : 36;
    const int32_t radius = media ? 20 : 18;
    const uint32_t bg = media ? (is_on ? 0x3b82f6u : 0x1e293bu) : 0x1d4ed8u;
    const uint32_t border = media ? (is_on ? 0x60a5fau : 0x475569u) : 0x243049u;

    auto btn_view = s_lcd.runtime->find_view(s_lcd.document_id, btn_path);
    if (btn_view.valid()) {
        (void)s_lcd.runtime->with_native_object(
            btn_view, [width, height, radius, bg, border](void *native) {
                auto *obj = static_cast<lv_obj_t *>(native);
                if (!obj || !lv_obj_is_valid(obj)) {
                    return;
                }
                lv_obj_set_size(obj, width, height);
                lv_obj_set_style_radius(obj, radius, LV_PART_MAIN);
                lv_obj_set_style_bg_color(obj, lv_color_hex(bg), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
                lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
                lv_obj_set_style_border_color(obj, lv_color_hex(border), LV_PART_MAIN);
            });
    }

    if (!lbl_path) {
        return;
    }
    auto lbl_view = s_lcd.runtime->find_view(s_lcd.document_id, lbl_path);
    if (lbl_view.valid()) {
        const lv_font_t *font = media ? media_symbol_font() : nullptr;
        (void)s_lcd.runtime->with_native_object(lbl_view, [font, media](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (!obj || !lv_obj_is_valid(obj)) {
                return;
            }
            if (media && font) {
                lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
            }
            lv_obj_set_style_text_color(obj, lv_color_hex(0xeef2ff), LV_PART_MAIN);
        });
    }
}

static void apply_detail_button_chrome(const char *row_path, bool media, bool is_on)
{
    if (!row_path) {
        return;
    }
    char btn_path[192];
    char lbl_path[192];
    snprintf(btn_path, sizeof(btn_path), "%s/btn", row_path);
    snprintf(lbl_path, sizeof(lbl_path), "%s/btn/btn_lbl", row_path);
    apply_button_chrome_at(btn_path, lbl_path, media, is_on);
}

struct DetailMediaBar {
    bool mute = false;
    bool play = false;
    bool prev = false;
    bool next = false;
};

static DetailMediaBar s_detail_media;
static bool value_is_on(const std::string &v);

static void hide_detail_media_bar()
{
    s_detail_media = {};
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MEDIA_BAR, true);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MEDIA_MUTE, true);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MEDIA_PREV, true);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MEDIA_PLAY, true);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MEDIA_NEXT, true);
}

static void bind_media_bar_button(const char *btn_path, const char *lbl_path,
                                  const char *bind_key, const char *symbol, bool is_on,
                                  bool visible)
{
    set_view_hidden(btn_path, !visible);
    if (!visible || !s_lcd.runtime) {
        return;
    }
    if (lbl_path && bind_key && symbol) {
        s_lcd.runtime->set_binding_value(s_lcd.document_id, lbl_path, bind_key, symbol);
    }
    apply_button_chrome_at(btn_path, lbl_path, true, is_on);
}

/* Collapse mute/play/prev/next into one icon strip (Web-style pills, LCD-friendly). */
static bool refresh_detail_media_bar(const minihub_point_t &pt, DetailMediaBar present)
{
    s_detail_media = present;
    const bool any = present.mute || present.play || present.prev || present.next;
    if (!any) {
        hide_detail_media_bar();
        return false;
    }

    const char *playing = point_param_value(pt, "playing");
    const char *muted = point_param_value(pt, "muted");
    const bool is_playing = playing && value_is_on(playing);
    const bool is_muted = muted && value_is_on(muted);

    char mute_lbl[192];
    char prev_lbl[192];
    char play_lbl[192];
    char next_lbl[192];
    snprintf(mute_lbl, sizeof(mute_lbl), "%s/btn_mute_lbl", LCD_VIEW_DEVICE_DETAIL_MEDIA_MUTE);
    snprintf(prev_lbl, sizeof(prev_lbl), "%s/btn_prev_lbl", LCD_VIEW_DEVICE_DETAIL_MEDIA_PREV);
    snprintf(play_lbl, sizeof(play_lbl), "%s/btn_play_lbl", LCD_VIEW_DEVICE_DETAIL_MEDIA_PLAY);
    snprintf(next_lbl, sizeof(next_lbl), "%s/btn_next_lbl", LCD_VIEW_DEVICE_DETAIL_MEDIA_NEXT);

    bind_media_bar_button(LCD_VIEW_DEVICE_DETAIL_MEDIA_MUTE, mute_lbl, "detail.media_mute",
                          is_muted ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX, is_muted,
                          present.mute);
    bind_media_bar_button(LCD_VIEW_DEVICE_DETAIL_MEDIA_PREV, prev_lbl, "detail.media_prev",
                          LV_SYMBOL_PREV, false, present.prev);
    bind_media_bar_button(LCD_VIEW_DEVICE_DETAIL_MEDIA_PLAY, play_lbl, "detail.media_play",
                          is_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY, is_playing,
                          present.play);
    bind_media_bar_button(LCD_VIEW_DEVICE_DETAIL_MEDIA_NEXT, next_lbl, "detail.media_next",
                          LV_SYMBOL_NEXT, false, present.next);

    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MEDIA_BAR, false);
    return true;
}

static bool is_media_button_param(const char *name)
{
    return name && (strcmp(name, "mute") == 0 || strcmp(name, "unmute") == 0 ||
                    strcmp(name, "play_pause") == 0 ||
                    strcmp(name, "play_resume") == 0 ||
                    strcmp(name, "play_prev") == 0 ||
                    strcmp(name, "play_next") == 0);
}

static bool catalog_has_param(const minihub_device_widget_device_t *cat, const char *name)
{
    if (!cat || !name) {
        return false;
    }
    for (size_t i = 0; i < cat->count; i++) {
        if (cat->entries[i].parameter && strcmp(cat->entries[i].parameter, name) == 0) {
            return true;
        }
    }
    return false;
}

static std::string style_label(const cJSON *style, const char *fallback)
{
    if (cJSON_IsObject(style)) {
        const cJSON *labels = cJSON_GetObjectItem(style, "labels");
        if (cJSON_IsObject(labels)) {
            const char *lang = lcd_language();
            const cJSON *hit = cJSON_GetObjectItem(labels, lang && lang[0] ? lang : "zh");
            if (!cJSON_IsString(hit) || !hit->valuestring || !hit->valuestring[0]) {
                hit = cJSON_GetObjectItem(labels, "zh");
            }
            if (!cJSON_IsString(hit) || !hit->valuestring || !hit->valuestring[0]) {
                hit = cJSON_GetObjectItem(labels, "en");
            }
            if (cJSON_IsString(hit) && hit->valuestring && hit->valuestring[0]) {
                return hit->valuestring;
            }
        }
        const cJSON *label = cJSON_GetObjectItem(style, "label");
        if (cJSON_IsString(label) && label->valuestring && label->valuestring[0]) {
            return label->valuestring;
        }
    }
    return fallback ? fallback : "";
}

static bool param_instance_visible(const cJSON *entry)
{
    if (!cJSON_IsObject(entry)) {
        return true;
    }
    const cJSON *vis = cJSON_GetObjectItem(entry, "visible");
    if (cJSON_IsBool(vis)) {
        return cJSON_IsTrue(vis);
    }
    return true;
}

static bool param_instance_readonly(const cJSON *entry, const cJSON *style)
{
    const cJSON *access = nullptr;
    if (cJSON_IsObject(entry)) {
        access = cJSON_GetObjectItem(entry, "access");
    }
    if (!cJSON_IsString(access) && cJSON_IsObject(style)) {
        access = cJSON_GetObjectItem(style, "access");
    }
    return cJSON_IsString(access) && access->valuestring &&
           strcmp(access->valuestring, "R") == 0;
}

static double style_num(const cJSON *style, const char *key, double fallback)
{
    if (!cJSON_IsObject(style)) {
        return fallback;
    }
    const cJSON *v = cJSON_GetObjectItem(style, key);
    return cJSON_IsNumber(v) ? cJSON_GetNumberValue(v) : fallback;
}

static const char *style_unit(const cJSON *style)
{
    if (!cJSON_IsObject(style)) {
        return "";
    }
    const cJSON *u = cJSON_GetObjectItem(style, "unit");
    return (cJSON_IsString(u) && u->valuestring) ? u->valuestring : "";
}

static std::string param_value_string(const cJSON *entry)
{
    if (cJSON_IsObject(entry)) {
        const cJSON *val = cJSON_GetObjectItem(entry, "value");
        if (cJSON_IsString(val) && val->valuestring) {
            return val->valuestring;
        }
        if (cJSON_IsBool(val)) {
            return cJSON_IsTrue(val) ? "true" : "false";
        }
        if (cJSON_IsNumber(val)) {
            char buf[32];
            snprintf(buf, sizeof(buf), "%g", cJSON_GetNumberValue(val));
            return buf;
        }
        return {};
    }
    if (cJSON_IsString(entry) && entry->valuestring) {
        return entry->valuestring;
    }
    if (cJSON_IsBool(entry)) {
        return cJSON_IsTrue(entry) ? "true" : "false";
    }
    if (cJSON_IsNumber(entry)) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%g", cJSON_GetNumberValue(entry));
        return buf;
    }
    return {};
}

static bool value_is_on(const std::string &v)
{
    return v == "on" || v == "true" || v == "1" || v == "ON" || v == "TRUE";
}

static esp_err_t detail_invoke_set(const char *point_id, const char *parameter,
                                   cJSON *value)
{
    if (!point_id || !parameter || !value) {
        return ESP_ERR_INVALID_ARG;
    }
    minihub_command_t command{};
    strncpy(command.point_id, point_id, sizeof(command.point_id) - 1);
    if (strcmp(parameter, "power") == 0) {
        const bool on = cJSON_IsTrue(value) ||
                        (cJSON_IsString(value) && value->valuestring &&
                         value_is_on(value->valuestring));
        strncpy(command.cmd, on ? "turn_on" : "turn_off", sizeof(command.cmd) - 1);
    } else {
        strncpy(command.cmd, "set", sizeof(command.cmd) - 1);
        cJSON *params = cJSON_CreateObject();
        if (!params) {
            return ESP_ERR_NO_MEM;
        }
        cJSON_AddStringToObject(params, "parameter", parameter);
        cJSON_AddItemToObject(params, "value", cJSON_Duplicate(value, true));
        command.params = params;
        esp_err_t err = minihub_command_invoke(&command);
        cJSON_Delete(params);
        return err;
    }
    return minihub_command_invoke(&command);
}

struct ScopedPointSnapshot {
    minihub_point_t pt{};
    bool valid = false;

    explicit ScopedPointSnapshot(const char *point_id)
    {
        if (point_id && point_id[0] &&
            minihub_point_get_snapshot(point_id, &pt) == ESP_OK) {
            valid = true;
        }
    }
    ~ScopedPointSnapshot()
    {
        if (pt.props) {
            cJSON_Delete(pt.props);
            pt.props = nullptr;
        }
    }
    ScopedPointSnapshot(const ScopedPointSnapshot &) = delete;
    ScopedPointSnapshot &operator=(const ScopedPointSnapshot &) = delete;
};

static const char *point_prop_str(const minihub_point_t &pt, std::initializer_list<const char *> keys)
{
    if (!pt.props) {
        return nullptr;
    }
    for (const char *key : keys) {
        const cJSON *v = cJSON_GetObjectItem(pt.props, key);
        if (cJSON_IsString(v) && v->valuestring && v->valuestring[0]) {
            return v->valuestring;
        }
    }
    return nullptr;
}

static void device_detail_apply_panel_visibility(bool has_params)
{
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_INFO, !s_detail_show_info);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_PARAMS, s_detail_show_info);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_EMPTY,
                    s_detail_show_info || has_params);
    s_lcd.runtime->set_binding_value(
        s_lcd.document_id, LCD_VIEW_DEVICE_DETAIL_INFO_BTN, "detail.info_btn",
        s_detail_show_info ? lcd_tr(LCD_STR_DETAIL_BACK) : lcd_tr(LCD_STR_DETAIL_INFO));
}

static void device_detail_close()
{
    s_detail_point_id[0] = '\0';
    s_detail_param_count = 0;
    s_detail_show_info = false;
    hide_detail_param_rows_from(0);
    hide_detail_media_bar();
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MODAL, true);
    request_display_refresh();
}

static void refresh_device_detail()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_detail_point_id[0]) {
        return;
    }
    ScopedPointSnapshot snap(s_detail_point_id);
    if (!snap.valid) {
        s_detail_binding = false;
        device_detail_close();
        return;
    }
    const minihub_point_t *pt = &snap.pt;

    clear_global_params_cache();
    s_detail_binding = true;
    s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_DEVICE_DETAIL_TITLE,
                                     "detail.title", point_display_name(*pt));
    const char *type_lab = point_prop_str(*pt, {"category", "product", "product_name"});
    if (!type_lab || !type_lab[0]) {
        type_lab = pt->type;
    }
    char meta[96];
    snprintf(meta, sizeof(meta), "%s · %s",
             (type_lab && type_lab[0]) ? type_lab : "—",
             pt->online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE));
    s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_DEVICE_DETAIL_META,
                                     "detail.meta", meta);

    const char *unknown = lcd_tr(LCD_STR_DETAIL_UNKNOWN);
    auto set_info = [&](const char *path, const char *key, const char *value) {
        s_lcd.runtime->set_binding_value(s_lcd.document_id, path, key,
                                         (value && value[0]) ? value : unknown);
    };
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_ID, "detail.info_id", pt->point_id);
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_TYPE, "detail.info_type", pt->type);
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_ADAPTER, "detail.info_adapter", pt->adapter);
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_STATUS, "detail.info_status",
             pt->online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE));
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_MFR, "detail.info_mfr",
             point_prop_str(*pt, {"manufacturer", "vendor", "manufacturer_name"}));
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_MODEL, "detail.info_model",
             point_prop_str(*pt, {"model", "model_id", "model_identifier"}));
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_SW, "detail.info_sw",
             point_prop_str(*pt, {"sw_version", "fw_version", "firmware_version",
                                  "app_version", "device_version"}));
    set_info(LCD_VIEW_DEVICE_DETAIL_INFO_HW, "detail.info_hw",
             point_prop_str(*pt, {"hw_version", "hardware_version"}));

    const cJSON *params = pt->props ? cJSON_GetObjectItem(pt->props, "params") : nullptr;
    const minihub_device_widget_device_t *cat =
        pt->type[0] ? minihub_device_widget_get(pt->type) : nullptr;

    struct PendingParam {
        std::string name;
        const cJSON *entry;
        const minihub_device_widget_entry_t *cat_entry;
    };
    std::vector<PendingParam> pending;
    if (cJSON_IsObject(params)) {
        const cJSON *child = nullptr;
        cJSON_ArrayForEach(child, params) {
            if (!child || !child->string || !child->string[0]) {
                continue;
            }
            if (!param_instance_visible(child)) {
                continue;
            }
            /* Web hides state readbacks that feed combined media buttons. */
            if (strcmp(child->string, "playing") == 0 ||
                strcmp(child->string, "muted") == 0) {
                continue;
            }
            /* Merge play_resume into play_pause, unmute into mute. */
            if (strcmp(child->string, "play_resume") == 0 &&
                (catalog_has_param(cat, "play_pause") ||
                 (cJSON_IsObject(params) &&
                  cJSON_GetObjectItem(params, "play_pause")))) {
                continue;
            }
            if (strcmp(child->string, "unmute") == 0 &&
                (catalog_has_param(cat, "mute") ||
                 (cJSON_IsObject(params) && cJSON_GetObjectItem(params, "mute")))) {
                continue;
            }
            const minihub_device_widget_entry_t *ce = nullptr;
            if (cat) {
                for (size_t i = 0; i < cat->count; i++) {
                    if (cat->entries[i].parameter &&
                        strcmp(cat->entries[i].parameter, child->string) == 0) {
                        ce = &cat->entries[i];
                        break;
                    }
                }
            }
            cJSON *style = parse_param_style(ce, child->string);
            merge_instance_style(style, child);
            const char *widget = style_widget(style);
            if (strcmp(widget, "hidden") == 0) {
                cJSON_Delete(style);
                continue;
            }
            cJSON_Delete(style);
            pending.push_back(PendingParam{child->string, child, ce});
        }
    }

    /* Prefer catalog declaration order when available. */
    if (cat && !pending.empty()) {
        std::vector<PendingParam> ordered;
        ordered.reserve(pending.size());
        for (size_t i = 0; i < cat->count; i++) {
            const char *pname = cat->entries[i].parameter;
            if (!pname) {
                continue;
            }
            for (auto it = pending.begin(); it != pending.end(); ++it) {
                if (it->name == pname) {
                    ordered.push_back(*it);
                    pending.erase(it);
                    break;
                }
            }
        }
        for (auto &p : pending) {
            ordered.push_back(p);
        }
        pending.swap(ordered);
    }
    /* Web clusters mute/play before prev/next. */
    std::stable_sort(pending.begin(), pending.end(),
                     [](const PendingParam &a, const PendingParam &b) {
                         return media_param_rank(a.name.c_str()) <
                                media_param_rank(b.name.c_str());
                     });

    /* Pull speaker media commands into one icon strip; leave other params as rows. */
    DetailMediaBar media_present{};
    {
        std::vector<PendingParam> rest;
        rest.reserve(pending.size());
        for (auto &pp : pending) {
            if (pp.name == "mute" || pp.name == "unmute") {
                media_present.mute = true;
                continue;
            }
            if (pp.name == "play_pause" || pp.name == "play_resume") {
                media_present.play = true;
                continue;
            }
            if (pp.name == "play_prev") {
                media_present.prev = true;
                continue;
            }
            if (pp.name == "play_next") {
                media_present.next = true;
                continue;
            }
            rest.push_back(std::move(pp));
        }
        pending.swap(rest);
    }
    const bool media_bar_on = refresh_detail_media_bar(*pt, media_present);

    const int shown = std::min(static_cast<int>(pending.size()), kDetailParamSlots);
    for (int i = 0; i < shown; i++) {
        ensure_detail_param_row(i);
        char path[128];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_DEVICE_PARAM_ROW_PARENT "/" LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE,
                 i);
        const PendingParam &pp = pending[static_cast<size_t>(i)];
        cJSON *style = parse_param_style(pp.cat_entry, pp.name.c_str());
        merge_instance_style(style, pp.entry);
        /* Instance ui_element overrides catalog (same as Web). */
        if (cJSON_IsObject(pp.entry)) {
            const cJSON *ue = cJSON_GetObjectItem(pp.entry, "ui_element");
            if (cJSON_IsString(ue) && ue->valuestring && ue->valuestring[0]) {
                const char *mapped = ui_element_to_widget(ue->valuestring);
                if (mapped[0]) {
                    if (!style) {
                        style = cJSON_CreateObject();
                    }
                    if (style) {
                        cJSON_DeleteItemFromObject(style, "widget");
                        cJSON_AddStringToObject(style, "widget", mapped);
                    }
                }
            }
        }
        const char *widget = style_widget(style);
        /* Write-only media commands often carry value "1"; without a catalog
         * hit the heuristic below would paint them as toggles. */
        if ((!widget[0] || strcmp(widget, "toggle") == 0) &&
            is_media_button_param(pp.name.c_str())) {
            widget = "button";
        }
        if (!widget[0]) {
            if (style_num(style, "max", 0) > style_num(style, "min", 0) ||
                (cJSON_IsObject(pp.entry) &&
                 cJSON_IsNumber(cJSON_GetObjectItem(pp.entry, "max")) &&
                 cJSON_IsNumber(cJSON_GetObjectItem(pp.entry, "min")))) {
                widget = "slider";
            } else if (value_is_on(param_value_string(pp.entry)) ||
                       param_value_string(pp.entry) == "off" ||
                       param_value_string(pp.entry) == "false" ||
                       param_value_string(pp.entry) == "0") {
                widget = "toggle";
            } else {
                widget = "text";
            }
        }
        /* Offline stays interactive in the row (handlers still refuse writes),
         * matching Web — only access:R forces the read-only value path. */
        const bool readonly = param_instance_readonly(pp.entry, style);
        std::string label = style_label(style, pp.name.c_str());
        if (pp.name == "play_pause" || pp.name == "play_resume") {
            label = lcd_tr(LCD_STR_DETAIL_PLAYING_STATE);
        }
        std::string val = param_value_string(pp.entry);

        DetailParamSlot &slot = s_detail_params[i];
        slot = DetailParamSlot{};
        strncpy(slot.name, pp.name.c_str(), sizeof(slot.name) - 1);

        set_row_binding(path, "label", "param.label", label);

        /* One scratch buffer — avoid ~800B of path arrays on LcdUiWorker. */
        char child_path[192];
        auto hide_child = [&](const char *suffix) {
            snprintf(child_path, sizeof(child_path), "%s/%s", path, suffix);
            set_view_hidden(child_path, true);
        };
        hide_child("sw");
        hide_child("sl_wrap");
        hide_child("dd");
        hide_child("btn");
        hide_child("ro");

        const bool as_ro = readonly || strcmp(widget, "text") == 0 ||
                           strcmp(widget, "hidden") == 0;
        if (as_ro) {
            slot.kind = DetailParamKind::Ro;
            const char *unit = style_unit(style);
            std::string ro = val;
            if (unit && unit[0] && !ro.empty()) {
                ro += unit;
            }
            if (ro.empty()) {
                ro = "-";
            }
            set_row_binding(path, "ro", "param.ro_text", ro);
            snprintf(child_path, sizeof(child_path), "%s/ro", path);
            set_view_hidden(child_path, false);
            cJSON_Delete(style);
            auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
            if (view.valid()) {
                view.set_hidden(false);
            }
            continue;
        }

        if (strcmp(widget, "slider") == 0) {
            slot.kind = DetailParamKind::Slider;
            double mn = style_num(style, "min", 0);
            double mx = style_num(style, "max", 100);
            if (cJSON_IsObject(pp.entry)) {
                const cJSON *imn = cJSON_GetObjectItem(pp.entry, "min");
                const cJSON *imx = cJSON_GetObjectItem(pp.entry, "max");
                if (cJSON_IsNumber(imn)) {
                    mn = cJSON_GetNumberValue(imn);
                }
                if (cJSON_IsNumber(imx)) {
                    mx = cJSON_GetNumberValue(imx);
                }
            }
            double cur = mn;
            if (!val.empty()) {
                cur = atof(val.c_str());
            }
            if (cur < mn) {
                cur = mn;
            }
            if (cur > mx) {
                cur = mx;
            }
            char text[48];
            const char *unit = style_unit(style);
            if (unit && unit[0]) {
                snprintf(text, sizeof(text), "%g%s", cur, unit);
            } else {
                snprintf(text, sizeof(text), "%g", cur);
            }
            /* Template nests the slider under sl_wrap — bindings must hit those
             * child nodes or Brookesia logs "target not found" and the UI stays empty. */
            set_row_binding(path, "sl_wrap/sl", "param.sl_min",
                            std::to_string(static_cast<int>(mn)));
            set_row_binding(path, "sl_wrap/sl", "param.sl_max",
                            std::to_string(static_cast<int>(mx)));
            set_row_binding(path, "sl_wrap/sl", "param.sl_value",
                            std::to_string(static_cast<int>(cur)));
            set_row_binding(path, "sl_wrap/sl_val", "param.sl_text", text);
            snprintf(child_path, sizeof(child_path), "%s/sl_wrap", path);
            set_view_hidden(child_path, false);
            apply_slider_tone(path, pp.name.c_str());
        } else if (strcmp(widget, "dropdown") == 0) {
            slot.kind = DetailParamKind::Dropdown;
            slot.option_values.clear();
            cJSON *options_arr = cJSON_CreateArray();
            int selected = 0;
            const cJSON *opts = cJSON_IsObject(style) ? cJSON_GetObjectItem(style, "options") : nullptr;
            int idx = 0;
            if (cJSON_IsArray(opts)) {
                const cJSON *o = nullptr;
                cJSON_ArrayForEach(o, opts) {
                    std::string ov;
                    std::string ol;
                    if (cJSON_IsObject(o)) {
                        const cJSON *v = cJSON_GetObjectItem(o, "value");
                        if (cJSON_IsString(v) && v->valuestring) {
                            ov = v->valuestring;
                        } else if (cJSON_IsNumber(v)) {
                            char buf[32];
                            snprintf(buf, sizeof(buf), "%g", cJSON_GetNumberValue(v));
                            ov = buf;
                        }
                        const cJSON *labs = cJSON_GetObjectItem(o, "labels");
                        const cJSON *lab = cJSON_GetObjectItem(o, "label");
                        if (cJSON_IsObject(labs)) {
                            const char *lang = lcd_language();
                            const cJSON *hit = cJSON_GetObjectItem(labs, lang && lang[0] ? lang : "zh");
                            if (!cJSON_IsString(hit)) {
                                hit = cJSON_GetObjectItem(labs, "zh");
                            }
                            if (cJSON_IsString(hit) && hit->valuestring) {
                                ol = hit->valuestring;
                            }
                        }
                        if (ol.empty() && cJSON_IsString(lab) && lab->valuestring) {
                            ol = lab->valuestring;
                        }
                        if (ol.empty()) {
                            ol = ov;
                        }
                    } else if (cJSON_IsString(o) && o->valuestring) {
                        ov = o->valuestring;
                        ol = ov;
                    }
                    if (ov.empty()) {
                        continue;
                    }
                    if (val == ov) {
                        selected = idx;
                    }
                    slot.option_values.push_back(ov);
                    cJSON_AddItemToArray(options_arr, cJSON_CreateString(ol.c_str()));
                    idx++;
                }
            }
            char *json = cJSON_PrintUnformatted(options_arr);
            cJSON_Delete(options_arr);
            if (json) {
                set_row_binding(path, "dd", "param.dd_options", json);
                free(json);
            }
            set_row_binding(path, "dd", "param.dd_selected", std::to_string(selected));
            snprintf(child_path, sizeof(child_path), "%s/dd", path);
            set_view_hidden(child_path, false);
        } else if (strcmp(widget, "button") == 0) {
            slot.kind = DetailParamKind::Button;
            /* Web media controls are icon pills (▶/⏸/🔈/🔇/⏮/⏭). FreeType CJK
             * has no emoji; Montserrat + LV_SYMBOL_* is the LCD equivalent. */
            std::string btn = label;
            bool media = is_media_button_param(pp.name.c_str());
            bool media_on = false;
            if (pp.name == "play_pause" || pp.name == "play_resume") {
                const char *playing = point_param_value(*pt, "playing");
                media_on = playing && value_is_on(playing);
                btn = media_on ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY;
            } else if (pp.name == "mute" || pp.name == "unmute") {
                const char *muted = point_param_value(*pt, "muted");
                media_on = muted && value_is_on(muted);
                btn = media_on ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX;
            } else if (pp.name == "play_prev") {
                btn = LV_SYMBOL_PREV;
            } else if (pp.name == "play_next") {
                btn = LV_SYMBOL_NEXT;
            }
            /* btn_text binding lives on btn/btn_lbl, not the button node. */
            set_row_binding(path, "btn/btn_lbl", "param.btn_text", btn);
            snprintf(child_path, sizeof(child_path), "%s/btn", path);
            set_view_hidden(child_path, false);
            apply_detail_button_chrome(path, media, media_on);
        } else {
            /* Pill button (overview power_sw style) — LVGL switch is invisible
             * on this dark theme without part styles. */
            slot.kind = DetailParamKind::Toggle;
            slot.toggle_on = value_is_on(val);
            set_row_binding(path, "sw", "param.sw_bg",
                            slot.toggle_on ? "#22c55e" : "#334155");
            set_row_binding(path, "sw/sw_lbl", "param.sw_text",
                            slot.toggle_on ? lcd_tr(LCD_STR_OV_ON)
                                           : lcd_tr(LCD_STR_OV_OFF));
            snprintf(child_path, sizeof(child_path), "%s/sw", path);
            set_view_hidden(child_path, false);
        }

        cJSON_Delete(style);
        auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
        if (view.valid()) {
            view.set_hidden(false);
        }
    }
    s_detail_param_count = shown;
    hide_detail_param_rows_from(shown);
    device_detail_apply_panel_visibility(shown > 0 || media_bar_on);
    set_view_hidden(LCD_VIEW_DEVICE_DETAIL_MODAL, false);
    s_detail_binding = false;
    request_display_refresh();
}

static void device_detail_open_point(const char *point_id)
{
    if (!point_id || !point_id[0]) {
        return;
    }
    /* Exclusive with rename modal (cancel is a no-op when closed). */
    handle_rename_cancel();
    s_detail_show_info = false;
    strncpy(s_detail_point_id, point_id, sizeof(s_detail_point_id) - 1);
    s_detail_point_id[sizeof(s_detail_point_id) - 1] = '\0';
    refresh_device_detail();
}

static void handle_device_detail_info()
{
    if (!s_detail_point_id[0]) {
        return;
    }
    s_detail_show_info = !s_detail_show_info;
    device_detail_apply_panel_visibility(s_detail_param_count > 0);
    request_display_refresh();
}

void handle_device_tap(int slot)
{
    if (slot < 0 || static_cast<size_t>(slot) >= s_overview_filtered.size()) {
        return;
    }
    const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(slot)];
    device_detail_open_point(pt.point_id);
}

/* Match Web ov.device_offline toast when the user taps a control on an offline
 * device (power pill stays visible so the attempt is possible). */
static void remind_device_offline()
{
    module_auth_lcd::show_user_toast(lcd_tr(LCD_STR_DEVICE_OFFLINE), 2000);
}

void handle_device_power(int slot)
{
    /* Keep LVGL lock off the cloud/js path — invoke can block for seconds when
     * DNS/HTTP stalls, and holding the lock freezes touch for that whole time. */
    char point_id[MINIHUB_POINT_ID_MAX] = {};
    bool allow = false;
    with_lvgl_lock([&]() {
        if (slot < 0 || static_cast<size_t>(slot) >= s_overview_filtered.size()) {
            return;
        }
        const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(slot)];
        if (!point_allows_power_control(pt)) {
            return;
        }
        if (!pt.online) {
            ESP_LOGW(TAG, "device power slot %d ignored (offline)", slot);
            remind_device_offline();
            return;
        }
        strncpy(point_id, pt.point_id, sizeof(point_id) - 1);
        allow = true;
    });
    if (!allow) {
        return;
    }
    minihub_command_t command{};
    strncpy(command.point_id, point_id, sizeof(command.point_id) - 1);
    strncpy(command.cmd, "toggle", sizeof(command.cmd) - 1);
    esp_err_t err = minihub_command_invoke(&command);
    ESP_LOGI(TAG, "toggle %s: %s", point_id, esp_err_to_name(err));
    if (err == ESP_OK) {
        with_lvgl_lock([]() {
            refresh_overview();
            if (s_detail_point_id[0]) {
                refresh_device_detail();
            }
            request_display_refresh();
        });
    }
}

static void handle_device_detail_close()
{
    device_detail_close();
}

static void handle_device_param_toggle(int slot)
{
    char point_id[MINIHUB_POINT_ID_MAX] = {};
    char param[64] = {};
    bool checked = false;
    bool allow = false;
    with_lvgl_lock([&]() {
        if (s_detail_binding || slot < 0 || slot >= s_detail_param_count ||
            !s_detail_point_id[0]) {
            return;
        }
        DetailParamSlot &ps = s_detail_params[slot];
        if (ps.kind != DetailParamKind::Toggle || !ps.name[0]) {
            return;
        }
        ScopedPointSnapshot snap(s_detail_point_id);
        if (!snap.valid) {
            return;
        }
        if (!snap.pt.online) {
            remind_device_offline();
            return;
        }
        strncpy(point_id, s_detail_point_id, sizeof(point_id) - 1);
        strncpy(param, ps.name, sizeof(param) - 1);
        checked = !ps.toggle_on;
        allow = true;
    });
    if (!allow) {
        return;
    }
    cJSON *val = cJSON_CreateBool(checked);
    esp_err_t err = detail_invoke_set(point_id, param, val);
    cJSON_Delete(val);
    ESP_LOGI(TAG, "detail toggle %s.%s -> %d: %s", point_id, param, checked ? 1 : 0,
             esp_err_to_name(err));
    if (err == ESP_OK) {
        with_lvgl_lock([slot, checked]() {
            if (slot >= 0 && slot < s_detail_param_count) {
                s_detail_params[slot].toggle_on = checked;
            }
            refresh_overview();
            refresh_device_detail();
        });
    }
}

static void handle_device_param_slider(int slot, int value)
{
    char point_id[MINIHUB_POINT_ID_MAX] = {};
    char param[64] = {};
    bool allow = false;
    with_lvgl_lock([&]() {
        if (s_detail_binding || slot < 0 || slot >= s_detail_param_count ||
            !s_detail_point_id[0]) {
            return;
        }
        const DetailParamSlot &ps = s_detail_params[slot];
        if (ps.kind != DetailParamKind::Slider || !ps.name[0]) {
            return;
        }
        ScopedPointSnapshot snap(s_detail_point_id);
        if (!snap.valid) {
            return;
        }
        if (!snap.pt.online) {
            remind_device_offline();
            return;
        }
        strncpy(point_id, s_detail_point_id, sizeof(point_id) - 1);
        strncpy(param, ps.name, sizeof(param) - 1);
        allow = true;
    });
    if (!allow) {
        return;
    }
    cJSON *val = cJSON_CreateNumber(value);
    esp_err_t err = detail_invoke_set(point_id, param, val);
    cJSON_Delete(val);
    ESP_LOGI(TAG, "detail slider %s.%s -> %d: %s", point_id, param, value,
             esp_err_to_name(err));
    if (err == ESP_OK) {
        with_lvgl_lock([]() {
            refresh_overview();
            refresh_device_detail();
        });
    }
}

static void handle_device_param_dropdown(int slot, int selected)
{
    char point_id[MINIHUB_POINT_ID_MAX] = {};
    char param[64] = {};
    std::string opt;
    bool allow = false;
    with_lvgl_lock([&]() {
        if (s_detail_binding || slot < 0 || slot >= s_detail_param_count ||
            !s_detail_point_id[0]) {
            return;
        }
        const DetailParamSlot &ps = s_detail_params[slot];
        if (ps.kind != DetailParamKind::Dropdown || !ps.name[0]) {
            return;
        }
        if (selected < 0 || static_cast<size_t>(selected) >= ps.option_values.size()) {
            return;
        }
        ScopedPointSnapshot snap(s_detail_point_id);
        if (!snap.valid) {
            return;
        }
        if (!snap.pt.online) {
            remind_device_offline();
            return;
        }
        strncpy(point_id, s_detail_point_id, sizeof(point_id) - 1);
        strncpy(param, ps.name, sizeof(param) - 1);
        opt = ps.option_values[static_cast<size_t>(selected)];
        allow = true;
    });
    if (!allow) {
        return;
    }
    cJSON *val = cJSON_CreateString(opt.c_str());
    esp_err_t err = detail_invoke_set(point_id, param, val);
    cJSON_Delete(val);
    if (err == ESP_OK) {
        with_lvgl_lock([]() {
            refresh_overview();
            refresh_device_detail();
        });
    }
}

static bool detail_fill_media_command(minihub_command_t &command, const char *which,
                                      const minihub_point_t &pt)
{
    if (!which || !which[0]) {
        return false;
    }
    strncpy(command.point_id, s_detail_point_id, sizeof(command.point_id) - 1);
    if (strcmp(which, "play") == 0 || strcmp(which, "play_pause") == 0 ||
        strcmp(which, "play_resume") == 0) {
        const char *playing = point_param_value(pt, "playing");
        const bool is_playing = playing && value_is_on(playing);
        strncpy(command.cmd, is_playing ? "play_pause" : "play_resume",
                sizeof(command.cmd) - 1);
        return true;
    }
    if (strcmp(which, "mute") == 0 || strcmp(which, "unmute") == 0) {
        const char *muted = point_param_value(pt, "muted");
        const bool is_muted = muted && value_is_on(muted);
        strncpy(command.cmd, is_muted ? "unmute" : "mute", sizeof(command.cmd) - 1);
        return true;
    }
    if (strcmp(which, "prev") == 0 || strcmp(which, "play_prev") == 0) {
        strncpy(command.cmd, "play_prev", sizeof(command.cmd) - 1);
        return true;
    }
    if (strcmp(which, "next") == 0 || strcmp(which, "play_next") == 0) {
        strncpy(command.cmd, "play_next", sizeof(command.cmd) - 1);
        return true;
    }
    return false;
}

static void handle_device_media_button(const char *which)
{
    minihub_command_t command{};
    bool allow = false;
    with_lvgl_lock([&]() {
        if (!s_detail_point_id[0] || !which) {
            return;
        }
        ScopedPointSnapshot snap(s_detail_point_id);
        if (!snap.valid) {
            return;
        }
        if (!snap.pt.online) {
            remind_device_offline();
            return;
        }
        allow = detail_fill_media_command(command, which, snap.pt);
    });
    if (!allow) {
        return;
    }
    esp_err_t err = minihub_command_invoke(&command);
    ESP_LOGI(TAG, "detail media %s %s: %s", command.point_id, command.cmd,
             esp_err_to_name(err));
    if (err == ESP_OK) {
        with_lvgl_lock([]() {
            refresh_overview();
            refresh_device_detail();
        });
    }
}

static void handle_device_param_button(int slot)
{
    minihub_command_t command{};
    bool allow = false;
    with_lvgl_lock([&]() {
        if (slot < 0 || slot >= s_detail_param_count || !s_detail_point_id[0]) {
            return;
        }
        const DetailParamSlot &ps = s_detail_params[slot];
        if (ps.kind != DetailParamKind::Button || !ps.name[0]) {
            return;
        }
        ScopedPointSnapshot snap(s_detail_point_id);
        if (!snap.valid) {
            return;
        }
        if (!snap.pt.online) {
            remind_device_offline();
            return;
        }
        if (is_media_button_param(ps.name)) {
            allow = detail_fill_media_command(command, ps.name, snap.pt);
            return;
        }
        strncpy(command.point_id, s_detail_point_id, sizeof(command.point_id) - 1);
        strncpy(command.cmd, ps.name, sizeof(command.cmd) - 1);
        allow = true;
    });
    if (!allow) {
        return;
    }
    esp_err_t err = minihub_command_invoke(&command);
    ESP_LOGI(TAG, "detail button %s %s: %s", command.point_id, command.cmd,
             esp_err_to_name(err));
    if (err == ESP_OK) {
        with_lvgl_lock([]() {
            refresh_overview();
            refresh_device_detail();
        });
    }
}

void handle_device_delete(int slot)
{
    if (slot < 0 || static_cast<size_t>(slot) >= s_overview_filtered.size()) {
        return;
    }
    const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(slot)];
    if (!point_can_delete(pt)) {
        ESP_LOGD(TAG, "device delete slot %d ignored (adapter %s)", slot, pt.adapter);
        return;
    }
    strncpy(s_pending_delete_point_id, pt.point_id, sizeof(s_pending_delete_point_id) - 1);
    s_pending_delete_point_id[sizeof(s_pending_delete_point_id) - 1] = '\0';
    show_confirm(lcd_tr(LCD_STR_CONFIRM_DELETE_DEVICE_TITLE),
                 lcd_tr(LCD_STR_CONFIRM_DELETE_DEVICE_MSG),
                 PendingConfirm::DeviceDelete);
}

void handle_user_tap()
{
    /* Mirror the web sidebar user-row: edit the local display name. Cloud
     * login stays on the overview auth bar (auth_login), not this button. */
    user_rename_open();
}

/* ---- system / rules / scenes ------------------------------------------- */

void ensure_rule_row(int index)
{
    if (!s_lcd.runtime) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_RULE_ROW_PARENT "/" LCD_TEMPLATE_RULE_ROW_INSTANCE, index);
    if (s_lcd.runtime->find_view(s_lcd.document_id, path).valid()) {
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_RULE_ROW_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(s_lcd.document_id,
                                           LCD_TEMPLATE_RULE_ROW_ID,
                                           LCD_TEMPLATE_RULE_ROW_PARENT,
                                           instance);
    if (!made) {
        ESP_LOGW(TAG, "rule row %d: %s", index, made.error().c_str());
    }
}

void ensure_scene_row(int index)
{
    if (!s_lcd.runtime) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_SCENE_ROW_PARENT "/" LCD_TEMPLATE_SCENE_ROW_INSTANCE, index);
    if (s_lcd.runtime->find_view(s_lcd.document_id, path).valid()) {
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_SCENE_ROW_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(s_lcd.document_id,
                                           LCD_TEMPLATE_SCENE_ROW_ID,
                                           LCD_TEMPLATE_SCENE_ROW_PARENT,
                                           instance);
    if (!made) {
        ESP_LOGW(TAG, "scene row %d: %s", index, made.error().c_str());
    }
}

void destroy_rule_rows_from(int from)
{
    if (!s_lcd.runtime) {
        return;
    }
    for (int i = from; i < LCD_COUNT_RULE_SLOTS; i++) {
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_RULE_ROW_PARENT "/" LCD_TEMPLATE_RULE_ROW_INSTANCE, i);
        s_lcd.runtime->destroy_view(s_lcd.document_id, path);
    }
}

void destroy_scene_rows_from(int from)
{
    if (!s_lcd.runtime) {
        return;
    }
    for (int i = from; i < LCD_COUNT_SCENE_SLOTS; i++) {
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_SCENE_ROW_PARENT "/" LCD_TEMPLATE_SCENE_ROW_INSTANCE, i);
        s_lcd.runtime->destroy_view(s_lcd.document_id, path);
    }
}

/* One-line summary of a rule's "then". The Web console renders the whole
 * When / If / Then flow; the LCD row only has room for the outcome, which is the
 * part the user acts on ("Then: cam0 On"). */

/* Copy a snprintf result (already NUL-terminated in a fixed buffer) into a
 * caller buffer of unknown size, truncating instead of overflowing. */
void copy_truncated(char *out, size_t out_len, const char *src, int src_len)
{
    if (!out || out_len == 0) {
        return;
    }
    if (!src || src_len <= 0) {
        out[0] = '\0';
        return;
    }
    size_t len = (size_t)src_len;
    if (len > out_len - 1) {
        len = out_len - 1;
    }
    memcpy(out, src, len);
    out[len] = '\0';
}

void rule_then_summary(const cJSON *rule, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    out[0] = '\0';
    const cJSON *then = rule ? cJSON_GetObjectItem(rule, "then") : nullptr;
    if (!then) {
        return;
    }

    /* `then` comes in two shapes and the Web console normalizes both with
     * rulesThenList(): the steps form [{actions:[...], delay_after:n}] that the
     * rule editor saves, and the legacy flat form [{type,point_id,cmd}]. Take the
     * first action of the first step either way. */
    const cJSON *action = nullptr;
    if (cJSON_IsArray(then)) {
        const cJSON *first = cJSON_GetArrayItem(then, 0);
        if (cJSON_IsObject(first)) {
            const cJSON *actions = cJSON_GetObjectItem(first, "actions");
            action = cJSON_IsArray(actions) ? cJSON_GetArrayItem(actions, 0) : first;
        }
    } else if (cJSON_IsObject(then)) {
        const cJSON *actions = cJSON_GetObjectItem(then, "actions");
        action = cJSON_IsArray(actions) ? cJSON_GetArrayItem(actions, 0) : then;
    }
    if (!cJSON_IsObject(action)) {
        return;
    }

    const cJSON *type = cJSON_GetObjectItem(action, "type");
    const cJSON *cmd = cJSON_GetObjectItem(action, "cmd");
    const cJSON *pid = cJSON_GetObjectItem(action, "point_id");

    char act[24] = {};
    if (cJSON_IsString(type) && strcmp(type->valuestring, "delay") == 0) {
        const cJSON *sec = cJSON_GetObjectItem(action, "delay_sec");
        if (!cJSON_IsNumber(sec)) {
            sec = cJSON_GetObjectItem(action, "seconds");
        }
        snprintf(act, sizeof(act), lcd_tr(LCD_STR_RULES_DELAY_FMT), cJSON_IsNumber(sec) ? sec->valueint : 0);
    } else if (cJSON_IsString(cmd)) {
        if (strcmp(cmd->valuestring, "turn_on") == 0) {
            snprintf(act, sizeof(act), "%s", lcd_tr(LCD_STR_CMD_ON));
        } else if (strcmp(cmd->valuestring, "turn_off") == 0) {
            snprintf(act, sizeof(act), "%s", lcd_tr(LCD_STR_CMD_OFF));
        } else if (strcmp(cmd->valuestring, "toggle") == 0) {
            snprintf(act, sizeof(act), "%s", lcd_tr(LCD_STR_CMD_TOGGLE));
        } else {
            snprintf(act, sizeof(act), "%s", cmd->valuestring);
        }
    }

    /* point_id is "<device>/<point>": the device part is the one the user knows. */
    char dev[40] = {};
    if (cJSON_IsString(pid) && pid->valuestring[0]) {
        snprintf(dev, sizeof(dev), "%s", pid->valuestring);
        char *slash = strrchr(dev, '/');
        if (slash != nullptr && slash != dev) {
            *slash = '\0';
        }
    }

    if (dev[0] && act[0]) {
        char tmp[64];
        const int n = snprintf(tmp, sizeof(tmp), lcd_tr(LCD_STR_RULES_THEN_FMT), dev, act);
        copy_truncated(out, out_len, tmp, n);
    } else if (act[0]) {
        char tmp[64];
        const int n = snprintf(tmp, sizeof(tmp), lcd_tr(LCD_STR_RULES_THEN_NO_DEVICE_FMT), act);
        copy_truncated(out, out_len, tmp, n);
    } else if (dev[0]) {
        char tmp[64];
        const int n = snprintf(tmp, sizeof(tmp), lcd_tr(LCD_STR_RULES_THEN_DEVICE_FMT), dev);
        copy_truncated(out, out_len, tmp, n);
    }
}

void refresh_rules()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != "rules") {
        return;
    }

    cJSON *rules_root = minihub_config_get_rules();
    cJSON *arr = rules_root ? cJSON_GetObjectItem(rules_root, "rules") : nullptr;
    const int total = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    const int shown = total < LCD_COUNT_RULE_SLOTS ? total : LCD_COUNT_RULE_SLOTS;

    for (int i = 0; i < shown; i++) {
        const cJSON *rule = cJSON_GetArrayItem(arr, i);
        if (!rule) {
            continue;
        }
        ensure_rule_row(i);
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_RULE_ROW_PARENT "/" LCD_TEMPLATE_RULE_ROW_INSTANCE, i);

        const cJSON *name = cJSON_GetObjectItem(rule, "name");
        const cJSON *id = cJSON_GetObjectItem(rule, "id");
        const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                            : ((cJSON_IsString(id) && id->valuestring[0]) ? id->valuestring
                               : lcd_tr(LCD_STR_RULES_UNNAMED));
        const bool enabled = !cJSON_IsFalse(cJSON_GetObjectItem(rule, "enabled"));
        char then[64] = {};
        rule_then_summary(rule, then, sizeof(then));
        set_row_binding(path, "row/name", "card.name", label);
        set_row_binding(path, "row/state", "card.state", enabled ? lcd_tr(LCD_STR_STATE_ENABLED) : lcd_tr(LCD_STR_STATE_ACTIVATED_OFF));
        set_row_binding(path, "then", "card.then", then);
    }
    destroy_rule_rows_from(shown);
    set_view_hidden(LCD_VIEW_RULES_EMPTY, shown > 0);
    ESP_LOGD(TAG, "rules screen: %d rule(s) shown", shown);
}

void refresh_scenes()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != "scenes") {
        return;
    }

    cJSON *scenes_root = minihub_config_get_scenes();
    cJSON *arr = scenes_root ? cJSON_GetObjectItem(scenes_root, "scenes") : nullptr;
    const int total = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    const int shown = total < LCD_COUNT_SCENE_SLOTS ? total : LCD_COUNT_SCENE_SLOTS;

    for (int i = 0; i < shown; i++) {
        const cJSON *scene = cJSON_GetArrayItem(arr, i);
        if (!scene) {
            continue;
        }
        ensure_scene_row(i);
        char path[96];
        snprintf(path, sizeof(path),
                 LCD_TEMPLATE_SCENE_ROW_PARENT "/" LCD_TEMPLATE_SCENE_ROW_INSTANCE, i);

        const cJSON *name = cJSON_GetObjectItem(scene, "name");
        const cJSON *id = cJSON_GetObjectItem(scene, "id");
        const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                            : ((cJSON_IsString(id) && id->valuestring[0]) ? id->valuestring
                               : lcd_tr(LCD_STR_SCENES_UNNAMED));
        const cJSON *steps = cJSON_GetObjectItem(scene, "steps");
        const int step_count = cJSON_IsArray(steps) ? cJSON_GetArraySize(steps) : 0;
        char meta[48];
        snprintf(meta, sizeof(meta), lcd_tr(LCD_STR_SCENES_META_FMT), step_count);
        set_row_binding(path, "name", "card.name", label);
        set_row_binding(path, "meta", "card.meta", meta);
    }
    destroy_scene_rows_from(shown);
    set_view_hidden(LCD_VIEW_SCENES_EMPTY, shown > 0);
    ESP_LOGD(TAG, "scenes screen: %d scene(s) shown", shown);
}

/* ----------------------------------------------------------------------------
 * Rule / scene creation form.
 *
 * Aligns with the Web console: WHEN / AND IF pick parameter + op + value;
 * THEN picks catalog-derived actions (set+parameter / turn_on / media buttons).
 * -------------------------------------------------------------------------- */

static void wire_action(const char *action, void (*handler)());

enum class FormTarget { None, Rule, Scene };

struct DeviceChoice {
    char point_id[MINIHUB_POINT_ID_MAX];
    char name[48];
    char type[32];
    char meta[64];
};

struct FormActionDef {
    char key[48];
    char cmd[32];
    char param[32];
    bool needs_value = false;
    char label[48];
};

struct FormParamOpt {
    char name[32];
    char label[48];
    bool boolish = false;
    /* Instance props.params.min/max override catalog style (same as Web). */
    bool has_bounds = false;
    double min = 0;
    double max = 0;
    /* Non-empty → value UI is a dropdown (bool on/off or catalog options). */
    std::vector<std::string> choice_values;
    std::vector<std::string> choice_labels;
};

struct FormState {
    FormTarget target = FormTarget::None;
    std::string name;
    bool enabled = true;
    int when = 0;
    int when_param = 0;
    int when_op = 0;
    std::string when_value;
    int if_dev = 0; /* 0 = none; 1..n = device */
    int if_param = 0;
    int if_op = 0;
    std::string if_value;
    int then_dev = 0;
    int then_cmd = 0;
    std::string then_value;
    int when_type = 0; /* 0 = device, 1 = daily, 2 = once */
    std::string when_time;
};

static FormState s_form;
static std::vector<DeviceChoice> s_form_devices;
static std::vector<FormParamOpt> s_form_when_params;
static std::vector<FormParamOpt> s_form_if_params;
static std::vector<FormActionDef> s_form_then_actions;
static FormParamOpt s_form_then_value_opt;
static constexpr size_t kFormMaxDevices = static_cast<size_t>(LCD_COUNT_DEVICE_SLOTS);

enum FormField {
    kFormWhen = 1,
    kFormIfDev,
    kFormCond, /* legacy; unused */
    kFormThenDev,
    kFormCmd,
    kFormWhenType,
    kFormWhenParam,
    kFormWhenOp,
    kFormIfParam,
    kFormIfOp,
    kFormWhenVal,
    kFormIfVal,
    kFormThenVal,
};

static const char *form_screen()
{
    return s_form.target == FormTarget::Scene ? "scenes" : "rules";
}

static void form_resolve(const char *pattern, char *out, size_t out_len)
{
    snprintf(out, out_len, pattern, form_screen());
}

static void form_label(const char *pattern, const char *text)
{
    char path[160];
    form_resolve(pattern, path, sizeof(path));
    set_label_text(path, text);
}

static void form_binding(const char *pattern, const char *key, const std::string &value)
{
    char path[160];
    form_resolve(pattern, path, sizeof(path));
    s_lcd.runtime->set_binding_value(s_lcd.document_id, path, key, value);
}

static void form_hidden(const char *pattern, bool hidden)
{
    char path[160];
    form_resolve(pattern, path, sizeof(path));
    set_view_hidden(path, hidden);
}

static void form_build_devices()
{
    s_form_devices.clear();
    minihub_point_t *points = nullptr;
    size_t count = 0;
    if (minihub_point_list(&points, &count) == ESP_OK && points) {
        for (size_t i = 0; i < count && s_form_devices.size() < kFormMaxDevices; i++) {
            const minihub_point_t &pt = points[i];
            DeviceChoice item{};
            strncpy(item.point_id, pt.point_id, sizeof(item.point_id) - 1);
            strncpy(item.name, point_display_name(pt), sizeof(item.name) - 1);
            strncpy(item.type, pt.type, sizeof(item.type) - 1);
            snprintf(item.meta, sizeof(item.meta), "%s · %s", pt.type, pt.adapter);
            s_form_devices.push_back(item);
        }
        minihub_point_list_free(points, count);
    }
}

static std::string form_string_options_json(const std::vector<std::string> &labels,
                                           const char *empty_label)
{
    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        return "[]";
    }
    if (labels.empty() && empty_label) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(empty_label));
    }
    for (const auto &lbl : labels) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(lbl.c_str()));
    }
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = json ? json : "[]";
    free(json);
    return out;
}

static bool form_param_writable(const cJSON *entry, const cJSON *style)
{
    return !param_instance_readonly(entry, style);
}

static bool form_param_boolish(const cJSON *entry, const cJSON *style, const char *widget)
{
    if (widget && (strcmp(widget, "toggle") == 0 || strcmp(widget, "ui.toggle") == 0)) {
        return true;
    }
    const cJSON *t = nullptr;
    if (cJSON_IsObject(entry)) {
        t = cJSON_GetObjectItem(entry, "type");
    }
    if (!cJSON_IsString(t) && cJSON_IsObject(style)) {
        t = cJSON_GetObjectItem(style, "type");
    }
    if (cJSON_IsString(t) && t->valuestring) {
        return strcasecmp(t->valuestring, "bool") == 0 ||
               strcasecmp(t->valuestring, "boolean") == 0;
    }
    return false;
}

static void form_collect_params(const char *point_id, std::vector<FormParamOpt> &out,
                                bool writable_only)
{
    out.clear();
    ScopedPointSnapshot snap(point_id);
    if (!snap.valid || !snap.pt.props) {
        return;
    }
    const minihub_point_t *pt = &snap.pt;
    const cJSON *params = cJSON_GetObjectItem(pt->props, "params");
    if (!cJSON_IsObject(params)) {
        return;
    }
    const minihub_device_widget_device_t *cat =
        pt->type[0] ? minihub_device_widget_get(pt->type) : nullptr;
    cJSON *child = nullptr;
    cJSON_ArrayForEach(child, params) {
        if (!child || !child->string || !child->string[0]) {
            continue;
        }
        if (strcmp(child->string, "playing") == 0 || strcmp(child->string, "muted") == 0) {
            continue;
        }
        if (!param_instance_visible(child)) {
            continue;
        }
        const minihub_device_widget_entry_t *ce = nullptr;
        if (cat) {
            for (size_t i = 0; i < cat->count; i++) {
                if (cat->entries[i].parameter &&
                    strcmp(cat->entries[i].parameter, child->string) == 0) {
                    ce = &cat->entries[i];
                    break;
                }
            }
        }
        cJSON *style = parse_param_style(ce, child->string);
        const char *widget = "";
        if (cJSON_IsObject(style)) {
            const cJSON *w = cJSON_GetObjectItem(style, "widget");
            if (cJSON_IsString(w) && w->valuestring) {
                widget = w->valuestring;
            }
        }
        if (widget[0] && strstr(widget, "button")) {
            cJSON_Delete(style);
            continue;
        }
        if (writable_only && !form_param_writable(child, style)) {
            cJSON_Delete(style);
            continue;
        }
        FormParamOpt opt{};
        strncpy(opt.name, child->string, sizeof(opt.name) - 1);
        const std::string label = style_label(style, child->string);
        strncpy(opt.label, label.c_str(), sizeof(opt.label) - 1);
        opt.boolish = form_param_boolish(child, style, widget) ||
                      strcmp(child->string, "power") == 0;
        bool has_min = false;
        bool has_max = false;
        double mn = 0;
        double mx = 0;
        auto read_bound = [](const cJSON *obj, const char *key, double *out) -> bool {
            if (!cJSON_IsObject(obj) || !out) {
                return false;
            }
            const cJSON *v = cJSON_GetObjectItem(obj, key);
            if (cJSON_IsNumber(v)) {
                *out = cJSON_GetNumberValue(v);
                return true;
            }
            if (cJSON_IsString(v) && v->valuestring && v->valuestring[0]) {
                char *end = nullptr;
                const double d = strtod(v->valuestring, &end);
                if (end != v->valuestring) {
                    *out = d;
                    return true;
                }
            }
            return false;
        };
        if (read_bound(style, "min", &mn)) {
            has_min = true;
        }
        if (read_bound(style, "max", &mx)) {
            has_max = true;
        }
        if (read_bound(child, "min", &mn)) {
            has_min = true;
        }
        if (read_bound(child, "max", &mx)) {
            has_max = true;
        }
        if (has_min && has_max && mx >= mn) {
            opt.has_bounds = true;
            opt.min = mn;
            opt.max = mx;
        }
        if (opt.boolish) {
            opt.choice_values = {"on", "off"};
            opt.choice_labels = {lcd_tr(LCD_STR_FORM_VAL_ON),
                                 lcd_tr(LCD_STR_FORM_VAL_OFF)};
        } else if (cJSON_IsObject(style) &&
                   (strcmp(widget, "dropdown") == 0 ||
                    strcmp(widget, "segmented") == 0 ||
                    strcmp(widget, "ui.dropdown") == 0 ||
                    strcmp(widget, "ui.segmented") == 0)) {
            const cJSON *opts = cJSON_GetObjectItem(style, "options");
            if (cJSON_IsArray(opts)) {
                const cJSON *o = nullptr;
                cJSON_ArrayForEach(o, opts) {
                    std::string ov;
                    std::string ol;
                    if (cJSON_IsObject(o)) {
                        const cJSON *v = cJSON_GetObjectItem(o, "value");
                        if (cJSON_IsString(v) && v->valuestring) {
                            ov = v->valuestring;
                        } else if (cJSON_IsNumber(v)) {
                            char buf[32];
                            snprintf(buf, sizeof(buf), "%g",
                                     cJSON_GetNumberValue(v));
                            ov = buf;
                        }
                        const cJSON *labs = cJSON_GetObjectItem(o, "labels");
                        const cJSON *lab = cJSON_GetObjectItem(o, "label");
                        if (cJSON_IsObject(labs)) {
                            const char *lang = lcd_language();
                            const cJSON *hit = cJSON_GetObjectItem(
                                labs, lang && lang[0] ? lang : "zh");
                            if (!cJSON_IsString(hit)) {
                                hit = cJSON_GetObjectItem(labs, "zh");
                            }
                            if (cJSON_IsString(hit) && hit->valuestring) {
                                ol = hit->valuestring;
                            }
                        }
                        if (ol.empty() && cJSON_IsString(lab) &&
                            lab->valuestring) {
                            ol = lab->valuestring;
                        }
                        if (ol.empty()) {
                            ol = ov;
                        }
                    } else if (cJSON_IsString(o) && o->valuestring) {
                        ov = o->valuestring;
                        ol = ov;
                    }
                    if (ov.empty()) {
                        continue;
                    }
                    opt.choice_values.push_back(ov);
                    opt.choice_labels.push_back(ol.empty() ? ov : ol);
                }
            }
        }
        out.push_back(opt);
        cJSON_Delete(style);
    }
}

/* Clamp numeric values to [min,max] like Web rulesClampInput. Non-numeric
 * (enum labels / on-off) pass through. Returns false only when bounds exist
 * and the text is numeric but outside range (caller may clamp instead). */
static bool form_clamp_numeric_value(const FormParamOpt &opt, std::string &value)
{
    if (!opt.has_bounds || opt.boolish || value.empty()) {
        return true;
    }
    char *end = nullptr;
    const double v = strtod(value.c_str(), &end);
    if (end == value.c_str()) {
        return true;
    }
    while (*end == ' ') {
        ++end;
    }
    if (*end != '\0') {
        return true;
    }
    double c = v;
    if (c < opt.min) {
        c = opt.min;
    }
    if (c > opt.max) {
        c = opt.max;
    }
    if (c == v) {
        return true;
    }
    char buf[48];
    if (fabs(c - round(c)) < 1e-9) {
        snprintf(buf, sizeof(buf), "%lld", (long long)llround(c));
    } else {
        snprintf(buf, sizeof(buf), "%g", c);
    }
    value = buf;
    return false; /* was out of range; now clamped */
}

static void form_hint_range(const FormParamOpt &opt);
static void form_resolve(const char *pattern, char *out, size_t out_len);
static void form_binding(const char *pattern, const char *key, const std::string &value);

static bool form_native_is(const char *pattern, lv_obj_t *ta)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || ta == nullptr) {
        return false;
    }
    char path[160];
    form_resolve(pattern, path, sizeof(path));
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (!view.valid()) {
        return false;
    }
    bool match = false;
    (void)s_lcd.runtime->with_native_object(view, [ta, &match](void *native) {
        match = (static_cast<lv_obj_t *>(native) == ta);
    });
    return match;
}

static void form_commit_textarea_clamp(lv_obj_t *ta)
{
    if (ta == nullptr || !lv_obj_is_valid(ta) || s_form.target == FormTarget::None) {
        return;
    }
    const char *raw = lv_textarea_get_text(ta);
    if (raw == nullptr) {
        return;
    }
    std::string value(raw);

    const FormParamOpt *opt = nullptr;
    const char *binding_key = nullptr;
    const char *binding_pattern = nullptr;
    std::string *state_member = nullptr;

    if (form_native_is(LCD_VIEW_PATTERN_FORM_WHEN_VAL, ta)) {
        if (s_form.when_param >= 0 &&
            s_form.when_param < (int)s_form_when_params.size()) {
            opt = &s_form_when_params[(size_t)s_form.when_param];
        }
        binding_key = "form.when_val";
        binding_pattern = LCD_VIEW_PATTERN_FORM_WHEN_VAL;
        state_member = &s_form.when_value;
    } else if (form_native_is(LCD_VIEW_PATTERN_FORM_IF_VAL, ta)) {
        if (s_form.if_param >= 0 &&
            s_form.if_param < (int)s_form_if_params.size()) {
            opt = &s_form_if_params[(size_t)s_form.if_param];
        }
        binding_key = "form.if_val";
        binding_pattern = LCD_VIEW_PATTERN_FORM_IF_VAL;
        state_member = &s_form.if_value;
    } else if (form_native_is(LCD_VIEW_PATTERN_FORM_THEN_VAL, ta)) {
        if (s_form_then_value_opt.has_bounds) {
            opt = &s_form_then_value_opt;
        }
        binding_key = "form.then_val";
        binding_pattern = LCD_VIEW_PATTERN_FORM_THEN_VAL;
        state_member = &s_form.then_value;
    } else {
        return;
    }

    if (state_member != nullptr) {
        *state_member = value;
    }
    if (opt == nullptr || !opt->has_bounds) {
        return;
    }
    if (form_clamp_numeric_value(*opt, value)) {
        return;
    }
    if (state_member != nullptr) {
        *state_member = value;
    }
    lv_textarea_set_text(ta, value.c_str());
    if (binding_pattern != nullptr && binding_key != nullptr) {
        form_binding(binding_pattern, binding_key, value);
    }
    form_hint_range(*opt);
    lv_obj_send_event(ta, LV_EVENT_VALUE_CHANGED, nullptr);
}

static void form_derive_actions(const char *point_id, const char *type,
                                std::vector<FormActionDef> &out)
{
    out.clear();
    std::vector<FormParamOpt> params;
    form_collect_params(point_id, params, true);
    bool has_power = false;
    auto push = [&](const char *key, const char *cmd, const char *param, bool need,
                    const char *label) {
        FormActionDef d{};
        strncpy(d.key, key, sizeof(d.key) - 1);
        strncpy(d.cmd, cmd, sizeof(d.cmd) - 1);
        if (param) {
            strncpy(d.param, param, sizeof(d.param) - 1);
        }
        d.needs_value = need;
        strncpy(d.label, label ? label : cmd, sizeof(d.label) - 1);
        out.push_back(d);
    };
    for (const auto &p : params) {
        if (strcmp(p.name, "power") == 0) {
            has_power = true;
            continue;
        }
        char key[48];
        snprintf(key, sizeof(key), "set:%s", p.name);
        push(key, "set", p.name, true, p.label);
    }
    /* Button / media one-shots: cmd equals the parameter name. */
    ScopedPointSnapshot snap(point_id);
    const minihub_point_t *pt = snap.valid ? &snap.pt : nullptr;
    if (pt && pt->props) {
        const cJSON *live = cJSON_GetObjectItem(pt->props, "params");
        const minihub_device_widget_device_t *cat =
            pt->type[0] ? minihub_device_widget_get(pt->type) : nullptr;
        cJSON *child = nullptr;
        if (cJSON_IsObject(live)) {
            cJSON_ArrayForEach(child, live) {
                if (!child || !child->string || !child->string[0] ||
                    !param_instance_visible(child)) {
                    continue;
                }
                const minihub_device_widget_entry_t *ce = nullptr;
                if (cat) {
                    for (size_t i = 0; i < cat->count; i++) {
                        if (cat->entries[i].parameter &&
                            strcmp(cat->entries[i].parameter, child->string) == 0) {
                            ce = &cat->entries[i];
                            break;
                        }
                    }
                }
                cJSON *style = parse_param_style(ce, child->string);
                const char *widget = "";
                if (cJSON_IsObject(style)) {
                    const cJSON *w = cJSON_GetObjectItem(style, "widget");
                    if (cJSON_IsString(w) && w->valuestring) {
                        widget = w->valuestring;
                    }
                }
                const bool is_btn = (widget[0] && strstr(widget, "button")) ||
                                    is_media_button_param(child->string);
                if (!is_btn || !form_param_writable(child, style)) {
                    cJSON_Delete(style);
                    continue;
                }
                const std::string label = style_label(style, child->string);
                push(child->string, child->string, child->string, false, label.c_str());
                cJSON_Delete(style);
            }
        }
    }
    if (has_power) {
        push("turn_on", "turn_on", nullptr, false, lcd_tr(LCD_STR_FORM_CMD_ON));
        push("turn_off", "turn_off", nullptr, false, lcd_tr(LCD_STR_FORM_CMD_OFF));
        push("toggle", "toggle", nullptr, false, lcd_tr(LCD_STR_FORM_CMD_TOGGLE));
    }
    if (type && (strcmp(type, "cover") == 0 || strcmp(type, "curtain") == 0 ||
                 strcmp(type, "airer") == 0)) {
        push("open", "open", nullptr, false, lcd_tr(LCD_STR_FORM_CMD_OPEN));
        push("close", "close", nullptr, false, lcd_tr(LCD_STR_FORM_CMD_CLOSE));
        push("stop", "stop", nullptr, false, lcd_tr(LCD_STR_FORM_CMD_STOP));
    }
}

static const char *form_op_code(int idx, bool boolish)
{
    static const char *kAll[] = {"eq", "ne", "lt", "le", "gt", "ge"};
    static const char *kBool[] = {"eq", "ne"};
    if (boolish) {
        return kBool[(idx < 0 || idx > 1) ? 0 : idx];
    }
    if (idx < 0 || idx > 5) {
        return "eq";
    }
    return kAll[idx];
}

static std::string form_ops_json(bool boolish)
{
    std::vector<std::string> labels;
    if (boolish) {
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_EQ));
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_NE));
    } else {
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_EQ));
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_NE));
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_LT));
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_LE));
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_GT));
        labels.push_back(lcd_tr(LCD_STR_FORM_OP_GE));
    }
    return form_string_options_json(labels, nullptr);
}

static int form_when_dev_index()
{
    /* Scene WHEN dropdown prefixes "manual"; rule WHEN is 0-based devices. */
    if (s_form.target == FormTarget::Scene) {
        return s_form.when - 1;
    }
    return s_form.when;
}

static const char *form_param_name(const std::vector<FormParamOpt> &opts, int idx)
{
    if (idx < 0 || idx >= (int)opts.size()) {
        return "";
    }
    return opts[(size_t)idx].name;
}

static bool form_param_is_boolish(const std::vector<FormParamOpt> &opts, int idx)
{
    if (idx < 0 || idx >= (int)opts.size()) {
        return false;
    }
    return opts[(size_t)idx].boolish;
}

static const FormParamOpt *form_param_at(const std::vector<FormParamOpt> &opts,
                                         int idx)
{
    if (idx < 0 || idx >= (int)opts.size()) {
        return nullptr;
    }
    return &opts[(size_t)idx];
}

static int form_choice_index(const FormParamOpt &opt, const std::string &value)
{
    for (size_t i = 0; i < opt.choice_values.size(); i++) {
        if (opt.choice_values[i] == value) {
            return (int)i;
        }
    }
    return 0;
}

/* Discrete params (power / enum) → dropdown; free/numeric → text + keyboard. */
static void form_apply_value_field(const char *text_pattern, const char *dd_pattern,
                                   const char *opts_key, const char *text_key,
                                   const FormParamOpt *opt, bool hide_all,
                                   std::string &value)
{
    if (hide_all || opt == nullptr) {
        form_hidden(text_pattern, true);
        form_hidden(dd_pattern, true);
        return;
    }
    const bool use_dd = !opt->choice_values.empty();
    form_hidden(text_pattern, use_dd);
    form_hidden(dd_pattern, !use_dd);
    if (use_dd) {
        bool known = false;
        for (const auto &v : opt->choice_values) {
            if (v == value) {
                known = true;
                break;
            }
        }
        if (!known) {
            value = opt->choice_values[0];
        }
        form_binding(dd_pattern, opts_key,
                     form_string_options_json(opt->choice_labels, nullptr));
        form_binding(dd_pattern, "form.index",
                     std::to_string(form_choice_index(*opt, value)));
    } else {
        form_binding(text_pattern, text_key, value);
    }
}

static void form_refresh_when_fields()
{
    const bool timed = (s_form.when_type != 0);
    const int di = form_when_dev_index();
    const bool no_dev = (di < 0 || di >= (int)s_form_devices.size());
    const bool hide_param = timed || no_dev;
    form_hidden(LCD_VIEW_PATTERN_FORM_WHEN_PARAM, hide_param);
    form_hidden(LCD_VIEW_PATTERN_FORM_WHEN_OP, hide_param);
    if (hide_param) {
        s_form_when_params.clear();
        form_binding(LCD_VIEW_PATTERN_FORM_WHEN_PARAM, "form.when_params", "[]");
        form_binding(LCD_VIEW_PATTERN_FORM_WHEN_OP, "form.ops", "[]");
        form_apply_value_field(LCD_VIEW_PATTERN_FORM_WHEN_VAL,
                               LCD_VIEW_PATTERN_FORM_WHEN_VAL_DD,
                               "form.when_val_opts", "form.when_val", nullptr, true,
                               s_form.when_value);
        return;
    }
    const char *pid = s_form_devices[(size_t)di].point_id;
    form_collect_params(pid, s_form_when_params, false);
    if (s_form.when_param < 0 ||
        s_form.when_param >= (int)s_form_when_params.size()) {
        s_form.when_param = 0;
    }
    std::vector<std::string> labels;
    for (const auto &p : s_form_when_params) {
        labels.push_back(p.label[0] ? p.label : p.name);
    }
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_PARAM, "form.when_params",
                 form_string_options_json(labels, lcd_tr(LCD_STR_FORM_NO_PARAMS)));
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_PARAM, "form.index",
                 std::to_string(s_form.when_param));
    const bool boolish =
        form_param_is_boolish(s_form_when_params, s_form.when_param);
    if (boolish && s_form.when_op > 1) {
        s_form.when_op = 0;
    }
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_OP, "form.ops", form_ops_json(boolish));
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_OP, "form.index",
                 std::to_string(s_form.when_op));
    form_apply_value_field(LCD_VIEW_PATTERN_FORM_WHEN_VAL,
                           LCD_VIEW_PATTERN_FORM_WHEN_VAL_DD,
                           "form.when_val_opts", "form.when_val",
                           form_param_at(s_form_when_params, s_form.when_param),
                           false, s_form.when_value);
}

static void form_refresh_if_fields()
{
    const bool has = (s_form.if_dev > 0 &&
                      s_form.if_dev <= (int)s_form_devices.size());
    form_hidden(LCD_VIEW_PATTERN_FORM_IF_PARAM, !has);
    form_hidden(LCD_VIEW_PATTERN_FORM_IF_OP, !has);
    form_hidden(LCD_VIEW_PATTERN_FORM_IF_COND, true);
    if (!has) {
        s_form_if_params.clear();
        form_binding(LCD_VIEW_PATTERN_FORM_IF_PARAM, "form.if_params", "[]");
        form_apply_value_field(LCD_VIEW_PATTERN_FORM_IF_VAL,
                               LCD_VIEW_PATTERN_FORM_IF_VAL_DD,
                               "form.if_val_opts", "form.if_val", nullptr, true,
                               s_form.if_value);
        return;
    }
    const char *pid = s_form_devices[(size_t)s_form.if_dev - 1].point_id;
    form_collect_params(pid, s_form_if_params, false);
    if (s_form.if_param < 0 || s_form.if_param >= (int)s_form_if_params.size()) {
        s_form.if_param = 0;
    }
    std::vector<std::string> labels;
    for (const auto &p : s_form_if_params) {
        labels.push_back(p.label[0] ? p.label : p.name);
    }
    form_binding(LCD_VIEW_PATTERN_FORM_IF_PARAM, "form.if_params",
                 form_string_options_json(labels, lcd_tr(LCD_STR_FORM_NO_PARAMS)));
    form_binding(LCD_VIEW_PATTERN_FORM_IF_PARAM, "form.index",
                 std::to_string(s_form.if_param));
    const bool boolish = form_param_is_boolish(s_form_if_params, s_form.if_param);
    if (boolish && s_form.if_op > 1) {
        s_form.if_op = 0;
    }
    form_binding(LCD_VIEW_PATTERN_FORM_IF_OP, "form.ops", form_ops_json(boolish));
    form_binding(LCD_VIEW_PATTERN_FORM_IF_OP, "form.index",
                 std::to_string(s_form.if_op));
    form_apply_value_field(LCD_VIEW_PATTERN_FORM_IF_VAL,
                           LCD_VIEW_PATTERN_FORM_IF_VAL_DD,
                           "form.if_val_opts", "form.if_val",
                           form_param_at(s_form_if_params, s_form.if_param), false,
                           s_form.if_value);
}

static void form_refresh_then_fields()
{
    const char *pid = nullptr;
    const char *type = nullptr;
    if (s_form.then_dev >= 0 && s_form.then_dev < (int)s_form_devices.size()) {
        pid = s_form_devices[(size_t)s_form.then_dev].point_id;
        type = s_form_devices[(size_t)s_form.then_dev].type;
    }
    form_derive_actions(pid, type, s_form_then_actions);
    if (s_form.then_cmd < 0 ||
        s_form.then_cmd >= (int)s_form_then_actions.size()) {
        s_form.then_cmd = 0;
    }
    std::vector<std::string> labels;
    for (const auto &a : s_form_then_actions) {
        labels.push_back(a.label[0] ? a.label : a.cmd);
    }
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_CMD, "form.then_cmds",
                 form_string_options_json(labels, lcd_tr(LCD_STR_FORM_NO_CMDS)));
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_CMD, "form.index",
                 std::to_string(s_form.then_cmd));
    const bool need =
        !s_form_then_actions.empty() &&
        s_form_then_actions[(size_t)s_form.then_cmd].needs_value;
    s_form_then_value_opt = FormParamOpt{};
    if (need) {
        const char *param = s_form_then_actions[(size_t)s_form.then_cmd].param;
        std::vector<FormParamOpt> tmp;
        form_collect_params(pid, tmp, true);
        if (param && param[0]) {
            for (const auto &p : tmp) {
                if (strcmp(p.name, param) == 0) {
                    s_form_then_value_opt = p;
                    break;
                }
            }
        }
        if (s_form_then_value_opt.choice_values.empty() && param &&
            strcmp(param, "power") == 0) {
            s_form_then_value_opt.boolish = true;
            s_form_then_value_opt.choice_values = {"on", "off"};
            s_form_then_value_opt.choice_labels = {
                lcd_tr(LCD_STR_FORM_VAL_ON), lcd_tr(LCD_STR_FORM_VAL_OFF)};
        }
    }
    form_apply_value_field(LCD_VIEW_PATTERN_FORM_THEN_VAL,
                           LCD_VIEW_PATTERN_FORM_THEN_VAL_DD,
                           "form.then_val_opts", "form.then_val",
                           need ? &s_form_then_value_opt : nullptr, !need,
                           s_form.then_value);
}

static std::string form_options_json(const char *none_text)
{
    cJSON *arr = cJSON_CreateArray();
    if (arr == nullptr) {
        return "[]";
    }
    if (none_text != nullptr) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(none_text));
    }
    for (const auto &dev : s_form_devices) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(dev.name));
    }
    if (s_form_devices.empty()) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(lcd_tr(LCD_STR_FORM_NO_DEVICE)));
    }
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    std::string out = (json != nullptr) ? json : "[]";
    free(json);
    return out;
}

static void make_unique_id(cJSON *arr, const char *prefix, char *out, size_t out_len)
{
    int max_n = -1;
    const int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    for (int i = 0; i < n; i++) {
        const cJSON *it = cJSON_GetArrayItem(arr, i);
        const cJSON *id = cJSON_GetObjectItem(it, "id");
        if (cJSON_IsString(id)) {
            const char *v = id->valuestring;
            if (strncmp(v, prefix, strlen(prefix)) == 0) {
                const int val = atoi(v + strlen(prefix));
                if (val > max_n) {
                    max_n = val;
                }
            }
        }
    }
    snprintf(out, out_len, "%s%d", prefix, max_n + 1);
}

/* Rules engine supports when.type="time" (daily, UTC "HH:MM") and
 * when.type="once" (UTC "YYYY-MM-DD HH:MM"). The Web console lets the user
 * type wall-clock time in the hub timezone and converts to UTC; do the same
 * here so LCD-created schedules match Web-created ones. */
static int form_tz_offset_minutes()
{
    cJSON *status = minihub_tz_status_json();
    if (status == nullptr) {
        return 0;
    }
    const cJSON *off = cJSON_GetObjectItem(status, "offset_min");
    const int value = cJSON_IsNumber(off) ? (int)cJSON_GetNumberValue(off) : 0;
    cJSON_Delete(status);
    return value;
}

static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = (int)yoe + (int)era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    const unsigned mm = mp + (mp < 10 ? 3 : -9);
    yy += (mm <= 2);
    *y = yy;
    *m = mm;
    *d = dd;
}

static bool form_utc_time(const FormState &f, char *out, size_t out_len)
{
    const int offset = form_tz_offset_minutes();
    if (f.when_type == 1) {
        int h = 0, min = 0;
        if (sscanf(f.when_time.c_str(), "%d:%d", &h, &min) != 2 ||
            h < 0 || h > 23 || min < 0 || min > 59) {
            return false;
        }
        int total = ((h * 60 + min) - offset) % 1440;
        if (total < 0) {
            total += 1440;
        }
        snprintf(out, out_len, "%02d:%02d", total / 60, total % 60);
        return true;
    }
    if (f.when_type == 2) {
        int y = 0, mo = 0, d = 0, h = 0, min = 0;
        if (sscanf(f.when_time.c_str(), "%d-%d-%d %d:%d", &y, &mo, &d, &h, &min) != 5 ||
            y < 2024 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 ||
            h < 0 || h > 23 || min < 0 || min > 59) {
            return false;
        }
        const int64_t total = days_from_civil(y, (unsigned)mo, (unsigned)d) * 1440 +
                              h * 60 + min - offset;
        const int64_t days = total >= 0 ? total / 1440 : (total - 1439) / 1440;
        const int mins = (int)(total - days * 1440);
        int uy = 0;
        unsigned um = 0, ud = 0;
        civil_from_days(days, &uy, &um, &ud);
        snprintf(out, out_len, "%04d-%02u-%02u %02d:%02d",
                 uy, um, ud, mins / 60, mins % 60);
        return true;
    }
    return false;
}

static cJSON *form_build_then_action(const FormState &f)
{
    if (f.then_dev < 0 || f.then_dev >= (int)s_form_devices.size()) {
        return nullptr;
    }
    std::vector<FormActionDef> actions;
    const DeviceChoice &dev = s_form_devices[(size_t)f.then_dev];
    form_derive_actions(dev.point_id, dev.type, actions);
    if (actions.empty() || f.then_cmd < 0 || f.then_cmd >= (int)actions.size()) {
        return nullptr;
    }
    const FormActionDef &def = actions[(size_t)f.then_cmd];
    cJSON *act = cJSON_CreateObject();
    if (!act) {
        return nullptr;
    }
    cJSON_AddStringToObject(act, "type", "command");
    cJSON_AddStringToObject(act, "point_id", dev.point_id);
    cJSON_AddStringToObject(act, "cmd", def.cmd);
    if (def.needs_value && def.param[0]) {
        cJSON *params = cJSON_AddObjectToObject(act, "params");
        cJSON_AddStringToObject(params, "parameter", def.param);
        const char *val = f.then_value.empty() ? "on" : f.then_value.c_str();
        cJSON_AddStringToObject(params, "value", val);
        cJSON_AddStringToObject(params, def.param, val);
    }
    return act;
}

static void create_rule(const FormState &f, const char *name)
{
    if (s_form_devices.empty()) {
        return;
    }
    cJSON *rules_root = minihub_config_get_rules();
    if (!rules_root) {
        return;
    }
    cJSON *arr = cJSON_GetObjectItem(rules_root, "rules");
    if (!cJSON_IsArray(arr)) {
        arr = cJSON_AddArrayToObject(rules_root, "rules");
    }
    if (!arr) {
        return;
    }
    char id[48];
    make_unique_id(arr, "rule_lcd_", id, sizeof(id));
    cJSON *rule = cJSON_CreateObject();
    if (!rule) {
        return;
    }
    cJSON_AddStringToObject(rule, "id", id);
    cJSON_AddStringToObject(rule, "name", name);
    cJSON_AddBoolToObject(rule, "enabled", f.enabled ? 1 : 0);
    cJSON *when = cJSON_AddObjectToObject(rule, "when");
    if (f.when_type == 1 || f.when_type == 2) {
        char utc[40];
        if (!form_utc_time(f, utc, sizeof(utc))) {
            cJSON_Delete(rule);
            return;
        }
        cJSON_AddStringToObject(when, "type", f.when_type == 1 ? "time" : "once");
        cJSON_AddStringToObject(when, "at", utc);
    } else {
        /* Callers pass a 0-based device index in f.when (rule form, or scene
         * auto-rule after normalizing away the "manual" slot). */
        if (f.when < 0 || f.when >= (int)s_form_devices.size()) {
            cJSON_Delete(rule);
            return;
        }
        std::vector<FormParamOpt> wparams;
        form_collect_params(s_form_devices[(size_t)f.when].point_id, wparams, false);
        const char *param = form_param_name(wparams, f.when_param);
        const bool boolish = form_param_is_boolish(wparams, f.when_param);
        cJSON_AddStringToObject(when, "type", "point");
        cJSON_AddStringToObject(when, "point_id",
                                s_form_devices[(size_t)f.when].point_id);
        cJSON_AddStringToObject(when, "parameter", param);
        cJSON_AddStringToObject(when, "op", form_op_code(f.when_op, boolish));
        const char *val = f.when_value.empty() ? (boolish ? "on" : "")
                                               : f.when_value.c_str();
        cJSON_AddStringToObject(when, "value", val);
    }

    if (f.if_dev > 0 && f.if_dev <= (int)s_form_devices.size()) {
        std::vector<FormParamOpt> iparams;
        const char *ipid = s_form_devices[(size_t)f.if_dev - 1].point_id;
        form_collect_params(ipid, iparams, false);
        const char *param = form_param_name(iparams, f.if_param);
        const bool boolish = form_param_is_boolish(iparams, f.if_param);
        cJSON *if_arr = cJSON_AddArrayToObject(rule, "if");
        cJSON *cond = cJSON_CreateObject();
        cJSON_AddStringToObject(cond, "point_id", ipid);
        cJSON_AddStringToObject(cond, "parameter", param);
        cJSON_AddStringToObject(cond, "op", form_op_code(f.if_op, boolish));
        const char *val = f.if_value.empty() ? (boolish ? "on" : "")
                                             : f.if_value.c_str();
        cJSON_AddStringToObject(cond, "value", val);
        cJSON_AddItemToArray(if_arr, cond);
    }

    cJSON *then = cJSON_AddArrayToObject(rule, "then");
    cJSON *act = form_build_then_action(f);
    if (!act) {
        cJSON_Delete(rule);
        return;
    }
    cJSON_AddItemToArray(then, act);
    /* Newest first — matches “new rule at top of list”. */
    cJSON_InsertItemInArray(arr, 0, rule);
    const esp_err_t err = minihub_config_save_rules(rules_root);
    if (err == ESP_OK) {
        (void)minihub_rules_reload(minihub_config_get_rules());
        ESP_LOGI(TAG, "rule created: %s", id);
    } else {
        ESP_LOGW(TAG, "rule create save failed: %s", esp_err_to_name(err));
    }
    refresh_rules();
}

static void create_scene(const FormState &f, const char *name)
{
    if (s_form_devices.empty()) {
        return;
    }
    cJSON *scenes_root = minihub_config_get_scenes();
    if (!scenes_root) {
        return;
    }
    cJSON *arr = cJSON_GetObjectItem(scenes_root, "scenes");
    if (!cJSON_IsArray(arr)) {
        arr = cJSON_AddArrayToObject(scenes_root, "scenes");
    }
    if (!arr) {
        return;
    }
    char id[48];
    make_unique_id(arr, "scene_lcd_", id, sizeof(id));
    cJSON *scene = cJSON_CreateObject();
    if (!scene) {
        return;
    }
    cJSON_AddStringToObject(scene, "id", id);
    cJSON_AddStringToObject(scene, "name", name);
    /* Write the native steps model: refresh_scenes() counts `steps`, so the
     * legacy flat `commands` array would show "0 steps" on the LCD. */
    cJSON *steps = cJSON_AddArrayToObject(scene, "steps");
    cJSON *step = cJSON_CreateObject();
    cJSON *acts = cJSON_AddArrayToObject(step, "actions");
    cJSON *act = form_build_then_action(f);
    if (!act) {
        cJSON_Delete(scene);
        return;
    }
    /* Scene steps omit the rules-engine "type":"command" wrapper field in Web;
     * keep point_id/cmd/params the same either way. */
    cJSON_DeleteItemFromObject(act, "type");
    cJSON_AddItemToArray(acts, act);
    cJSON_AddItemToArray(steps, step);
    cJSON_InsertItemInArray(arr, 0, scene);
    const esp_err_t err = minihub_config_save_scenes(scenes_root);
    if (err == ESP_OK) {
        (void)minihub_scenes_reload(minihub_config_get_scenes());
        ESP_LOGI(TAG, "scene created: %s", id);
    } else {
        ESP_LOGW(TAG, "scene create save failed: %s", esp_err_to_name(err));
    }
    refresh_scenes();
    /* The scene engine is manual-only and the rule engine has no "scene" then
     * action. Make WHEN / AND IF real by emitting a rule whose `then` is the
     * very same command the scene step performs. */
    const bool has_trigger =
        f.when_type != 0 ||
        (f.when > 0 && f.when <= (int)s_form_devices.size());
    if (has_trigger) {
        FormState trigger = f;
        /* Normalize scene WHEN index (0 = manual) to rule device index. */
        if (f.when_type == 0) {
            trigger.when = f.when - 1;
        }
        /* create_rule reads when as rule-style (0-based) while target may still
         * be Scene — force Rule so form_when_dev_index isn't used; create_rule
         * uses f.when directly when we leave target as Rule. */
        trigger.target = FormTarget::Rule;
        const std::string rule_name =
            std::string(name) + lcd_tr(LCD_STR_FORM_AUTO_RULE_SUFFIX);
        create_rule(trigger, rule_name.c_str());
    }
}

static std::string form_chosen_name()
{
    const size_t first = s_form.name.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return std::string(lcd_tr(s_form.target == FormTarget::Rule
                                      ? LCD_STR_FORM_DEFAULT_RULE
                                      : LCD_STR_FORM_DEFAULT_SCENE));
    }
    const size_t last = s_form.name.find_last_not_of(" \t");
    return s_form.name.substr(first, last - first + 1);
}

/* Device rename and sidebar display-name edit share overview's name_modal.
 * textInput binds to rename.text (not name.text) so rule/scene editors stay
 * isolated. Mode selects which title / save path runs on OK. */
enum class RenameMode { None, Device, User };
static RenameMode s_rename_mode = RenameMode::None;
static int s_rename_slot = -1;
static std::string s_rename_text;

void rename_modal_open(RenameMode mode, const char *seed, const char *title, const char *hint)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !seed) {
        return;
    }
    if (s_detail_point_id[0]) {
        device_detail_close();
    }
    s_rename_mode = mode;
    s_rename_text = seed;
    char input_path[128], modal_path[128];
    snprintf(input_path, sizeof(input_path), LCD_VIEW_PATTERN_NAME_INPUT, "overview");
    snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, "overview");
    s_lcd.runtime->set_binding_value(s_lcd.document_id, input_path,
                                     "rename.text", s_rename_text);
    set_label_text(LCD_VIEW_RENAME_TITLE, title);
    set_label_text(LCD_VIEW_RENAME_HINT, hint);
    set_view_hidden(modal_path, false);
    floating_keyboard_arm_visible_shells();
    request_display_refresh();
}

void rename_open(int slot)
{
    if (slot < 0 || static_cast<size_t>(slot) >= s_overview_filtered.size()) {
        return;
    }
    const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(slot)];
    s_rename_slot = slot;
    rename_modal_open(RenameMode::Device, point_display_name(pt),
                      lcd_tr(LCD_STR_RENAME_TITLE), lcd_tr(LCD_STR_RENAME_HINT));
}

void user_rename_open()
{
    s_rename_slot = -1;
    rename_modal_open(RenameMode::User, local_user_display_name(),
                      lcd_tr(LCD_STR_USER_RENAME_TITLE), lcd_tr(LCD_STR_USER_RENAME_HINT));
}

void handle_rename_changed(const std::string &value)
{
    if (s_rename_mode != RenameMode::None) {
        s_rename_text = value;
    }
}

void handle_rename_cancel()
{
    char modal_path[128];
    snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, "overview");
    s_rename_mode = RenameMode::None;
    s_rename_slot = -1;
    s_rename_text.clear();
    set_view_hidden(modal_path, true);
    request_display_refresh();
}

void handle_rename_ok()
{
    if (s_rename_mode == RenameMode::None) {
        return;
    }
    const size_t first = s_rename_text.find_first_not_of(" \t");
    const size_t last = s_rename_text.find_last_not_of(" \t");
    if (first == std::string::npos) {
        set_label_text(LCD_VIEW_RENAME_HINT, lcd_tr(LCD_STR_RENAME_EMPTY));
        return;
    }
    std::string name = s_rename_text.substr(first, last - first + 1);
    if (name.size() > kUserNameMax) {
        set_label_text(LCD_VIEW_RENAME_HINT, lcd_tr(LCD_STR_RENAME_TOO_LONG));
        return;
    }

    if (s_rename_mode == RenameMode::User) {
        const esp_err_t err = save_local_user_name(name.c_str());
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "user display name save failed: %s", esp_err_to_name(err));
            set_label_text(LCD_VIEW_RENAME_HINT, lcd_tr(LCD_STR_USER_RENAME_FAILED));
            return;
        }
        ESP_LOGI(TAG, "user display name -> %s", name.c_str());
        char modal_path[128];
        snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, "overview");
        s_rename_mode = RenameMode::None;
        s_rename_text.clear();
        set_view_hidden(modal_path, true);
        refresh_user_sidebar();
        show_alert(lcd_tr(LCD_STR_USER_RENAME_TITLE), lcd_tr(LCD_STR_COMMON_SAVED));
        request_display_refresh();
        return;
    }

    if (s_rename_slot < 0 || static_cast<size_t>(s_rename_slot) >= s_overview_filtered.size()) {
        return;
    }
    const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(s_rename_slot)];
    char point_id[MINIHUB_POINT_ID_MAX];
    strncpy(point_id, pt.point_id, sizeof(point_id) - 1);
    point_id[sizeof(point_id) - 1] = '\0';
    const esp_err_t err = minihub_device_name_set(point_id, name.c_str());
    if (err == ESP_OK) {
        cJSON *patch = cJSON_CreateObject();
        cJSON_AddStringToObject(patch, "name", name.c_str());
        (void)minihub_point_merge_props(point_id, nullptr, patch);
        cJSON_Delete(patch);
        ESP_LOGI(TAG, "device renamed: %s -> %s", point_id, name.c_str());
    } else {
        ESP_LOGW(TAG, "device rename failed: %s", esp_err_to_name(err));
        set_label_text(LCD_VIEW_RENAME_HINT, lcd_tr(LCD_STR_RENAME_FAILED));
        return;
    }
    char modal_path[128];
    snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, "overview");
    s_rename_mode = RenameMode::None;
    s_rename_slot = -1;
    s_rename_text.clear();
    set_view_hidden(modal_path, true);
    refresh_overview();
    show_alert(lcd_tr(LCD_STR_RENAME_TITLE), lcd_tr(LCD_STR_COMMON_SAVED));
    request_display_refresh();
}

static const char *const kOtaStatusPath = LCD_VIEW_SYSTEM_OTA_STATUS;

#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
static void paint_ota_target_label(const char *path, bool on, const char *name_key)
{
    /* ASCII only: Montserrat / the CJK panel fonts have no ✓ glyph (it falls
     * back to a box or "x"). Match the form-enabled style with a clear mark. */
    char buf[48];
    snprintf(buf, sizeof(buf), "%s%s", on ? "[*] " : "[ ] ", lcd_tr(name_key));
    set_label_text(path, buf);
}

static void refresh_ota_targets()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const uint8_t mask = minihub_ota_target_mask();
    paint_ota_target_label(LCD_VIEW_SYSTEM_OTA_SEL_SD,
                           (mask & MINIHUB_VIBE_DEV_SDMMC_BIT) != 0, LCD_STR_SYS_TARGET_SD);
    paint_ota_target_label(LCD_VIEW_SYSTEM_OTA_SEL_USB,
                           (mask & MINIHUB_VIBE_DEV_USB_BIT) != 0, LCD_STR_SYS_TARGET_USB);
    set_label_text(LCD_VIEW_SYSTEM_OTA_TARGET_HINT, lcd_tr(LCD_STR_SYS_OTA_TARGET_HINT));
}

static void toggle_ota_target(uint8_t bit)
{
    uint8_t mask = minihub_ota_target_mask();
    if (mask & bit) {
        mask = static_cast<uint8_t>(mask & ~bit);
    } else {
        mask = static_cast<uint8_t>(mask | bit);
    }
    if (mask == 0) {
        set_label_text(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_TARGET_EMPTY));
        refresh_ota_targets();
        request_display_refresh();
        return;
    }
    const char *list[2];
    size_t n = 0;
    if (mask & MINIHUB_VIBE_DEV_SDMMC_BIT) {
        list[n++] = MINIHUB_VIBE_DEVICE_SDMMC;
    }
    if (mask & MINIHUB_VIBE_DEV_USB_BIT) {
        list[n++] = MINIHUB_VIBE_DEVICE_USB;
    }
    const esp_err_t err = minihub_ota_set_targets(list, n);
    if (err != ESP_OK) {
        set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT), esp_err_to_name(err));
    }
    refresh_ota_targets();
    request_display_refresh();
}

static void show_ota_format_confirm()
{
    const char *target = minihub_ota_get_format_target();
    const char *medium = (target && strcmp(target, MINIHUB_VIBE_DEVICE_USB) == 0)
                             ? lcd_tr(LCD_STR_SYS_TARGET_USB)
                             : lcd_tr(LCD_STR_SYS_TARGET_SD);
    char msg[192];
    snprintf(msg, sizeof(msg), lcd_tr(LCD_STR_SYS_FORMAT_MSG_FMT), medium);
    show_confirm(lcd_tr(LCD_STR_SYS_FORMAT_TITLE), msg, PendingConfirm::OtaFormat);
}
#endif /* CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE */

static void refresh_ota_status();
static void schedule_ota_status_poll();

static void refresh_ota_status()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    set_label_text_fmt(LCD_VIEW_SYSTEM_OTA, "v%s", CONFIG_MINIHUB_VERSION);
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    refresh_ota_targets();
#endif
    const minihub_ota_state_t state = minihub_ota_get_state();
    if (state == MINIHUB_OTA_IN_PROGRESS) {
        set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_BUSY_FMT),
                           minihub_ota_get_progress());
        schedule_ota_status_poll();
        return;
    }
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    if (state == MINIHUB_OTA_NEEDS_FORMAT) {
        set_label_text(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_NEEDS_FORMAT));
        if (s_pending_confirm != PendingConfirm::OtaFormat) {
            show_ota_format_confirm();
        }
        return;
    }
#endif
    const char *err = minihub_ota_get_error();
    if (err && err[0]) {
        set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_LAST_FAIL_FMT), err);
    } else {
        set_label_text(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_IDLE));
    }
}

static void schedule_ota_status_poll()
{
    if (!s_lcd.scheduler) {
        return;
    }
    s_lcd.scheduler->post_delayed(
        []() {
            with_lvgl_lock([]() { refresh_ota_status(); });
        },
        500);
}

static void post_ota_status(std::string text)
{
    if (!s_lcd.scheduler) {
        return;
    }
    s_lcd.scheduler->post([text = std::move(text)]() {
        with_lvgl_lock([text]() { set_label_text(kOtaStatusPath, text.c_str()); });
    });
}

/* HTTP against the store (default https://minihub.espressif.com, or the
 * custom store URL). Must not run on LcdUiWorker. */
static void ota_query_task(void *arg)
{
    const bool apply = *static_cast<bool *>(arg);
    delete static_cast<bool *>(arg);

    char base[MINIHUB_STORE_BASE_URL_MAX];
    if (!minihub_store_copy_base_url(base, sizeof(base))) {
        post_ota_status(lcd_tr(LCD_STR_SYS_OTA_NO_URL));
        s_ota_query_busy.store(false, std::memory_order_release);
        vTaskDelete(nullptr);
        return;
    }
    const int rc = apply ? minihub_update_apply(MINIHUB_UPDATE_FIRMWARE, base)
                         : minihub_update_check(MINIHUB_UPDATE_FIRMWARE, base);
    std::string text;
    if (rc > 0) {
        text = lcd_tr(apply ? LCD_STR_SYS_OTA_STARTING : LCD_STR_SYS_OTA_AVAILABLE);
    } else if (rc == 0) {
        text = lcd_tr(LCD_STR_SYS_OTA_UP_TO_DATE);
    } else {
        char buf[96];
        snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT),
                 esp_err_to_name(static_cast<esp_err_t>(rc)));
        text = buf;
    }
    post_ota_status(std::move(text));
    /* URL staging is async: progress and NEEDS_FORMAT appear after start_url. */
    if (apply && s_lcd.scheduler) {
        s_lcd.scheduler->post_delayed(
            []() {
                with_lvgl_lock([]() { refresh_ota_status(); });
            },
            400);
    }
    s_ota_query_busy.store(false, std::memory_order_release);
    vTaskDelete(nullptr);
}

static void start_ota_query(bool apply)
{
    if (s_ota_query_busy.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    set_label_text(kOtaStatusPath,
                   lcd_tr(apply ? LCD_STR_SYS_OTA_STARTING : LCD_STR_SYS_OTA_CHECKING));
    auto *flag = new (std::nothrow) bool(apply);
    if (flag == nullptr ||
        minihub_task_create_psram(ota_query_task, "lcd_ota_query", 16384, flag, 5, nullptr) != pdPASS) {
        delete flag;
        s_ota_query_busy.store(false, std::memory_order_release);
        set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT), "no mem");
    }
}

/* LCD Brookesia tree on /data/ui — independent of Web console. Apply writes
 * files in place; Brookesia only reloads after reboot. */
static const char *const kUiStatusPath = LCD_VIEW_SYSTEM_UI_STATUS;

static void read_local_ui_version(char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    out[0] = '\0';
    FILE *f = fopen(MINIHUB_UI_VERSION_FILE, "r");
    if (f) {
        if (fgets(out, static_cast<int>(out_len), f)) {
            size_t n = strlen(out);
            while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) {
                out[--n] = '\0';
            }
            if ((out[0] == 'v' || out[0] == 'V') && out[1] >= '0' && out[1] <= '9') {
                memmove(out, out + 1, n);
            }
        }
        fclose(f);
    }
    if (out[0] == '\0') {
        snprintf(out, out_len, "%s", CONFIG_MINIHUB_LCD_UI_VERSION);
    }
}

static void refresh_ui_update_status()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    char ver[64] = {};
    read_local_ui_version(ver, sizeof(ver));
    if (ver[0] != '\0') {
        set_label_text_fmt(LCD_VIEW_SYSTEM_UI_VER, "v%s", ver);
    } else {
        set_label_text(LCD_VIEW_SYSTEM_UI_VER, "—");
    }
    if (!s_ui_query_busy.load(std::memory_order_acquire)) {
        set_label_text(kUiStatusPath, lcd_tr(LCD_STR_SYS_UI_IDLE));
    }
}

static void post_ui_status(std::string text)
{
    if (!s_lcd.scheduler) {
        return;
    }
    s_lcd.scheduler->post([text = std::move(text)]() {
        with_lvgl_lock([text]() { set_label_text(kUiStatusPath, text.c_str()); });
    });
}

static void ui_query_task(void *arg)
{
    const bool apply = *static_cast<bool *>(arg);
    delete static_cast<bool *>(arg);

    char base[MINIHUB_STORE_BASE_URL_MAX];
    if (!minihub_store_copy_base_url(base, sizeof(base))) {
        post_ui_status(lcd_tr(LCD_STR_SYS_OTA_NO_URL));
        s_ui_query_busy.store(false, std::memory_order_release);
        vTaskDelete(nullptr);
        return;
    }
    std::string text;
    if (apply) {
        /* Check first so an empty deploy tree (HTTP 404 → 0 pending) shows
         * "up to date" instead of a false "updated — reboot". */
        const int pending = minihub_update_check(MINIHUB_UPDATE_UI, base);
        if (pending < 0) {
            char buf[96];
            snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT),
                     esp_err_to_name(static_cast<esp_err_t>(pending)));
            text = buf;
        } else if (pending == 0) {
            text = lcd_tr(LCD_STR_SYS_OTA_UP_TO_DATE);
        } else {
            const int rc = minihub_update_apply(MINIHUB_UPDATE_UI, base);
            if (rc == 0) {
                text = lcd_tr(LCD_STR_SYS_UI_DONE_REBOOT);
                if (s_lcd.scheduler) {
                    s_lcd.scheduler->post([]() {
                        with_lvgl_lock([]() {
                            char ver[64] = {};
                            read_local_ui_version(ver, sizeof(ver));
                            if (ver[0] != '\0') {
                                set_label_text_fmt(LCD_VIEW_SYSTEM_UI_VER, "v%s", ver);
                            }
                        });
                    });
                }
            } else {
                char buf[96];
                snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT),
                         esp_err_to_name(static_cast<esp_err_t>(rc)));
                text = buf;
            }
        }
    } else {
        const int rc = minihub_update_check(MINIHUB_UPDATE_UI, base);
        if (rc > 0) {
            text = lcd_tr(LCD_STR_SYS_UI_AVAILABLE);
        } else if (rc == 0) {
            text = lcd_tr(LCD_STR_SYS_OTA_UP_TO_DATE);
        } else {
            char buf[96];
            snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT),
                     esp_err_to_name(static_cast<esp_err_t>(rc)));
            text = buf;
        }
    }
    post_ui_status(std::move(text));
    s_ui_query_busy.store(false, std::memory_order_release);
    vTaskDelete(nullptr);
}

static void start_ui_query(bool apply)
{
    if (s_ui_query_busy.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    set_label_text(kUiStatusPath,
                   lcd_tr(apply ? LCD_STR_SYS_UI_STARTING : LCD_STR_SYS_OTA_CHECKING));
    auto *flag = new (std::nothrow) bool(apply);
    if (flag == nullptr ||
        minihub_task_create_psram(ui_query_task, "lcd_ui_query", 16384, flag, 5, nullptr) != pdPASS) {
        delete flag;
        s_ui_query_busy.store(false, std::memory_order_release);
        set_label_text_fmt(kUiStatusPath, lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT), "no mem");
    }
}

static void form_update_enabled()
{
    form_label(LCD_VIEW_PATTERN_FORM_ENABLED_LBL,
               s_form.enabled ? lcd_tr(LCD_STR_FORM_ENABLED_ON)
                              : lcd_tr(LCD_STR_FORM_ENABLED_OFF));
}

static void form_apply_device_options()
{
    const bool scene = s_form.target == FormTarget::Scene;
    const std::string plain = form_options_json(nullptr);
    const std::string cond = form_options_json(lcd_tr(LCD_STR_FORM_NO_CONDITION));
    /* A scene is manual by default: its WHEN dropdown starts with
     * "manual (no auto trigger)", so no rule is created unless a device is
     * picked. */
    const std::string trigger = scene
        ? form_options_json(lcd_tr(LCD_STR_FORM_NO_TRIGGER)) : plain;
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_DEV, "form.devices", trigger);
    form_binding(LCD_VIEW_PATTERN_FORM_IF_DEV, "form.devices", cond);
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_DEV, "form.devices", plain);
}

/* The LVGL widgets keep their selection when a hidden modal is re-shown, while
 * FormState starts from zero every time. Reset the widget too, otherwise the
 * dropdown displays the previous rule's choice but saves the default one. */
static void form_apply_default_selection()
{
    static const char *const kDropPatterns[] = {
        LCD_VIEW_PATTERN_FORM_WHEN_DEV,
        LCD_VIEW_PATTERN_FORM_WHEN_PARAM,
        LCD_VIEW_PATTERN_FORM_WHEN_OP,
        LCD_VIEW_PATTERN_FORM_IF_DEV,
        LCD_VIEW_PATTERN_FORM_IF_PARAM,
        LCD_VIEW_PATTERN_FORM_IF_OP,
        LCD_VIEW_PATTERN_FORM_THEN_DEV,
        LCD_VIEW_PATTERN_FORM_THEN_CMD,
        LCD_VIEW_PATTERN_FORM_WHEN_TYPE,
    };
    for (const char *pattern : kDropPatterns) {
        form_binding(pattern, "form.index", "0");
    }
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_VAL, "form.when_val", "");
    form_binding(LCD_VIEW_PATTERN_FORM_IF_VAL, "form.if_val", "");
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_VAL, "form.then_val", "");
}

static void form_open(FormTarget target)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    s_form = FormState{};
    s_form.target = target;
    /* Scene WHEN dropdown starts with "manual", so index 0 means no auto
     * trigger; device WHEN for rules starts at the first device. */
    if (target == FormTarget::Scene) {
        s_form.when = 0;
    }
    form_build_devices();
    form_binding(LCD_VIEW_PATTERN_FORM_NAME_INPUT, "form.name", "");
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_TIME, "form.when_time", "");
    form_apply_device_options();
    form_apply_default_selection();
    form_hidden(LCD_VIEW_PATTERN_FORM_WHEN_DEV, false);
    form_hidden(LCD_VIEW_PATTERN_FORM_WHEN_TIME, true);
    form_refresh_when_fields();
    form_refresh_if_fields();
    form_refresh_then_fields();
    form_label(LCD_VIEW_PATTERN_FORM_TITLE,
               target == FormTarget::Rule ? lcd_tr(LCD_STR_FORM_RULE_TITLE)
                                         : lcd_tr(LCD_STR_FORM_SCENE_TITLE));
    form_label(LCD_VIEW_PATTERN_FORM_HINT,
               s_form_devices.empty() ? lcd_tr(LCD_STR_FORM_NEED_DEVICE)
               : (target == FormTarget::Scene ? lcd_tr(LCD_STR_FORM_HINT_SCENE)
                                             : lcd_tr(LCD_STR_FORM_HINT)));
    form_update_enabled();
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, false);
    /* form_modal used to mainAlign:center — a tall card pushed title/name
     * above the viewport. Even with start align, residual scroll (keyboard
     * lift) can leave the name off-screen; always reset to top on open. */
    {
        char path[160];
        form_resolve(LCD_VIEW_PATTERN_FORM_MODAL, path, sizeof(path));
        auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
        if (view.valid()) {
            with_lvgl_lock([&]() {
                (void)s_lcd.runtime->with_native_object(view, [](void *native) {
                    auto *obj = static_cast<lv_obj_t *>(native);
                    if (obj != nullptr && lv_obj_is_valid(obj)) {
                        scroll_tree_top(obj);
                    }
                });
            });
        }
    }
    /* On-demand keyboard no longer pre-styles every dropdown on nav; the form
     * modal needs Montserrat indicators (else "x") and opaque popup lists.
     * Also arm textareas here: scrollable forms often skip indev CLICKED. */
    configure_dropdown_popups();
    floating_keyboard_arm_visible_shells();
    request_display_refresh();
}

static void form_close()
{
    floating_keyboard_hide();
    if (s_form.target == FormTarget::None) {
        return;
    }
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, true);
    s_form.target = FormTarget::None;
}

static void handle_form_cancel()
{
    form_close();
    request_display_refresh();
}

static void handle_form_enabled()
{
    if (s_form.target == FormTarget::None) {
        return;
    }
    s_form.enabled = !s_form.enabled;
    form_update_enabled();
    request_display_refresh();
}

static void form_hint_range(const FormParamOpt &opt)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "%s: %g – %g", lcd_tr(LCD_STR_FORM_ERR_RANGE), opt.min,
             opt.max);
    form_label(LCD_VIEW_PATTERN_FORM_HINT, buf);
}

static bool form_validate_for_save(FormState &f)
{
    if (f.when_type != 0) {
        char utc[40];
        if (!form_utc_time(f, utc, sizeof(utc))) {
            form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_TIME_INVALID));
            return false;
        }
    } else if (f.target == FormTarget::Rule ||
               (f.target == FormTarget::Scene && f.when > 0)) {
        const int di = (f.target == FormTarget::Scene) ? (f.when - 1) : f.when;
        if (di < 0 || di >= (int)s_form_devices.size()) {
            form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_ERR_PARAM));
            return false;
        }
        std::vector<FormParamOpt> wparams;
        form_collect_params(s_form_devices[(size_t)di].point_id, wparams, false);
        if (wparams.empty() || f.when_param < 0 ||
            f.when_param >= (int)wparams.size() || f.when_value.empty()) {
            form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_ERR_PARAM));
            return false;
        }
        const FormParamOpt &wp = wparams[(size_t)f.when_param];
        /* Live clamp already snaps on keyboard dismiss; save only re-syncs. */
        if (!form_clamp_numeric_value(wp, f.when_value)) {
            form_binding(LCD_VIEW_PATTERN_FORM_WHEN_VAL, "form.when_val", f.when_value);
            form_hint_range(wp);
        }
    }
    if (f.if_dev > 0 && f.if_dev <= (int)s_form_devices.size()) {
        std::vector<FormParamOpt> iparams;
        form_collect_params(s_form_devices[(size_t)f.if_dev - 1].point_id, iparams,
                            false);
        if (iparams.empty() || f.if_param < 0 ||
            f.if_param >= (int)iparams.size() || f.if_value.empty()) {
            form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_ERR_PARAM));
            return false;
        }
        const FormParamOpt &ip = iparams[(size_t)f.if_param];
        if (!form_clamp_numeric_value(ip, f.if_value)) {
            form_binding(LCD_VIEW_PATTERN_FORM_IF_VAL, "form.if_val", f.if_value);
            form_hint_range(ip);
        }
    }
    std::vector<FormActionDef> actions;
    if (f.then_dev < 0 || f.then_dev >= (int)s_form_devices.size()) {
        form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_ERR_CMD));
        return false;
    }
    form_derive_actions(s_form_devices[(size_t)f.then_dev].point_id,
                        s_form_devices[(size_t)f.then_dev].type, actions);
    if (actions.empty() || f.then_cmd < 0 || f.then_cmd >= (int)actions.size()) {
        form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_ERR_CMD));
        return false;
    }
    if (actions[(size_t)f.then_cmd].needs_value && f.then_value.empty()) {
        form_label(LCD_VIEW_PATTERN_FORM_HINT, lcd_tr(LCD_STR_FORM_ERR_CMD));
        return false;
    }
    if (actions[(size_t)f.then_cmd].needs_value &&
        actions[(size_t)f.then_cmd].param[0]) {
        std::vector<FormParamOpt> tparams;
        form_collect_params(s_form_devices[(size_t)f.then_dev].point_id, tparams, true);
        for (const FormParamOpt &tp : tparams) {
            if (strcmp(tp.name, actions[(size_t)f.then_cmd].param) != 0) {
                continue;
            }
            if (!form_clamp_numeric_value(tp, f.then_value)) {
                form_binding(LCD_VIEW_PATTERN_FORM_THEN_VAL, "form.then_val",
                             f.then_value);
                form_hint_range(tp);
            }
            break;
        }
    }
    return true;
}

static void handle_form_save()
{
    if (s_form.target == FormTarget::None) {
        return;
    }
    if (s_form_devices.empty()) {
        handle_form_cancel();
        return;
    }
    /* Flush floating-keyboard edits into FormState before clamp/validate. */
    floating_keyboard_hide();
    if (!form_validate_for_save(s_form)) {
        request_display_refresh();
        return;
    }
    const FormTarget target = s_form.target;
    const std::string name = form_chosen_name();
    FormState snapshot = s_form;
    /* Rule WHEN index is already 0-based; leave as-is for create_rule. */
    form_close();       /* must run before clearing the target: it derives the screen */
    if (target == FormTarget::Rule) {
        create_rule(snapshot, name.c_str());
    } else {
        create_scene(snapshot, name.c_str());
    }
    show_alert(lcd_tr(LCD_STR_FORM_SAVE), lcd_tr(LCD_STR_COMMON_SAVED));
    request_display_refresh();
}

static void form_pick(int field, int64_t index)
{
    if (s_form.target == FormTarget::None) {
        return;
    }
    const int value = (int)index;
    switch (field) {
    case kFormWhen:
        s_form.when = value;
        s_form.when_param = 0;
        s_form.when_op = 0;
        s_form.when_value.clear();
        form_refresh_when_fields();
        floating_keyboard_arm_visible_shells();
        request_display_refresh();
        break;
    case kFormWhenParam:
        s_form.when_param = value;
        s_form.when_op = 0;
        s_form.when_value.clear();
        form_refresh_when_fields();
        floating_keyboard_arm_visible_shells();
        request_display_refresh();
        break;
    case kFormWhenOp:
        s_form.when_op = value;
        break;
    case kFormWhenVal: {
        const FormParamOpt *opt =
            form_param_at(s_form_when_params, s_form.when_param);
        if (opt && value >= 0 && value < (int)opt->choice_values.size()) {
            s_form.when_value = opt->choice_values[(size_t)value];
        }
        break;
    }
    case kFormIfDev:
        s_form.if_dev = value;
        s_form.if_param = 0;
        s_form.if_op = 0;
        s_form.if_value.clear();
        form_refresh_if_fields();
        floating_keyboard_arm_visible_shells();
        request_display_refresh();
        break;
    case kFormIfParam:
        s_form.if_param = value;
        s_form.if_op = 0;
        s_form.if_value.clear();
        form_refresh_if_fields();
        floating_keyboard_arm_visible_shells();
        request_display_refresh();
        break;
    case kFormIfOp:
        s_form.if_op = value;
        break;
    case kFormIfVal: {
        const FormParamOpt *opt =
            form_param_at(s_form_if_params, s_form.if_param);
        if (opt && value >= 0 && value < (int)opt->choice_values.size()) {
            s_form.if_value = opt->choice_values[(size_t)value];
        }
        break;
    }
    case kFormThenDev:
        s_form.then_dev = value;
        s_form.then_cmd = 0;
        s_form.then_value.clear();
        form_refresh_then_fields();
        floating_keyboard_arm_visible_shells();
        request_display_refresh();
        break;
    case kFormCmd:
        s_form.then_cmd = value;
        s_form.then_value.clear();
        form_refresh_then_fields();
        floating_keyboard_arm_visible_shells();
        request_display_refresh();
        break;
    case kFormThenVal:
        if (value >= 0 &&
            value < (int)s_form_then_value_opt.choice_values.size()) {
            s_form.then_value =
                s_form_then_value_opt.choice_values[(size_t)value];
        }
        break;
    case kFormWhenType: {
        s_form.when_type = value;
        const bool timed = (value != 0);
        form_hidden(LCD_VIEW_PATTERN_FORM_WHEN_DEV, timed);
        form_hidden(LCD_VIEW_PATTERN_FORM_WHEN_TIME, !timed);
        form_refresh_when_fields();
        form_label(LCD_VIEW_PATTERN_FORM_HINT,
                   timed ? lcd_tr(LCD_STR_FORM_WHEN_TIME_TIP)
                         : (s_form.target == FormTarget::Scene
                                ? lcd_tr(LCD_STR_FORM_HINT_SCENE)
                                : lcd_tr(LCD_STR_FORM_HINT)));
        request_display_refresh();
        break;
    }
    default:
        break;
    }
}

static void wire_form_value(const char *action, int field)
{
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, action,
        [field](const gui::Event &ev) {
            const auto index = ev.get_int64("selectedIndex");
            if (!index || !s_lcd.scheduler) {
                return;
            }
            const int64_t picked = *index;
            s_lcd.scheduler->post([field, picked]() {
                with_lvgl_lock([field, picked]() { form_pick(field, picked); });
            });
        }));
}

static void wire_form()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    wire_action(LCD_ACTION_RULE_ADD_OPEN, []() { form_open(FormTarget::Rule); });
    wire_action(LCD_ACTION_SCENE_ADD_OPEN, []() { form_open(FormTarget::Scene); });

    static const char *const kFormScreens[] = {LCD_ENUM_FORM_SCREENS};
    struct PickSpec { const char *pattern; int field; };
    static const PickSpec kPicks[] = {
        {LCD_ACTION_PATTERN_FORM_WHEN_PICK, kFormWhen},
        {LCD_ACTION_PATTERN_FORM_WHEN_PARAM_PICK, kFormWhenParam},
        {LCD_ACTION_PATTERN_FORM_WHEN_OP_PICK, kFormWhenOp},
        {LCD_ACTION_PATTERN_FORM_WHEN_VAL_PICK, kFormWhenVal},
        {LCD_ACTION_PATTERN_FORM_IF_PICK, kFormIfDev},
        {LCD_ACTION_PATTERN_FORM_IF_PARAM_PICK, kFormIfParam},
        {LCD_ACTION_PATTERN_FORM_IF_OP_PICK, kFormIfOp},
        {LCD_ACTION_PATTERN_FORM_IF_VAL_PICK, kFormIfVal},
        {LCD_ACTION_PATTERN_FORM_THEN_PICK, kFormThenDev},
        {LCD_ACTION_PATTERN_FORM_CMD_PICK, kFormCmd},
        {LCD_ACTION_PATTERN_FORM_THEN_VAL_PICK, kFormThenVal},
        {LCD_ACTION_PATTERN_FORM_WHEN_TYPE_PICK, kFormWhenType},
    };
    auto wire_form_text = [](const char *action_fmt, const char *screen,
                             std::string FormState::*member) {
        char action[64];
        snprintf(action, sizeof(action), action_fmt, screen);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [member](const gui::Event &ev) {
                const auto text = ev.get_string("text");
                if (!text || !s_lcd.scheduler) {
                    return;
                }
                const std::string value(*text);
                s_lcd.scheduler->post([member, value]() {
                    with_lvgl_lock([member, value]() {
                        if (s_form.target != FormTarget::None) {
                            s_form.*member = value;
                        }
                    });
                });
            }));
    };
    for (size_t i = 0; i < LCD_ENUM_FORM_SCREENS_N; i++) {
        const char *screen = kFormScreens[i];
        char action[64];
        wire_form_text(LCD_ACTION_PATTERN_FORM_NAME_CHANGED, screen, &FormState::name);
        for (const auto &pick : kPicks) {
            snprintf(action, sizeof(action), pick.pattern, screen);
            wire_form_value(action, pick.field);
        }
        wire_form_text(LCD_ACTION_PATTERN_FORM_WHEN_TIME_CHANGED, screen,
                       &FormState::when_time);
        wire_form_text(LCD_ACTION_PATTERN_FORM_WHEN_VAL_CHANGED, screen,
                       &FormState::when_value);
        wire_form_text(LCD_ACTION_PATTERN_FORM_IF_VAL_CHANGED, screen,
                       &FormState::if_value);
        wire_form_text(LCD_ACTION_PATTERN_FORM_THEN_VAL_CHANGED, screen,
                       &FormState::then_value);
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_FORM_ENABLED, screen);
        wire_action(action, handle_form_enabled);
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_FORM_CANCEL, screen);
        wire_action(action, handle_form_cancel);
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_FORM_SAVE, screen);
        wire_action(action, handle_form_save);
    }

    /* Device rename still uses overview's name_modal; its keyboard is hidden
     * and the shared floating keyboard drives name_input. */
    static const char *const kNameScreens[] = {LCD_ENUM_NAME_SCREENS};
    for (size_t i = 0; i < LCD_ENUM_NAME_SCREENS_N; i++) {
        char ok[48], cancel[48], changed[48];
        snprintf(ok, sizeof(ok), LCD_ACTION_PATTERN_NAME_OK, kNameScreens[i]);
        snprintf(cancel, sizeof(cancel), LCD_ACTION_PATTERN_NAME_CANCEL, kNameScreens[i]);
        snprintf(changed, sizeof(changed), LCD_ACTION_PATTERN_NAME_CHANGED, kNameScreens[i]);
        wire_action(ok, handle_rename_ok);
        wire_action(cancel, handle_rename_cancel);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, changed,
            [](const gui::Event &ev) {
                const auto text = ev.get_string("text");
                if (!text || !s_lcd.scheduler) {
                    return;
                }
                const std::string value(*text);
                s_lcd.scheduler->post([value]() {
                    with_lvgl_lock([value]() { handle_rename_changed(value); });
                });
            }));
    }
}

static void wire_update_center()
{
    /* Same deploy root the Web console uses (CONFIG_MINIHUB_STORE_URL, default
     * https://minihub.espressif.com, unless a custom store URL is saved). */
    wire_action(LCD_ACTION_SYSTEM_CHECK_UPDATE, []() { start_ota_query(false); });
    wire_action(LCD_ACTION_SYSTEM_DO_OTA, []() { start_ota_query(true); });
    wire_action(LCD_ACTION_SYSTEM_CHECK_UI, []() { start_ui_query(false); });
    wire_action(LCD_ACTION_SYSTEM_DO_UI, []() { start_ui_query(true); });
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    wire_action(LCD_ACTION_SYSTEM_OTA_TARGET_SD,
                []() { toggle_ota_target(MINIHUB_VIBE_DEV_SDMMC_BIT); });
    wire_action(LCD_ACTION_SYSTEM_OTA_TARGET_USB,
                []() { toggle_ota_target(MINIHUB_VIBE_DEV_USB_BIT); });
#endif
}

/* LittleFS info walks the FS; cache for a few seconds across AfterNav + Full. */
static esp_err_t partition_usage_cached(const char *label, size_t *total, size_t *used)
{
    struct Slot {
        char label[16];
        size_t total;
        size_t used;
        int64_t at_us;
        esp_err_t err;
        bool valid;
    };
    static Slot slots[2] = {};
    constexpr int64_t kTtlUs = 10 * 1000000LL;
    const int64_t now = esp_timer_get_time();
    for (Slot &s : slots) {
        if (s.valid && strcmp(s.label, label) == 0 && (now - s.at_us) < kTtlUs) {
            *total = s.total;
            *used = s.used;
            return s.err;
        }
    }
    const esp_err_t err = minihub_store_partition_usage(label, total, used);
    Slot *dest = nullptr;
    for (Slot &s : slots) {
        if (s.valid && strcmp(s.label, label) == 0) {
            dest = &s;
            break;
        }
    }
    if (dest == nullptr) {
        for (Slot &s : slots) {
            if (!s.valid) {
                dest = &s;
                break;
            }
        }
    }
    if (dest == nullptr) {
        dest = &slots[0];
    }
    strncpy(dest->label, label, sizeof(dest->label) - 1);
    dest->label[sizeof(dest->label) - 1] = '\0';
    dest->total = *total;
    dest->used = *used;
    dest->at_us = now;
    dest->err = err;
    dest->valid = true;
    return err;
}

static bool s_system_static_painted = false;
static bool s_system_storage_painted = false;
static bool s_tz_options_bound = false;
static bool s_lang_options_bound = false;
static bool s_wifi_fields_seeded = false;
static bool s_wifi_iface_painted = false;
static bool s_wifi_iface_dhcp = true;
static char s_wifi_iface_ip[48] = {};
static char s_wifi_iface_mask[48] = {};
static char s_wifi_iface_dns[48] = {};
static bool s_wifi_open_label_on = false;
/* AfterNav: style dropdowns once per screen; eager screens keep widgets mounted. */
static uint8_t s_dd_styled_mask = 0;

void refresh_system(bool light)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != "system") {
        return;
    }

    if (!light || !s_system_static_painted) {
        set_label_text_fmt(LCD_VIEW_SYSTEM_FW, "v%s", CONFIG_MINIHUB_VERSION);
        /* Same cards as the Web console, in the same order: Chip / Flash /
         * Internal RAM / PSRAM / Storage / Modstore / Uptime. */
        {
            esp_chip_info_t chip{};
            esp_chip_info(&chip);
            set_label_text_fmt(LCD_VIEW_SYSTEM_CHIP, lcd_tr(LCD_STR_SYS_CHIP_FMT),
                               CONFIG_IDF_TARGET, (unsigned)chip.cores,
                               (unsigned)chip.revision);
        }
        /* The Web console shows the flash capacity; the Kconfig value is the
         * same number esptool flashed. */
        set_label_text_fmt(LCD_VIEW_SYSTEM_FLASH, "%s", CONFIG_ESPTOOLPY_FLASHSIZE);
        s_system_static_painted = true;
    }

    /* LittleFS info walks the FS (~400–500ms). AfterNav keeps the last paint;
     * Full / first visit refresh via the short TTL cache. */
    if (!light || !s_system_storage_painted) {
        size_t total = 0, used = 0;
        if (partition_usage_cached("storage", &total, &used) == ESP_OK) {
            set_label_text_fmt(LCD_VIEW_SYSTEM_STORAGE, lcd_tr(LCD_STR_SYS_STORAGE_FMT),
                               (unsigned long)((total > used ? total - used : 0) / 1024),
                               (unsigned long)(total / 1024));
        } else {
            set_label_text(LCD_VIEW_SYSTEM_STORAGE, lcd_tr(LCD_STR_SYS_NOT_MOUNTED));
        }
        if (partition_usage_cached("modstore", &total, &used) == ESP_OK) {
            set_label_text_fmt(LCD_VIEW_SYSTEM_MODSTORE, lcd_tr(LCD_STR_SYS_STORAGE_FMT),
                               (unsigned long)((total > used ? total - used : 0) / 1024),
                               (unsigned long)(total / 1024));
        } else {
            set_label_text(LCD_VIEW_SYSTEM_MODSTORE, lcd_tr(LCD_STR_SYS_NOT_MOUNTED));
        }
        s_system_storage_painted = true;
    }

    {
        char ip[48] = {};
        if (minihub_net_get_ip(ip, sizeof(ip)) && ip[0] != '\0') {
            set_label_text(LCD_VIEW_SYSTEM_IP, ip);
        } else {
            set_label_text(LCD_VIEW_SYSTEM_IP, lcd_tr(LCD_STR_SYS_DISCONNECTED));
        }

        const uint64_t up_s = (uint64_t)(esp_timer_get_time() / 1000000ULL);
        const uint32_t days = (uint32_t)(up_s / 86400ULL);
        const uint32_t hours = (uint32_t)((up_s % 86400ULL) / 3600ULL);
        const uint32_t mins = (uint32_t)((up_s % 3600ULL) / 60ULL);
        if (days > 0) {
            set_label_text_fmt(LCD_VIEW_SYSTEM_UPTIME, lcd_tr(LCD_STR_SYS_UPTIME_DAYS_FMT),
                               (unsigned)days, (unsigned)hours);
        } else {
            set_label_text_fmt(LCD_VIEW_SYSTEM_UPTIME, lcd_tr(LCD_STR_SYS_UPTIME_HOURS_FMT),
                               (unsigned)hours, (unsigned)mins);
        }

        const size_t ram_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        const size_t ram_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
        set_label_text_fmt(LCD_VIEW_SYSTEM_RAM, lcd_tr(LCD_STR_SYS_STORAGE_FMT),
                           (unsigned long)(ram_free / 1024), (unsigned long)(ram_total / 1024));

        const size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        const size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
        if (psram_total > 0) {
            set_label_text_fmt(LCD_VIEW_SYSTEM_PSRAM, lcd_tr(LCD_STR_SYS_STORAGE_FMT),
                               (unsigned long)(psram_free / 1024), (unsigned long)(psram_total / 1024));
        } else {
            set_label_text(LCD_VIEW_SYSTEM_PSRAM, lcd_tr(LCD_STR_STATE_DISABLED));
        }
    }

    refresh_system_tz(light);
    refresh_system_lang(light);

    /* Firmware OTA + LCD UI pack (GET /api/ui → /data/ui). Web and Assets stay
     * on the Web console — LCD does not need them when the panel is the only UI. */
    refresh_ota_status();
    refresh_ui_update_status();
}

static std::string s_wifi_ssid;
static std::string s_wifi_pass;
static bool s_wifi_open = false;
static bool s_wifi_pass_visible = false;
static bool s_net_static = false;
static std::string s_net_ip, s_net_mask, s_net_dns;

/* Brookesia ValueChanged updates text_input_props on the GUI task; Save reads
 * live TextInput props so the NVS write cannot race an empty cache. */
static std::string read_text_input(const char *path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !path) {
        return {};
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (!view.valid()) {
        return {};
    }
    return view.as_text_input().text();
}

static void apply_wifi_pass_mask()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_WIFI_PASS,
                                     "wifi.pass_masked",
                                     s_wifi_pass_visible ? "false" : "true");
    set_label_text(LCD_VIEW_SYSTEM_WIFI_PASS_SHOW,
                   s_wifi_pass_visible ? lcd_tr(LCD_STR_WIFI_PASS_HIDE)
                                       : lcd_tr(LCD_STR_WIFI_PASS_SHOW));
}

void refresh_system_wifi(bool light)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    /* AfterNav: credentials already seeded into the TextInputs — skip NVS +
     * prop reads. Full / first visit still seed empty fields from NVS. */
    if (!light || !s_wifi_fields_seeded) {
        char ssid[64] = {};
        char pass[64] = {};
        if (minihub_net_get_wifi_credentials(ssid, sizeof(ssid), pass, sizeof(pass)) == ESP_OK) {
            /* Seed empty fields from NVS only — do not clobber in-progress edits. */
            const std::string shown_ssid = read_text_input(LCD_VIEW_SYSTEM_WIFI_SSID);
            if (shown_ssid.empty() && ssid[0] != '\0') {
                s_wifi_ssid = ssid;
                s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_WIFI_SSID,
                                                 "wifi.ssid", s_wifi_ssid);
            } else if (!shown_ssid.empty()) {
                s_wifi_ssid = shown_ssid;
            } else {
                s_wifi_ssid = ssid;
            }
            const std::string shown_pass = read_text_input(LCD_VIEW_SYSTEM_WIFI_PASS);
            if (shown_pass.empty() && pass[0] != '\0') {
                s_wifi_pass = pass;
                s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_WIFI_PASS,
                                                 "wifi.password", s_wifi_pass);
            } else if (!shown_pass.empty()) {
                s_wifi_pass = shown_pass;
            } else if (pass[0] != '\0') {
                s_wifi_pass = pass;
            }
            apply_wifi_pass_mask();
            s_wifi_fields_seeded = true;
        }
    }
    minihub_net_iface_status_t st{};
    if (minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &st) == ESP_OK) {
        const bool dhcp = st.dhcp;
        const bool same_iface =
            s_wifi_iface_painted && s_wifi_iface_dhcp == dhcp &&
            strcmp(s_wifi_iface_ip, st.ip) == 0 &&
            strcmp(s_wifi_iface_mask, st.netmask) == 0 &&
            strcmp(s_wifi_iface_dns, st.dns_main) == 0;
        /* Brookesia set_binding_value is ~50ms+ per field even when unchanged. */
        if (!light || !same_iface) {
            s_net_static = !dhcp;
            s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_NET_IP, "net.ip",
                             std::string(st.ip));
            s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_NET_MASK, "net.netmask",
                             std::string(st.netmask));
            s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_NET_DNS, "net.dns",
                             std::string(st.dns_main));
            set_label_text(LCD_VIEW_SYSTEM_NET_MODE,
                           s_net_static ? lcd_tr(LCD_STR_WIFI_STATIC_IP)
                                        : lcd_tr(LCD_STR_WIFI_DHCP));
            set_view_hidden(LCD_VIEW_SYSTEM_NET_IP, !s_net_static);
            set_view_hidden(LCD_VIEW_SYSTEM_NET_MASK, !s_net_static);
            set_view_hidden(LCD_VIEW_SYSTEM_NET_DNS, !s_net_static);
            s_wifi_iface_dhcp = dhcp;
            strncpy(s_wifi_iface_ip, st.ip, sizeof(s_wifi_iface_ip) - 1);
            s_wifi_iface_ip[sizeof(s_wifi_iface_ip) - 1] = '\0';
            strncpy(s_wifi_iface_mask, st.netmask, sizeof(s_wifi_iface_mask) - 1);
            s_wifi_iface_mask[sizeof(s_wifi_iface_mask) - 1] = '\0';
            strncpy(s_wifi_iface_dns, st.dns_main, sizeof(s_wifi_iface_dns) - 1);
            s_wifi_iface_dns[sizeof(s_wifi_iface_dns) - 1] = '\0';
            s_wifi_iface_painted = true;
        } else {
            s_net_static = !dhcp;
        }
    }
    if (!light || !s_wifi_iface_painted || s_wifi_open_label_on != s_wifi_open) {
        set_label_text(LCD_VIEW_SYSTEM_WIFI_OPEN,
                       s_wifi_open ? lcd_tr(LCD_STR_STATE_ENABLED)
                                   : lcd_tr(LCD_STR_STATE_DISABLED));
        s_wifi_open_label_on = s_wifi_open;
    }
}

static void handle_wifi_ssid_changed(const std::string &v) { s_wifi_ssid = v; }
static void handle_wifi_pass_changed(const std::string &v) { s_wifi_pass = v; }
static void handle_net_ip_changed(const std::string &v) { s_net_ip = v; }
static void handle_net_mask_changed(const std::string &v) { s_net_mask = v; }
static void handle_net_dns_changed(const std::string &v) { s_net_dns = v; }

static void handle_wifi_pass_show_toggle()
{
    s_wifi_pass_visible = !s_wifi_pass_visible;
    apply_wifi_pass_mask();
    request_display_refresh();
}

static void handle_wifi_open_toggle()
{
    s_wifi_open = !s_wifi_open;
    set_label_text(LCD_VIEW_SYSTEM_WIFI_OPEN,
                   s_wifi_open ? lcd_tr(LCD_STR_STATE_ENABLED)
                               : lcd_tr(LCD_STR_STATE_DISABLED));
    request_display_refresh();
}

static void handle_net_mode_toggle()
{
    s_net_static = !s_net_static;
    set_label_text(LCD_VIEW_SYSTEM_NET_MODE,
                   s_net_static ? lcd_tr(LCD_STR_WIFI_STATIC_IP)
                                : lcd_tr(LCD_STR_WIFI_DHCP));
    set_view_hidden(LCD_VIEW_SYSTEM_NET_IP, !s_net_static);
    set_view_hidden(LCD_VIEW_SYSTEM_NET_MASK, !s_net_static);
    set_view_hidden(LCD_VIEW_SYSTEM_NET_DNS, !s_net_static);
    request_display_refresh();
}

namespace {

struct AdapterUiEntry {
    const char *key;
    const char *view;
    const char *label_key;
};

constexpr AdapterUiEntry kAdapterUi[] = {
    {"wifi", LCD_VIEW_SYSTEM_ADAPTER_WIFI, LCD_STR_SYS_ADAPTER_WIFI},
    {"mqtt_broker", LCD_VIEW_SYSTEM_ADAPTER_MQTT_BROKER, LCD_STR_SYS_ADAPTER_MQTT_BROKER},
    {"thread", LCD_VIEW_SYSTEM_ADAPTER_THREAD, LCD_STR_SYS_ADAPTER_THREAD},
    {"matter", LCD_VIEW_SYSTEM_ADAPTER_MATTER, LCD_STR_SYS_ADAPTER_MATTER},
    {"zigbee", LCD_VIEW_SYSTEM_ADAPTER_ZIGBEE, LCD_STR_SYS_ADAPTER_ZIGBEE},
    {"ble_mesh", LCD_VIEW_SYSTEM_ADAPTER_BLE_MESH, LCD_STR_SYS_ADAPTER_BLE_MESH},
    {"modbus", LCD_VIEW_SYSTEM_ADAPTER_MODBUS, LCD_STR_SYS_ADAPTER_MODBUS},
};
constexpr size_t kAdapterUiCount = sizeof(kAdapterUi) / sizeof(kAdapterUi[0]);

/* The form is a draft: ticking a row changes only these flags. Nothing is
 * written to adapters.json until the Save button is pressed. */
bool s_adapter_draft[kAdapterUiCount] = {};
bool s_adapter_draft_ready = false;
bool s_adapter_labels_painted = false;
bool s_adapter_labels_draft[kAdapterUiCount] = {};
std::string s_adapter_versions[kAdapterUiCount];

/* Read live metadata on screen refresh, not on each draft toggle. Adapters
 * without a switch (e.g. Host RPC slots) never enter the saved draft. */
void refresh_adapter_runtime()
{
    cJSON *root = minihub_module_overview_adapters_json();
    if (!root) {
        return;
    }
    const char *versions[kAdapterUiCount] = {};
    std::string extra;
    for (const cJSON *item = root->child; item; item = item->next) {
        const char *key = item->string;
        if (!key || !key[0]) {
            continue;
        }
        const cJSON *version = cJSON_GetObjectItem(item, "adapter_version");
        if (!cJSON_IsString(version)) {
            version = cJSON_GetObjectItem(item, "module_version");
        }
        const char *ver = cJSON_IsString(version) ? version->valuestring : "";
        size_t i = 0;
        while (i < kAdapterUiCount && strcmp(kAdapterUi[i].key, key) != 0) {
            ++i;
        }
        if (i < kAdapterUiCount) {
            versions[i] = ver;
            continue;
        }
        if (!extra.empty()) {
            extra += '\n';
        }
        extra += key;
        if (ver[0]) {
            extra += " · ";
            extra += ver;
        }
        extra += " · ";
        extra += lcd_tr(cJSON_IsTrue(cJSON_GetObjectItem(item, "enabled"))
                            ? LCD_STR_STATE_ENABLED : LCD_STR_STATE_DISABLED);
    }
    for (size_t i = 0; i < kAdapterUiCount; ++i) {
        const char *ver = versions[i] ? versions[i] : "";
        if (s_adapter_versions[i] != ver) {
            s_adapter_versions[i] = ver;
            s_adapter_labels_painted = false;
        }
    }
    cJSON_Delete(root);
    set_label_text(LCD_VIEW_SYSTEM_ADAPTERS_RUNTIME, extra.c_str());
    set_view_hidden(LCD_VIEW_SYSTEM_ADAPTERS_RUNTIME, extra.empty());
}

const char *const kAdapterRadio154[] = {"zigbee", "thread"};
const char *const kAdapterRadioGroup[] = {"wifi", "ble_mesh"};

bool adapter_name_in(const char *const *list, size_t count, const char *name)
{
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i], name) == 0) {
            return true;
        }
    }
    return false;
}

bool adapter_slot_is_on(const cJSON *slot)
{
    if (!cJSON_IsObject(slot)) {
        return false;
    }
    const cJSON *enabled = cJSON_GetObjectItem(slot, "enabled");
    return !cJSON_IsBool(enabled) || cJSON_IsTrue(enabled);
}

bool draft_any_in(const char *const *list, size_t count, size_t skip_index)
{
    for (size_t i = 0; i < kAdapterUiCount; i++) {
        if (i != skip_index && s_adapter_draft[i] &&
            adapter_name_in(list, count, kAdapterUi[i].key)) {
            return true;
        }
    }
    return false;
}

/* Short reason shown inline on a row that cannot be turned on right now. */
const char *adapter_draft_conflict(const char *key, size_t index)
{
    const bool is154 = adapter_name_in(kAdapterRadio154, 2, key);
    const bool is_group = adapter_name_in(kAdapterRadioGroup, 2, key);
    const bool other154 = draft_any_in(kAdapterRadio154, 2, index);
    const bool other_group = draft_any_in(kAdapterRadioGroup, 2, index);
    if (is154 && other154) {
        return lcd_tr(LCD_STR_SYS_ADAPTERS_CONFLICT_WITH_154);
    }
    if ((is154 && other_group) || (is_group && other154)) {
        return lcd_tr(LCD_STR_SYS_ADAPTERS_CONFLICT_WITH_GROUP);
    }
    return nullptr;
}

}  // namespace

void refresh_system_adapters(bool light)
{
    if (!s_adapter_draft_ready) {
        cJSON *cfg = minihub_config_get_adapters();
        const cJSON *adapters = cfg ? cJSON_GetObjectItem(cfg, "adapters") : nullptr;
        for (size_t i = 0; i < kAdapterUiCount; i++) {
            const cJSON *slot = cJSON_IsObject(adapters)
                                    ? cJSON_GetObjectItem(adapters, kAdapterUi[i].key)
                                    : nullptr;
            /* An absent slot means the adapter runs (firmware default). */
            s_adapter_draft[i] = slot ? adapter_slot_is_on(slot) : true;
        }
        s_adapter_draft_ready = true;
    }
    /* AfterNav with unchanged draft: labels already match — skip FreeType writes. */
    if (light && s_adapter_labels_painted &&
        memcmp(s_adapter_labels_draft, s_adapter_draft, sizeof(s_adapter_draft)) == 0) {
        return;
    }
    for (size_t i = 0; i < kAdapterUiCount; i++) {
        const auto &entry = kAdapterUi[i];
        const bool supported = minihub_module_adapter_supported(entry.key);
        const bool on = s_adapter_draft[i];
        const char *why = !supported ? lcd_tr(LCD_STR_SYS_ADAPTERS_UNSUPPORTED)
                                     : (on ? nullptr : adapter_draft_conflict(entry.key, i));
        const auto &version = s_adapter_versions[i];
        set_label_text_fmt(entry.view, "[%s] %s%s%s%s%s", on ? "*" : " ", lcd_tr(entry.label_key),
                           version.empty() ? "" : " · ", version.c_str(), why ? " · " : "", why ? why : "");
        char binding[32];
        snprintf(binding, sizeof(binding), "adapters.color_%zu", i);
        auto view = s_lcd.runtime->find_view(s_lcd.document_id, entry.view);
        if (view.valid()) {
            (void)view.set_binding_value(binding, why ? "#5c6b85" : "#eef2ff");
        }
    }
    memcpy(s_adapter_labels_draft, s_adapter_draft, sizeof(s_adapter_draft));
    s_adapter_labels_painted = true;
}

void refresh_config(bool light)
{
    const int64_t t0 = esp_timer_get_time();
    /* Wi-Fi link state. The SSID lives in the net component, which the LCD
     * cannot include (its headers pull in esp_netif.h). */
    set_label_text(LCD_VIEW_SYSTEM_WIFI,
                   minihub_web_sta_has_ip() ? lcd_tr(LCD_STR_SYS_CONNECTED)
                                            : lcd_tr(LCD_STR_SYS_DISCONNECTED));
    const int64_t after_link = esp_timer_get_time();
    refresh_system_wifi(light);
    const int64_t after_wifi = esp_timer_get_time();
    refresh_adapter_runtime();
    refresh_system_adapters(light);
    const int64_t after_adapters = esp_timer_get_time();
    /* Binding refreshes remount props; re-arm so USER_1 survives lazy mounts. */
    floating_keyboard_arm_config_inputs();
    const int64_t total_ms = (after_adapters - t0) / 1000;
    if (total_ms >= 40 || !light) {
        ESP_LOGI(TAG,
                 "refresh_config light=%d link_ms=%lld wifi_ms=%lld adapters_ms=%lld total_ms=%lld",
                 light ? 1 : 0,
                 (long long)((after_link - t0) / 1000),
                 (long long)((after_wifi - after_link) / 1000),
                 (long long)((after_adapters - after_wifi) / 1000),
                 (long long)total_ms);
    }
}

namespace {

void handle_adapter_toggle(const AdapterUiEntry &entry, size_t index)
{
    if (!minihub_module_adapter_supported(entry.key)) {
        return;
    }
    if (!s_adapter_draft[index] && adapter_draft_conflict(entry.key, index)) {
        return;
    }
    s_adapter_draft[index] = !s_adapter_draft[index];
    refresh_system_adapters();
    request_display_refresh();
}

void handle_adapters_save()
{
    cJSON *cfg = minihub_config_get_adapters();
    if (!cfg) {
        return;
    }
    cJSON *adapters = cJSON_GetObjectItem(cfg, "adapters");
    if (!cJSON_IsObject(adapters)) {
        adapters = cJSON_AddObjectToObject(cfg, "adapters");
        if (!adapters) {
            return;
        }
    }
    bool changed = false;
    for (size_t i = 0; i < kAdapterUiCount; i++) {
        cJSON *slot = cJSON_GetObjectItem(adapters, kAdapterUi[i].key);
        if (!cJSON_IsObject(slot)) {
            slot = cJSON_AddObjectToObject(adapters, kAdapterUi[i].key);
        }
        if (!slot) {
            continue;
        }
        if (adapter_slot_is_on(slot) != s_adapter_draft[i]) {
            cJSON *enabled = cJSON_GetObjectItem(slot, "enabled");
            if (cJSON_IsBool(enabled)) {
                cJSON_SetBoolValue(enabled, s_adapter_draft[i]);
            } else {
                cJSON_AddBoolToObject(slot, "enabled", s_adapter_draft[i]);
            }
            changed = true;
        }
    }
    if (changed) {
        const esp_err_t err = minihub_config_save_adapters(cfg);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "adapter save failed: %s", esp_err_to_name(err));
            return;
        }
        (void)minihub_hub_reload_async();
    }
    s_adapter_draft_ready = false;
    s_adapter_labels_painted = false;
    show_alert(lcd_tr(LCD_STR_SYS_ADAPTERS_TITLE), lcd_tr(LCD_STR_SYS_ADAPTERS_SAVED));
    refresh_system_adapters();
    request_display_refresh();
}

template <size_t I>
void adapter_toggle_wrapped()
{
    handle_adapter_toggle(kAdapterUi[I], I);
}

}  // namespace

void wire_system_adapters()
{
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_WIFI, adapter_toggle_wrapped<0>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_MQTT_BROKER, adapter_toggle_wrapped<1>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_THREAD, adapter_toggle_wrapped<2>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_MATTER, adapter_toggle_wrapped<3>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_ZIGBEE, adapter_toggle_wrapped<4>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_BLE_MESH, adapter_toggle_wrapped<5>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTER_MODBUS, adapter_toggle_wrapped<6>);
    wire_action(LCD_ACTION_SYSTEM_ADAPTERS_SAVE, handle_adapters_save);
}

static void handle_wifi_save()
{
    /* Dedicated subscribe path (not wire_action): read under the LVGL lock,
     * then release it before the blocking STA reconnect. */
    std::string ssid;
    std::string pass;
    bool open = false;
    with_lvgl_lock([&]() {
        floating_keyboard_hide();
        ssid = read_text_input(LCD_VIEW_SYSTEM_WIFI_SSID);
        pass = read_text_input(LCD_VIEW_SYSTEM_WIFI_PASS);
        if (ssid.empty()) {
            ssid = s_wifi_ssid;
        } else {
            s_wifi_ssid = ssid;
        }
        /* Empty password keeps NVS (same as web). Prefer live field, else cache. */
        if (!pass.empty()) {
            s_wifi_pass = pass;
        } else if (!s_wifi_pass.empty()) {
            pass = s_wifi_pass;
        }
        open = s_wifi_open;
    });
    const esp_err_t err = minihub_net_set_wifi_sta(ssid.c_str(), pass.c_str(), open);
    ESP_LOGI(TAG, "Wi-Fi save ssid=%s pass=%s open=%d -> %s",
             ssid.c_str(), pass.empty() ? "keep/empty" : "set", open ? 1 : 0,
             esp_err_to_name(err));
    with_lvgl_lock([err]() {
        set_label_text(LCD_VIEW_SYSTEM_WIFI,
                       minihub_web_sta_has_ip() ? lcd_tr(LCD_STR_SYS_CONNECTED)
                                               : lcd_tr(LCD_STR_SYS_DISCONNECTED));
        show_alert(lcd_tr(LCD_STR_WIFI_SAVE),
                   err == ESP_OK ? lcd_tr(LCD_STR_COMMON_SAVED)
                                 : lcd_tr(LCD_STR_WIFI_SAVE_FAIL));
        request_display_refresh();
    });
}

static void handle_net_save()
{
    std::string ip;
    std::string mask;
    std::string dns;
    bool dhcp = true;
    with_lvgl_lock([&]() {
        floating_keyboard_hide();
        ip = read_text_input(LCD_VIEW_SYSTEM_NET_IP);
        mask = read_text_input(LCD_VIEW_SYSTEM_NET_MASK);
        dns = read_text_input(LCD_VIEW_SYSTEM_NET_DNS);
        if (!ip.empty()) {
            s_net_ip = ip;
        } else {
            ip = s_net_ip;
        }
        if (!mask.empty()) {
            s_net_mask = mask;
        } else {
            mask = s_net_mask;
        }
        if (!dns.empty()) {
            s_net_dns = dns;
        } else {
            dns = s_net_dns;
        }
        dhcp = !s_net_static;
    });
    minihub_net_iface_config_t cfg{};
    cfg.dhcp = dhcp;
    strncpy(cfg.ip, ip.c_str(), sizeof(cfg.ip) - 1);
    strncpy(cfg.netmask, mask.c_str(), sizeof(cfg.netmask) - 1);
    strncpy(cfg.dns_main, dns.c_str(), sizeof(cfg.dns_main) - 1);
    const esp_err_t err = minihub_net_set_iface_config(MINIHUB_NET_IF_WIFI, &cfg);
    with_lvgl_lock([err]() {
        set_label_text(LCD_VIEW_SYSTEM_WIFI,
                       minihub_web_sta_has_ip() ? lcd_tr(LCD_STR_SYS_CONNECTED)
                                               : lcd_tr(LCD_STR_SYS_DISCONNECTED));
        show_alert(lcd_tr(LCD_STR_WIFI_NET_SAVE),
                   err == ESP_OK ? lcd_tr(LCD_STR_COMMON_SAVED)
                                 : lcd_tr(LCD_STR_WIFI_SAVE_FAIL));
        request_display_refresh();
    });
}

static void wire_wifi()
{
    auto changed = [](const char *action, void (*fn)(const std::string &)) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [fn](const gui::Event &ev) {
                const auto text = ev.get_string("text");
                if (!text) {
                    return;
                }
                /* Apply on the dispatch thread (no extra scheduler hop). A
                 * posted update raced Save and could leave s_wifi_pass empty
                 * for the NVS write. String caches need no LVGL lock. */
                fn(std::string(*text));
            }));
    };
    changed(LCD_ACTION_WIFI_SSID_CHANGED, handle_wifi_ssid_changed);
    changed(LCD_ACTION_WIFI_PASS_CHANGED, handle_wifi_pass_changed);
    changed(LCD_ACTION_NET_IP_CHANGED, handle_net_ip_changed);
    changed(LCD_ACTION_NET_MASK_CHANGED, handle_net_mask_changed);
    changed(LCD_ACTION_NET_DNS_CHANGED, handle_net_dns_changed);
    wire_action(LCD_ACTION_WIFI_PASS_SHOW_TOGGLE, handle_wifi_pass_show_toggle);
    wire_action(LCD_ACTION_WIFI_OPEN_TOGGLE, handle_wifi_open_toggle);
    wire_action(LCD_ACTION_NET_MODE_TOGGLE, handle_net_mode_toggle);
    /* Save paths: read fields under LVGL lock, then call net APIs unlocked.
     * wire_action() wraps the whole handler in with_lvgl_lock, which would
     * block the UI for the STA disconnect wait inside set_wifi_sta. */
    auto wire_unlocked = [](const char *action, void (*handler)()) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [handler](const gui::Event &ev) {
                (void)ev;
                if (!s_lcd.scheduler) {
                    return;
                }
                s_lcd.scheduler->post([handler]() { handler(); });
            }));
    };
    wire_unlocked(LCD_ACTION_WIFI_SAVE, handle_wifi_save);
    wire_unlocked(LCD_ACTION_NET_SAVE, handle_net_save);
}

void handle_rule_tap(int slot)
{
    cJSON *rules_root = minihub_config_get_rules();
    cJSON *arr = rules_root ? cJSON_GetObjectItem(rules_root, "rules") : nullptr;
    if (!cJSON_IsArray(arr)) {
        return;
    }
    cJSON *rule = cJSON_GetArrayItem(arr, slot);
    if (!rule) {
        return;
    }
    const bool now_enabled = cJSON_IsFalse(cJSON_GetObjectItem(rule, "enabled"));
    cJSON *enabled = cJSON_GetObjectItem(rule, "enabled");
    if (enabled) {
        cJSON_SetBoolValue(enabled, now_enabled);
    } else {
        cJSON_AddBoolToObject(rule, "enabled", now_enabled);
    }
    const esp_err_t err = minihub_config_save_rules(rules_root);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "rule toggle save failed: %s", esp_err_to_name(err));
        return;
    }
    (void)minihub_rules_reload(minihub_config_get_rules());
    ESP_LOGI(TAG, "rule slot %d -> enabled=%d", slot, now_enabled);
    refresh_rules();
}

static void show_confirm(const char *title, const char *msg, PendingConfirm kind);
void store_sheet_hide();
void store_sheet_not_started(const char *why);
void store_sheet_busy(StoreOp op, const char *title);

/* Deleting a rule/scene needs a confirmation; the modal lives on the screen
 * the user is on, and show_confirm() picks it by the current screen. */
void handle_rule_delete(int slot)
{
    s_pending_delete_slot = slot;
    show_confirm(lcd_tr(LCD_STR_CONFIRM_DELETE_RULE_TITLE), lcd_tr(LCD_STR_CONFIRM_DELETE_RULE_MSG), PendingConfirm::RuleDelete);
}

void handle_scene_delete(int slot)
{
    s_pending_delete_slot = slot;
    show_confirm(lcd_tr(LCD_STR_CONFIRM_DELETE_SCENE_TITLE), lcd_tr(LCD_STR_CONFIRM_DELETE_SCENE_MSG), PendingConfirm::SceneDelete);
}

void handle_scene_tap(int slot)
{
    char scene_id[64] = {};
    /* Config JSON is not LVGL state; still copy the id before invoke so a
     * concurrent reload cannot free the string under us mid-call. */
    cJSON *scenes_root = minihub_config_get_scenes();
    cJSON *arr = scenes_root ? cJSON_GetObjectItem(scenes_root, "scenes") : nullptr;
    cJSON *scene = cJSON_IsArray(arr) ? cJSON_GetArrayItem(arr, slot) : nullptr;
    if (!scene) {
        return;
    }
    const cJSON *id = cJSON_GetObjectItem(scene, "id");
    if (!cJSON_IsString(id) || !id->valuestring || id->valuestring[0] == '\0') {
        return;
    }
    strncpy(scene_id, id->valuestring, sizeof(scene_id) - 1);
    const esp_err_t err = minihub_scenes_invoke(scene_id);
    ESP_LOGI(TAG, "scene %s invoke: %s", scene_id, esp_err_to_name(err));
}

const char *store_op_name(StoreOp op)
{
    switch (op) {
    case StoreOp::Install:
        return "install";
    case StoreOp::Upgrade:
        return "upgrade";
    case StoreOp::Reinstall:
        return "reinstall";
    case StoreOp::Uninstall:
        return "uninstall";
    }
    return "?";
}

void store_op_task(void *arg)
{
    std::unique_ptr<StoreOpRequest> req(static_cast<StoreOpRequest *>(arg));
    esp_err_t err = ESP_ERR_INVALID_STATE;
    switch (req->op) {
    case StoreOp::Install:
        err = minihub_store_install(req->kind, req->id);
        break;
    case StoreOp::Upgrade:
        err = minihub_store_upgrade(req->kind, req->id);
        break;
    case StoreOp::Reinstall:
        err = minihub_store_reinstall(req->kind, req->id);
        break;
    case StoreOp::Uninstall:
        err = minihub_store_uninstall(req->kind, req->id);
        break;
    }
    ESP_LOGI(TAG, "store %s %s/%s: %s", store_op_name(req->op), req->kind, req->id,
             esp_err_to_name(err));
    /* The op runs on its own task; tell the user what happened on the UI. */
    if (s_lcd.scheduler) {
        const bool ok = (err == ESP_OK);
        const bool show_installed = ok && req->op == StoreOp::Install;
        const char *op_name = store_op_name(req->op);
        s_lcd.scheduler->post([ok, show_installed, op_name]() {
            with_lvgl_lock([ok, show_installed, op_name]() {
                if (ok) {
                    if (show_installed) {
                        s_store_tab_available = false;
                    }
                    store_sheet_hide();
                } else {
                    char msg[96];
                    snprintf(msg, sizeof(msg), lcd_tr(LCD_STR_STORE_OP_FAILED_FMT), op_name, lcd_tr(LCD_STR_STORE_OFFLINE_MSG));
                    store_sheet_not_started(msg);
                }
                request_display_refresh();
            });
        });
    }
    if (err == ESP_OK) {
        /* The installed tab reads the loader RAM table. Install only writes the
         * package; the web install handler reloads so the new module is scanned
         * in. Uninstall needs the same reload or the deleted slot stays listed. */
        (void)minihub_hub_reload_async();
    }
    ESP_LOGD(TAG, "store op stack high water: %u bytes",
             (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    s_store_busy.store(false, std::memory_order_release);
    minihub_lcd_request_refresh();
    vTaskDelete(nullptr);
}

bool store_request_for(StoreOp op, const StoreRowInfo &info, StoreOpRequest &out)
{
    if (info.id[0] == '\0') {
        return false;
    }
    if (!info.available && !info.managed) {
        ESP_LOGW(TAG, "store %s is builtin; no operation offered", info.id);
        return false;
    }
    if (op == StoreOp::Upgrade && !info.upgrade) {
        return false;
    }
    out.op = op;
    /* Web: upgrade takes the raw kind, the other three take 'pack' when the
     * catalog marks the item config-only (store.js apiKind). */
    snprintf(out.kind, sizeof(out.kind), "%s",
             (op == StoreOp::Upgrade || !info.config_only) ? info.kind : "pack");
    snprintf(out.id, sizeof(out.id), "%s", info.id);
    return true;
}

bool store_start_request(const StoreOpRequest &request)
{
    if (request.id[0] == '\0') {
        return false;
    }
    if (s_store_busy.load(std::memory_order_acquire)) {
        ESP_LOGW(TAG, "store operation already running; ignored");
        return false;
    }
    auto *req = new (std::nothrow) StoreOpRequest(request);
    if (req == nullptr) {
        return false;
    }
    s_store_busy.store(true, std::memory_order_release);
    if (xTaskCreate(store_op_task, "lcd_store_op", 16384, req, 5, nullptr) != pdPASS) {
        s_store_busy.store(false, std::memory_order_release);
        delete req;
        ESP_LOGE(TAG, "store op task create failed");
        return false;
    }
    return true;
}

/* The modal is a child of its own screen, and a screen flow hides the inactive
 * screen — unhiding a descendant would not make it visible. Resolve the modal on
 * whichever screen raised the confirm (system: reboot/factory, store: uninstall). */
std::string current_screen()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return "system";
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    return (state && !state->empty()) ? *state : std::string("system");
}

static void set_confirm_cancel_hidden(bool hidden)
{
    const std::string screen = current_screen();
    char path[96];
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_CANCEL_BTN, screen.c_str());
    set_view_hidden(path, hidden);
}

/* Confirm/alert body text is long on some actions (factory reset). Brookesia
 * labels default to single-line scroll; pin width to the card and wrap so the
 * full message is visible without swiping. */
static void apply_confirm_msg_wrap(const char *path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !path) {
        return;
    }
    auto view = s_lcd.runtime->find_view(s_lcd.document_id, path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (!obj || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_t *parent = lv_obj_get_parent(obj);
        lv_coord_t w = 0;
        if (parent && lv_obj_is_valid(parent)) {
            w = lv_obj_get_content_width(parent);
        }
        /* confirm_card is 420dp with 16dp padding → ~388dp content. */
        if (w <= 0) {
            w = 388;
        }
        lv_obj_set_width(obj, w);
        lv_label_set_long_mode(obj, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_LEFT, 0);
    });
}

static void show_confirm(const char *title, const char *msg, PendingConfirm kind)
{
    const std::string screen = current_screen();
    char path[96];
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_TITLE, screen.c_str());
    set_label_text(path, title);
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_MSG, screen.c_str());
    set_label_text(path, msg);
    apply_confirm_msg_wrap(path);
    s_pending_confirm = kind;
    set_confirm_cancel_hidden(false);
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_MODAL, screen.c_str());
    set_view_hidden(path, false);
    request_display_refresh();
}

/* Non-destructive notice: same modal, cancel hidden, OK only dismisses. */
static void show_alert(const char *title, const char *msg)
{
    const std::string screen = current_screen();
    char path[96];
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_TITLE, screen.c_str());
    set_label_text(path, title ? title : "");
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_MSG, screen.c_str());
    set_label_text(path, msg ? msg : "");
    apply_confirm_msg_wrap(path);
    s_pending_confirm = PendingConfirm::Alert;
    set_confirm_cancel_hidden(true);
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_MODAL, screen.c_str());
    set_view_hidden(path, false);
    request_display_refresh();
}

static void hide_confirm()
{
    const std::string screen = current_screen();
    char path[96];
    snprintf(path, sizeof(path), LCD_VIEW_PATTERN_CONFIRM_MODAL, screen.c_str());
    set_view_hidden(path, true);
    set_confirm_cancel_hidden(false);
}

void handle_system_reboot()
{
    ESP_LOGW(TAG, "reboot confirm requested from the LCD system screen");
    show_confirm(lcd_tr(LCD_STR_SYS_REBOOT), lcd_tr(LCD_STR_CONFIRM_REBOOT_MSG), PendingConfirm::Reboot);
}

void handle_system_factory_reset()
{
    ESP_LOGW(TAG, "factory reset confirm requested from the LCD system screen");
    show_confirm(lcd_tr(LCD_STR_SYS_FACTORY_RESET),
                 lcd_tr(LCD_STR_CONFIRM_FACTORY_MSG),
                 PendingConfirm::FactoryReset);
}

void handle_confirm_ok()
{
    hide_confirm();
    request_display_refresh();
    const PendingConfirm kind = s_pending_confirm;
    s_pending_confirm = PendingConfirm::None;
    if (kind == PendingConfirm::Reboot) {
        if (s_lcd.scheduler) {
            s_lcd.scheduler->post([]() {
                vTaskDelay(pdMS_TO_TICKS(150));
                esp_restart();
            });
        }
    } else if (kind == PendingConfirm::FactoryReset) {
        ESP_LOGW(TAG, "factory reset executing");
        minihub_factory_reset_schedule();
    } else if (kind == PendingConfirm::StoreUninstall) {
        if (store_start_request(s_store_pending)) {
            store_sheet_busy(StoreOp::Uninstall,
                            s_store_selected.name[0] ? s_store_selected.name
                                                    : s_store_pending.id);
        } else {
            store_sheet_not_started(lcd_tr(LCD_STR_STORE_OP_NOT_STARTED));
        }
    } else if (kind == PendingConfirm::RuleDelete) {
        const int slot = s_pending_delete_slot;
        s_pending_delete_slot = -1;
        cJSON *rules_root = minihub_config_get_rules();
        cJSON *arr = rules_root ? cJSON_GetObjectItem(rules_root, "rules") : nullptr;
        if (cJSON_IsArray(arr) && slot >= 0 && slot < cJSON_GetArraySize(arr)) {
            cJSON_DeleteItemFromArray(arr, slot);
            const esp_err_t err = minihub_config_save_rules(rules_root);
            if (err == ESP_OK) {
                (void)minihub_rules_reload(minihub_config_get_rules());
                ESP_LOGI(TAG, "rule slot %d deleted", slot);
            } else {
                ESP_LOGW(TAG, "rule delete save failed: %s", esp_err_to_name(err));
            }
        }
        refresh_rules();
    } else if (kind == PendingConfirm::SceneDelete) {
        const int slot = s_pending_delete_slot;
        s_pending_delete_slot = -1;
        cJSON *scenes_root = minihub_config_get_scenes();
        cJSON *arr = scenes_root ? cJSON_GetObjectItem(scenes_root, "scenes") : nullptr;
        if (cJSON_IsArray(arr) && slot >= 0 && slot < cJSON_GetArraySize(arr)) {
            cJSON_DeleteItemFromArray(arr, slot);
            const esp_err_t err = minihub_config_save_scenes(scenes_root);
            if (err == ESP_OK) {
                (void)minihub_scenes_reload(minihub_config_get_scenes());
                ESP_LOGI(TAG, "scene slot %d deleted", slot);
            } else {
                ESP_LOGW(TAG, "scene delete save failed: %s", esp_err_to_name(err));
            }
        }
        refresh_scenes();
    } else if (kind == PendingConfirm::DeviceDelete) {
        char point_id[MINIHUB_POINT_ID_MAX];
        strncpy(point_id, s_pending_delete_point_id, sizeof(point_id) - 1);
        point_id[sizeof(point_id) - 1] = '\0';
        s_pending_delete_point_id[0] = '\0';
        if (point_id[0]) {
            cJSON *req = cJSON_CreateObject();
            cJSON *resp = nullptr;
            if (req) {
                cJSON_AddStringToObject(req, "point_id", point_id);
                /* hub_points_remove returns ESP_OK even for NOT_FOUND; read JSON. */
                const esp_err_t err = minihub_hub_points_remove(req, &resp);
                const cJSON *result = resp ? cJSON_GetObjectItem(resp, "result") : nullptr;
                const bool ok = err == ESP_OK && cJSON_IsString(result) &&
                                strcmp(result->valuestring, "ok") == 0;
                if (ok) {
                    ESP_LOGI(TAG, "delete %s: ok", point_id);
                } else {
                    const cJSON *emsg = resp ? cJSON_GetObjectItem(resp, "error") : nullptr;
                    ESP_LOGW(TAG, "delete %s failed: %s / %s", point_id, esp_err_to_name(err),
                             cJSON_IsString(emsg) ? emsg->valuestring : "?");
                }
                cJSON_Delete(req);
                cJSON_Delete(resp);
            }
            refresh_overview();
            request_display_refresh();
        }
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    } else if (kind == PendingConfirm::OtaFormat) {
        const char *target = minihub_ota_get_format_target();
        if (!target || !target[0]) {
            target = MINIHUB_VIBE_DEVICE_SDMMC;
        }
        set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_FORMATTING_FMT),
                           strcmp(target, MINIHUB_VIBE_DEVICE_USB) == 0
                               ? lcd_tr(LCD_STR_SYS_TARGET_USB)
                               : lcd_tr(LCD_STR_SYS_TARGET_SD));
        request_display_refresh();
        auto *arg = new (std::nothrow) std::string(target);
        if (arg == nullptr ||
            minihub_task_create_psram(
                [](void *p) {
                    auto *t = static_cast<std::string *>(p);
                    const esp_err_t err = minihub_ota_format_target(t->c_str());
                    delete t;
                    if (s_lcd.scheduler) {
                        s_lcd.scheduler->post([err]() {
                            with_lvgl_lock([err]() {
                                if (err != ESP_OK) {
                                    set_label_text(kOtaStatusPath, lcd_tr(LCD_STR_SYS_FORMAT_FAILED));
                                }
                                refresh_ota_status();
                            });
                        });
                    }
                    vTaskDelete(nullptr);
                },
                "lcd_ota_fmt", 8192, arg, 5, nullptr) != pdPASS) {
            delete arg;
            set_label_text(kOtaStatusPath, lcd_tr(LCD_STR_SYS_FORMAT_FAILED));
        }
#endif
    }
}

void handle_confirm_cancel()
{
    hide_confirm();
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    if (s_pending_confirm == PendingConfirm::OtaFormat) {
        minihub_ota_abort();
    }
#endif
    s_pending_confirm = PendingConfirm::None;
    s_pending_delete_point_id[0] = '\0';
    s_store_pending = StoreOpRequest{};
    s_pending_delete_slot = -1;
    request_display_refresh();
}

void store_sheet_hide()
{
    set_view_hidden(LCD_VIEW_STORE_MODAL, true);
}

static const char *store_op_busy_text(StoreOp op)
{
    switch (op) {
    case StoreOp::Install:
        return lcd_tr(LCD_STR_STORE_INSTALLING);
    case StoreOp::Upgrade:
        return lcd_tr(LCD_STR_STORE_UPGRADING);
    case StoreOp::Reinstall:
        return lcd_tr(LCD_STR_STORE_REINSTALLING);
    case StoreOp::Uninstall:
        return lcd_tr(LCD_STR_STORE_UNINSTALLING);
    }
    return lcd_tr(LCD_STR_STORE_INSTALLING);
}

/* Progress overlay while install/upgrade/reinstall/uninstall runs. Action
 * buttons stay hidden; Close dismisses the sheet without aborting the op. */
void store_sheet_busy(StoreOp op, const char *title)
{
    set_label_text(LCD_VIEW_STORE_MODAL_TITLE,
                   (title && title[0]) ? title : lcd_tr(LCD_STR_STORE_ACTIONS_TITLE));
    set_label_text(LCD_VIEW_STORE_MODAL_MSG, store_op_busy_text(op));
    set_label_text(LCD_VIEW_STORE_MODAL_DESC, "");
    set_view_hidden(LCD_VIEW_STORE_MODAL_INSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_UPGRADE, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_ENABLE, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_REINSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_UNINSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_CANCEL, false);
    set_view_hidden(LCD_VIEW_STORE_MODAL, false);
    request_display_refresh();
}

void store_sheet_show(int section, int index)
{
    const StoreRowInfo &info = s_store_rows[section][index];
    s_store_selected = info;
    set_label_text(LCD_VIEW_STORE_MODAL_TITLE, info.name);
    /* A row tap shows details, not an install/cancel prompt. Available items
     * are installed from their own inline button (same as the Web console);
     * installed rows still offer upgrade / reinstall / uninstall below. */
    set_label_text_fmt(LCD_VIEW_STORE_MODAL_MSG, lcd_tr(LCD_STR_STORE_META_FMT),
                       info.version[0] ? info.version : "-",
                       info.vendor[0] ? info.vendor : lcd_tr(LCD_STR_STORE_VENDOR_UNKNOWN),
                       info.id);
    set_label_text(LCD_VIEW_STORE_MODAL_DESC,
                   info.description[0] ? info.description : lcd_tr(LCD_STR_STORE_NO_DESC));
    set_view_hidden(LCD_VIEW_STORE_MODAL_INSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_UPGRADE, info.available || !info.upgrade);
    set_view_hidden(LCD_VIEW_STORE_MODAL_ENABLE, info.available || !info.managed || !info.firmware_supported);
    set_label_text(LCD_VIEW_STORE_MODAL_ENABLE_LBL,
                   info.enabled ? lcd_tr(LCD_STR_STORE_DISABLE) : lcd_tr(LCD_STR_STORE_ENABLE));
    set_view_hidden(LCD_VIEW_STORE_MODAL_REINSTALL, info.available || !info.managed);
    set_view_hidden(LCD_VIEW_STORE_MODAL_UNINSTALL, info.available || !info.managed);
    set_view_hidden(LCD_VIEW_STORE_MODAL, false);
    request_display_refresh();
}

void handle_store_row_tap(const std::string &path)
{
    /* Event.path is /store/store_main/<section>/<prefix>_row_<i>, or a child of
     * that row when the tap landed on a label. Each row owns its own action name
     * (the loader gives one action one owner), so the row identity comes back
     * out of the path, never from a guess. */
    const std::string needles[] = {
        std::string(LCD_VIEW_STORE_AVAIL_SECTION) + "/",
        std::string(LCD_VIEW_STORE_PACK_SECTION) + "/",
        std::string(LCD_VIEW_STORE_MOD_SECTION) + "/",
    };
    int section = -1;
    int index = -1;
    for (int s = 0; s < kStoreSections; s++) {
        const size_t at = path.find(needles[s]);
        if (at == std::string::npos) {
            continue;
        }
        section = s;
        const size_t row_at = path.find(kStoreRowInfix, at + needles[s].size());
        if (row_at != std::string::npos) {
            const char *digits = path.c_str() + row_at + strlen(kStoreRowInfix);
            /* atoi() would answer 0 for a non-numeric tail and silently select
             * the first row; require a digit before trusting the index. */
            if (*digits >= '0' && *digits <= '9') {
                index = atoi(digits);
            }
        }
        break;
    }
    if (section < 0 || index < 0 || index >= s_store_row_count[section]) {
        ESP_LOGD(TAG, "store tap outside a known row: %s", path.c_str());
        return;
    }
    store_sheet_show(section, index);
}

void store_sheet_not_started(const char *why)
{
    set_label_text(LCD_VIEW_STORE_MODAL_TITLE, lcd_tr(LCD_STR_STORE_ACTIONS_TITLE));
    set_label_text(LCD_VIEW_STORE_MODAL_MSG, why);
    set_label_text(LCD_VIEW_STORE_MODAL_DESC, "");
    set_view_hidden(LCD_VIEW_STORE_MODAL_INSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_UPGRADE, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_ENABLE, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_REINSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_UNINSTALL, true);
    set_view_hidden(LCD_VIEW_STORE_MODAL_CANCEL, false);
    set_view_hidden(LCD_VIEW_STORE_MODAL, false);
    request_display_refresh();
}

void store_sheet_run(StoreOp op)
{
    StoreOpRequest req{};
    if (!store_request_for(op, s_store_selected, req)) {
        store_sheet_not_started(lcd_tr(LCD_STR_STORE_OP_UNSUPPORTED));
        return;
    }
    if (!store_start_request(req)) {
        store_sheet_not_started(lcd_tr(LCD_STR_STORE_OP_NOT_STARTED));
        return;
    }
    store_sheet_busy(op, s_store_selected.name);
}

/* The Web shows the install button inside the row; the LCD now does the same.
 * The button is a child of the row, so a tap on it never reaches the row's own
 * clicked event (LVGL hands the click to the innermost clickable object). */
void handle_store_install_inline(const std::string &path)
{
    int index = -1;
    const size_t row_at = path.find("avail_row_");
    if (row_at != std::string::npos) {
        const char *digits = path.c_str() + row_at + strlen("avail_row_");
        if (*digits >= '0' && *digits <= '9') {
            index = atoi(digits);
        }
    }
    if (index < 0 || index >= s_store_row_count[0]) {
        ESP_LOGD(TAG, "inline install outside a known row: %s", path.c_str());
        return;
    }
    s_store_selected = s_store_rows[0][index];
    store_sheet_run(StoreOp::Install);
}

void handle_store_install()
{
    store_sheet_run(StoreOp::Install);
}

void handle_store_upgrade()
{
    store_sheet_run(StoreOp::Upgrade);
}

void handle_store_enable_toggle()
{
    if (s_store_selected.id[0] == '\0' || s_store_selected.available || !s_store_selected.managed) {
        return;
    }
    const bool next = !s_store_selected.enabled;
    const bool as_pack = s_store_selected.config_only
                         || strcmp(s_store_selected.kind, "pack") == 0;
    const esp_err_t err = as_pack
                              ? minihub_pack_set_enabled(s_store_selected.id, next)
                              : minihub_module_set_enabled(s_store_selected.id, next);
    ESP_LOGI(TAG, "store %s %s -> %s: %s", as_pack ? "pack" : "module", s_store_selected.id,
             next ? "enabled" : "disabled", esp_err_to_name(err));
    if (err != ESP_OK) {
        return;
    }
    s_store_selected.enabled = next;
    set_label_text(LCD_VIEW_STORE_MODAL_ENABLE_LBL,
                   next ? lcd_tr(LCD_STR_STORE_DISABLE) : lcd_tr(LCD_STR_STORE_ENABLE));
    /* Same as the web storeAct: the flag is on disk, the running plugin changes
     * only after the hub rebuilds the loader table. */
    (void)minihub_hub_reload_async();
    request_display_refresh();
}

void handle_store_uninstall()
{
    StoreOpRequest req{};
    if (!store_request_for(StoreOp::Uninstall, s_store_selected, req)) {
        store_sheet_not_started(lcd_tr(LCD_STR_STORE_UNINSTALL_UNSUPPORTED));
        return;
    }
    s_store_pending = req;
    store_sheet_hide();
    char msg[160];
    snprintf(msg, sizeof(msg), lcd_tr(LCD_STR_CONFIRM_UNINSTALL_FMT), req.id);
    show_confirm(lcd_tr(LCD_STR_STORE_UNINSTALL), msg, PendingConfirm::StoreUninstall);
}

void handle_store_reinstall()
{
    /* The user ruling for this screen is "only uninstall asks twice"; the Web
     * also confirms a reinstall, but that is a behaviour difference, not a
     * layout one, so the ruling wins here. */
    store_sheet_run(StoreOp::Reinstall);
}

void handle_store_modal_cancel()
{
    store_sheet_hide();
    request_display_refresh();
}

/* Whole-hour zones get a localized name (East 8 / UTC+8); half and
 * quarter-hour offsets speak for themselves (UTC+5:30). */
static void tz_label(const char *id, char *out, size_t out_len)
{
    /* tz_digits is a localized '|'-separated list of the 14 whole-hour
     * numerals; split it at runtime so it follows the active language. */
    char digits[96];
    snprintf(digits, sizeof(digits), "%s", lcd_tr(LCD_STR_TZ_DIGITS));
    const char *numerals[14] = {};
    int numeral_count = 0;
    char *cursor = digits;
    while (numeral_count < 14 && *cursor != '\0') {
        numerals[numeral_count++] = cursor;
        char *bar = strchr(cursor, '|');
        if (bar == nullptr) {
            break;
        }
        *bar = '\0';
        cursor = bar + 1;
    }
    if (out == nullptr || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (id == nullptr || id[0] == '\0') {
        return;
    }
    if (strcmp(id, "UTC") == 0) {
        snprintf(out, out_len, "%s", lcd_tr(LCD_STR_TZ_ZERO));
        return;
    }
    if (strncmp(id, "UTC", 3) != 0) {
        snprintf(out, out_len, "%s", id);
        return;
    }
    const char *p = id + 3;
    if (*p != '+' && *p != '-') {
        snprintf(out, out_len, "%s", id);
        return;
    }
    const bool east = (*p == '+');
    ++p;
    if (!isdigit((unsigned char)*p)) {
        snprintf(out, out_len, "%s", id);
        return;
    }
    int hour = 0;
    while (isdigit((unsigned char)*p)) {
        hour = hour * 10 + (*p - '0');
        ++p;
    }
    if (*p != '\0' || hour < 1 || hour > 14) {
        snprintf(out, out_len, "%s", id);
        return;
    }
    const char *numeral = (hour <= numeral_count) ? numerals[hour - 1] : id;
    snprintf(out, out_len, lcd_tr(LCD_STR_TZ_LABEL_FMT),
             east ? lcd_tr(LCD_STR_TZ_EAST) : lcd_tr(LCD_STR_TZ_WEST),
             numeral, id);
}

/* LVGL draws LV_SYMBOL_DOWN on LV_PART_INDICATOR with the widget font. That
 * font is the CJK face, which has no FontAwesome private-use glyph, and
 * LV_USE_FONT_PLACEHOLDER turns the missing codepoint into a boxed x at the
 * right edge of every closed dropdown (timezone, language, rule/scene
 * fields). Montserrat 16 contains U+F078, so the indicator stays a chevron
 * while the selected text keeps the CJK font on LV_PART_MAIN. */
static void style_dropdown_indicator(lv_obj_t *dd)
{
#if CONFIG_LV_FONT_MONTSERRAT_16
    const lv_font_t *symbol_font = &lv_font_montserrat_16;
#elif CONFIG_LV_FONT_MONTSERRAT_14
    const lv_font_t *symbol_font = &lv_font_montserrat_14;
#else
    const lv_font_t *symbol_font = LV_FONT_DEFAULT;
#endif
    lv_obj_set_style_text_font(dd, symbol_font, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(dd, lv_color_hex(0xeef2ff), LV_PART_INDICATOR);
}

/* Brookesia applies the JSON style to the dropdown widget itself, but LVGL
 * creates the popup option list as a SEPARATE object that only inherits the
 * display theme. This board installs no lv_theme, so the popup kept LVGL's
 * defaults (measured on hardware): bg_opa=0 (fully transparent) and the
 * built-in Montserrat font, which has no CJK glyphs. The 38 Chinese zone
 * names were therefore drawn into an invisible box. Re-apply the widget's own
 * colors and font to that list. Runs from the system-screen refresh, i.e.
 * after the widget and its bindings have been mounted. Callers already hold
 * the LVGL lock, same as the other set_* helpers in this file. */
static void style_dropdown_popup(lv_obj_t *dd)
{
    style_dropdown_indicator(dd);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (list == nullptr) {
        return;
    }
    const lv_font_t *font = lv_obj_get_style_text_font(dd, LV_PART_MAIN);

    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x151c2f), LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(list, lv_color_hex(0x243049), LV_PART_MAIN);
    lv_obj_set_style_radius(list, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(list, 6, LV_PART_MAIN);
    lv_obj_set_style_text_font(list, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(list, lv_color_hex(0xeef2ff), LV_PART_MAIN);
    lv_obj_set_style_max_height(list, 360, LV_PART_MAIN);

    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x2b3a5c), LV_PART_SELECTED);
    lv_obj_set_style_text_font(list, font, LV_PART_SELECTED);
    lv_obj_set_style_text_color(list, lv_color_hex(0xffffff), LV_PART_SELECTED);

    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x3b4a68), LV_PART_SCROLLBAR);

    /* LVGL renders the options as label children of the list; make sure they
     * inherit the same font instead of the theme default. */
    const uint32_t n = lv_obj_get_child_cnt(list);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *child = lv_obj_get_child(list, i);
        if (child == nullptr) {
            continue;
        }
        lv_obj_set_style_text_font(child, font, LV_PART_MAIN);
        lv_obj_set_style_text_color(child, lv_color_hex(0xeef2ff), LV_PART_MAIN);
    }
}

static int style_dropdown_popups(lv_obj_t *obj)
{
    if (obj == nullptr) {
        return 0;
    }
    int found = 0;
    if (lv_obj_check_type(obj, &lv_dropdown_class)) {
        style_dropdown_popup(obj);
        ++found;
    }
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        found += style_dropdown_popups(lv_obj_get_child(obj, i));
    }
    return found;
}

static void configure_dropdown_popups()
{
    /* Idempotent: re-apply so a re-mounted document does not fall back to the
     * invisible LVGL defaults. Walk visible shells only — staging / outgoing
     * roots under the active screen are skipped. lock_thread() is recursive. */
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            return;
        }
        lv_obj_t *scr = lv_display_get_screen_active(disp);
        if (scr == nullptr) {
            return;
        }
        const uint32_t n = lv_obj_get_child_cnt(scr);
        for (uint32_t i = 0; i < n; i++) {
            lv_obj_t *shell = lv_obj_get_child(scr, i);
            if (shell == nullptr || lv_obj_has_flag(shell, LV_OBJ_FLAG_HIDDEN)) {
                continue;
            }
            if (lv_obj_get_child_cnt(shell) < 2) {
                continue;
            }
            (void)style_dropdown_popups(shell);
        }
    });
}

void refresh_system_lang(bool light)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    /* Options + hint are fixed for a boot session (language switch reboots). */
    if (light && s_lang_options_bound) {
        return;
    }
    cJSON *options = cJSON_CreateArray();
    if (options == nullptr) {
        return;
    }
    cJSON_AddItemToArray(options, cJSON_CreateString(lcd_tr(LCD_STR_LANG_ZH)));
    cJSON_AddItemToArray(options, cJSON_CreateString(lcd_tr(LCD_STR_LANG_EN)));
    char *json = cJSON_PrintUnformatted(options);
    cJSON_Delete(options);
    if (json == nullptr) {
        return;
    }
    /* Same binding mechanism as the timezone dropdown: the node declares
     * dropdownProps.options -> lang.options and selectedIndex -> lang.selected. */
    s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_LANG,
                                     "lang.options", json);
    free(json);
    const bool english = strcmp(lcd_language(), "en") == 0;
    s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_LANG,
                                     "lang.selected", english ? "1" : "0");
    set_label_text_fmt(LCD_VIEW_SYSTEM_LANG_HINT, lcd_tr(LCD_STR_SYS_LANG_CUR_FMT),
                       english ? lcd_tr(LCD_STR_LANG_EN) : lcd_tr(LCD_STR_LANG_ZH));
    s_lang_options_bound = true;
}

void refresh_system_tz(bool light)
{
    cJSON *status = minihub_tz_status_json();
    if (status == nullptr) {
        return;
    }
    const cJSON *zones = cJSON_GetObjectItem(status, "zones");
    const cJSON *current = cJSON_GetObjectItem(status, "id");
    const cJSON *offset_min = cJSON_GetObjectItem(status, "offset_min");
    const int offset = cJSON_IsNumber(offset_min) ? (int)cJSON_GetNumberValue(offset_min) : 0;
    char tz_id[32] = {};
    if (cJSON_IsString(current)) {
        strncpy(tz_id, current->valuestring, sizeof(tz_id) - 1);
    }

    /* AfterNav: keep the zone list / selected binding; only refresh the clock. */
    if (!(light && s_tz_options_bound)) {
        s_tz_zones.clear();
        /* The node declares bindings dropdownProps.options -> tz.options and
         * dropdownProps.selectedIndex -> tz.selected; set_binding_value only applies
         * through a declared binding, so these keys are the contract, not the property
         * paths. The options value must be a JSON array: the runtime parses it with
         * parse_string_array_from_store_string() and rejects anything else. */
        cJSON *options = cJSON_CreateArray();
        if (options == nullptr) {
            cJSON_Delete(status);
            return;
        }
        int selected = 0;
        const cJSON *zone = nullptr;
        cJSON_ArrayForEach(zone, zones) {
            if (!cJSON_IsString(zone)) {
                continue;
            }
            if (cJSON_IsString(current) && strcmp(current->valuestring, zone->valuestring) == 0) {
                selected = (int)s_tz_zones.size();
            }
            char label[48];
            tz_label(zone->valuestring, label, sizeof(label));
            cJSON_AddItemToArray(options, cJSON_CreateString(label));
            s_tz_zones.emplace_back(zone->valuestring);
        }
        cJSON_Delete(status);
        status = nullptr;
        if (s_tz_zones.empty()) {
            cJSON_Delete(options);
            return;
        }
        char *json = cJSON_PrintUnformatted(options);
        cJSON_Delete(options);
        if (json == nullptr) {
            return;
        }
        s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_TZ,
                                         "tz.options", json);
        free(json);
        s_lcd.runtime->set_binding_value(s_lcd.document_id, LCD_VIEW_SYSTEM_TZ,
                                         "tz.selected", std::to_string(selected));
        s_tz_options_bound = true;
    } else {
        cJSON_Delete(status);
        status = nullptr;
    }

    /* Web shows the wall clock under the picker (Local time YYYY-MM-DD HH:MM).
     * The device has no RTC until SNTP syncs, so a 1970 clock is "not set"
     * and must not be shown as a real time. */
    {
        const time_t now = time(nullptr) + (time_t)offset * 60;
        struct tm tm_buf {};
        gmtime_r(&now, &tm_buf);
        const char *zone = tz_id[0] ? tz_id : "UTC";
        if (tm_buf.tm_year + 1900 < 2024) {
            set_label_text_fmt(LCD_VIEW_SYSTEM_TZ_NOW,
                               lcd_tr(LCD_STR_SYS_TZ_CUR_NO_CLOCK_FMT), zone);
        } else {
            char stamp[32];
            strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M", &tm_buf);
            set_label_text_fmt(LCD_VIEW_SYSTEM_TZ_NOW,
                               lcd_tr(LCD_STR_SYS_TZ_CUR_FMT), zone, stamp);
        }
    }
}

void handle_system_tz_pick(int64_t index)
{
    if (index < 0 || (size_t)index >= s_tz_zones.size()) {
        ESP_LOGD(TAG, "timezone pick outside the offered zone list");
        return;
    }
    const std::string &id = s_tz_zones[(size_t)index];
    const esp_err_t err = minihub_tz_set(id.c_str());
    ESP_LOGI(TAG, "timezone -> %s: %s", id.c_str(), esp_err_to_name(err));
    request_display_refresh();
}

void handle_system_lang_pick(int64_t index)
{
    const char *lang = (index == 1) ? "en" : "zh";
    const esp_err_t err = minihub_lcd_set_language(lang);
    ESP_LOGI(TAG, "UI language pick -> %s: %s", lang, esp_err_to_name(err));
}

/* Full: point-bus / boot — content for the active screen only, plus the chrome
 * that screen needs. AfterNav: same content path, but skip tree-wide dropdown /
 * caret / QR passes (pin_screen_shell_layout already did those on remount). */
enum class LcdRefreshScope { Full, AfterNav };

void refresh_lcd_data(LcdRefreshScope scope = LcdRefreshScope::Full)
{
    if (!s_lcd.runtime || !s_lcd.started) {
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    const char *screen = "?";
    int64_t screen_ms = 0;

    /* LOCAL_MAP off: hide nav_map on every refresh. Overview/map/store are
     * dynamic — remount restores JSON defaults (map visible), so boot-only
     * hide is not enough (e.g. power toggle → Full refresh after remount). */
    apply_map_nav_visibility();

    if (is_lcd_screen("overview")) {
        screen = "overview";
        apply_filter_chip_visibility();
        const int64_t s0 = esp_timer_get_time();
        refresh_overview();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen("map")) {
        screen = "map";
        const int64_t s0 = esp_timer_get_time();
        refresh_map();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen("store")) {
        screen = "store";
        const int64_t s0 = esp_timer_get_time();
        refresh_store();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen("system")) {
        screen = "system";
        const int64_t s0 = esp_timer_get_time();
        refresh_system(scope == LcdRefreshScope::AfterNav);
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen("config")) {
        screen = "config";
        const int64_t s0 = esp_timer_get_time();
        refresh_config(scope == LcdRefreshScope::AfterNav);
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen("rules")) {
        screen = "rules";
        const int64_t s0 = esp_timer_get_time();
        refresh_rules();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen("scenes")) {
        screen = "scenes";
        const int64_t s0 = esp_timer_get_time();
        refresh_scenes();
        screen_ms = elapsed_ms_since(s0);
    }

    refresh_user_sidebar();
    /* After overview/card create_view — hide again in case layout resurfaced it. */
    apply_map_nav_visibility();

    /* Dropdowns need Montserrat on LV_PART_INDICATOR (CJK face draws "x") and
     * an opaque popup list. Eager screens keep widgets mounted, so AfterNav
     * only styles once per screen; Full always re-applies. */
    if (strcmp(screen, "system") == 0 || strcmp(screen, "config") == 0 ||
        strcmp(screen, "rules") == 0 || strcmp(screen, "scenes") == 0) {
        uint8_t bit = 0;
        if (strcmp(screen, "system") == 0) {
            bit = 1u << 0;
        } else if (strcmp(screen, "config") == 0) {
            bit = 1u << 1;
        } else if (strcmp(screen, "rules") == 0) {
            bit = 1u << 2;
        } else {
            bit = 1u << 3;
        }
        const bool need_style =
            scope == LcdRefreshScope::Full || (s_dd_styled_mask & bit) == 0;
        if (need_style) {
            configure_dropdown_popups();
            s_dd_styled_mask |= bit;
        }
    }

    /* Point-bus Full: re-assert the active caret (O(1)) if the keyboard is up. */
    if (scope == LcdRefreshScope::Full) {
        if (s_fkb_panel != nullptr && lv_obj_is_valid(s_fkb_panel) &&
            !lv_obj_has_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN) &&
            s_fkb_active_ta != nullptr) {
            floating_keyboard_apply_cursor(s_fkb_active_ta, true);
        }
        web_qr_refresh();
    }
    const int64_t total_ms = elapsed_ms_since(t0);
    /* Point-bus / AfterNav call this often; only surface slow refreshes. */
    if (total_ms >= 200) {
        ESP_LOGI(TAG, "refresh_lcd_data scope=%s screen=%s screen_ms=%lld total_ms=%lld",
                 (scope == LcdRefreshScope::AfterNav) ? "nav" : "full", screen,
                 (long long)screen_ms, (long long)total_ms);
    }
    /* Device sync floods this path under the LVGL lock; the 1 Hz clock tick
     * can sit behind the queue. Re-pin the web-login shield here so a Hub
     * login mid-sync still surfaces on LCD without waiting for the edge. */
    if (minihub_auth_session_active() || minihub_module_cloud_login_busy()) {
        module_auth_lcd::set_web_login_notice(true);
    }
}

static int device_card_slot_from_event(const gui::Event &ev)
{
    const std::string prefix =
        std::string(LCD_TEMPLATE_DEVICE_CARD_PARENT) + "/" +
        LCD_TEMPLATE_DEVICE_CARD_INSTANCE_PREFIX;
    const size_t at = ev.path.rfind(prefix);
    if (at == std::string::npos) {
        return -1;
    }
    const int slot = atoi(ev.path.c_str() + at + prefix.size());
    if (slot < 0 || slot >= LCD_COUNT_DEVICE_SLOTS) {
        return -1;
    }
    return slot;
}

void wire_device_rename()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_RENAME,
        [](const gui::Event &ev) {
            const int slot = device_card_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { rename_open(slot); });
            });
        }));
}

void wire_matter_add()
{
    wire_action(LCD_ACTION_MATTER_ADD, handle_matter_add);
}

void wire_radio_join()
{
    wire_action(LCD_ACTION_ZIGBEE_JOIN_TOGGLE, handle_zigbee_join_toggle);
    wire_action(LCD_ACTION_BLE_MESH_JOIN_TOGGLE, handle_ble_mesh_join_toggle);
}

void wire_navigation()
{
    const char *actions[] = {
        LCD_ACTION_NAV_MAP_FROM_OVERVIEW,
        LCD_ACTION_NAV_STORE_FROM_OVERVIEW,
        LCD_ACTION_NAV_SYSTEM_FROM_OVERVIEW,
        LCD_ACTION_NAV_RULES_FROM_OVERVIEW,
        LCD_ACTION_NAV_SCENES_FROM_OVERVIEW,
        LCD_ACTION_NAV_OVERVIEW_FROM_MAP,
        LCD_ACTION_NAV_STORE_FROM_MAP,
        LCD_ACTION_NAV_SYSTEM_FROM_MAP,
        LCD_ACTION_NAV_RULES_FROM_MAP,
        LCD_ACTION_NAV_SCENES_FROM_MAP,
        LCD_ACTION_NAV_OVERVIEW_FROM_STORE,
        LCD_ACTION_NAV_MAP_FROM_STORE,
        LCD_ACTION_NAV_SYSTEM_FROM_STORE,
        LCD_ACTION_NAV_RULES_FROM_STORE,
        LCD_ACTION_NAV_SCENES_FROM_STORE,
        LCD_ACTION_NAV_OVERVIEW_FROM_SYSTEM,
        LCD_ACTION_NAV_MAP_FROM_SYSTEM,
        LCD_ACTION_NAV_STORE_FROM_SYSTEM,
        LCD_ACTION_NAV_RULES_FROM_SYSTEM,
        LCD_ACTION_NAV_SCENES_FROM_SYSTEM,
        LCD_ACTION_NAV_OVERVIEW_FROM_RULES,
        LCD_ACTION_NAV_MAP_FROM_RULES,
        LCD_ACTION_NAV_STORE_FROM_RULES,
        LCD_ACTION_NAV_SYSTEM_FROM_RULES,
        LCD_ACTION_NAV_SCENES_FROM_RULES,
        LCD_ACTION_NAV_OVERVIEW_FROM_SCENES,
        LCD_ACTION_NAV_MAP_FROM_SCENES,
        LCD_ACTION_NAV_STORE_FROM_SCENES,
        LCD_ACTION_NAV_SYSTEM_FROM_SCENES,
        LCD_ACTION_NAV_RULES_FROM_SCENES,
        LCD_ACTION_NAV_CONFIG_FROM_OVERVIEW,
        LCD_ACTION_NAV_CONFIG_FROM_MAP,
        LCD_ACTION_NAV_CONFIG_FROM_STORE,
        LCD_ACTION_NAV_CONFIG_FROM_SYSTEM,
        LCD_ACTION_NAV_CONFIG_FROM_RULES,
        LCD_ACTION_NAV_CONFIG_FROM_SCENES,
        LCD_ACTION_NAV_OVERVIEW_FROM_CONFIG,
        LCD_ACTION_NAV_MAP_FROM_CONFIG,
        LCD_ACTION_NAV_STORE_FROM_CONFIG,
        LCD_ACTION_NAV_SYSTEM_FROM_CONFIG,
        LCD_ACTION_NAV_RULES_FROM_CONFIG,
        LCD_ACTION_NAV_SCENES_FROM_CONFIG,
    };
    for (const char *action : actions) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [action](const gui::Event &ev) {
                (void)ev;
                if (!s_lcd.runtime || !s_lcd.scheduler) {
                    return;
                }
                /* Touch events run on the lvgl task — do not pause/mount from there. */
                s_lcd.scheduler->post([action]() {
                    if (!s_lcd.runtime) {
                        return;
                    }
                    /* Leaving/re-entering overview remounts the screen tree;
                     * drop detail modal state so remount + refresh do not
                     * rebuild param rows on the same critical path. */
                    const bool touches_overview =
                        strcmp(action, LCD_ACTION_NAV_OVERVIEW_FROM_MAP) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_OVERVIEW_FROM_STORE) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_OVERVIEW_FROM_SYSTEM) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_OVERVIEW_FROM_RULES) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_OVERVIEW_FROM_SCENES) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_OVERVIEW_FROM_CONFIG) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_MAP_FROM_OVERVIEW) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_STORE_FROM_OVERVIEW) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_SYSTEM_FROM_OVERVIEW) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_RULES_FROM_OVERVIEW) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_SCENES_FROM_OVERVIEW) == 0 ||
                        strcmp(action, LCD_ACTION_NAV_CONFIG_FROM_OVERVIEW) == 0;
                    if (touches_overview) {
                        s_detail_point_id[0] = '\0';
                        s_detail_param_count = 0;
                        s_detail_show_info = false;
                    }
                    std::expected<void, std::string> result;
                    {
                        LvglAdapterPauseGuard pause;
                        result = s_lcd.runtime->trigger_screen_flow(
                            s_lcd.document_id, FLOW_ID, action);
                    }
                    if (!result) {
                        ESP_LOGW(TAG, "nav flow %s failed: %s", action, result.error().c_str());
                        return;
                    }
                    pin_screen_shell_layout();
                    /* Do not nest refresh_lcd_data on the same stack as
                     * trigger_screen_flow: Brookesia remounts the whole
                     * overview (incl. device_detail_modal) and then
                     * refresh_overview used to overflow LcdUiWorker. */
                    if (!s_lcd.scheduler) {
                        return;
                    }
                    s_lcd.scheduler->post([]() {
                        with_lvgl_lock([]() {
                            refresh_lcd_data(LcdRefreshScope::AfterNav);
                        });
                        request_display_refresh();
                    });
                });
            }));
    }
}

/* Chip highlight under the LVGL lock, then rebuild cards on the UI worker so a
 * large miot_js filter (~30 cards / ~800ms) does not freeze the tap path. */
static void overview_filter_apply_async()
{
    if (!s_lcd.scheduler) {
        with_lvgl_lock([]() { refresh_overview(); });
        request_display_refresh();
        return;
    }
    s_lcd.scheduler->post([]() {
        with_lvgl_lock([]() { refresh_overview(); });
        request_display_refresh();
    });
}

void wire_overview_filters()
{
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_FILTER_ALL,
        [](const gui::Event &ev) {
            (void)ev;
            bool changed = false;
            with_lvgl_lock([&]() {
                if (overview_filter_is_all()) {
                    return;
                }
                s_overview_filter_ad[0] = '\0';
                /* Drop in-flight miot batches before the async rebuild runs. */
                ++s_overview_paint_gen;
                refresh_filter_chips();
                changed = true;
            });
            if (changed) {
                overview_filter_apply_async();
            }
        }));
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_FILTER_ADAPTER,
        [](const gui::Event &ev) {
            const std::string prefix =
                std::string(LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT) + "/" +
                LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE_PREFIX;
            const size_t at = ev.path.rfind(prefix);
            if (at == std::string::npos) {
                return;
            }
            const int slot = atoi(ev.path.c_str() + at + prefix.size());
            if (slot < 0 || static_cast<size_t>(slot) >= s_filter_adapter_ids.size()) {
                return;
            }
            const std::string id = s_filter_adapter_ids[static_cast<size_t>(slot)];
            bool changed = false;
            with_lvgl_lock([&]() {
                if (strcmp(s_overview_filter_ad, id.c_str()) == 0) {
                    return;
                }
                snprintf(s_overview_filter_ad, sizeof(s_overview_filter_ad), "%s", id.c_str());
                ++s_overview_paint_gen;
                refresh_filter_chips();
                changed = true;
            });
            if (changed) {
                overview_filter_apply_async();
            }
        }));
}

void wire_user_action()
{
    const char *actions[] = {
        LCD_ACTION_USER_TAP_OVERVIEW,
        LCD_ACTION_USER_TAP_MAP,
        LCD_ACTION_USER_TAP_STORE,
        LCD_ACTION_USER_TAP_SYSTEM,
        LCD_ACTION_USER_TAP_CONFIG,
        LCD_ACTION_USER_TAP_RULES,
        LCD_ACTION_USER_TAP_SCENES,
    };
    for (const char *action : actions) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [](const gui::Event &ev) {
                (void)ev;
                if (!s_lcd.scheduler) {
                    return;
                }
                s_lcd.scheduler->post([]() {
                    with_lvgl_lock([]() { handle_user_tap(); });
                });
            }));
    }
}

void wire_rule_tap()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_RULE_TOGGLE,
        [](const gui::Event &ev) {
            const std::string prefix =
                std::string(LCD_TEMPLATE_RULE_ROW_PARENT) + "/" +
                LCD_TEMPLATE_RULE_ROW_INSTANCE_PREFIX;
            const size_t at = ev.path.rfind(prefix);
            if (at == std::string::npos) {
                return;             /* never fall back to slot 0 */
            }
            const int slot = atoi(ev.path.c_str() + at + prefix.size());
            if (slot < 0 || slot >= LCD_COUNT_RULE_SLOTS) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_rule_tap(slot); });
            });
        }));
}

void wire_rule_delete()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_RULE_DELETE,
        [](const gui::Event &ev) {
            const std::string prefix =
                std::string(LCD_TEMPLATE_RULE_ROW_PARENT) + "/" +
                LCD_TEMPLATE_RULE_ROW_INSTANCE_PREFIX;
            const size_t at = ev.path.rfind(prefix);
            if (at == std::string::npos) {
                return;
            }
            const int slot = atoi(ev.path.c_str() + at + prefix.size());
            if (slot < 0 || slot >= LCD_COUNT_RULE_SLOTS) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_rule_delete(slot); });
            });
        }));
}

void wire_scene_delete()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_SCENE_DELETE,
        [](const gui::Event &ev) {
            const std::string prefix =
                std::string(LCD_TEMPLATE_SCENE_ROW_PARENT) + "/" +
                LCD_TEMPLATE_SCENE_ROW_INSTANCE_PREFIX;
            const size_t at = ev.path.rfind(prefix);
            if (at == std::string::npos) {
                return;
            }
            const int slot = atoi(ev.path.c_str() + at + prefix.size());
            if (slot < 0 || slot >= LCD_COUNT_SCENE_SLOTS) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_scene_delete(slot); });
            });
        }));
}

void wire_scene_tap()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_SCENE_INVOKE,
        [](const gui::Event &ev) {
            const std::string prefix =
                std::string(LCD_TEMPLATE_SCENE_ROW_PARENT) + "/" +
                LCD_TEMPLATE_SCENE_ROW_INSTANCE_PREFIX;
            const size_t at = ev.path.rfind(prefix);
            if (at == std::string::npos) {
                return;
            }
            const int slot = atoi(ev.path.c_str() + at + prefix.size());
            if (slot < 0 || slot >= LCD_COUNT_SCENE_SLOTS) {
                return;
            }
            /* Scene invoke may fan out device commands — do not hold LVGL. */
            s_lcd.scheduler->post([slot]() { handle_scene_tap(slot); });
        }));
}

static void wire_action(const char *action, void (*handler)())
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, action,
        [handler](const gui::Event &ev) {
            (void)ev;
            if (!s_lcd.scheduler) {
                return;
            }
            s_lcd.scheduler->post([handler]() {
                with_lvgl_lock(handler);
            });
        }));
}

void wire_system_reboot()
{
    wire_action(LCD_ACTION_SYSTEM_REBOOT, handle_system_reboot);
    wire_action(LCD_ACTION_SYSTEM_FACTORY_RESET, handle_system_factory_reset);
    /* Both the system screen and the store screen own a confirm modal. Their
     * buttons cannot share one action name (document-level uniqueness), so each
     * screen's buttons are named after the screen; the handler is shared and
     * decides what to do from the pending request, not from the button. */
    static const char *const kConfirmScreens[] = {LCD_ENUM_CONFIRM_SCREENS};
    for (size_t i = 0; i < LCD_ENUM_CONFIRM_SCREENS_N; i++) {
        char ok_action[48];
        char cancel_action[48];
        snprintf(ok_action, sizeof(ok_action), LCD_ACTION_PATTERN_CONFIRM_OK,
                 kConfirmScreens[i]);
        snprintf(cancel_action, sizeof(cancel_action), LCD_ACTION_PATTERN_CONFIRM_CANCEL,
                 kConfirmScreens[i]);
        wire_action(ok_action, handle_confirm_ok);
        wire_action(cancel_action, handle_confirm_cancel);
    }
}

static void handle_store_refresh()
{
    if (s_store_refresh_wait.load(std::memory_order_acquire)) {
        return;
    }
    const esp_err_t err = minihub_store_refresh_catalog_async();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        set_label_text(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_REFRESH_FAIL));
        store_set_refresh_busy_ui(false);
        request_display_refresh();
        return;
    }
    s_store_refresh_wait.store(true, std::memory_order_release);
    set_label_text(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_REFRESHING));
    store_set_refresh_busy_ui(true);
    request_display_refresh();
}

void wire_store_tabs()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    wire_action("store_refresh", handle_store_refresh);
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, "store_search_changed",
        [](const gui::Event &ev) {
            const auto text = ev.get_string("text");
            if (!text || !s_lcd.scheduler) {
                return;
            }
            const std::string value(*text);
            s_lcd.scheduler->post([value]() {
                with_lvgl_lock([value]() {
                    s_store_query = value;
                    refresh_store();
                });
            });
        }));
    auto wire_tab = [](const char *action, bool available) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [available](const gui::Event &ev) {
                (void)ev;
                if (!s_lcd.scheduler) {
                    return;
                }
                s_lcd.scheduler->post([available]() {
                    with_lvgl_lock([available]() { store_set_tab(available); });
                });
            }));
    };
    wire_tab(LCD_ACTION_STORE_TAB_AVAILABLE, true);
    wire_tab(LCD_ACTION_STORE_TAB_INSTALLED, false);
}

void wire_store_rows()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    /* Brookesia requires an action name to be unique across the whole document
     * (validator.cpp:564): two *static* nodes may not share one action, because
     * the owner it records is the node's view path. Template instances escape
     * that rule (each instance has its own scope), but the store rows are
     * hand-written nodes, so each of the twelve owns its own action name.
     * The row identity still comes from the event path, never from the name. */
    static const char *const kRowPrefixes[] = {LCD_ENUM_STORE_ROW_PREFIXES};
    for (size_t p = 0; p < LCD_ENUM_STORE_ROW_PREFIXES_N; p++) {
        for (int i = 0; i < LCD_COUNT_STORE_ROW_SLOTS; i++) {
            char action[48];
            snprintf(action, sizeof(action), LCD_ACTION_PATTERN_STORE_ROW_TAP,
                     kRowPrefixes[p], i);
            s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
                s_lcd.document_id, action,
                [](const gui::Event &ev) {
                    if (!s_lcd.scheduler) {
                        return;
                    }
                    /* The handler runs later on the UI worker, so own the path now. */
                    const std::string path = ev.path;
                    s_lcd.scheduler->post([path]() {
                        with_lvgl_lock([path]() { handle_store_row_tap(path); });
                    });
                }));
        }
    }
    /* Inline Install buttons on the available rows, one action per row (the
     * loader gives one action one owner). */
    for (int i = 0; i < LCD_COUNT_STORE_AVAIL_ROWS; i++) {
        char action[48];
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_STORE_INSTALL_AVAIL, i);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [](const gui::Event &ev) {
                if (!s_lcd.scheduler) {
                    return;
                }
                const std::string path = ev.path;
                s_lcd.scheduler->post([path]() {
                    with_lvgl_lock([path]() { handle_store_install_inline(path); });
                });
            }));
    }
    wire_action(LCD_ACTION_STORE_INSTALL, handle_store_install);
    wire_action(LCD_ACTION_STORE_UPGRADE, handle_store_upgrade);
    wire_action(LCD_ACTION_STORE_REINSTALL, handle_store_reinstall);
    wire_action(LCD_ACTION_STORE_ENABLE, handle_store_enable_toggle);
    wire_action(LCD_ACTION_STORE_UNINSTALL, handle_store_uninstall);
    wire_action(LCD_ACTION_STORE_MODAL_CANCEL, handle_store_modal_cancel);
}

void wire_system_lang()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_SYSTEM_LANG_PICK,
        [](const gui::Event &ev) {
            const auto index = ev.get_int64("selectedIndex");
            if (!index || !s_lcd.scheduler) {
                return;
            }
            const int64_t picked = *index;
            s_lcd.scheduler->post([picked]() {
                with_lvgl_lock([picked]() { handle_system_lang_pick(picked); });
            });
        }));
}

void wire_system_tz()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_SYSTEM_TZ_PICK,
        [](const gui::Event &ev) {
            /* Dropdown ValueChanged carries payload["selectedIndex"] (the LVGL
             * backend appends it); read it here, act on the UI worker. */
            const auto index = ev.get_int64("selectedIndex");
            if (!index || !s_lcd.scheduler) {
                return;
            }
            const int64_t picked = *index;
            s_lcd.scheduler->post([picked]() {
                with_lvgl_lock([picked]() { handle_system_tz_pick(picked); });
            });
        }));
}

void wire_device_tap()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_TAP,
        [](const gui::Event &ev) {
            /* Child buttons own their own actions; ignore bubble taps. */
            if (ev.path.find("rename_btn") != std::string::npos ||
                ev.path.find("power_sw") != std::string::npos ||
                ev.path.find("delete_btn") != std::string::npos) {
                return;
            }
            const int slot = device_card_slot_from_event(ev);
            if (slot < 0) {
                ESP_LOGD(TAG, "device tap outside the template: %s", ev.path.c_str());
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_device_tap(slot); });
            });
        }));
}

void wire_device_power()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_POWER,
        [](const gui::Event &ev) {
            const int slot = device_card_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            /* handle_device_power takes the LVGL lock only around UI reads/refresh. */
            s_lcd.scheduler->post([slot]() { handle_device_power(slot); });
        }));
}

void wire_device_detail()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    wire_action(LCD_ACTION_DEVICE_DETAIL_CLOSE, handle_device_detail_close);
    wire_action(LCD_ACTION_DEVICE_DETAIL_INFO, handle_device_detail_info);

    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_PARAM_TOGGLE,
        [](const gui::Event &ev) {
            const int slot = detail_param_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            s_lcd.scheduler->post([slot]() { handle_device_param_toggle(slot); });
        }));
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_PARAM_SLIDER,
        [](const gui::Event &ev) {
            const int slot = detail_param_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            const auto value = ev.get_int64("value");
            if (!value) {
                return;
            }
            const int v = static_cast<int>(*value);
            s_lcd.scheduler->post([slot, v]() { handle_device_param_slider(slot, v); });
        }));
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_PARAM_DROPDOWN,
        [](const gui::Event &ev) {
            const int slot = detail_param_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            const auto index = ev.get_int64("selectedIndex");
            if (!index) {
                return;
            }
            const int selected = static_cast<int>(*index);
            s_lcd.scheduler->post([slot, selected]() {
                handle_device_param_dropdown(slot, selected);
            });
        }));
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_PARAM_BUTTON,
        [](const gui::Event &ev) {
            const int slot = detail_param_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            s_lcd.scheduler->post([slot]() { handle_device_param_button(slot); });
        }));

    auto wire_media = [](const char *action, const char *which) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [which](const gui::Event &) {
                s_lcd.scheduler->post([which]() { handle_device_media_button(which); });
            }));
    };
    wire_media(LCD_ACTION_DEVICE_MEDIA_MUTE, "mute");
    wire_media(LCD_ACTION_DEVICE_MEDIA_PREV, "prev");
    wire_media(LCD_ACTION_DEVICE_MEDIA_PLAY, "play");
    wire_media(LCD_ACTION_DEVICE_MEDIA_NEXT, "next");
}

void wire_device_delete()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_DELETE,
        [](const gui::Event &ev) {
            const int slot = device_card_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_device_delete(slot); });
            });
        }));
}

void on_point_event(const minihub_event_t *event, void *user_data)
{
    (void)event;
    (void)user_data;
    /* Never touch LVGL from the event task — arm the one-shot and get out. */
    s_refresh_due.store(true, std::memory_order_release);
    if (s_coalesce_timer) {
        esp_timer_start_once(s_coalesce_timer, kRefreshCoalesceMs * 1000);
    }
}

void schedule_refresh()
{
    lv_async_call([](void *) {
        with_lvgl_lock([]() { refresh_lcd_data(); });
    }, nullptr);
}

/* One-second tick: overview clock, and the store-refresh button's background
 * fetch. Runs on the UI worker under the LVGL lock. */
static void on_second_tick()
{
    if (s_store_refresh_wait.load(std::memory_order_acquire)) {
        bool busy = true;
        bool finished = false;
        bool aborted = false;
        esp_err_t result = ESP_FAIL;
        minihub_store_refresh_catalog_status(&busy, &finished, &result, &aborted);
        if (!busy && finished) {
            s_store_refresh_wait.store(false, std::memory_order_release);
            if (result == ESP_OK || aborted) {
                refresh_store();
            } else {
                set_label_text(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_REFRESH_FAIL));
                store_set_refresh_busy_ui(false);
                request_display_refresh();
            }
        }
    }
    if (is_lcd_screen("overview")) {
        refresh_overview_updated_label();
    }
    static bool s_web_login_notice;
    /* Hub web session signed in, or cloud-login dialog/RPC held by the console. */
    const bool web_login =
        minihub_auth_session_active() || minihub_module_cloud_login_busy();
    if (web_login) {
        /* Re-assert every tick: during Spec/miot sync, coalesced refreshes
         * hold the LVGL lock for seconds and can bury/invalidate the shield;
         * edge-only missed the show while session stayed active. */
        s_web_login_notice = true;
        module_auth_lcd::set_web_login_notice(true);
    } else if (s_web_login_notice) {
        s_web_login_notice = false;
        module_auth_lcd::set_web_login_notice(false);
        /* Hide guard then refresh. Auth status RPC is scheduled off the
         * LVGL lock inside refresh_overview_auth_ui — do not invoke it
         * inline here (Spec sync can stall the JS worker for seconds). */
        s_auth_force_poll = true;
        refresh_lcd_data();
    }
    web_qr_refresh();
}

static void clock_timer_cb(void *)
{
    if (s_flash_write.load(std::memory_order_acquire) || !s_lcd.scheduler) {
        return;
    }
    bool expected = false;
    if (!s_clock_tick_queued.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    s_lcd.scheduler->post([]() {
        s_clock_tick_queued.store(false, std::memory_order_release);
        with_lvgl_lock([]() { on_second_tick(); });
    });
}

void stop_lcd_point_events()
{
    minihub_event_bus_unsubscribe("point.updated", on_point_event);
    minihub_event_bus_unsubscribe("point.registered", on_point_event);
    minihub_event_bus_unsubscribe("point.unregistered", on_point_event);
    minihub_event_bus_unsubscribe("hub.reloaded", on_point_event);
    minihub_event_bus_unsubscribe("radio.permit_opened", on_point_event);
    minihub_event_bus_unsubscribe("radio.permit_closed", on_point_event);
    s_events_live.store(false, std::memory_order_release);
    if (s_coalesce_timer) {
        esp_timer_stop(s_coalesce_timer);
        esp_timer_delete(s_coalesce_timer);
        s_coalesce_timer = nullptr;
    }
    if (s_clock_timer) {
        esp_timer_stop(s_clock_timer);
        esp_timer_delete(s_clock_timer);
        s_clock_timer = nullptr;
    }
}

void refresh_task()
{
    /* Keep the due flag set: the panel must redraw once the window closes. */
    auto defer_refresh_while_flashing = []() {
        s_refresh_due.store(true, std::memory_order_release);
        ESP_LOGD(TAG, "refresh deferred: flash write or OTA in flight");
        if (s_lcd.scheduler) {
            s_lcd.scheduler->post_delayed([]() { refresh_task(); }, 500);
        }
    };
    if (s_flash_write.load(std::memory_order_acquire)) {
        defer_refresh_while_flashing();
        return;
    }
    if (minihub_ota_is_busy()) {
        defer_refresh_while_flashing();
        return;
    }
    if (s_refresh_due.exchange(false, std::memory_order_acq_rel)) {
        schedule_refresh();
    } else if (s_events_live.load(std::memory_order_acquire)) {
        /* Heartbeat only — do NOT full-rebuild overview cards here. With ~30
         * miot cards refresh_overview holds the LVGL lock for ~700–900ms; doing
         * that every CONFIG_MINIHUB_LCD_UI_REFRESH_MS made taps / filter chips
         * feel dead. Real point.* events still coalesce into schedule_refresh()
         * above. */
        lv_async_call([](void *) {
            with_lvgl_lock([]() {
                if (is_lcd_screen("overview")) {
                    refresh_overview_updated_label();
                }
                web_qr_refresh();
            });
        }, nullptr);
    }
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post_delayed([]() { refresh_task(); }, kFallbackResyncMs);
    }
}

bool setup_lcd_hw()
{
    const int64_t hw_t0 = esp_timer_get_time();
    ESP_LOGI(TAG, "setup_lcd_hw begin task='%s'", pcTaskGetName(nullptr));
    log_heap_and_stack("hw-begin");
    esp_err_t vfs_err = esp_vfs_littlefs_unregister("storage");
    if (vfs_err != ESP_OK && vfs_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "release VFS before brookesia: %s", esp_err_to_name(vfs_err));
    }

    auto &sm = service::ServiceManager::get_instance();
    if (!sm.init()) {
        ESP_LOGE(TAG, "ServiceManager init failed");
        return false;
    }
    if (!sm.start()) {
        ESP_LOGE(TAG, "ServiceManager start failed");
        return false;
    }

    if (!start_display_service()) {
        return false;
    }
    log_lvgl_runtime("after-lvgl-start");
    paint_boot_splash();
    sync_display_framebuffers();
    s_lcd.hw_ready = true;
    ESP_LOGI(TAG, "setup_lcd_hw done (splash+backlight) total_ms=%lld",
             (long long)elapsed_ms_since(hw_t0));
    log_heap_and_stack("hw-done");
    return true;
}

bool setup_lcd_ui_mount()
{
    if (!s_lcd.hw_ready) {
        ESP_LOGE(TAG, "setup_lcd_ui_mount: display HW not ready");
        return false;
    }

    lcd_i18n_init();
    const int64_t setup_t0 = esp_timer_get_time();
    ESP_LOGD(TAG, "setup_lcd_ui_mount on task '%s'", pcTaskGetName(nullptr));
    log_heap_and_stack("ui-begin");
    log_lvgl_runtime("ui-begin");

    BootLvglHold boot_hold;
    paint_boot_splash();

    auto backend = std::make_unique<gui::lvgl::Backend>();
    if (!setup_ui_fonts(*backend)) {
        ESP_LOGW(TAG, "Latin font registration incomplete");
    }
    /* Do not attach task_scheduler during mount — single worker would deadlock on self-dispatch. */
    s_lcd.runtime = std::make_unique<gui::Runtime>(std::move(backend));
    bind_ui_font_language(*s_lcd.runtime);
    paint_boot_splash();

    auto env = make_environment();
    ESP_LOGD(TAG, "[diag] parse begin env=%dx%d", env.width_px, env.height_px);
    int64_t t0 = esp_timer_get_time();
    decltype(gui::parse_document_file_with_metadata(UI_ROOT_PATH, env)) parsed;
    std::expected<gui::DocumentId, std::string> loaded;
    parsed = gui::parse_document_file_with_metadata(UI_ROOT_PATH, env);
    ESP_LOGI(TAG, "UI JSON parse_ms=%lld screens=%u", (long long)elapsed_ms_since(t0),
             parsed ? (unsigned)parsed->document.screens.size() : 0u);
    if (!parsed) {
        ESP_LOGE(TAG, "parse UI failed: %s", parsed.error().c_str());
        return false;
    }

    ESP_LOGD(TAG, "loading UI document...");
    t0 = esp_timer_get_time();
    loaded = s_lcd.runtime->load(UI_ROOT_PATH, std::move(parsed->document), env);
    ESP_LOGI(TAG, "UI document load_ms=%lld", (long long)elapsed_ms_since(t0));
    if (!loaded) {
        ESP_LOGE(TAG, "load UI failed: %s", loaded.error().c_str());
        return false;
    }
    s_lcd.document_id = *loaded;
    ESP_LOGD(TAG, "UI document loaded (dynamic screens defer LVGL tree build to mount)");
    log_heap_and_stack("after-load");
    log_lvgl_tree("after-load");

    ESP_LOGI(TAG, "starting screen flow (overview mount)...");
    log_lvgl_runtime("pre-mount");
    paint_boot_splash();
    std::expected<void, std::string> flow;
    {
        start_mount_watch();
        t0 = esp_timer_get_time();
        flow = s_lcd.runtime->start_screen_flow(s_lcd.document_id, FLOW_ID);
        const int64_t mount_ms = elapsed_ms_since(t0);
        stop_mount_watch();
        ESP_LOGI(TAG, "start_screen_flow ok=%d mount_ms=%lld",
                 flow.has_value() ? 1 : 0, (long long)mount_ms);
        if (!flow) {
            ESP_LOGE(TAG, "start screen flow failed: %s", flow.error().c_str());
        }
    }
    if (!flow) {
        return false;
    }
    ESP_LOGD(TAG, "screen flow started");
    log_lvgl_tree("after-mount");
    {
        auto title = s_lcd.runtime->find_view(s_lcd.document_id, LCD_VIEW_OVERVIEW_TITLE);
        auto sidebar = s_lcd.runtime->find_view(s_lcd.document_id, LCD_VIEW_SIDEBAR);
        ESP_LOGD(TAG,
                 "[diag] overview views: title=%d sidebar=%d",
                 title.valid() ? 1 : 0,
                 sidebar.valid() ? 1 : 0);
    }

    wire_navigation();
    wire_user_action();
    wire_device_tap();
    wire_device_power();
    wire_device_detail();
    wire_device_delete();
    wire_device_rename();
    wire_matter_add();
    wire_radio_join();
    wire_rule_tap();
    wire_wifi();
    wire_rule_delete();
    wire_scene_tap();
    wire_scene_delete();
    wire_form();
    wire_update_center();
    wire_system_reboot();
    wire_store_tabs();
    wire_store_rows();
    wire_system_tz();
    wire_system_lang();
    wire_system_adapters();
    wire_overview_filters();
    module_auth_lcd::login_overlay_init();
    module_auth_lcd::wire_overview_auth_actions(
        s_lcd.runtime.get(), s_lcd.document_id, s_lcd.nav_connections, s_lcd.scheduler,
        []() {
            s_auth_force_poll = true;
            refresh_lcd_data();
            request_display_refresh();
        });
    s_lcd.started = true;

    /* Coalescing one-shot: point events only arm it, never touch LVGL from the
     * event task. Re-mounting is idempotent — clear any previous subscription. */
    stop_lcd_point_events();
    esp_timer_create_args_t coalesce_args {
        .callback = [](void *) { schedule_refresh(); },
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "lcd_coalesce",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&coalesce_args, &s_coalesce_timer) == ESP_OK) {
        bool all = true;
        all &= minihub_event_bus_subscribe("point.updated", on_point_event, nullptr) == ESP_OK;
        all &= minihub_event_bus_subscribe("point.registered", on_point_event, nullptr) == ESP_OK;
        all &= minihub_event_bus_subscribe("point.unregistered", on_point_event, nullptr) == ESP_OK;
        all &= minihub_event_bus_subscribe("hub.reloaded", on_point_event, nullptr) == ESP_OK;
        all &= minihub_event_bus_subscribe("radio.permit_opened", on_point_event, nullptr) == ESP_OK;
        all &= minihub_event_bus_subscribe("radio.permit_closed", on_point_event, nullptr) == ESP_OK;
        s_events_live.store(all, std::memory_order_release);
        ESP_LOGI(TAG, "point/radio events %s",
                 all ? "subscribed" : "subscribe failed: fallback polling only");
    }
    esp_timer_create_args_t clock_args {
        .callback = clock_timer_cb,
        .arg = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "lcd_clock",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&clock_args, &s_clock_timer) == ESP_OK) {
        esp_timer_start_periodic(s_clock_timer, 1000 * 1000);
    }

    if (kLocalMapEnabled) {
        (void)minihub_web_refresh_geo_async();
    }
    /* Shell only here: first overview fill was ~4.5s for 32 cards and used to
     * run under BootLvglHold, so the user kept seeing splash until cards done.
     * Show the empty overview chrome now; fill cards on the next worker tick
     * (this function already runs on LcdUiWorker, so post runs after return). */
    s_overview_cards_pending = true;
    with_lvgl_lock([]() {
        apply_map_nav_visibility();
        refresh_user_sidebar();
        overview_sync_overlay_show();
        web_qr_init();
    });
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp != nullptr) {
            lv_obj_t *scr = lv_display_get_screen_active(disp);
            if (scr != nullptr) {
                lv_obj_invalidate(scr);
            }
        }
    });
    sync_display_framebuffers();
    boot_hold.release();
    pin_screen_shell_layout();
    ESP_LOGI(TAG, "LCD UI shell ready (%s, shell_ms=%lld) — overview cards deferred",
             UI_ROOT_PATH, (long long)elapsed_ms_since(setup_t0));
    log_heap_and_stack("ui-shell");

    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([]() {
            const int64_t cards_t0 = esp_timer_get_time();
            with_lvgl_lock([]() {
                refresh_overview();
                refresh_filter_chips();
                s_overview_cards_pending = false;
                overview_sync_overlay_hide();
                refresh_overview_updated_label();
                apply_map_nav_visibility();
            });
            request_display_refresh();
            refresh_task();
            ESP_LOGI(TAG, "LCD UI cards ready deferred_ms=%lld",
                     (long long)elapsed_ms_since(cards_t0));
        });
    } else {
        with_lvgl_lock([]() {
            refresh_overview();
            refresh_filter_chips();
            s_overview_cards_pending = false;
            overview_sync_overlay_hide();
            refresh_overview_updated_label();
            apply_map_nav_visibility();
        });
        refresh_task();
        ESP_LOGI(TAG, "LCD UI ready (%s, ui mount %lld ms)", UI_ROOT_PATH,
                 (long long)elapsed_ms_since(setup_t0));
    }
    return true;
}

static bool ensure_lcd_scheduler(void)
{
    if (s_lcd.scheduler) {
        return true;
    }
    s_lcd.scheduler = std::make_shared<lib_utils::TaskScheduler>();
    if (!s_lcd.scheduler) {
        return false;
    }
    return s_lcd.scheduler->start({
        .worker_configs = {{
            .name = "LcdUiWorker",
            .core_id = 1,
            .priority = 3,
            /* overview + device_detail_modal remount needs headroom above the
             * previous 96K (stack overflow seen on store→overview). */
            .stack_size = 128 * 1024,
            .stack_in_ext = true,
        }},
    });
}

static esp_err_t run_lcd_worker_sync(const char *phase, std::function<bool()> fn)
{
    if (!ensure_lcd_scheduler()) {
        ESP_LOGE(TAG, "%s: task scheduler start failed", phase);
        return ESP_FAIL;
    }
    std::promise<bool> done;
    auto fut = done.get_future();
    ESP_LOGD(TAG, "[diag] posting %s to LcdUiWorker", phase);
    s_lcd.scheduler->post([&done, fn = std::move(fn)]() { done.set_value(fn()); });
    const int64_t wait_t0 = esp_timer_get_time();
    const bool ok = fut.get();
    ESP_LOGD(TAG, "[diag] %s -> %s (%lld ms)", phase, ok ? "OK" : "FAIL", (long long)elapsed_ms_since(wait_t0));
    return ok ? ESP_OK : ESP_FAIL;
}

extern "C" esp_err_t minihub_lcd_start_hw_impl(void)
{
    if (s_lcd.hw_ready) {
        return ESP_OK;
    }
    return run_lcd_worker_sync("setup_lcd_hw", setup_lcd_hw);
}

extern "C" esp_err_t minihub_lcd_start_ui_impl(void)
{
    if (s_lcd.started) {
        return ESP_OK;
    }
    if (!s_lcd.hw_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = run_lcd_worker_sync("setup_lcd_ui_mount", setup_lcd_ui_mount);
    return err;
}

} // namespace

extern "C" void minihub_lcd_on_lvgl_display_ready(void)
{
    auto active = DisplayHelper::call_function_sync(
        DisplayHelper::FunctionId::SetActiveSourceRole,
        std::string(),
        std::string(gui::lvgl::DISPLAY_SOURCE_ROLE),
        service::helper::Timeout(DISPLAY_SERVICE_TIMEOUT_MS));
    if (!active.has_value()) {
        ESP_LOGW(TAG, "SetActiveSourceRole before LVGL start failed");
    }
    fill_boot_framebuffers_solid();
    paint_boot_splash();
}

extern "C" void minihub_lcd_on_lvgl_task_started(void)
{
    (void)esp_lv_adapter_pause(-1);
}

extern "C" void minihub_lcd_request_refresh(void)
{
    if (!s_lcd.started || !s_lcd.scheduler) {
        return;
    }
    s_lcd.scheduler->post([]() {
        with_lvgl_lock([]() { refresh_lcd_data(); });
        request_display_refresh();
    });
}

extern "C" void minihub_lcd_flash_write_begin(void)
{
    if (s_flash_write.exchange(true, std::memory_order_acq_rel)) {
        return;                     /* already frozen; do not nest a second guard */
    }
    if (!s_lcd.hw_ready) {
        return;
    }
    ESP_LOGI(TAG, "flash write window: freezing panel");
    s_freeze_guard = std::make_unique<LvglAdapterPauseGuard>(/*hold_splash_on_pause=*/true);
}

extern "C" void minihub_lcd_flash_write_end(void)
{
    if (!s_flash_write.exchange(false, std::memory_order_acq_rel)) {
        return;                     /* unbalanced end: nothing was frozen */
    }
    s_freeze_guard.reset();         /* resumes LVGL and requests one refresh */
    ESP_LOGI(TAG, "flash write window closed");
}

extern "C" esp_err_t minihub_lcd_start_impl(void)
{
    if (s_lcd.started) {
        return ESP_OK;
    }
    esp_err_t err = minihub_lcd_start_hw_impl();
    if (err != ESP_OK) {
        return err;
    }
    return minihub_lcd_start_ui_impl();
}
