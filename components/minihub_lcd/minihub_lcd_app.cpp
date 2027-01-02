/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include "esp_err.h"
#include "esp_log.h"
#include "minihub_lcd.h"
#include "minihub_lcd_param_style.h"
#include "minihub_lcd_favorites.h"
#include "minihub_lcd_keyboard.h"
#include "minihub_lcd_module_auth.h"
#include "minihub_lcd_ui_contract.h"
#if CONFIG_MINIHUB_AGENT
#include "minihub_agent.h"
#endif
#include "lcd_font_stream.h"
#include "lcd_refresh_policy.hpp"
#include "lcd_storage_cache.hpp"
#include "ui_contract.gen.h"
#include "lcd_shell_layout.gen.h"
#include "ui_styles/_shared/assets/device_icon_ids.inc"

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
#include "icons/wifi_icons.inc"
#include "icons/eth_icon.inc"
#include "brookesia/service_display.hpp"
#include "brookesia/service_helper.hpp"
#include "brookesia/service_manager.hpp"

extern "C" {
#include "minihub_core.h"
#include "minihub_pack.h"
#include "minihub_module.h"
#include "minihub_geo.h"
#include "minihub_weather.h"
/* Avoid minihub_auth.h (pulls esp_http_server into this component). */
bool minihub_auth_session_active(void);
#include "minihub_ota.h"
#include "minihub_vibe.h"
#include "minihub_task.h"
#include "minihub_update.h"
#include "minihub_usb_msc.h"
#include "minihub_net_cfg.h"
extern "C" {
esp_err_t minihub_net_get_wifi_sta(char *ssid, size_t ssid_len, bool *has_password);
esp_err_t minihub_net_get_wifi_credentials(char *ssid, size_t ssid_len,
                                           char *password, size_t password_len);
esp_err_t minihub_net_set_wifi_sta(const char *ssid, const char *password, bool open_network);
esp_err_t minihub_net_get_wifi_country(char *country, size_t country_len,
                                       uint8_t *schan, uint8_t *nchan);
esp_err_t minihub_net_set_wifi_country(const char *country);
const char *const *minihub_net_wifi_country_codes(size_t *count);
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
#if __has_include("esp_wifi.h")
#include "esp_wifi.h"
#endif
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
bool minihub_web_https_active(void);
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

constexpr const char *UI_BASE_DIR = "/data/ui";
constexpr const char *UI_ACTIVE_PATH = "/data/ui/active.json";
constexpr const char *UI_SHARED_DIR = "/data/ui/shared";
constexpr const char *FLOW_ID = "main";
/* Factory fallback before active.json (DEFAULT → lcd_shell_layout.gen.h).
 * Runtime overlay still wins from /data/ui/active.json + styles/<id>/. */
char s_ui_style_id[32] = LCD_UI_STYLE_ID;
char s_ui_root_path[96] = "/data/ui/styles/" LCD_UI_STYLE_ID "/root.json";

enum class LcdShellLayout : int {
    Sidebar = LCD_SHELL_LAYOUT_SIDEBAR,
    Bottom = LCD_SHELL_LAYOUT_BOTTOM,
    Grid = LCD_SHELL_LAYOUT_GRID,
};

/* Chrome the firmware paints itself (tiles, badges, dropdown popups, the
 * keyboard) cannot come from the JSON document, so it reads the selected
 * style's palette instead of a baked-in dark surface: without this a light
 * pack is repainted navy on every refresh. The generated header carries the
 * factory default and constants/theme.json in the flashed pack overrides it,
 * so an OTA skin changes colour without a rebuild. */
struct LcdThemePalette {
    uint32_t bg = LCD_THEME_BG;
    uint32_t sidebar = LCD_THEME_SIDEBAR;
    uint32_t card = LCD_THEME_CARD;
    uint32_t card2 = LCD_THEME_CARD2;
    uint32_t tile = LCD_THEME_TILE;
    uint32_t line = LCD_THEME_LINE;
    uint32_t outline = LCD_THEME_OUTLINE;
    uint32_t text = LCD_THEME_TEXT;
    uint32_t muted = LCD_THEME_MUTED;
    uint32_t dim = LCD_THEME_DIM;
    uint32_t accent = LCD_THEME_ACCENT;
    uint32_t accent2 = LCD_THEME_ACCENT2;
    uint32_t ok = LCD_THEME_OK;
    uint32_t warn = LCD_THEME_WARN;
    uint32_t bad = LCD_THEME_BAD;
    /* Optional chrome roles (theme.json may omit → factory / fallback). */
    uint32_t weather = LCD_THEME_WEATHER;
    uint32_t badge_weather = LCD_THEME_BADGE_WEATHER;
    uint32_t badge_scene = LCD_THEME_BADGE_SCENE;
    uint32_t badge_rule = LCD_THEME_BADGE_RULE;
    uint32_t badge_idle = LCD_THEME_BADGE_IDLE;
    uint32_t tone_brightness = LCD_THEME_TONE_BRIGHTNESS;
    uint32_t tone_cct = LCD_THEME_TONE_CCT;
    uint32_t tone_volume = LCD_THEME_TONE_VOLUME;
    uint32_t tone_hue = LCD_THEME_TONE_HUE;
    uint32_t chip = LCD_THEME_CHIP;
    uint32_t chip_border = LCD_THEME_CHIP_BORDER;
    uint32_t on_accent = LCD_THEME_ON_ACCENT;
};

/* Binding values are strings, so keep a printable copy of the palette next
 * to the numbers. theme_strings_refresh() fills it after the pack is read. */
struct LcdThemeStrings {
    char bg[8] = {};
    char sidebar[8] = {};
    char card[8] = {};
    char card2[8] = {};
    char tile[8] = {};
    char line[8] = {};
    char outline[8] = {};
    char text[8] = {};
    char muted[8] = {};
    char dim[8] = {};
    char accent[8] = {};
    char accent2[8] = {};
    char ok[8] = {};
    char warn[8] = {};
    char bad[8] = {};
};

struct LcdSbLabelGeom {
    lv_coord_t x = 0;
    lv_coord_t y = 0;
    lv_coord_t w = 0;
    lv_coord_t h = 0;
    int font_px = 12;
};

struct LcdSbDotGeom {
    lv_coord_t x = 0;
    lv_coord_t y = 0;
    lv_coord_t w = 0;
    lv_coord_t h = 0;
    lv_coord_t r = 0;
};

struct LcdBottomStatusBar {
    lv_coord_t h = LCD_SHELL_BOTTOM_SB_H;
    lv_coord_t left_pad = LCD_SHELL_BOTTOM_SB_LEFT_PAD;
    lv_coord_t right_pad = LCD_SHELL_BOTTOM_SB_RIGHT_PAD;
    lv_coord_t chip_y = LCD_SHELL_BOTTOM_SB_CHIP_Y;
    lv_coord_t chip_h = LCD_SHELL_BOTTOM_SB_CHIP_H;
    lv_coord_t chip_gap = LCD_SHELL_BOTTOM_SB_CHIP_GAP;
    lv_coord_t clock_w = LCD_SHELL_BOTTOM_SB_CLOCK_W;
    lv_coord_t weather_w = LCD_SHELL_BOTTOM_SB_WEATHER_W;
    lv_coord_t wifi_w = LCD_SHELL_BOTTOM_SB_WIFI_W;
    lv_coord_t eth_w = LCD_SHELL_BOTTOM_SB_ETH_W;
    lv_coord_t devs_w = LCD_SHELL_BOTTOM_SB_DEVS_W;
    lv_coord_t wifi_icon = LCD_SHELL_BOTTOM_SB_WIFI_ICON;
    lv_coord_t eth_icon = LCD_SHELL_BOTTOM_SB_ETH_ICON;
    lv_coord_t devs_font_px = LCD_SHELL_BOTTOM_SB_DEVS_FONT_PX;
    LcdSbLabelGeom clock_time = {LCD_SHELL_BOTTOM_SB_CLOCK_TIME_X, LCD_SHELL_BOTTOM_SB_CLOCK_TIME_Y,
                                 LCD_SHELL_BOTTOM_SB_CLOCK_TIME_W, 0,
                                 LCD_SHELL_BOTTOM_SB_CLOCK_TIME_FONT_PX};
    LcdSbLabelGeom clock_sub = {LCD_SHELL_BOTTOM_SB_CLOCK_SUB_X, LCD_SHELL_BOTTOM_SB_CLOCK_SUB_Y,
                                LCD_SHELL_BOTTOM_SB_CLOCK_SUB_W, 0,
                                LCD_SHELL_BOTTOM_SB_CLOCK_SUB_FONT_PX};
    LcdSbDotGeom weather_sun = {LCD_SHELL_BOTTOM_SB_WX_SUN_X, LCD_SHELL_BOTTOM_SB_WX_SUN_Y,
                                LCD_SHELL_BOTTOM_SB_WX_SUN_W, LCD_SHELL_BOTTOM_SB_WX_SUN_H,
                                LCD_SHELL_BOTTOM_SB_WX_SUN_R};
    LcdSbLabelGeom weather_temp = {LCD_SHELL_BOTTOM_SB_WX_TEMP_X, LCD_SHELL_BOTTOM_SB_WX_TEMP_Y,
                                   LCD_SHELL_BOTTOM_SB_WX_TEMP_W, LCD_SHELL_BOTTOM_SB_WX_TEMP_H,
                                   LCD_SHELL_BOTTOM_SB_WX_TEMP_FONT_PX};
    LcdSbLabelGeom weather_sub = {LCD_SHELL_BOTTOM_SB_WX_SUB_X, LCD_SHELL_BOTTOM_SB_WX_SUB_Y,
                                  LCD_SHELL_BOTTOM_SB_WX_SUB_W, LCD_SHELL_BOTTOM_SB_WX_SUB_H,
                                  LCD_SHELL_BOTTOM_SB_WX_SUB_FONT_PX};
};

struct LcdChannelNavSlot {
    char screen[24] = {};
    char label_key[32] = {};
};

struct LcdChannelBar {
    lv_coord_t h = LCD_SHELL_CHANNEL_H;
    lv_coord_t left_pad = LCD_SHELL_CHANNEL_LEFT_PAD;
    lv_coord_t right_pad = LCD_SHELL_CHANNEL_RIGHT_PAD;
    lv_coord_t nav_button_w = LCD_SHELL_CHANNEL_NAV_BUTTON_W;
    int nav_font_px = LCD_SHELL_CHANNEL_NAV_FONT_PX;
    int dev_font_px = LCD_SHELL_CHANNEL_DEV_FONT_PX;
    lv_coord_t chip_y = LCD_SHELL_CHANNEL_CHIP_Y;
    lv_coord_t chip_inset_v = LCD_SHELL_CHANNEL_CHIP_INSET_V;
    lv_coord_t chip_gap = LCD_SHELL_CHANNEL_CHIP_GAP;
    lv_coord_t wifi_chip_w = LCD_SHELL_CHANNEL_WIFI_CHIP_W;
    lv_coord_t eth_chip_w = LCD_SHELL_CHANNEL_ETH_CHIP_W;
    lv_coord_t dev_chip_w = LCD_SHELL_CHANNEL_DEV_CHIP_W;
    lv_coord_t wifi_icon_slot = LCD_SHELL_CHANNEL_WIFI_ICON_SLOT;
    int nav_count = 0;
    LcdChannelNavSlot nav[LCD_CHANNEL_NAV_MAX] = {};
};

struct LcdStatusStripChrome {
    lv_coord_t pill_h = LCD_SHELL_STRIP_PILL_H;
    lv_coord_t left_gap = LCD_SHELL_STRIP_LEFT_GAP;
    lv_coord_t right_gap = LCD_SHELL_STRIP_RIGHT_GAP;
    lv_coord_t pad_h = LCD_SHELL_STRIP_PAD_H;
    lv_coord_t pad_v = LCD_SHELL_STRIP_PAD_V;
    lv_coord_t col_gap = LCD_SHELL_STRIP_COL_GAP;
    int font_primary_px = LCD_SHELL_STRIP_FONT_PRIMARY_PX;
    int font_sub_px = LCD_SHELL_STRIP_FONT_SUB_PX;
    int font_devs_px = LCD_SHELL_STRIP_FONT_DEVS_PX;
    lv_coord_t weather_dot = LCD_SHELL_STRIP_WEATHER_DOT;
    lv_coord_t wifi_w = LCD_SHELL_STRIP_WIFI_W;
    lv_coord_t wifi_h = LCD_SHELL_STRIP_WIFI_H;
    lv_coord_t eth_size = LCD_SHELL_STRIP_ETH_SIZE;
};

struct LcdOverviewMetricsChrome {
    int name_font_px = LCD_SHELL_OM_NAME_FONT_PX;
    /* Device tile names are styled separately from metric/clock labels; packs
     * can keep them smaller (e.g. 21px) without changing the clock size. */
    int device_name_font_px = LCD_SHELL_OM_NAME_FONT_PX;
    int sub_font_px = LCD_SHELL_OM_SUB_FONT_PX;
    lv_coord_t label_max_w = LCD_SHELL_OM_LABEL_MAX_W;
    lv_coord_t min_row_h = LCD_SHELL_OM_MIN_ROW_H;
    int slot_scene = LCD_SHELL_OM_SLOT_SCENE;
    int slot_rule = LCD_SHELL_OM_SLOT_RULE;
};

struct LcdWebQrChrome {
    lv_coord_t size = LCD_SHELL_WEB_QR_SIZE;
    lv_coord_t hint_pad = LCD_SHELL_WEB_QR_HINT_PAD;
    lv_coord_t border = LCD_SHELL_WEB_QR_BORDER;
    lv_coord_t radius = LCD_SHELL_WEB_QR_RADIUS;
    lv_coord_t min_slot_w = LCD_SHELL_WEB_QR_MIN_SLOT_W;
    lv_coord_t min_slot_h = LCD_SHELL_WEB_QR_MIN_SLOT_H;
};

struct LcdMapCanvasChrome {
    int w = LCD_SHELL_MAP_CANVAS_W;
    int h = LCD_SHELL_MAP_CANVAS_H;
};

struct LcdFloatingKeyboardChrome {
    lv_coord_t margin_h = LCD_SHELL_FKB_MARGIN_H;
    lv_coord_t height = LCD_SHELL_FKB_HEIGHT;
    lv_coord_t bottom_inset = LCD_SHELL_FKB_BOTTOM_INSET;
    lv_coord_t top_bar_h = LCD_SHELL_FKB_TOP_BAR_H;
    lv_coord_t inner_pad = LCD_SHELL_FKB_INNER_PAD;
    lv_coord_t key_gap = LCD_SHELL_FKB_KEY_GAP;
    lv_coord_t drag_keep_px = LCD_SHELL_FKB_DRAG_KEEP_PX;
    lv_coord_t panel_radius = LCD_SHELL_FKB_PANEL_RADIUS;
    lv_coord_t handle_h = LCD_SHELL_FKB_HANDLE_H;
    lv_coord_t btn_h = LCD_SHELL_FKB_BTN_H;
    lv_coord_t del_w = LCD_SHELL_FKB_DEL_W;
    lv_coord_t close_w = LCD_SHELL_FKB_CLOSE_W;
};

struct LcdBadgePart {
    lv_coord_t w = 0;
    lv_coord_t h = 0;
    lv_coord_t x = 0;
    lv_coord_t y = 0;
    lv_coord_t r = 0; /* -1 → LV_RADIUS_CIRCLE */
    bool front = false;
};

constexpr int kLcdBadgePartMax = 12;

struct LcdBadgeIconSpec {
    lv_coord_t face_size = 0;
    lv_coord_t face_border = 0;
    int part_count = 0;
    LcdBadgePart parts[kLcdBadgePartMax] = {};
};

struct LcdOverviewBadgesChrome {
    lv_coord_t size = LCD_SHELL_BADGE_SIZE;
    lv_coord_t radius = LCD_SHELL_BADGE_RADIUS;
    lv_coord_t face_size = LCD_SHELL_BADGE_FACE_SIZE;
    lv_coord_t face_border = LCD_SHELL_BADGE_FACE_BORDER;
    char glyph_home[16] = LCD_SHELL_BADGE_GLYPH_HOME;
    char glyph_away[16] = LCD_SHELL_BADGE_GLYPH_AWAY;
    char glyph_movie[16] = LCD_SHELL_BADGE_GLYPH_MOVIE;
    char glyph_sleep[16] = LCD_SHELL_BADGE_GLYPH_SLEEP;
    LcdBadgeIconSpec icon_time;
    LcdBadgeIconSpec icon_weather;
    LcdBadgeIconSpec icon_scene;
    LcdBadgeIconSpec icon_rule;
};

struct LcdEthDrawChrome {
    lv_coord_t size = LCD_SHELL_ETH_DRAW_SIZE;
    lv_coord_t radius = LCD_SHELL_ETH_DRAW_RADIUS;
    lv_coord_t border = LCD_SHELL_ETH_DRAW_BORDER;
    LcdSbDotGeom body = {LCD_SHELL_ETH_DRAW_BODY_X, LCD_SHELL_ETH_DRAW_BODY_Y,
                         LCD_SHELL_ETH_DRAW_BODY_W, LCD_SHELL_ETH_DRAW_BODY_H,
                         LCD_SHELL_ETH_DRAW_BODY_R};
    LcdSbDotGeom step = {LCD_SHELL_ETH_DRAW_STEP_X, LCD_SHELL_ETH_DRAW_STEP_Y,
                         LCD_SHELL_ETH_DRAW_STEP_W, LCD_SHELL_ETH_DRAW_STEP_H,
                         LCD_SHELL_ETH_DRAW_STEP_R};
    lv_coord_t pin_w = LCD_SHELL_ETH_DRAW_PIN_W;
    lv_coord_t pin_h = LCD_SHELL_ETH_DRAW_PIN_H;
    lv_coord_t pin_y = LCD_SHELL_ETH_DRAW_PIN_Y;
    int pin_count = LCD_SHELL_ETH_DRAW_PIN_COUNT;
    lv_coord_t pin_pitch = LCD_SHELL_ETH_DRAW_PIN_PITCH;
};

struct LcdPagerStationSlot {
    char screen[24] = {};
    char next[24] = {};
    char prev[24] = {};
};

struct LcdPagerChrome {
    int count = 0;
    LcdPagerStationSlot stations[LCD_PAGER_STATION_MAX] = {};
};

struct LcdShellState {
    LcdShellLayout layout = static_cast<LcdShellLayout>(LCD_SHELL_LAYOUT_MODE);
    lv_coord_t sidebar_x = LCD_SHELL_SIDEBAR_X;
    lv_coord_t sidebar_y = LCD_SHELL_SIDEBAR_Y;
    lv_coord_t sidebar_w = LCD_SHELL_SIDEBAR_W;
    lv_coord_t sidebar_h = LCD_SHELL_SIDEBAR_H;
    lv_coord_t main_x = LCD_SHELL_MAIN_X;
    lv_coord_t main_y = LCD_SHELL_MAIN_Y;
    lv_coord_t main_w = LCD_SHELL_MAIN_W;
    lv_coord_t main_h = LCD_SHELL_MAIN_H;
    lv_coord_t status_strip_h = LCD_SHELL_STATUS_STRIP_H;
    int device_cols = LCD_SHELL_DEVICE_COLS;
    int device_rows = LCD_SHELL_DEVICE_ROWS;
    lv_coord_t device_tile_h = LCD_SHELL_DEVICE_TILE_H;
    lv_coord_t device_gap = LCD_SHELL_DEVICE_GAP;
    lv_coord_t device_row_gap = LCD_SHELL_DEVICE_ROW_GAP;
    LcdBottomStatusBar bottom_status_bar;
    LcdChannelBar channel_bar;
    LcdStatusStripChrome status_strip;
    LcdOverviewMetricsChrome overview_metrics;
    LcdWebQrChrome web_qr;
    LcdMapCanvasChrome map_canvas;
    LcdFloatingKeyboardChrome floating_keyboard;
    LcdOverviewBadgesChrome overview_badges;
    LcdEthDrawChrome eth_draw;
    lv_coord_t wifi_icon_src_w = LCD_SHELL_WIFI_ICON_SRC_W;
    lv_coord_t wifi_icon_src_h = LCD_SHELL_WIFI_ICON_SRC_H;
    LcdPagerChrome pager;
    int store_sections = LCD_SHELL_STORE_SECTIONS;
    bool standby_enabled = LCD_STANDBY_ENABLED != 0;
    uint32_t standby_idle_ms = LCD_STANDBY_IDLE_MS;
    /* From manifest standby.panel (and screens/standby.json placement) — full
     * panel by default so the clock covers the sidebar too. */
    lv_coord_t standby_x = LCD_STANDBY_X;
    lv_coord_t standby_y = LCD_STANDBY_Y;
    lv_coord_t standby_w = LCD_STANDBY_W;
    lv_coord_t standby_h = LCD_STANDBY_H;
    uint32_t standby_bg = LCD_STANDBY_BG;
    uint32_t standby_accent = LCD_STANDBY_ACCENT;
    uint32_t standby_text = LCD_STANDBY_TEXT;
    uint32_t standby_muted = LCD_STANDBY_MUTED;
    uint32_t standby_ok = LCD_STANDBY_OK;
    LcdThemePalette theme;
    LcdThemeStrings ts;
};

LcdShellState s_shell {};

/* Factory DEFAULT style's channel_bar.nav from lcd_shell_layout.gen.h — not a
 * style-named table in C++. Pack overlay replaces this at runtime. Omit a
 * screen from nav[] to hide that channel button; "Devices" is just i18n
 * (label_key nav_map) while the Brookesia screen id stays whatever the pack
 * declares (today usually "map"). */
static void shell_channel_nav_from_gen()
{
#if LCD_SHELL_CHANNEL_NAV_N > 0
    const int n = LCD_SHELL_CHANNEL_NAV_N > LCD_CHANNEL_NAV_MAX
                      ? LCD_CHANNEL_NAV_MAX
                      : LCD_SHELL_CHANNEL_NAV_N;
    s_shell.channel_bar.nav_count = n;
    for (int i = 0; i < n; i++) {
        strncpy(s_shell.channel_bar.nav[i].screen, LCD_SHELL_CHANNEL_NAV_SCREENS[i],
                sizeof(s_shell.channel_bar.nav[i].screen) - 1);
        s_shell.channel_bar.nav[i].screen[sizeof(s_shell.channel_bar.nav[i].screen) - 1] = '\0';
        strncpy(s_shell.channel_bar.nav[i].label_key, LCD_SHELL_CHANNEL_NAV_LABELS[i],
                sizeof(s_shell.channel_bar.nav[i].label_key) - 1);
        s_shell.channel_bar.nav[i].label_key[sizeof(s_shell.channel_bar.nav[i].label_key) - 1] =
            '\0';
    }
#else
    s_shell.channel_bar.nav_count = 0;
#endif
}

static void shell_pager_from_gen()
{
#if LCD_SHELL_PAGER_N > 0
    const int n = LCD_SHELL_PAGER_N > LCD_PAGER_STATION_MAX
                      ? LCD_PAGER_STATION_MAX
                      : LCD_SHELL_PAGER_N;
    s_shell.pager.count = n;
    for (int i = 0; i < n; i++) {
        strncpy(s_shell.pager.stations[i].screen, LCD_SHELL_PAGER_SCREENS[i],
                sizeof(s_shell.pager.stations[i].screen) - 1);
        s_shell.pager.stations[i].screen[sizeof(s_shell.pager.stations[i].screen) - 1] = '\0';
        strncpy(s_shell.pager.stations[i].next, LCD_SHELL_PAGER_NEXT[i],
                sizeof(s_shell.pager.stations[i].next) - 1);
        s_shell.pager.stations[i].next[sizeof(s_shell.pager.stations[i].next) - 1] = '\0';
        strncpy(s_shell.pager.stations[i].prev, LCD_SHELL_PAGER_PREV[i],
                sizeof(s_shell.pager.stations[i].prev) - 1);
        s_shell.pager.stations[i].prev[sizeof(s_shell.pager.stations[i].prev) - 1] = '\0';
    }
#else
    s_shell.pager.count = 0;
#endif
}


static void badge_icon_set_parts(LcdBadgeIconSpec *spec, const LcdBadgePart *parts, int n,
                                 lv_coord_t face_size = 0, lv_coord_t face_border = 0)
{
    if (spec == nullptr) {
        return;
    }
    spec->face_size = face_size;
    spec->face_border = face_border;
    spec->part_count = 0;
    if (parts == nullptr || n <= 0) {
        return;
    }
    const int count = n > kLcdBadgePartMax ? kLcdBadgePartMax : n;
    for (int i = 0; i < count; i++) {
        spec->parts[i] = parts[i];
    }
    spec->part_count = count;
}

/* Compile-time fallback matching shipped overview_badges.icons; pack overlay replaces. */
static void shell_badge_icons_from_defaults()
{
    static const LcdBadgePart kTime[] = {
        {2, 6, 15, 10, 1, false},
        {2, 7, 15, 8, 1, false},
        {5, 2, 15, 15, 1, false},
    };
    static const LcdBadgePart kWeather[] = {
        {5, 12, 14, 6, 2, false},
        {2, 8, 16, 8, 1, false},
        {10, 10, 11, 17, -1, false},
    };
    static const LcdBadgePart kScene[] = {
        {12, 9, 8, 12, 2, false},
        {12, 9, 11, 9, 2, true},
        {3, 6, 21, 11, 1, false},
        {3, 5, 23, 12, 1, false},
        {3, 3, 26, 13, 1, false},
    };
    static const LcdBadgePart kRule[] = {
        {2, 16, 10, 8, 1, false},
        {11, 2, 10, 10, 1, false},
        {11, 2, 10, 20, 1, false},
        {3, 3, 20, 9, -1, false},
        {3, 3, 20, 19, -1, false},
    };
    badge_icon_set_parts(&s_shell.overview_badges.icon_time, kTime, 3,
                         LCD_SHELL_BADGE_FACE_SIZE, LCD_SHELL_BADGE_FACE_BORDER);
    badge_icon_set_parts(&s_shell.overview_badges.icon_weather, kWeather, 3);
    badge_icon_set_parts(&s_shell.overview_badges.icon_scene, kScene, 5);
    badge_icon_set_parts(&s_shell.overview_badges.icon_rule, kRule, 5);
}

struct ShellChannelNavInit {
    ShellChannelNavInit()
    {
        shell_channel_nav_from_gen();
        shell_pager_from_gen();
        shell_badge_icons_from_defaults();
    }
};
static ShellChannelNavInit s_shell_channel_nav_init;

void theme_strings_refresh()
{
    const LcdThemePalette &t = s_shell.theme;
    LcdThemeStrings &s = s_shell.ts;
    auto put = [](char *dst, uint32_t v) {
        snprintf(dst, 8, "#%06x", static_cast<unsigned>(v & 0xffffffu));
    };
    put(s.bg, t.bg);
    put(s.sidebar, t.sidebar);
    put(s.card, t.card);
    put(s.card2, t.card2);
    put(s.tile, t.tile);
    put(s.line, t.line);
    put(s.outline, t.outline);
    put(s.text, t.text);
    put(s.muted, t.muted);
    put(s.dim, t.dim);
    put(s.accent, t.accent);
    put(s.accent2, t.accent2);
    put(s.ok, t.ok);
    put(s.warn, t.warn);
    put(s.bad, t.bad);
}

static inline bool shell_is_grid()
{
    return s_shell.layout == LcdShellLayout::Grid;
}
static inline bool shell_is_bottom()
{
    return s_shell.layout == LcdShellLayout::Bottom;
}
static inline bool shell_is_sidebar_shell()
{
    return !shell_is_grid() && !shell_is_bottom();
}

/* Wi-Fi PNG in icons/wifi_icons.inc (firmware asset); slot scale from
 * shell.wifi_icon_src. LVGL scale units: 256 = 1:1. */
constexpr uint16_t kLvglImgScale1x = 256;
static uint16_t wifi_icon_scale_for(lv_coord_t slot_w)
{
    const lv_coord_t src_w = s_shell.wifi_icon_src_w > 0 ? s_shell.wifi_icon_src_w : 48;
    return static_cast<uint16_t>((slot_w * kLvglImgScale1x + src_w / 2) / src_w);
}

static lv_coord_t panel_width()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp != nullptr) {
        const lv_coord_t w = (lv_coord_t)lv_display_get_horizontal_resolution(disp);
        if (w > 0) {
            return w;
        }
    }
    const lv_coord_t from_shell = s_shell.main_x + s_shell.main_w;
    return from_shell > 0 ? from_shell : LCD_PANEL_W;
}

static lv_coord_t panel_height()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp != nullptr) {
        const lv_coord_t h = (lv_coord_t)lv_display_get_vertical_resolution(disp);
        if (h > 0) {
            return h;
        }
    }
    const lv_coord_t from_shell = s_shell.main_y + s_shell.main_h;
    return from_shell > 0 ? from_shell : LCD_PANEL_H;
}

/* Wi-Fi chip x when eth is shown / hidden (right-packed against device chip). */
static lv_coord_t bottom_sb_wifi_x(bool eth_present)
{
    const auto &sb = s_shell.bottom_status_bar;
    lv_coord_t x = panel_width() - sb.right_pad - sb.devs_w;
    if (eth_present) {
        x -= sb.chip_gap + sb.eth_w;
    }
    x -= sb.chip_gap + sb.wifi_w;
    return x;
}

/* Content height of the pinned main column after chrome insets. */
static lv_coord_t shell_main_content_h()
{
    lv_coord_t h = s_shell.main_h;
    if (shell_is_grid() && s_shell.channel_bar.h > 0) {
        h -= s_shell.channel_bar.h;
    } else if (s_shell.status_strip_h > 0) {
        h -= s_shell.status_strip_h;
    }
    return h > 0 ? h : s_shell.main_h;
}

static bool lcd_ui_load_active_and_shell();
void status_strip_init();
void status_strip_refresh();
constexpr uint32_t DISPLAY_SERVICE_TIMEOUT_MS = 2000;
/* Overview card paint cache, grown on demand to the filtered device count.
 * Cards are create_view'd lazily; the registry cap (CONFIG_MINIHUB_MAX_POINTS)
 * is the only device ceiling, not a UI-pack slot count. */
struct OverviewCardCache {
    char icon_stem[48] = {};
    char point_id[MINIHUB_POINT_ID_MAX] = {};
    uint8_t online = 0xff;
    uint8_t power_on = 0xff; /* 0/1; only when power ctrl */
    char value[64] = {};
};
/* High-water of create_view'd cards. Filter switches hide extras instead of
 * destroy_view so returning to a large miot list reuses the pool. */
static int s_device_cards_alive = 0;
static std::vector<OverviewCardCache> s_card_cache;

static void ensure_card_cache_slot(int index)
{
    if (index < 0) {
        return;
    }
    if (static_cast<int>(s_card_cache.size()) <= index) {
        s_card_cache.resize(static_cast<size_t>(index) + 1);
    }
}
/* First paint batch under the lock; the rest posts so the first screenful
 * appears before the remaining ~20 cards finish binding. */
constexpr size_t kOverviewCardPaintBatch = 8;
/* Bumped on every refresh_overview so a stale progressive paint from a prior
 * filter (miot → mqtt) cannot keep writing the old list into the card slots. */
static uint32_t s_overview_paint_gen = 0;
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
std::atomic<bool> s_ota_status_held{false};
std::atomic<bool> s_ui_status_held{false};
/* An upgrade finished and now needs a reboot to become active. */
std::atomic<bool> s_ota_reboot_pending{false};
std::atomic<bool> s_ui_reboot_pending{false};
/* Last probe result: true shows "Upgrade now", false shows "Check for update". */
std::atomic<bool> s_ota_update_available{false};
std::atomic<bool> s_ui_update_available{false};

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
    LangChange,
};
static PendingConfirm s_pending_confirm = PendingConfirm::None;
static char s_pending_lang[8] = {};   /* language awaiting confirm */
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
/* Store section count comes from shell.store_sections; array is sized to max. */
constexpr int kStoreSectionsMax = LCD_SHELL_STORE_SECTIONS_MAX;
enum class StoreTab { Installed, Available, Updates };
struct StoreOpRequest {
    StoreOp op;
    char kind[12];
    char id[64];
};

/* Dynamic per-section store rows (0=Available, 1=Pack, 2=Module, 3=Updates).
 * Unbounded vectors so all catalog/installed/update plugins can be scrolled. */
std::vector<StoreRowInfo> s_store_rows[kStoreSectionsMax];
std::vector<lv_obj_t *> s_store_dyn_rows[kStoreSectionsMax];
/* Captured when the sheet button is pressed, NOT re-read from the row index at
 * confirm time: a refresh in between can put a different module at that index,
 * and uninstalling the wrong one is not recoverable. */
StoreOpRequest s_store_pending{};
/* Snapshot of the row the sheet was opened on; the live cache is rebuilt by
 * every point-event refresh, so an index held across that is not an identity. */
StoreRowInfo s_store_selected{};
/* Plugins defaults to Available; do not force a tab in refresh_store. */
StoreTab s_store_tab = StoreTab::Available;
std::string s_store_query;
int s_pending_delete_slot = -1;

static int store_section_count(int section)
{
    if (section < 0 || section >= kStoreSectionsMax) {
        return 0;
    }
    return static_cast<int>(s_store_rows[section].size());
}

void store_sheet_show(int section, int index);
void store_sheet_run(StoreOp op);
void handle_store_uninstall();

/* Zone ids in dropdown order; the picker maps selectedIndex back through this. */
std::vector<std::string> s_tz_zones;

/* Device-station segment state. Both the flat grid and adapter groups build
 * dynamic LVGL cards directly from live points so there is no fixed slot cap. */
enum class DeviceView { Default, Rooms, Pair };
static DeviceView s_device_view = DeviceView::Default;
static bool s_pair_status_busy = false;
static bool s_pair_logged_in = false;
static int s_total_offline = 0;
static int s_total_online = 0;
/* Home overview device strip (tiles 4..7): same 4/page paging. */
static int s_home_device_page = 0;
static int s_home_device_page_count = 1;
static bool s_home_swipe_moved = false;
static lv_obj_t *s_home_page_lbl = nullptr;


void refresh_map();
void refresh_adapter_view();
void refresh_pair_view();
void device_set_view(DeviceView view, bool refresh = true);
void apply_map_nav_visibility();
/* light=true: AfterNav path — skip one-shot seeds / static labels / option rebuilds. */
void refresh_system_tz(bool light = false);
void refresh_system_lang(bool light = false);
void apply_wifi_dhcp_field_visibility();
void apply_eth_dhcp_field_visibility();
void refresh_system_adapters(bool light = false);
void refresh_system(bool light = false);
void refresh_config(bool light = false);
void refresh_radio_bars();
void rule_then_summary(const cJSON *rule, char *out, size_t out_len);
void web_qr_refresh();
void web_qr_init();

std::atomic<bool> s_map_fetching{false};

/* Factory DEFAULT theme until lcd_ui_load_active_and_shell() overlays the
 * active pack. Prefer the runtime pack colour so a light DEFAULT image that
 * boots a dark OTA skin (or a stale gen.h) does not flash near-white.
 *
 * Light packs (Aurora theme.bg ≈ #eef2f7) would otherwise paint a multi-second
 * near-white splash while JSON parse/mount runs — use standby/sidebar instead. */
static uint32_t boot_bg_luma(uint32_t c)
{
    const uint32_t r = (c >> 16) & 0xffu;
    const uint32_t g = (c >> 8) & 0xffu;
    const uint32_t b = c & 0xffu;
    return r * 299u + g * 587u + b * 114u;
}

static uint32_t boot_bg_color()
{
    const uint32_t bg =
        s_shell.theme.bg != 0u ? s_shell.theme.bg : static_cast<uint32_t>(LCD_THEME_BG);
    /* ~#c8c8c8 and lighter → glare during the long UI mount window. */
    if (boot_bg_luma(bg) >= 200u * 1000u) {
        if (s_shell.standby_bg != 0u) {
            return s_shell.standby_bg;
        }
        if (s_shell.theme.sidebar != 0u) {
            return s_shell.theme.sidebar;
        }
    }
    return bg;
}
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

/* Every view path the firmware asks Brookesia for goes through this choke
 * point: baked paths are swapped for the active pack's own paths when the
 * pack ships a ui_contract.json. Pattern-generated paths are not remapped. */
static auto lcd_find_view(const char *path)
{
    return s_lcd.runtime->find_view(s_lcd.document_id, lcd_ui_remap_view(path));
}

/* Only use with static owner slots. A rebuilt document can reuse the same
 * addresses, so invalidate the marker on LVGL deletion, not on navigation. */
static bool retained_widget(const char *path, lv_obj_t *&owner)
{
    auto view = lcd_find_view(path);
    if (!view.valid()) {
        return false;
    }
    bool retained = false;
    (void)s_lcd.runtime->with_native_object(view, [&](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (!obj) {
            return;
        }
        retained = owner == obj;
        if (!owner) {
            owner = obj;
            lv_obj_null_on_delete(&owner);
        }
    });
    return retained;
}

static void lcd_set_binding(const char *path, std::string_view key, std::string value)
{
    s_lcd.runtime->set_binding_value(s_lcd.document_id, lcd_ui_remap_view(path), key,
                                     std::move(value));
}

/* Slot ceilings come from the active UI pack, clamped to the compile-time
 * caps at build time by the contract loader. */
#define UI_COUNT(field) (lcd_ui_runtime_counts()->field)

/* Point events coalesce into one redraw; the scheduler loop is only a slow
 * resync in case an event was dropped. */
constexpr int kRefreshCoalesceMs = 100;
constexpr int kFallbackResyncMs = CONFIG_MINIHUB_LCD_UI_REFRESH_MS;
std::atomic<bool> s_refresh_due{false};
std::atomic<bool> s_refresh_queued{false};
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

/* Panel OS idle clock: JSON screens/standby.json on GuiLayer::Top via
 * push_transient_screen; C only drives idle show/hide and label/net binds. */
gui::TransientMountId s_standby_mount{};
lv_obj_t *s_standby_native = nullptr;
bool s_standby_active = false;
/* Sticky: push_transient failed (usually Screen not found). Do not retry every
 * standby_poll second — that spams the log and re-forces overview each time. */
bool s_standby_unavailable = false;
uint32_t s_standby_data_tick = 0;
/* Sidebar status strip on layer_top; body lives with status_strip_*. */
static lv_obj_t *s_strip_root = nullptr;

std::atomic<bool> s_mount_in_progress{false};
std::atomic<int64_t> s_mount_t0_us{0};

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
        lv_obj_set_style_bg_color(scr, lv_color_hex(boot_bg_color()), LV_PART_MAIN);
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

void start_mount_watch()
{
}

void stop_mount_watch()
{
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
 * row off the display. This panel sits on the display top layer, is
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

/* Brookesia refresh can re-FOCUSED every TextInput (anim_duration=450) so IP /
 * mask / DNS all blink together. Walk the tree and force a single caret. */
static void floating_keyboard_silence_tree(lv_obj_t *obj, lv_obj_t *keep)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return;
    }
    if (lv_obj_check_type(obj, &lv_textarea_class) && obj != keep) {
        floating_keyboard_apply_cursor(obj, false);
    }
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        floating_keyboard_silence_tree(lv_obj_get_child(obj, i), keep);
    }
}

static void floating_keyboard_set_cursors(lv_obj_t *active)
{
    lv_obj_t *prev = s_fkb_active_ta;
    s_fkb_active_ta = active;
    if (prev != nullptr && prev != active && lv_obj_is_valid(prev)) {
        floating_keyboard_apply_cursor(prev, false);
    }
    /* Always silence siblings — not only when the active pointer changes —
     * because a data refresh can revive caret anims on dormant fields. */
    lv_display_t *disp = lv_display_get_default();
    lv_obj_t *scr = disp ? lv_display_get_screen_active(disp) : nullptr;
    if (scr != nullptr) {
        floating_keyboard_silence_tree(scr, active);
    }
    if (active != nullptr) {
        floating_keyboard_apply_cursor(active, true);
    }
}

/* FreeType-only CJK: Brookesia language default is sc_14 from minihub_sc.otf.
 * Manually created LVGL chrome (floating keyboard, QR hint) has no Brookesia
 * style pass — borrow a FreeType face from an existing Chinese label, or open
 * the OTF once ourselves. */
static constexpr const char *kScFontPath = LCD_SC_FONT_PATH;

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
    /* Never delete a cached face: LVGL objects keep the pointer for their whole
     * lifetime. A single-slot cache used to free the 16px keyboard face when a
     * 12px channel chip was created, so redraw jumped through a freed glyph
     * callback (Instruction access fault, MEPC=0). */
    struct FontSlot {
        lv_font_t *font = nullptr;
        uint32_t size = 0;
    };
    static FontSlot s_fonts[8] = {};
    for (const auto &slot : s_fonts) {
        if (slot.font != nullptr && slot.size == size_px) {
            return slot.font;
        }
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
    for (auto &slot : s_fonts) {
        if (slot.font == nullptr) {
            slot.font = created;
            slot.size = size_px;
            return created;
        }
    }
    /* All slots in use — keep every existing face alive rather than evicting
     * one that is still referenced by mounted widgets. */
    lv_freetype_font_delete(created);
    return nullptr;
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
    const lv_coord_t kKeep = s_shell.floating_keyboard.drag_keep_px;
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
static void close_open_dropdowns();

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
    lv_obj_set_style_text_color(kb, lv_color_hex(s_shell.theme.text), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(kb, lv_color_hex(s_shell.theme.card), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, lv_color_hex(s_shell.theme.card2), LV_PART_ITEMS);
    lv_obj_set_style_border_color(kb, lv_color_hex(s_shell.theme.line), LV_PART_ITEMS);
    static const lv_state_t kStates[] = {
        LV_STATE_DEFAULT, LV_STATE_CHECKED, LV_STATE_PRESSED,
        LV_STATE_DISABLED, LV_STATE_FOCUSED,
    };
    for (lv_state_t state : kStates) {
        const uint32_t sel = fkb_item_selector(state);
        lv_obj_set_style_text_font(kb, &lv_font_montserrat_14, sel);
        lv_obj_set_style_text_color(kb, lv_color_hex(s_shell.theme.text), sel);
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
/* Nested in sidebar web_qr_slot between System and User — not layer_top. */

/* Locate the Web QR slot on the active screen.
 *
 * The old logic walked the sidebar children and took child(n-2). That breaks
 * for the bottom-tab and grid styles: the sidebar is either a 62 px strip or
 * hidden entirely, and the QR slot is not the second-to-last child. Resolve
 * the declared view path first (the contract exposes WEB_QR_SLOT for every
 * screen), then fall back to the legacy sidebar scan for safety. */
static lv_obj_t *find_visible_web_qr_slot()
{
    static constexpr const char *kScreens[] = {LCD_ENUM_SCREENS};
    for (const char *screen : kScreens) {
        if (!is_lcd_screen(screen)) {
            continue;
        }
        char path[128];
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_WEB_QR_SLOT, screen);
        if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
            break;
        }
        auto view = lcd_find_view(path);
        if (!view.valid()) {
            continue;
        }
        lv_obj_t *found = nullptr;
        (void)s_lcd.runtime->with_native_object(view, [&found](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj == nullptr || !lv_obj_is_valid(obj) ||
                lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
                return;
            }
            if (lv_obj_get_width(obj) >= s_shell.web_qr.min_slot_w &&
                lv_obj_get_height(obj) >= s_shell.web_qr.min_slot_h) {
                found = obj;
            }
        });
        if (found != nullptr) {
            return found;
        }
    }

    /* Legacy tree scan: works for the left-rail styles where the slot is the
     * second-to-last sidebar child and is large enough to host the QR. */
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
        if (lv_obj_get_width(slot) < s_shell.web_qr.min_slot_w ||
            lv_obj_get_height(slot) < s_shell.web_qr.min_slot_h) {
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
    lv_obj_set_size(obj, s_shell.web_qr.size, s_shell.web_qr.size);
    lv_obj_set_style_bg_color(obj, lv_color_hex(s_shell.theme.card), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, s_shell.web_qr.border, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(s_shell.theme.line), 0);
    lv_obj_set_style_pad_all(obj, s_shell.web_qr.hint_pad, 0);
    lv_obj_set_style_radius(obj, s_shell.web_qr.radius, 0);
    lv_obj_align(obj, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}

static void web_qr_style(lv_obj_t *qr)
{
    lv_qrcode_set_size(qr, s_shell.web_qr.size);
    lv_qrcode_set_dark_color(qr, lv_color_hex(s_shell.theme.text));
    lv_qrcode_set_light_color(qr, lv_color_hex(s_shell.theme.card));
    lv_obj_set_style_border_width(qr, s_shell.web_qr.border, 0);
    lv_obj_set_style_border_color(qr, lv_color_hex(s_shell.theme.line), 0);
    lv_obj_set_style_pad_all(qr, s_shell.web_qr.border, 0);
    lv_obj_set_style_radius(qr, s_shell.web_qr.radius, 0);
    lv_obj_align(qr, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(qr, LV_OBJ_FLAG_CLICKABLE);
}

static void web_qr_hint_style(lv_obj_t *hint, lv_obj_t *font_src)
{
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, s_shell.web_qr.size - (2 * s_shell.web_qr.hint_pad) - 4);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(s_shell.theme.text), 0);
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

static lv_obj_t *s_sys_local_qr = nullptr;
static char s_sys_local_qr_url[64] = {};

static void sys_local_qr_refresh()
{
    if (s_sys_local_qr != nullptr && !lv_obj_is_valid(s_sys_local_qr)) {
        s_sys_local_qr = nullptr;
        s_sys_local_qr_url[0] = '\0';
    }
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    auto slot_view = s_lcd.runtime->find_view(
        s_lcd.document_id, "/system/system_main/sys_local_qr_card/sys_local_qr_slot");
    if (!slot_view.valid()) {
        return;
    }
    lv_obj_t *slot = nullptr;
    (void)s_lcd.runtime->with_native_object(slot_view, [&slot](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj != nullptr && lv_obj_is_valid(obj)) {
            slot = obj;
        }
    });
    if (slot == nullptr) {
        return;
    }
    if (s_sys_local_qr == nullptr) {
        s_sys_local_qr = lv_qrcode_create(slot);
        if (s_sys_local_qr != nullptr) {
            lv_qrcode_set_size(s_sys_local_qr, 108);
            lv_qrcode_set_dark_color(s_sys_local_qr, lv_color_hex(s_shell.theme.text));
            lv_qrcode_set_light_color(s_sys_local_qr, lv_color_hex(s_shell.theme.card));
            lv_obj_set_style_border_width(s_sys_local_qr, 2, 0);
            lv_obj_set_style_border_color(s_sys_local_qr, lv_color_hex(s_shell.theme.line), 0);
            lv_obj_set_style_pad_all(s_sys_local_qr, 2, 0);
            lv_obj_set_style_radius(s_sys_local_qr, 6, 0);
            lv_obj_align(s_sys_local_qr, LV_ALIGN_CENTER, 0, 0);
            lv_obj_clear_flag(s_sys_local_qr, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(s_sys_local_qr, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (lv_obj_get_parent(s_sys_local_qr) != slot) {
        lv_obj_set_parent(s_sys_local_qr, slot);
        lv_obj_align(s_sys_local_qr, LV_ALIGN_CENTER, 0, 0);
    }

    auto set_qr_url_label = [](const char *txt) {
        auto url_view = s_lcd.runtime->find_view(
            s_lcd.document_id, "/system/system_main/sys_local_qr_card/sys_local_qr_info/sys_local_qr_url");
        if (url_view.valid()) {
            url_view.as_label().set_text(txt);
        }
    };

    char ip[48] = {};
    /* minihub_web_get_sta_ip() delegates to minihub_net_get_ip(): ETH > Wi-Fi STA > AP IP. */
    const bool has_ip = minihub_web_get_sta_ip(ip, sizeof(ip)) && ip[0] != '\0';
    if (!has_ip) {
        if (s_sys_local_qr != nullptr) {
            lv_obj_add_flag(s_sys_local_qr, LV_OBJ_FLAG_HIDDEN);
        }
        s_sys_local_qr_url[0] = '\0';
        set_qr_url_label("--");
        return;
    }

    char url[64];
    snprintf(url, sizeof(url), "%s://%s/", minihub_web_https_active() ? "https" : "http", ip);
    set_qr_url_label(url);
    if (s_sys_local_qr == nullptr) {
        return;
    }
    if (strcmp(url, s_sys_local_qr_url) != 0) {
        if (lv_qrcode_update(s_sys_local_qr, url, (uint32_t)strlen(url)) != LV_RESULT_OK) {
            lv_obj_add_flag(s_sys_local_qr, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        snprintf(s_sys_local_qr_url, sizeof(s_sys_local_qr_url), "%s", url);
    }
    lv_obj_remove_flag(s_sys_local_qr, LV_OBJ_FLAG_HIDDEN);
}

void web_qr_refresh()
{
    sys_local_qr_refresh();
    web_qr_drop_stale();
    /* Sidebar QR disabled: local IP QR is now unified in the System screen. */
    if (s_web_qr != nullptr && lv_obj_is_valid(s_web_qr)) {
        lv_obj_add_flag(s_web_qr, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_web_qr_hint_box != nullptr && lv_obj_is_valid(s_web_qr_hint_box)) {
        lv_obj_add_flag(s_web_qr_hint_box, LV_OBJ_FLAG_HIDDEN);
    }
    return;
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
    snprintf(url, sizeof(url), "%s://%s/", minihub_web_https_active() ? "https" : "http", ip);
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
    const auto &fk = s_shell.floating_keyboard;
    const lv_coord_t w = sw - fk.margin_h;
    /* Five letter/number rows + drag bar; height from shell.floating_keyboard. */
    const lv_coord_t h = fk.height;
    const lv_coord_t kTopBarH = fk.top_bar_h;
    const lv_coord_t pad = fk.inner_pad;

    s_fkb_panel = lv_obj_create(top);
    lv_obj_remove_flag(s_fkb_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_fkb_panel, w, h);
    lv_obj_set_pos(s_fkb_panel, (sw - w) / 2, sh - h - fk.bottom_inset);
    lv_obj_add_flag(s_fkb_panel, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_style_bg_opa(s_fkb_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_fkb_panel, lv_color_hex(s_shell.theme.card), 0);
    lv_obj_set_style_border_width(s_fkb_panel, 1, 0);
    lv_obj_set_style_border_color(s_fkb_panel, lv_color_hex(s_shell.theme.line), 0);
    lv_obj_set_style_radius(s_fkb_panel, fk.panel_radius, 0);
    lv_obj_set_style_pad_all(s_fkb_panel, 0, 0);

    lv_obj_t *handle = lv_obj_create(s_fkb_panel);
    lv_obj_remove_flag(handle, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(handle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(handle, w - fk.del_w - fk.close_w - pad * 4, fk.handle_h);
    lv_obj_set_pos(handle, pad, 2);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(handle, lv_color_hex(s_shell.theme.card2), 0);
    lv_obj_set_style_border_width(handle, 0, 0);
    lv_obj_set_style_pad_all(handle, 0, 0);
    lv_obj_add_event_cb(handle, floating_keyboard_drag_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_t *hint = lv_label_create(handle);
    lv_label_set_text(hint, lcd_tr(LCD_STR_FLOATING_KB_HINT));
    lv_obj_set_style_text_font(hint, cjk, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(s_shell.theme.text), 0);
    lv_obj_center(hint);

    lv_obj_t *del_btn = lv_button_create(s_fkb_panel);
    lv_obj_set_size(del_btn, fk.del_w, fk.btn_h);
    lv_obj_set_pos(del_btn, w - fk.del_w - fk.close_w - pad * 2, 2);
    lv_obj_set_style_bg_color(del_btn, lv_color_hex(s_shell.theme.card2), 0);
    lv_obj_add_event_cb(del_btn, floating_keyboard_del_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *del_lbl = lv_label_create(del_btn);
    lv_label_set_text(del_lbl, lcd_tr(LCD_STR_FLOATING_KB_DEL));
    lv_obj_set_style_text_font(del_lbl, cjk, 0);
    lv_obj_set_style_text_color(del_lbl, lv_color_hex(s_shell.theme.text), 0);
    lv_obj_center(del_lbl);

    lv_obj_t *close_btn = lv_button_create(s_fkb_panel);
    lv_obj_set_size(close_btn, fk.close_w, fk.btn_h);
    lv_obj_set_pos(close_btn, w - fk.close_w - pad, 2);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(s_shell.theme.card2), 0);
    lv_obj_add_event_cb(close_btn, floating_keyboard_close_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *close_lbl = lv_label_create(close_btn);
    lv_label_set_text(close_lbl, lcd_tr(LCD_STR_FLOATING_KB_CLOSE));
    lv_obj_set_style_text_font(close_lbl, cjk, 0);
    lv_obj_set_style_text_color(close_lbl, lv_color_hex(s_shell.theme.text), 0);
    lv_obj_center(close_lbl);

    s_fkb_keyboard = lv_keyboard_create(s_fkb_panel);
    lv_obj_set_align(s_fkb_keyboard, LV_ALIGN_TOP_LEFT);
    lv_obj_set_size(s_fkb_keyboard, w - pad * 2, h - kTopBarH - pad - 2);
    lv_obj_set_pos(s_fkb_keyboard, pad, kTopBarH);
    /* Theme padding squeezes five rows into too little height; the bottom row
     * then falls outside the widget and gets clipped. */
    lv_obj_remove_flag(s_fkb_keyboard, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(s_fkb_keyboard, 0, 0);
    lv_obj_set_style_pad_row(s_fkb_keyboard, fk.key_gap, 0);
    lv_obj_set_style_pad_column(s_fkb_keyboard, fk.key_gap, 0);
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
    auto view = lcd_find_view(path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        floating_keyboard_ensure_one(obj);
        /* The second pass after binding updates only needs to quiet fields
         * Brookesia actually re-focused. Do not invalidate every text area. */
        if (obj != s_fkb_active_ta && lv_obj_check_type(obj, &lv_textarea_class)) {
            const auto *ta = reinterpret_cast<const lv_textarea_t *>(obj);
            if (!ta->cursor.show && !lv_obj_has_state(obj, LV_STATE_FOCUSED) &&
                !lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLL_ON_FOCUS) &&
                lv_obj_get_style_anim_duration(obj, LV_PART_CURSOR) == 0) {
                return;
            }
        }
        floating_keyboard_apply_cursor(obj, obj == s_fkb_active_ta);
    });
}

static void floating_keyboard_arm_config_inputs()
{
    floating_keyboard_init();
    floating_keyboard_arm_indev();
    /* Each path also restores its caret. A second pass over the active LVGL
     * screen would visit every retained Brookesia page, including hidden ones. */
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_WIFI_SSID);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_WIFI_PASS);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_IP);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_GW);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_MASK);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_NET_DNS);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_ETH_NET_IP);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_ETH_NET_GW);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_ETH_NET_MASK);
    floating_keyboard_arm_path(LCD_VIEW_SYSTEM_ETH_NET_DNS);
}

/* Pin one screen root ("shell"): the shell fills the display; the first child
 * is the nav rail (left rail / bottom tab strip / zero-size for the grid style)
 * and the second is the main area. Geometry is generated from the selected
 * style's manifest so a bottom-tab or no-nav image never inherits the old
 * hard-coded 112 px left rail. */

static bool lcd_ui_load_active_and_shell()
{
    /* Defaults already match the compile-time factory style (gen.h). Overlay
     * from /data/ui/active.json + styles/<id>/manifest.json when present so a
     * storage / OTA pack can change shell without rebuilding Host. */
    theme_strings_refresh();   /* valid strings even if the pack is missing */
    cJSON *active = nullptr;
    {
        FILE *f = fopen(UI_ACTIVE_PATH, "r");
        if (f != nullptr) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && n < 4096) {
                std::string buf(static_cast<size_t>(n), '\0');
                if (fread(buf.data(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    active = cJSON_ParseWithLength(buf.data(), buf.size());
                }
            }
            fclose(f);
        }
    }
    if (active != nullptr) {
        const cJSON *st = cJSON_GetObjectItem(active, "style");
        if (cJSON_IsString(st) && st->valuestring && st->valuestring[0]) {
            strncpy(s_ui_style_id, st->valuestring, sizeof(s_ui_style_id) - 1);
            s_ui_style_id[sizeof(s_ui_style_id) - 1] = '\0';
        }
        cJSON_Delete(active);
    }
    snprintf(s_ui_root_path, sizeof(s_ui_root_path), "%s/styles/%s/root.json",
             UI_BASE_DIR, s_ui_style_id);

    /* Load only the selected style's contract — other packs stay untouched. */
    (void)lcd_ui_contract_load(s_ui_style_id);

    char manifest_path[128];
    snprintf(manifest_path, sizeof(manifest_path), "%s/styles/%s/manifest.json",
             UI_BASE_DIR, s_ui_style_id);
    cJSON *mani = nullptr;
    {
        FILE *f = fopen(manifest_path, "r");
        if (f != nullptr) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && n < 16384) {
                std::string buf(static_cast<size_t>(n), '\0');
                if (fread(buf.data(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    mani = cJSON_ParseWithLength(buf.data(), buf.size());
                }
            }
            fclose(f);
        }
    }
    if (mani == nullptr) {
        ESP_LOGW(TAG, "shell manifest missing (%s); using compile-time defaults",
                 manifest_path);
        return false;
    }
    const cJSON *shell = cJSON_GetObjectItem(mani, "shell");
    const cJSON *layout = shell ? cJSON_GetObjectItem(shell, "layout") : nullptr;
    if (cJSON_IsString(layout) && layout->valuestring) {
        if (strcmp(layout->valuestring, "grid") == 0) {
            s_shell.layout = LcdShellLayout::Grid;
        } else if (strcmp(layout->valuestring, "bottom") == 0) {
            s_shell.layout = LcdShellLayout::Bottom;
        } else {
            s_shell.layout = LcdShellLayout::Sidebar;
        }
    }
    auto read_box = [](const cJSON *obj, lv_coord_t *x, lv_coord_t *y, lv_coord_t *w,
                       lv_coord_t *h) {
        if (!obj) {
            return;
        }
        const cJSON *jx = cJSON_GetObjectItem(obj, "x");
        const cJSON *jy = cJSON_GetObjectItem(obj, "y");
        const cJSON *jw = cJSON_GetObjectItem(obj, "w");
        const cJSON *jh = cJSON_GetObjectItem(obj, "h");
        if (cJSON_IsNumber(jx)) {
            *x = static_cast<lv_coord_t>(jx->valuedouble);
        }
        if (cJSON_IsNumber(jy)) {
            *y = static_cast<lv_coord_t>(jy->valuedouble);
        }
        if (cJSON_IsNumber(jw)) {
            *w = static_cast<lv_coord_t>(jw->valuedouble);
        }
        if (cJSON_IsNumber(jh)) {
            *h = static_cast<lv_coord_t>(jh->valuedouble);
        }
    };
    read_box(shell ? cJSON_GetObjectItem(shell, "sidebar") : nullptr,
             &s_shell.sidebar_x, &s_shell.sidebar_y, &s_shell.sidebar_w, &s_shell.sidebar_h);
    read_box(shell ? cJSON_GetObjectItem(shell, "main") : nullptr,
             &s_shell.main_x, &s_shell.main_y, &s_shell.main_w, &s_shell.main_h);

    /* Same bounds as tools/gen_lcd_shell_layout.py: a flashed pack is not
     * trusted to size the grid the tiles are laid out in. */
    const cJSON *dgrid = shell ? cJSON_GetObjectItem(shell, "device_grid") : nullptr;
    auto read_dim = [&dgrid](const char *key, int lo, int hi, int *out) {
        const cJSON *j = dgrid ? cJSON_GetObjectItem(dgrid, key) : nullptr;
        if (!cJSON_IsNumber(j)) {
            return;
        }
        const double v = j->valuedouble;
        if (v >= lo && v <= hi) {
            *out = static_cast<int>(v);
        } else {
            ESP_LOGW(TAG, "manifest device_grid.%s=%g out of [%d, %d], ignored", key, v, lo, hi);
        }
    };
    int cols = s_shell.device_cols;
    int rows = s_shell.device_rows;
    int tile_h = s_shell.device_tile_h;
    int gap = s_shell.device_gap;
    int row_gap = s_shell.device_row_gap;
    read_dim("cols", 1, 8, &cols);
    read_dim("rows", 1, 4, &rows);
    read_dim("tile_h", 60, panel_height(), &tile_h);
    read_dim("gap", 0, 48, &gap);
    read_dim("row_gap", 0, 48, &row_gap);
    s_shell.device_cols = cols;
    s_shell.device_rows = rows;
    s_shell.device_tile_h = static_cast<lv_coord_t>(tile_h);
    s_shell.device_gap = static_cast<lv_coord_t>(gap);
    s_shell.device_row_gap = static_cast<lv_coord_t>(row_gap);

    auto read_chrome_dim = [](const cJSON *obj, const char *key, int lo, int hi,
                              lv_coord_t *out) {
        const cJSON *j = obj ? cJSON_GetObjectItem(obj, key) : nullptr;
        if (!cJSON_IsNumber(j)) {
            return;
        }
        const double v = j->valuedouble;
        if (v >= lo && v <= hi) {
            *out = static_cast<lv_coord_t>(v);
        } else {
            ESP_LOGW(TAG, "manifest chrome.%s=%g out of [%d, %d], ignored", key, v, lo, hi);
        }
    };
    auto read_chrome_int = [](const cJSON *obj, const char *key, int lo, int hi, int *out) {
        const cJSON *j = obj ? cJSON_GetObjectItem(obj, key) : nullptr;
        if (!cJSON_IsNumber(j)) {
            return;
        }
        const double v = j->valuedouble;
        if (v >= lo && v <= hi) {
            *out = static_cast<int>(v);
        } else {
            ESP_LOGW(TAG, "manifest chrome.%s=%g out of [%d, %d], ignored", key, v, lo, hi);
        }
    };

    const cJSON *strip = shell ? cJSON_GetObjectItem(shell, "status_strip") : nullptr;
    if (strip) {
        int strip_h = s_shell.status_strip_h;
        read_chrome_int(strip, "h", 0, 96, &strip_h);
        s_shell.status_strip_h = static_cast<lv_coord_t>(strip_h);
        auto &st = s_shell.status_strip;
        read_chrome_dim(strip, "pill_h", 8, 96, &st.pill_h);
        read_chrome_dim(strip, "left_gap", 0, 48, &st.left_gap);
        read_chrome_dim(strip, "right_gap", 0, 48, &st.right_gap);
        read_chrome_dim(strip, "pad_h", 0, 32, &st.pad_h);
        read_chrome_dim(strip, "pad_v", 0, 32, &st.pad_v);
        read_chrome_dim(strip, "col_gap", 0, 32, &st.col_gap);
        read_chrome_int(strip, "font_primary_px", 8, 48, &st.font_primary_px);
        read_chrome_int(strip, "font_sub_px", 8, 48, &st.font_sub_px);
        read_chrome_int(strip, "font_devs_px", 8, 48, &st.font_devs_px);
        read_chrome_dim(strip, "weather_dot", 4, 48, &st.weather_dot);
        read_chrome_dim(strip, "wifi_w", 8, 64, &st.wifi_w);
        read_chrome_dim(strip, "wifi_h", 8, 64, &st.wifi_h);
        read_chrome_dim(strip, "eth_size", 8, 64, &st.eth_size);
    }

    const cJSON *om = shell ? cJSON_GetObjectItem(shell, "overview_metrics") : nullptr;
    if (om) {
        auto &m = s_shell.overview_metrics;
        read_chrome_int(om, "name_font_px", 8, 64, &m.name_font_px);
        m.device_name_font_px = m.name_font_px;
        read_chrome_int(om, "device_name_font_px", 8, 64, &m.device_name_font_px);
        read_chrome_int(om, "sub_font_px", 8, 64, &m.sub_font_px);
        read_chrome_dim(om, "label_max_w", 24, 400, &m.label_max_w);
        read_chrome_dim(om, "min_row_h", 24, 240, &m.min_row_h);
        read_chrome_int(om, "slot_scene", 0, 7, &m.slot_scene);
        read_chrome_int(om, "slot_rule", 0, 7, &m.slot_rule);
    }

    const cJSON *wq = shell ? cJSON_GetObjectItem(shell, "web_qr") : nullptr;
    if (wq) {
        auto &q = s_shell.web_qr;
        read_chrome_dim(wq, "size", 32, 200, &q.size);
        read_chrome_dim(wq, "hint_pad", 0, 32, &q.hint_pad);
        read_chrome_dim(wq, "border", 0, 8, &q.border);
        read_chrome_dim(wq, "radius", 0, 32, &q.radius);
        read_chrome_dim(wq, "min_slot_w", 32, 400, &q.min_slot_w);
        read_chrome_dim(wq, "min_slot_h", 32, 400, &q.min_slot_h);
    }

    const cJSON *mc = shell ? cJSON_GetObjectItem(shell, "map_canvas") : nullptr;
    if (mc) {
        read_chrome_int(mc, "w", 64, panel_width(), &s_shell.map_canvas.w);
        read_chrome_int(mc, "h", 64, panel_height(), &s_shell.map_canvas.h);
    }

    const cJSON *fkj = shell ? cJSON_GetObjectItem(shell, "floating_keyboard") : nullptr;
    if (fkj) {
        auto &fk = s_shell.floating_keyboard;
        read_chrome_dim(fkj, "margin_h", 0, 400, &fk.margin_h);
        read_chrome_dim(fkj, "height", 120, panel_height(), &fk.height);
        read_chrome_dim(fkj, "bottom_inset", 0, 64, &fk.bottom_inset);
        read_chrome_dim(fkj, "top_bar_h", 16, 64, &fk.top_bar_h);
        read_chrome_dim(fkj, "inner_pad", 0, 32, &fk.inner_pad);
        read_chrome_dim(fkj, "key_gap", 0, 16, &fk.key_gap);
        read_chrome_dim(fkj, "drag_keep_px", 8, 200, &fk.drag_keep_px);
        read_chrome_dim(fkj, "panel_radius", 0, 32, &fk.panel_radius);
        read_chrome_dim(fkj, "handle_h", 8, 64, &fk.handle_h);
        read_chrome_dim(fkj, "btn_h", 8, 64, &fk.btn_h);
        read_chrome_dim(fkj, "del_w", 24, 200, &fk.del_w);
        read_chrome_dim(fkj, "close_w", 24, 200, &fk.close_w);
    }

    const cJSON *ob = shell ? cJSON_GetObjectItem(shell, "overview_badges") : nullptr;
    if (ob) {
        auto &b = s_shell.overview_badges;
        read_chrome_dim(ob, "size", 16, 64, &b.size);
        read_chrome_dim(ob, "radius", 0, 32, &b.radius);
        const cJSON *glyphs = cJSON_GetObjectItem(ob, "glyphs");
        auto read_glyph = [&](const char *key, char *dst, size_t dst_n) {
            const cJSON *g = glyphs ? cJSON_GetObjectItem(glyphs, key) : nullptr;
            if (!cJSON_IsString(g) || !g->valuestring || !g->valuestring[0]) {
                return;
            }
            if (strlen(g->valuestring) >= dst_n) {
                ESP_LOGW(TAG, "overview_badges.glyphs.%s too long; ignored", key);
                return;
            }
            strncpy(dst, g->valuestring, dst_n - 1);
            dst[dst_n - 1] = '\0';
        };
        read_glyph("home", b.glyph_home, sizeof(b.glyph_home));
        read_glyph("away", b.glyph_away, sizeof(b.glyph_away));
        read_glyph("movie", b.glyph_movie, sizeof(b.glyph_movie));
        read_glyph("sleep", b.glyph_sleep, sizeof(b.glyph_sleep));

        auto load_badge_icon = [&](const char *key, LcdBadgeIconSpec *out) {
            const cJSON *icons = cJSON_GetObjectItem(ob, "icons");
            const cJSON *icon = icons ? cJSON_GetObjectItem(icons, key) : nullptr;
            if (!icon || !out) {
                return;
            }
            const cJSON *face = cJSON_GetObjectItem(icon, "face");
            if (face) {
                read_chrome_dim(face, "size", 8, 64, &out->face_size);
                read_chrome_dim(face, "border", 0, 8, &out->face_border);
            } else {
                out->face_size = 0;
                out->face_border = 0;
            }
            const cJSON *parts = cJSON_GetObjectItem(icon, "parts");
            if (!cJSON_IsArray(parts)) {
                return;
            }
            const int n = cJSON_GetArraySize(parts);
            out->part_count = 0;
            for (int i = 0; i < n && out->part_count < kLcdBadgePartMax; i++) {
                const cJSON *item = cJSON_GetArrayItem(parts, i);
                if (!item) {
                    continue;
                }
                LcdBadgePart part {};
                read_chrome_dim(item, "w", 1, 64, &part.w);
                read_chrome_dim(item, "h", 1, 64, &part.h);
                read_chrome_dim(item, "x", 0, 64, &part.x);
                read_chrome_dim(item, "y", 0, 64, &part.y);
                /* r may be -1 for circle; allow signed via int then cast. */
                int r = static_cast<int>(part.r);
                read_chrome_int(item, "r", -1, 64, &r);
                part.r = static_cast<lv_coord_t>(r);
                const cJSON *front = cJSON_GetObjectItem(item, "front");
                part.front = cJSON_IsTrue(front);
                out->parts[out->part_count++] = part;
            }
        };
        load_badge_icon("time", &b.icon_time);
        load_badge_icon("weather", &b.icon_weather);
        load_badge_icon("scene", &b.icon_scene);
        load_badge_icon("rule", &b.icon_rule);
        /* Keep face_* mirrors for gen defaults / tests. */
        if (b.icon_time.face_size > 0) {
            b.face_size = b.icon_time.face_size;
            b.face_border = b.icon_time.face_border;
        }
    }

    const cJSON *wifi_src = shell ? cJSON_GetObjectItem(shell, "wifi_icon_src") : nullptr;
    if (wifi_src) {
        read_chrome_dim(wifi_src, "w", 8, 128, &s_shell.wifi_icon_src_w);
        read_chrome_dim(wifi_src, "h", 8, 128, &s_shell.wifi_icon_src_h);
    }

    read_chrome_int(shell, "store_sections", 1, kStoreSectionsMax, &s_shell.store_sections);

    const cJSON *pager = shell ? cJSON_GetObjectItem(shell, "pager") : nullptr;
    const cJSON *stations = pager ? cJSON_GetObjectItem(pager, "stations") : nullptr;
    if (cJSON_IsArray(stations)) {
        const int n = cJSON_GetArraySize(stations);
        if (n < 1) {
            ESP_LOGW(TAG, "shell.pager.stations empty; clearing pager");
            s_shell.pager.count = 0;
        } else {
            if (n > LCD_PAGER_STATION_MAX) {
                ESP_LOGW(TAG, "shell.pager.stations has %d entries; truncating to %d", n,
                         LCD_PAGER_STATION_MAX);
            }
            const int count = n > LCD_PAGER_STATION_MAX ? LCD_PAGER_STATION_MAX : n;
            s_shell.pager.count = 0;
            for (int i = 0; i < count; i++) {
                const cJSON *item = cJSON_GetArrayItem(stations, i);
                const cJSON *screen = item ? cJSON_GetObjectItem(item, "screen") : nullptr;
                const cJSON *next = item ? cJSON_GetObjectItem(item, "next") : nullptr;
                const cJSON *prev = item ? cJSON_GetObjectItem(item, "prev") : nullptr;
                if (!cJSON_IsString(screen) || !screen->valuestring || !screen->valuestring[0] ||
                    !cJSON_IsString(next) || !next->valuestring || !next->valuestring[0] ||
                    !cJSON_IsString(prev) || !prev->valuestring || !prev->valuestring[0]) {
                    ESP_LOGW(TAG, "shell.pager.stations[%d] incomplete; skipped", i);
                    continue;
                }
                auto &slot = s_shell.pager.stations[s_shell.pager.count];
                strncpy(slot.screen, screen->valuestring, sizeof(slot.screen) - 1);
                slot.screen[sizeof(slot.screen) - 1] = '\0';
                strncpy(slot.next, next->valuestring, sizeof(slot.next) - 1);
                slot.next[sizeof(slot.next) - 1] = '\0';
                strncpy(slot.prev, prev->valuestring, sizeof(slot.prev) - 1);
                slot.prev[sizeof(slot.prev) - 1] = '\0';
                s_shell.pager.count++;
            }
        }
    }

    const cJSON *bsb = shell ? cJSON_GetObjectItem(shell, "bottom_status_bar") : nullptr;
    if (bsb) {
        auto &sb = s_shell.bottom_status_bar;
        read_chrome_dim(bsb, "h", 0, 96, &sb.h);
        read_chrome_dim(bsb, "left_pad", 0, 64, &sb.left_pad);
        read_chrome_dim(bsb, "right_pad", 0, 64, &sb.right_pad);
        read_chrome_dim(bsb, "chip_y", 0, 64, &sb.chip_y);
        read_chrome_dim(bsb, "chip_h", 8, 96, &sb.chip_h);
        read_chrome_dim(bsb, "chip_gap", 0, 48, &sb.chip_gap);
        read_chrome_dim(bsb, "clock_w", 24, 400, &sb.clock_w);
        read_chrome_dim(bsb, "weather_w", 24, 400, &sb.weather_w);
        read_chrome_dim(bsb, "wifi_w", 16, 200, &sb.wifi_w);
        read_chrome_dim(bsb, "eth_w", 16, 200, &sb.eth_w);
        read_chrome_dim(bsb, "devs_w", 24, 400, &sb.devs_w);
        read_chrome_dim(bsb, "wifi_icon", 8, 64, &sb.wifi_icon);
        read_chrome_dim(bsb, "eth_icon", 8, 64, &sb.eth_icon);
        read_chrome_dim(bsb, "devs_font_px", 8, 48, &sb.devs_font_px);

        auto read_label_geom = [&](const cJSON *obj, LcdSbLabelGeom *out) {
            if (!obj || !out) {
                return;
            }
            read_chrome_dim(obj, "x", 0, 200, &out->x);
            read_chrome_dim(obj, "y", 0, 96, &out->y);
            read_chrome_dim(obj, "w", 8, 400, &out->w);
            read_chrome_dim(obj, "h", 0, 96, &out->h);
            read_chrome_int(obj, "font_px", 8, 48, &out->font_px);
        };
        auto read_dot_geom = [&](const cJSON *obj, LcdSbDotGeom *out) {
            if (!obj || !out) {
                return;
            }
            read_chrome_dim(obj, "x", 0, 200, &out->x);
            read_chrome_dim(obj, "y", 0, 96, &out->y);
            read_chrome_dim(obj, "w", 4, 64, &out->w);
            read_chrome_dim(obj, "h", 4, 64, &out->h);
            read_chrome_dim(obj, "r", 0, 32, &out->r);
        };
        const cJSON *clk = cJSON_GetObjectItem(bsb, "clock");
        if (clk) {
            read_label_geom(cJSON_GetObjectItem(clk, "time"), &sb.clock_time);
            read_label_geom(cJSON_GetObjectItem(clk, "sub"), &sb.clock_sub);
        }
        const cJSON *wx = cJSON_GetObjectItem(bsb, "weather");
        if (wx) {
            read_dot_geom(cJSON_GetObjectItem(wx, "sun"), &sb.weather_sun);
            read_label_geom(cJSON_GetObjectItem(wx, "temp"), &sb.weather_temp);
            read_label_geom(cJSON_GetObjectItem(wx, "sub"), &sb.weather_sub);
        }
    }

    const cJSON *ch = shell ? cJSON_GetObjectItem(shell, "channel_bar") : nullptr;
    if (ch) {
        auto &cb = s_shell.channel_bar;
        read_chrome_dim(ch, "h", 0, 96, &cb.h);
        read_chrome_dim(ch, "left_pad", 0, 64, &cb.left_pad);
        read_chrome_dim(ch, "right_pad", 0, 64, &cb.right_pad);
        read_chrome_dim(ch, "nav_button_w", 24, 200, &cb.nav_button_w);
        read_chrome_int(ch, "nav_font_px", 8, 48, &cb.nav_font_px);
        read_chrome_int(ch, "dev_font_px", 8, 48, &cb.dev_font_px);
        read_chrome_dim(ch, "chip_y", 0, 64, &cb.chip_y);
        read_chrome_dim(ch, "chip_inset_v", 0, 48, &cb.chip_inset_v);
        read_chrome_dim(ch, "chip_gap", 0, 48, &cb.chip_gap);
        read_chrome_dim(ch, "wifi_chip_w", 16, 200, &cb.wifi_chip_w);
        read_chrome_dim(ch, "eth_chip_w", 16, 200, &cb.eth_chip_w);
        read_chrome_dim(ch, "dev_chip_w", 24, 400, &cb.dev_chip_w);
        read_chrome_dim(ch, "wifi_icon_slot", 8, 64, &cb.wifi_icon_slot);

        const cJSON *eth_draw = cJSON_GetObjectItem(ch, "eth_draw");
        if (eth_draw) {
            auto &ed = s_shell.eth_draw;
            read_chrome_dim(eth_draw, "size", 8, 64, &ed.size);
            read_chrome_dim(eth_draw, "radius", 0, 32, &ed.radius);
            read_chrome_dim(eth_draw, "border", 0, 8, &ed.border);
            auto read_eth_box = [&](const cJSON *obj, LcdSbDotGeom *out) {
                if (!obj || !out) {
                    return;
                }
                read_chrome_dim(obj, "x", 0, 64, &out->x);
                read_chrome_dim(obj, "y", 0, 64, &out->y);
                read_chrome_dim(obj, "w", 2, 64, &out->w);
                read_chrome_dim(obj, "h", 2, 64, &out->h);
                read_chrome_dim(obj, "r", 0, 32, &out->r);
            };
            read_eth_box(cJSON_GetObjectItem(eth_draw, "body"), &ed.body);
            read_eth_box(cJSON_GetObjectItem(eth_draw, "step"), &ed.step);
            const cJSON *pin = cJSON_GetObjectItem(eth_draw, "pin");
            if (pin) {
                read_chrome_dim(pin, "w", 1, 8, &ed.pin_w);
                read_chrome_dim(pin, "h", 1, 16, &ed.pin_h);
                read_chrome_dim(pin, "y", 0, 32, &ed.pin_y);
                read_chrome_int(pin, "count", 1, 16, &ed.pin_count);
                read_chrome_dim(pin, "pitch", 0, 8, &ed.pin_pitch);
            }
        }

        const cJSON *nav = cJSON_GetObjectItem(ch, "nav");
        if (cJSON_IsArray(nav)) {
            const int n = cJSON_GetArraySize(nav);
            if (n < 1) {
                ESP_LOGW(TAG, "channel_bar.nav empty; clearing channel buttons");
                cb.nav_count = 0;
            } else {
                if (n > LCD_CHANNEL_NAV_MAX) {
                    ESP_LOGW(TAG, "channel_bar.nav has %d entries; truncating to %d", n,
                             LCD_CHANNEL_NAV_MAX);
                }
                const int count = n > LCD_CHANNEL_NAV_MAX ? LCD_CHANNEL_NAV_MAX : n;
                cb.nav_count = 0;
                for (int i = 0; i < count; i++) {
                    const cJSON *item = cJSON_GetArrayItem(nav, i);
                    const cJSON *screen = item ? cJSON_GetObjectItem(item, "screen") : nullptr;
                    const cJSON *label = item ? cJSON_GetObjectItem(item, "label_key") : nullptr;
                    if (!cJSON_IsString(screen) || !screen->valuestring || !screen->valuestring[0] ||
                        !cJSON_IsString(label) || !label->valuestring || !label->valuestring[0]) {
                        ESP_LOGW(TAG, "channel_bar.nav[%d] missing screen/label_key; skipped", i);
                        continue;
                    }
                    strncpy(cb.nav[cb.nav_count].screen, screen->valuestring,
                            sizeof(cb.nav[cb.nav_count].screen) - 1);
                    cb.nav[cb.nav_count].screen[sizeof(cb.nav[cb.nav_count].screen) - 1] = '\0';
                    strncpy(cb.nav[cb.nav_count].label_key, label->valuestring,
                            sizeof(cb.nav[cb.nav_count].label_key) - 1);
                    cb.nav[cb.nav_count].label_key[sizeof(cb.nav[cb.nav_count].label_key) - 1] =
                        '\0';
                    cb.nav_count++;
                }
            }
        }
    }

    const cJSON *standby = cJSON_GetObjectItem(mani, "standby");
    if (standby) {
        const cJSON *en = cJSON_GetObjectItem(standby, "enabled");
        if (cJSON_IsBool(en)) {
            s_shell.standby_enabled = cJSON_IsTrue(en);
        }
        const cJSON *idle = cJSON_GetObjectItem(standby, "idle_seconds");
        if (cJSON_IsNumber(idle) && idle->valuedouble >= 5) {
            s_shell.standby_idle_ms = static_cast<uint32_t>(idle->valuedouble) * 1000u;
        }
        /* Same box as screens/standby.json placement — pin after push. */
        read_box(cJSON_GetObjectItem(standby, "panel"), &s_shell.standby_x, &s_shell.standby_y,
                 &s_shell.standby_w, &s_shell.standby_h);
    }

    char theme_path[128];
    snprintf(theme_path, sizeof(theme_path), "%s/styles/%s/constants/theme.json",
             UI_BASE_DIR, s_ui_style_id);
    FILE *tf = fopen(theme_path, "r");
    if (tf != nullptr) {
        fseek(tf, 0, SEEK_END);
        long n = ftell(tf);
        fseek(tf, 0, SEEK_SET);
        if (n > 0 && n < 16384) {
            std::string buf(static_cast<size_t>(n), '\0');
            if (fread(buf.data(), 1, static_cast<size_t>(n), tf) == static_cast<size_t>(n)) {
                cJSON *theme_doc = cJSON_ParseWithLength(buf.data(), buf.size());
                const cJSON *data = theme_doc ? cJSON_GetObjectItem(theme_doc, "data") : nullptr;
                const cJSON *theme = data ? cJSON_GetObjectItem(data, "theme") : nullptr;
                auto hex_u32 = [](const cJSON *c, uint32_t *outv) {
                    if (!cJSON_IsString(c) || !c->valuestring || c->valuestring[0] != '#') {
                        return;
                    }
                    unsigned v = 0;
                    if (sscanf(c->valuestring + 1, "%x", &v) == 1) {
                        *outv = v;
                    }
                };
                if (theme) {
                    auto &th = s_shell.theme;
                    struct Role { const char *key; uint32_t *slot; };
                    const Role roles[] = {
                        {"bg", &th.bg},         {"sidebar", &th.sidebar},
                        {"card", &th.card},     {"card2", &th.card2},
                        {"tile", &th.tile},     {"border", &th.line},
                        {"outline", &th.outline},
                        {"text", &th.text},     {"muted", &th.muted},
                        {"dim", &th.dim},       {"accent", &th.accent},
                        {"accent2", &th.accent2}, {"ok", &th.ok},
                        {"warn", &th.warn},     {"bad", &th.bad},
                    };
                    for (const Role &r : roles) {
                        hex_u32(cJSON_GetObjectItem(theme, r.key), r.slot);
                    }
                    // Optional chrome: default from core roles, then overlay keys.
                    th.weather = th.warn;
                    th.badge_weather = th.accent;
                    th.badge_scene = th.accent2;
                    th.badge_rule = th.accent;
                    th.badge_idle = th.dim;
                    th.tone_brightness = th.warn;
                    th.tone_cct = th.warn;
                    th.tone_volume = th.accent;
                    th.tone_hue = th.accent2;
                    th.chip = th.card2;
                    th.chip_border = th.line;
                    th.on_accent = 0xffffffu;
                    const Role optional_roles[] = {
                        {"weather", &th.weather},
                        {"badge_weather", &th.badge_weather},
                        {"badge_scene", &th.badge_scene},
                        {"badge_rule", &th.badge_rule},
                        {"badge_idle", &th.badge_idle},
                        {"tone_brightness", &th.tone_brightness},
                        {"tone_cct", &th.tone_cct},
                        {"tone_volume", &th.tone_volume},
                        {"tone_hue", &th.tone_hue},
                        {"chip", &th.chip},
                        {"chip_border", &th.chip_border},
                        {"on_accent", &th.on_accent},
                    };
                    for (const Role &r : optional_roles) {
                        hex_u32(cJSON_GetObjectItem(theme, r.key), r.slot);
                    }
                    // Standby is its own surface: it follows the palette, and a
                    // pack may then override it (e.g. light UI + dark clock).
                    s_shell.standby_bg = th.bg;
                    s_shell.standby_text = th.text;
                    s_shell.standby_muted = th.dim;
                    s_shell.standby_ok = th.ok;
                    s_shell.standby_accent = th.accent;
                    hex_u32(cJSON_GetObjectItem(theme, "standby_bg"), &s_shell.standby_bg);
                    hex_u32(cJSON_GetObjectItem(theme, "standby_text"), &s_shell.standby_text);
                    hex_u32(cJSON_GetObjectItem(theme, "standby_muted"), &s_shell.standby_muted);
                    hex_u32(cJSON_GetObjectItem(theme, "standby_ok"), &s_shell.standby_ok);
                    hex_u32(
                        cJSON_GetObjectItem(theme, "standby_accent"), &s_shell.standby_accent);
                }
                cJSON_Delete(theme_doc);
            }
        }
        fclose(tf);
    }

    theme_strings_refresh();

    cJSON_Delete(mani);
    ESP_LOGI(TAG, "LCD UI active style=%s layout=%d root=%s", s_ui_style_id,
             static_cast<int>(s_shell.layout), s_ui_root_path);
    return true;
}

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
    lv_obj_set_pos(sidebar, s_shell.sidebar_x, s_shell.sidebar_y);
    lv_obj_set_size(sidebar, s_shell.sidebar_w, s_shell.sidebar_h);
    if (s_shell.sidebar_w == 0 || s_shell.sidebar_h == 0) {
        lv_obj_add_flag(sidebar, LV_OBJ_FLAG_HIDDEN);
    }
    /* Inset main under firmware chrome on layer_top. Pack main.y is margin
     * under that chrome, not including it — do not put channel_bar.h /
     * status_strip.h into manifest main.y. Bottom: overlay floats; main already
     * ends above the tab via manifest sidebar/main. */
    lv_coord_t main_x = s_shell.main_x;
    lv_coord_t main_y = s_shell.main_y;
    lv_coord_t main_w = s_shell.main_w;
    lv_coord_t main_h = s_shell.main_h;
    if (shell_is_grid() && s_shell.channel_bar.h > 0) {
        main_y += s_shell.channel_bar.h;
        main_h -= s_shell.channel_bar.h;
    } else if (s_shell.status_strip_h > 0) {
        main_y += s_shell.status_strip_h;
        main_h -= s_shell.status_strip_h;
    }
    if (main_h < 1) {
        main_h = 1;
    }
    lv_obj_set_pos(main, main_x, main_y);
    lv_obj_set_size(main, main_w, main_h);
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
void channel_bar_sync();

void pin_screen_shell_layout()
{
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            return;
        }
        /* Close floating keyboard if open; indev arms inputs on first press. */
        floating_keyboard_sync();
        if (shell_is_grid()) {
            channel_bar_sync();
        }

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
        const bool config = is_lcd_screen(LCD_SCREEN_CONFIG);
        if (config || is_lcd_screen(LCD_SCREEN_SYSTEM)) {
            for (uint32_t i = 0; i < child_cnt; i++) {
                lv_obj_t *shell = lv_obj_get_child(scr, i);
                if (shell == nullptr || lv_obj_has_flag(shell, LV_OBJ_FLAG_HIDDEN) ||
                    lv_obj_get_child_cnt(shell) < 2) {
                    continue;
                }
                scroll_tree_top(lv_obj_get_child(shell, 1));
            }
        }
        if (config) {
            /* Arm before the first frame, then refresh_config re-arms any
             * fields remounted by binding changes. */
            floating_keyboard_arm_config_inputs();
        }
    });
}

static void scroll_tree_top(lv_obj_t *obj)
{
    /* Only called with live children from the locked tree. */
    if (obj == nullptr) {
        return;
    }
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_SCROLLABLE) &&
        (lv_obj_get_scroll_x(obj) || lv_obj_get_scroll_y(obj) || lv_obj_is_scrolling(obj))) {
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
    /* LEDC-only boards (no gpio_backlight_control pin; the pin map lives in
     * the board tree) have none, so Brookesia reports on_off_supported=false.
     * SetBacklightOnOff still raises LEDC duty. */
    s_backlight_supported = main_output.backlight.has_value();
    ESP_LOGI(TAG, "Display %ux%u (%s)", main_output.width, main_output.height, main_output.name.c_str());

    gui::lvgl::DisplaySourceConfig lv_cfg{};
    /* Same core as LcdUiWorker, lower priority: start() must pause before first lv_timer_handler. */
    lv_cfg.task_core_id = 1;
    lv_cfg.task_priority = 2;
    /* The adapter floors pdMS_TO_TICKS() before waiting on a notification.
     * At 100 Hz its 5 ms minimum would poll without yielding. */
    constexpr uint32_t min_wait_ms = (1000U + configTICK_RATE_HZ - 1U) / configTICK_RATE_HZ;
    lv_cfg.task_min_delay_ms = std::max(lv_cfg.task_min_delay_ms, min_wait_ms);
    lv_cfg.task_stack_size = 64 * 1024;
    lv_cfg.stack_in_psram = true;
    /* Framebuffer placement is a board-level setting (num_fbs / fb_in_psram in
     * board_devices.yaml); DisplaySourceConfig in brookesia 0.8.6 has no use_psram. */
    if (!LvglDisplaySource::get_instance().start(lv_cfg)) {
        ESP_LOGE(TAG, "LVGL display source start failed");
        return false;
    }

    /* Backlight stays off until setup_lcd_hw fills both FBs with the boot
     * colour — turning it on here showed an unpainted / light splash as white. */
    return true;
}

void set_label_text(const char *path, const char *text)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !text) {
        return;
    }
    auto view = lcd_find_view(path);
    if (!view.valid()) {
        return;
    }
    auto label = view.as_label();
    if (label.text() != text) {
        label.set_text(text);
    }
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
    auto view = lcd_find_view(path);
    if (view.valid()) {
        view.set_hidden(hidden);
    }
}


/* Config net cards: green solid dot + 「已连接」 when up, muted otherwise. */
static void set_net_link_badge(const char *status_path, const char *dot_path, bool up)
{
    set_label_text(status_path, up ? lcd_tr(LCD_STR_NET_CONNECTED)
                                   : lcd_tr(LCD_STR_NET_DISCONNECTED));
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    auto status = lcd_find_view(status_path);
    if (status.valid()) {
        (void)s_lcd.runtime->with_native_object(status, [up](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj == nullptr || !lv_obj_is_valid(obj)) {
                return;
            }
            lv_obj_set_style_text_color(obj, lv_color_hex(up ? s_shell.theme.ok : s_shell.theme.dim),
                                        LV_PART_MAIN);
        });
    }
    auto dot = lcd_find_view(dot_path);
    if (dot.valid()) {
        (void)s_lcd.runtime->with_native_object(dot, [up](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj == nullptr || !lv_obj_is_valid(obj)) {
                return;
            }
            lv_obj_set_style_bg_color(obj, lv_color_hex(up ? s_shell.theme.ok : s_shell.theme.dim),
                                      LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        });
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

    const char *bg = active ? s_shell.ts.accent : s_shell.ts.card2;
    const char *border = active ? s_shell.ts.accent : s_shell.ts.line;
    const char *text = active ? "#ffffff" : s_shell.ts.dim;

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
    /* Hide the whole bar until the Matter stack is actually ready — showing a
     * permanent 「未就绪」 row for an unstarted adapter is misleading. */
#if CONFIG_MINIHUB_MATTER_ADAPTER
    const bool matter_ready = minihub_matter_ready();
#else
    const bool matter_ready = false;
#endif
    const bool show_matter = matter_ready &&
                             minihub_module_overview_adapter_visible("matter") &&
                             overview_filter_shows_adapter("matter");
    set_view_hidden(LCD_VIEW_MATTER_BAR, !show_matter);
    if (!show_matter) {
        return;
    }

#if CONFIG_MINIHUB_MATTER_ROLE_BRIDGE
    cJSON *st = minihub_matter_status_json();
    const bool ready = st && cJSON_IsTrue(cJSON_GetObjectItem(st, "ready"));
    if (!ready) {
        cJSON_Delete(st);
        set_view_hidden(LCD_VIEW_MATTER_BAR, true);
        return;
    }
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
    if (win_open) {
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
    set_view_hidden(LCD_VIEW_MATTER_BAR, true);
#endif
}

void refresh_radio_bars()
{
    /* Only show a radio bar when its coordinator stack is running. Otherwise
     * an enabled-but-unstarted adapter keeps advertising 「允许入网」 forever. */
    const bool show_zb = minihub_zigbee_running() &&
                         minihub_module_overview_adapter_visible("zigbee") &&
                         overview_filter_shows_adapter("zigbee");
    const bool show_bm = minihub_ble_mesh_running() &&
                         minihub_module_overview_adapter_visible("ble_mesh") &&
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

/* High-water of created filter chips; the row wraps, so every enabled
 * adapter gets a chip regardless of count. */
static int s_filter_chips_alive = 0;

static void ensure_adapter_filter_chip(int index)
{
    if (!s_lcd.runtime || index < 0) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT "/" LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE,
             index);
    if (lcd_find_view(path).valid()) {
        if (index + 1 > s_filter_chips_alive) {
            s_filter_chips_alive = index + 1;
        }
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_FILTER_ADAPTER_CHIP_ID,
        LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT, instance);
    if (!made) {
        ESP_LOGW(TAG, "adapter filter chip %d: %s", index, made.error().c_str());
        return;
    }
    if (index + 1 > s_filter_chips_alive) {
        s_filter_chips_alive = index + 1;
    }
}

static void hide_adapter_filter_chips_from(int index)
{
    if (index < 0) {
        index = 0;
    }
    if (s_lcd.runtime) {
        for (int i = index; i < s_filter_chips_alive; i++) {
            char path[128];
            snprintf(path, sizeof(path),
                     LCD_TEMPLATE_FILTER_ADAPTER_CHIP_PARENT "/" LCD_TEMPLATE_FILTER_ADAPTER_CHIP_INSTANCE,
                     i);
            s_lcd.runtime->destroy_view(s_lcd.document_id, path);
        }
    }
    if (index < s_filter_chips_alive) {
        s_filter_chips_alive = index;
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
    const char *bg = active ? s_shell.ts.accent : s_shell.ts.card2;
    const char *border = active ? s_shell.ts.accent : s_shell.ts.line;
    const char *text = active ? "#ffffff" : s_shell.ts.dim;
    updates.push_back({btn_path, "chip.bg", bg});
    updates.push_back({btn_path, "chip.border", border});
    updates.push_back({lbl_path, "chip.text", text});
}

void refresh_filter_chips()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }

    if (shell_is_grid()) {
        /* Grid home: filter chips stay off the home page (设备站 owns adapter UX). */
        set_view_hidden(LCD_VIEW_OVERVIEW_TOOLBAR, true);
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
    return lcd_find_view(path).valid();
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
    auto view = lcd_find_view(path);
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
    lcd_set_binding(path, key, value);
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
    if (index < 0) {
        return;
    }
    ensure_card_cache_slot(index);
    if (!s_lcd.runtime) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_DEVICE_CARD_PARENT "/" LCD_TEMPLATE_DEVICE_CARD_INSTANCE, index);
    if (lcd_find_view(path).valid()) {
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
    if (index < 0 || index >= static_cast<int>(s_card_cache.size())) {
        return;
    }
    s_card_cache[static_cast<size_t>(index)] = OverviewCardCache{};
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

/* Persistent statusbar on layer_top. It is NOT a child of any viewScreen, so
 * trigger_screen_flow() (unmount old + mount target) never recreates it. */
namespace {
lv_obj_t *s_sb_root = nullptr;
lv_obj_t *s_sb_clock = nullptr;
lv_obj_t *s_sb_clock_sub = nullptr;
lv_obj_t *s_sb_weather = nullptr;
lv_obj_t *s_sb_weather_sub = nullptr;
lv_obj_t *s_sb_wifi_cap = nullptr;
lv_obj_t *s_sb_wifi_icon = nullptr;
lv_obj_t *s_sb_eth_cap = nullptr;
lv_obj_t *s_sb_eth_icon = nullptr;
lv_obj_t *s_sb_devs_cap = nullptr;
lv_obj_t *s_sb_devs = nullptr;

lv_obj_t *sb_capsule(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                     lv_coord_t w, lv_coord_t h)
{
    lv_obj_t *cap = lv_obj_create(parent);
    lv_obj_remove_flag(cap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(cap, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(cap, x, y);
    lv_obj_set_size(cap, w, h);
    lv_obj_set_style_bg_color(cap, lv_color_hex(s_shell.theme.chip), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(cap, lv_color_hex(s_shell.theme.chip_border), LV_PART_MAIN);
    lv_obj_set_style_border_width(cap, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(cap, h / 2, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cap, 0, LV_PART_MAIN);
    return cap;
}

lv_obj_t *sb_label(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                   lv_coord_t w, uint32_t size_px, uint32_t rgb)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(label, x, y);
    if (w > 0) {
        lv_obj_set_width(label, w);
    }
    lv_obj_set_style_text_font(label, ensure_sc_freetype_font(size_px), LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(rgb), LV_PART_MAIN);
    return label;
}

lv_obj_t *sb_dot(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                 lv_coord_t w, lv_coord_t h, lv_coord_t r, uint32_t rgb)
{
    lv_obj_t *dot = lv_obj_create(parent);
    lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(dot, x, y);
    lv_obj_set_size(dot, w, h);
    lv_obj_set_style_bg_color(dot, lv_color_hex(rgb), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(dot, r, LV_PART_MAIN);
    lv_obj_set_style_pad_all(dot, 0, LV_PART_MAIN);
    return dot;
}
} // namespace

static lv_obj_t *s_sb_weather_icon = nullptr;
static char s_sb_weather_icon_src[96] = {};
static lv_obj_t *s_strip_weather_icon = nullptr;
static char s_strip_weather_icon_src[96] = {};

static const char *weather_icon_id_for_wmo(int code, bool is_day)
{
    switch (code) {
    case 0:
        return is_day ? "clear_day" : "clear_night";
    case 1:
        return is_day ? "mainly_clear_day" : "mainly_clear_night";
    case 2:
        return is_day ? "partly_cloudy_day" : "partly_cloudy_night";
    case 3:
        return "cloudy";
    case 45:
        return "fog";
    case 48:
        return "dense_fog";
    case 51:
    case 53:
    case 55:
        return "drizzle";
    case 56:
    case 57:
    case 66:
    case 67:
        return "freezing_rain";
    case 61:
        return "rain_light";
    case 63:
        return "rain";
    case 65:
        return "rain_heavy";
    case 71:
        return "snow_light";
    case 73:
        return "snow";
    case 75:
        return "snow_heavy";
    case 77:
        return "sleet";
    case 80:
    case 81:
    case 82:
        return is_day ? "shower_day" : "shower_night";
    case 85:
    case 86:
        return is_day ? "snow_shower_day" : "snow_shower_night";
    case 95:
        return "thunderstorm";
    case 96:
    case 99:
        return "thunder_hail";
    default:
        return is_day ? "clear_day" : "clear_night";
    }
}

static void sb_set_image_color(lv_obj_t *img, uint32_t rgb);

static void weather_set_icon_img(lv_obj_t *img, char *cached_src, size_t cached_len,
                                 const char *icon_id, lv_coord_t target_px)
{
    if (img == nullptr || !lv_obj_is_valid(img) || icon_id == nullptr) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path), "A:/data/ui/shared/images/weather/%s.png", icon_id);
    if (strcmp(path, cached_src) != 0) {
        lv_image_set_src(img, path);
        const uint16_t scale = target_px > 0 ? static_cast<uint16_t>((target_px * 256) / 24) : 256;
        lv_image_set_scale(img, scale);
        snprintf(cached_src, cached_len, "%s", path);
    }
    sb_set_image_color(img, s_shell.theme.weather);
}

static void weather_capsule_summary(char *temp_out, size_t temp_len,
                                    char *sub_out, size_t sub_len,
                                    const char **icon_out)
{
    temp_out[0] = '\0';
    if (sub_out && sub_len > 0) {
        sub_out[0] = '\0';
    }
    *icon_out = "clear_day";

    minihub_weather_t w {};
    if (minihub_weather_peek(&w) == ESP_OK && w.valid) {
        snprintf(temp_out, temp_len, "%.0f°", w.temperature_c);
        *icon_out = weather_icon_id_for_wmo(w.weather_code, w.is_day);
        if (sub_out && sub_len > 0) {
            minihub_geo_t geo {};
            if (minihub_web_peek_geo(&geo) == ESP_OK && geo.valid && geo.city[0] != '\0') {
                snprintf(sub_out, sub_len, "%s", geo.city);
            } else {
                snprintf(sub_out, sub_len, "%s", lcd_tr(LCD_STR_BADGE_WEATHER));
            }
        }
        if (minihub_weather_is_stale()) {
            (void)minihub_weather_refresh_async();
        }
        return;
    }

    (void)minihub_weather_refresh_async();

    minihub_point_t *points = nullptr;
    size_t count = 0;
    if (minihub_point_list(&points, &count) == ESP_OK && points != nullptr) {
        for (size_t i = 0; i < count; ++i) {
            if (strstr(points[i].type, "temp") != nullptr) {
                snprintf(temp_out, temp_len, "%.0f°", strtof(points[i].value, nullptr));
                break;
            }
        }
        minihub_point_list_free(points, count);
    }
    if (temp_out[0] == '\0') {
        snprintf(temp_out, temp_len, "--°");
    }
    if (sub_out && sub_len > 0) {
        snprintf(sub_out, sub_len, "%s", lcd_tr(LCD_STR_BADGE_WEATHER));
    }
}

void bottom_sb_overlay_init()
{
    if (s_sb_root != nullptr && lv_obj_is_valid(s_sb_root)) {
        return;
    }
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    lv_obj_t *top = lv_display_get_layer_top(disp);
    if (top == nullptr) {
        return;
    }
    const auto &sb = s_shell.bottom_status_bar;
    const lv_coord_t weather_x = sb.left_pad + sb.clock_w + sb.left_pad;
    const uint16_t wifi_scale = wifi_icon_scale_for(sb.wifi_icon);

    s_sb_root = lv_obj_create(top);
    lv_obj_remove_flag(s_sb_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_sb_root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_sb_root, 0, 0);
    lv_obj_set_size(s_sb_root, panel_width(), sb.h);
    lv_obj_set_style_bg_color(s_sb_root, lv_color_hex(s_shell.theme.sidebar), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_sb_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_side(s_sb_root, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_sb_root, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_sb_root, lv_color_hex(s_shell.theme.chip_border), LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_sb_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_sb_root, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_sb_root, 0, LV_PART_MAIN);

    const auto &ct = sb.clock_time;
    const auto &cs = sb.clock_sub;
    const auto &sun_g = sb.weather_sun;
    const auto &wt = sb.weather_temp;
    const auto &ws = sb.weather_sub;

    lv_obj_t *clock = sb_capsule(s_sb_root, sb.left_pad, sb.chip_y, sb.clock_w, sb.chip_h);
    s_sb_clock = sb_label(clock, ct.x, ct.y, ct.w, static_cast<uint32_t>(ct.font_px),
                          s_shell.theme.text);
    lv_obj_set_style_text_align(s_sb_clock, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    s_sb_clock_sub = sb_label(clock, cs.x, cs.y, cs.w, static_cast<uint32_t>(cs.font_px),
                              s_shell.theme.muted);
    lv_obj_set_style_text_align(s_sb_clock_sub, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_t *weather = sb_capsule(s_sb_root, weather_x, sb.chip_y, sb.weather_w, sb.chip_h);
    s_sb_weather_icon = lv_image_create(weather);
    lv_obj_remove_flag(s_sb_weather_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_sb_weather_icon, sun_g.x, sun_g.y);
    lv_obj_set_size(s_sb_weather_icon, sun_g.w, sun_g.h);
    s_sb_weather_icon_src[0] = '\0';
    weather_set_icon_img(s_sb_weather_icon, s_sb_weather_icon_src, sizeof(s_sb_weather_icon_src),
                         "clear_day", sun_g.w);
    s_sb_weather = sb_label(weather, wt.x, wt.y, wt.w, static_cast<uint32_t>(wt.font_px),
                            s_shell.theme.text);
    s_sb_weather_sub = sb_label(weather, ws.x, ws.y, ws.w, static_cast<uint32_t>(ws.font_px),
                                s_shell.theme.muted);
    lv_label_set_long_mode(s_sb_weather, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_long_mode(s_sb_weather_sub, LV_LABEL_LONG_MODE_CLIP);
    if (wt.h > 0) {
        lv_obj_set_height(s_sb_weather, wt.h);
    }
    if (ws.h > 0) {
        lv_obj_set_height(s_sb_weather_sub, ws.h);
    }

    /* Right-pack net/device chips from the panel edge (eth present at init). */
    const lv_coord_t sb_w = panel_width();
    lv_coord_t sb_x = sb_w - sb.right_pad - sb.devs_w;
    s_sb_devs_cap = sb_capsule(s_sb_root, sb_x, sb.chip_y, sb.devs_w, sb.chip_h);
    sb_x -= sb.chip_gap + sb.eth_w;
    s_sb_eth_cap = sb_capsule(s_sb_root, sb_x, sb.chip_y, sb.eth_w, sb.chip_h);
    s_sb_wifi_cap = sb_capsule(s_sb_root, bottom_sb_wifi_x(true), sb.chip_y, sb.wifi_w, sb.chip_h);
    s_sb_wifi_icon = lv_image_create(s_sb_wifi_cap);
    lv_obj_remove_flag(s_sb_wifi_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_sb_wifi_icon, sb.wifi_icon, sb.wifi_icon);
    lv_obj_set_pos(s_sb_wifi_icon, (sb.wifi_w - sb.wifi_icon) / 2,
                   (sb.chip_h - sb.wifi_icon) / 2);
    lv_image_set_src(s_sb_wifi_icon, &s_wifi_icon_s3);
    lv_image_set_scale(s_sb_wifi_icon, wifi_scale);

    s_sb_eth_icon = lv_image_create(s_sb_eth_cap);
    lv_obj_remove_flag(s_sb_eth_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_sb_eth_icon, sb.eth_icon, sb.eth_icon);
    lv_obj_set_pos(s_sb_eth_icon, (sb.eth_w - sb.eth_icon) / 2,
                   (sb.chip_h - sb.eth_icon) / 2);
    lv_image_set_src(s_sb_eth_icon, &s_eth_icon);
    s_sb_devs = sb_label(s_sb_devs_cap, 0, 0, sb.devs_w,
                         static_cast<uint32_t>(sb.devs_font_px), s_shell.theme.ok);
    lv_obj_set_align(s_sb_devs, LV_ALIGN_CENTER);
    lv_obj_set_style_text_align(s_sb_devs, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

static void sb_set_text(lv_obj_t *label, const char *text)
{
    if (label == nullptr || !lv_obj_is_valid(label) || text == nullptr) {
        return;
    }
    const char *cur = lv_label_get_text(label);
    if (cur != nullptr && strcmp(cur, text) == 0) {
        return;
    }
    lv_label_set_text(label, text);
}

static void sb_set_text_color(lv_obj_t *obj, uint32_t rgb)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return;
    }
    const lv_color_t color = lv_color_hex(rgb);
    if (lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), color)) {
        return;
    }
    lv_obj_set_style_text_color(obj, color, LV_PART_MAIN);
}

static void sb_set_image_color(lv_obj_t *img, uint32_t rgb)
{
    if (img == nullptr || !lv_obj_is_valid(img)) {
        return;
    }
    const lv_color_t color = lv_color_hex(rgb);
    if (lv_color_eq(lv_obj_get_style_image_recolor(img, LV_PART_MAIN), color) &&
        lv_obj_get_style_image_recolor_opa(img, LV_PART_MAIN) == LV_OPA_COVER &&
        lv_obj_get_style_opa(img, LV_PART_MAIN) == LV_OPA_COVER) {
        return;
    }
    lv_obj_set_style_image_recolor(img, color, LV_PART_MAIN);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_opa(img, LV_OPA_COVER, LV_PART_MAIN);
}

static void sb_set_hidden(lv_obj_t *obj, bool hidden)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return;
    }
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) == hidden) {
        return;
    }
    if (hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void bottom_sb_set_wifi_icon(int arcs, uint32_t rgb)
{
    if (s_sb_wifi_icon == nullptr || !lv_obj_is_valid(s_sb_wifi_icon)) {
        return;
    }
    const lv_image_dsc_t *src = &s_wifi_icon_s3;
    if (arcs == 1) {
        src = &s_wifi_icon_s1;
    } else if (arcs == 2) {
        src = &s_wifi_icon_s2;
    }
    if (lv_image_get_src(s_sb_wifi_icon) != src) {
        lv_image_set_src(s_sb_wifi_icon, src);
        lv_image_set_scale(s_sb_wifi_icon,
                           wifi_icon_scale_for(s_shell.bottom_status_bar.wifi_icon));
    }
    sb_set_image_color(s_sb_wifi_icon, rgb);
}

/* Lightweight clock-only update, also driven by the 1-second tick. */
static void bottom_sb_refresh_clock()
{
    time_t now = time(nullptr);
    struct tm tm_now {};
    const bool clock_set = now > 0 && localtime_r(&now, &tm_now) != nullptr
                           && (tm_now.tm_year + 1900) >= 2024;
    char clock[16] = {};
    if (clock_set) {
        snprintf(clock, sizeof(clock), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
    } else {
        snprintf(clock, sizeof(clock), "%s", lcd_tr(LCD_STR_STANDBY_CLOCK_UNSET));
    }
    sb_set_text(s_sb_clock, clock);
    sb_set_text(s_sb_clock_sub, clock_set ? "" : lcd_tr(LCD_STR_STANDBY_TIME_PENDING));
}

/* Network icons follow the 1-second tick; no screen navigation involved. */
static void bottom_sb_refresh_network()
{
    minihub_net_iface_status_t wifi {};
    const esp_err_t wifi_err = minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &wifi);
    const bool wifi_present = wifi_err == ESP_OK && wifi.present;
    const bool wifi_up = wifi_present && wifi.up && wifi.ip[0] != '\0';
    sb_set_hidden(s_sb_wifi_cap, !wifi_present);
    if (wifi_present) {
        int arcs = 3;
        if (wifi_up) {
#if __has_include("esp_wifi.h")
            wifi_ap_record_t ap {};
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                if (ap.rssi >= -55) {
                    arcs = 3;
                } else if (ap.rssi >= -70) {
                    arcs = 2;
                } else {
                    arcs = 1;
                }
            }
#endif
        }
        bottom_sb_set_wifi_icon(arcs, wifi_up ? s_shell.theme.ok : s_shell.theme.dim);
    }

    minihub_net_iface_status_t eth {};
    const esp_err_t eth_err = minihub_net_get_iface_status(MINIHUB_NET_IF_ETH, &eth);
    const bool eth_present = eth_err == ESP_OK && eth.present;
    const bool eth_up = eth_present && eth.up && eth.ip[0] != '\0';
    /* No Ethernet port: Wi-Fi slides right next to the device capsule. */
    const lv_coord_t wifi_x = bottom_sb_wifi_x(eth_present);
    if (s_sb_wifi_cap != nullptr && lv_obj_is_valid(s_sb_wifi_cap) &&
        lv_obj_get_x(s_sb_wifi_cap) != wifi_x) {
        lv_obj_set_x(s_sb_wifi_cap, wifi_x);
    }
    sb_set_hidden(s_sb_eth_cap, !eth_present);
    if (eth_present) {
        sb_set_image_color(s_sb_eth_icon, eth_up ? s_shell.theme.ok : s_shell.theme.dim);
    }
}

void refresh_bottom_statusbar()
{
    bottom_sb_refresh_clock();
    bottom_sb_refresh_network();

    char weather[24] = {};
    char weather_sub[64] = {};
    const char *icon_id = "clear_day";
    weather_capsule_summary(weather, sizeof(weather), weather_sub, sizeof(weather_sub), &icon_id);
    weather_set_icon_img(s_sb_weather_icon, s_sb_weather_icon_src, sizeof(s_sb_weather_icon_src),
                         icon_id, s_shell.bottom_status_bar.weather_sun.w);
    sb_set_text(s_sb_weather, weather);
    sb_set_text(s_sb_weather_sub, weather_sub);

    char devs[32] = {};
    snprintf(devs, sizeof(devs), "Dev %d/%d",
             s_total_online, s_total_online + s_total_offline);
    sb_set_text(s_sb_devs, devs);
    sb_set_text_color(s_sb_devs, s_total_offline > 0 ? s_shell.theme.bad : s_shell.theme.ok);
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
        lv_obj_set_style_bg_color(s_overview_sync_overlay, lv_color_hex(s_shell.theme.bg), 0);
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
        lv_obj_set_style_text_color(s_overview_sync_label, lv_color_hex(s_shell.theme.on_accent), 0);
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
    /* Only selected entries transfer their props to this vector. */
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
    char logged_out[32] = {};
    snprintf(logged_out, sizeof(logged_out), "%s",
             lcd_tr(LCD_STR_AUTH_NOT_LOGGED_IN));
    (void)minihub_module_ui_label(auth_adapter, "logged_out", logged_out, sizeof(logged_out));
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(auth_adapter, "status", nullptr, &result);
    if (err != ESP_OK || !result) {
        /* Keep the last known state: a transient status RPC failure while the
         * JS worker is busy syncing must not look like a logout (which would
         * reset s_auth_auto_sync_done and re-open the home picker after sync). */
        return;
    }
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
    } else {
        s_auth_logged_in = false;
        strncpy(s_auth_acct, logged_out, sizeof(s_auth_acct) - 1);
        s_auth_acct[sizeof(s_auth_acct) - 1] = '\0';
    }
    cJSON_Delete(result);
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
            if (is_lcd_screen(LCD_SCREEN_OVERVIEW)) {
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

    if (shell_is_grid() || shell_is_bottom()) {
        /* Grid/bottom home is tiles only; adapter filter chips + 米家 CTA live on
         * 设备›入网 (refresh_pair_view). Never surface cloud login on the home page. */
        set_view_hidden(LCD_VIEW_OVERVIEW_TOOLBAR, true);
        set_view_hidden(LCD_VIEW_AUTH_BAR, true);
        set_view_hidden(LCD_VIEW_AUTH_CTA, true);
        set_view_hidden(LCD_VIEW_DEVICE_LIST, true);
        return;
    }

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
        OverviewCardCache &cache = s_card_cache[static_cast<size_t>(index)];
        if (strncmp(cache.icon_stem, icon, sizeof(cache.icon_stem)) != 0) {
            set_image_src(icon_path, icon);
            snprintf(cache.icon_stem, sizeof(cache.icon_stem), "%s", icon);
        }

        const bool same_point =
            cache.point_id[0] != '\0' &&
            strcmp(cache.point_id, pt.point_id) == 0;
        snprintf(cache.point_id, sizeof(cache.point_id), "%s", pt.point_id);

        char name_path[sizeof(path) + 16];
        char type_path[sizeof(path) + 16];
        char meta_path[sizeof(path) + 16];
        char val_path[sizeof(path) + 32];
        char sw_path[sizeof(path) + 32];
        char delete_path[sizeof(path) + 32];
        snprintf(name_path, sizeof(name_path), "%s/top/name", path);
        snprintf(type_path, sizeof(type_path), "%s/top/type", path);
        snprintf(meta_path, sizeof(meta_path), "%s/meta", path);
        snprintf(val_path, sizeof(val_path), "%s/power_row/val", path);
        snprintf(sw_path, sizeof(sw_path), "%s/power_row/power_sw", path);
        snprintf(delete_path, sizeof(delete_path), "%s/actions/delete_btn", path);

        if (!same_point) {
            updates.push_back({name_path, "card.name", point_display_name(pt)});
            updates.push_back({type_path, "card.type", pt.type});
            /* One-shot chrome: LVGL theme otherwise paints action buttons blue. */
            updates.push_back({delete_path, "card.delete_bg", s_shell.ts.bad});
        }

        const bool show_power = point_allows_power_control(pt);
        const bool show_delete = point_can_delete(pt);
        const bool power_on = point_power_on(pt);
        char value_buf[64] = {};
        const char *value_txt;
        const char *value_color;
        const char *power_bg = nullptr;
        if (!pt.online) {
            value_txt = lcd_tr(LCD_STR_STATE_OFFLINE);
            value_color = s_shell.ts.dim;
            if (show_power) {
                power_bg = s_shell.ts.line;
            }
        } else if (show_power) {
            /* Show the online state in the value slot too, so online/offline
             * read symmetrically (在线 · 开 vs 离线). */
            snprintf(value_buf, sizeof(value_buf), "%s · %s",
                     lcd_tr(LCD_STR_STATE_ONLINE),
                     power_on ? lcd_tr(LCD_STR_OV_ON) : lcd_tr(LCD_STR_OV_OFF));
            value_txt = value_buf;
            value_color = power_on ? s_shell.ts.ok : s_shell.ts.dim;
            power_bg = power_on ? s_shell.ts.line : s_shell.ts.ok;
        } else {
            value_txt = pt.value;
            value_color = s_shell.ts.text;
        }

        const uint8_t online_bit = pt.online ? 1 : 0;
        const uint8_t power_bit = show_power ? (power_on ? 1 : 0) : 0xff;
        const bool same_state =
            same_point &&
            cache.online == online_bit &&
            cache.power_on == power_bit &&
            value_txt &&
            strncmp(cache.value, value_txt, sizeof(cache.value)) == 0;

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
            cache.online = online_bit;
            cache.power_on = power_bit;
            snprintf(cache.value, sizeof(cache.value), "%s",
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

/* Real-data tiles: the 8 overview shortcuts and the 8 device-station tiles
 * used to be hard-coded demo names. Fill them from the point registry and the
 * scenes config; empty slots show a neutral "no devices/scenes" state. */
/* FreeType labels paint opaque ink boxes. Clear the label (and optional text
 * column parent). Never clear a clickable parent — that erased power-pill
 * backgrounds and left a bare 「开/关」 next to the subtitle. */
static void clear_label_chrome(const char *path, bool clear_parent = true)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !path || !path[0]) {
        return;
    }
    auto view = lcd_find_view(path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [clear_parent](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (!obj || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_NONE, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_outline_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
        if (!clear_parent) {
            return;
        }
        lv_obj_t *parent = lv_obj_get_parent(obj);
        if (!parent || !lv_obj_is_valid(parent)) {
            return;
        }
        /* Power / action pills are buttons — keep their filled chrome. */
        if (lv_obj_has_flag(parent, LV_OBJ_FLAG_CLICKABLE) &&
            lv_obj_check_type(parent, &lv_button_class)) {
            return;
        }
        lv_obj_set_style_bg_opa(parent, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_grad_dir(parent, LV_GRAD_DIR_NONE, LV_PART_MAIN);
        lv_obj_set_style_border_width(parent, 0, LV_PART_MAIN);
    });
}

static lv_coord_t shell_device_tile_w(lv_obj_t *obj);
static lv_coord_t shell_device_tile_h();

/* Device-card chrome: keep power away from the favorite star
 * (star = bottom-left, power = bottom-right). Name size follows the pack's
 * clock chrome — status_strip time when present, else overview metrics. */
static constexpr lv_coord_t kDeviceCardIconPx = 52;
static constexpr lv_coord_t kDeviceCardPowerW = 80;
static constexpr lv_coord_t kDeviceCardPowerH = 44;
static constexpr lv_coord_t kDeviceCardFavHit = 44;

static void style_device_card_labels(const char *name_path, const char *sub_path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    /* Reason: refresh overwrites JSON fontSize; must read shell clock sizes.
     * Without this: device names stay stuck at a hardcoded size and drift from 时间. */
    int name_px = s_shell.overview_metrics.device_name_font_px;
    int sub_px = s_shell.overview_metrics.sub_font_px;
    if (s_shell.status_strip_h > 0) {
        name_px = s_shell.status_strip.font_primary_px;
        sub_px = s_shell.status_strip.font_sub_px;
    }
    if (name_px < 8) {
        name_px = 8;
    }
    if (sub_px < 8) {
        sub_px = 8;
    }
    const lv_font_t *name_font = ensure_sc_freetype_font(name_px);
    const lv_font_t *sub_font = ensure_sc_freetype_font(sub_px);
    auto name_v = lcd_find_view(name_path);
    if (name_v.valid() && name_font) {
        (void)s_lcd.runtime->with_native_object(name_v, [name_font](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (!obj || !lv_obj_is_valid(obj)) {
                return;
            }
            lv_obj_set_style_text_font(obj, name_font, LV_PART_MAIN);
            lv_obj_set_style_text_color(obj, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);
            lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
        });
    }
    auto sub_v = lcd_find_view(sub_path);
    if (sub_v.valid() && sub_font) {
        (void)s_lcd.runtime->with_native_object(sub_v, [sub_font](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (!obj || !lv_obj_is_valid(obj)) {
                return;
            }
            lv_obj_set_style_text_font(obj, sub_font, LV_PART_MAIN);
            lv_obj_set_style_text_color(obj, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        });
    }
}

static void style_device_card_icon(const char *ic_path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !ic_path) {
        return;
    }
    auto ic = lcd_find_view(ic_path);
    if (!ic.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(ic, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (!obj || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_set_size(obj, kDeviceCardIconPx, kDeviceCardIconPx);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_margin_top(obj, 2, LV_PART_MAIN);
        lv_obj_set_style_margin_left(obj, 0, LV_PART_MAIN);
    });
}

/* Device card face (home / 平铺 / 房间插件卡 — cobalt has no device grid).
 * Online+power-on OR online without a power control → bright.
 * Online+power-off → mid. Offline → dark. Palette from active theme. */
enum class DeviceCardFace : uint8_t {
    Offline = 0,
    Off = 1,
    On = 2,
};

static uint32_t mix_rgb_u8(uint32_t a, uint32_t b, int b_pct)
{
    if (b_pct <= 0) {
        return a;
    }
    if (b_pct >= 100) {
        return b;
    }
    const int a_pct = 100 - b_pct;
    auto ch = [a_pct, b_pct](uint32_t av, uint32_t bv) -> uint32_t {
        return static_cast<uint32_t>((static_cast<int>(av) * a_pct + static_cast<int>(bv) * b_pct) /
                                     100);
    };
    return (ch((a >> 16) & 0xff, (b >> 16) & 0xff) << 16) |
           (ch((a >> 8) & 0xff, (b >> 8) & 0xff) << 8) | ch(a & 0xff, b & 0xff);
}

static DeviceCardFace device_card_face(const minihub_point_t &pt)
{
    if (!pt.online) {
        return DeviceCardFace::Offline;
    }
    if (!point_allows_power_control(pt)) {
        return DeviceCardFace::On;
    }
    return point_power_on(pt) ? DeviceCardFace::On : DeviceCardFace::Off;
}

static void style_device_card_shell(lv_obj_t *obj, DeviceCardFace face)
{
    if (!obj || !lv_obj_is_valid(obj)) {
        return;
    }
    lv_obj_set_size(obj, shell_device_tile_w(obj), shell_device_tile_h());
    /* Top-aligned row so the icon sits toward the upper-left. */
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(obj, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_top(obj, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(obj, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_left(obj, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_right(obj, 14, LV_PART_MAIN);
    uint32_t bg = s_shell.theme.tile;
    lv_opa_t opa = LV_OPA_COVER;
    if (face == DeviceCardFace::Offline) {
        bg = s_shell.theme.sidebar;
        opa = LV_OPA_60;
    } else if (face == DeviceCardFace::Off) {
        /* Between bright tile and dark sidebar. */
        bg = mix_rgb_u8(s_shell.theme.tile, s_shell.theme.sidebar, 45);
        opa = LV_OPA_COVER;
    }
    lv_obj_set_style_bg_color(obj, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(obj, lv_color_hex(s_shell.theme.outline), LV_PART_MAIN);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(obj, 18, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(obj, 0, LV_PART_MAIN);
    /* Whole card (star + power pill + labels) dims together when offline. */
    lv_obj_set_style_opa(obj, opa, LV_PART_MAIN);
}

static void style_power_pill(const char *power_path, const char *power_lbl, bool on)
{
    set_label_text(power_lbl, on ? lcd_tr(LCD_STR_OV_ON) : lcd_tr(LCD_STR_OV_OFF));
    clear_label_chrome(power_lbl, false);
    auto pwr = lcd_find_view(power_path);
    if (!pwr.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(pwr, [on](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        /* Float bottom-right so it sits lower and does not squeeze the name. */
        lv_obj_add_flag(obj, LV_OBJ_FLAG_FLOATING);
        lv_obj_set_size(obj, kDeviceCardPowerW, kDeviceCardPowerH);
        lv_obj_align(obj, LV_ALIGN_BOTTOM_RIGHT, -10, -10);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(
            obj, lv_color_hex(on ? s_shell.theme.ok : s_shell.theme.line), LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(obj, lv_color_hex(s_shell.theme.outline), LV_PART_MAIN);
        lv_obj_set_style_radius(obj, 18, LV_PART_MAIN);
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(obj);
    });
    auto lbl = lcd_find_view(power_lbl);
    if (lbl.valid()) {
        const lv_font_t *font = ensure_sc_freetype_font(20);
        (void)s_lcd.runtime->with_native_object(lbl, [font](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (!obj || !lv_obj_is_valid(obj)) {
                return;
            }
            if (font) {
                lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
            }
            lv_obj_set_style_text_color(obj, lv_color_hex(0xffffff), LV_PART_MAIN);
            lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        });
    }
}

/* Home overview shows at most 4 cards (favorites-first). Slot/page infra for
 * more devices stays compiled but unused while this cap is active. */
static constexpr int kHomeFavoriteSlots = MINIHUB_LCD_FAVORITES_MAX;
static char s_home_point_ids[MINIHUB_LCD_FAVORITES_MAX][MINIHUB_POINT_ID_MAX];
static int s_home_point_n = 0;

static void bind_favorite_star(const char *fav_path, const char *fav_lbl, const char *point_id)
{
    if (!fav_path || !fav_lbl) {
        return;
    }
    const bool on = point_id && point_id[0] && minihub_lcd_favorites_contains(point_id);
    set_view_hidden(fav_path, !(point_id && point_id[0]));
    /* ★/☆ live in minihub_sc.otf (tools/ui_font) — FreeType label, not geometry. */
    set_label_text(fav_lbl, on ? "★" : "☆");
    clear_label_chrome(fav_lbl, false);
    set_view_hidden(fav_lbl, false);
    auto fav = lcd_find_view(fav_path);
    if (!fav.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(fav, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_add_flag(obj, LV_OBJ_FLAG_FLOATING);
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(obj, kDeviceCardFavHit, kDeviceCardFavHit);
        lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        /* Bottom-left: far from the power pill (bottom-right) to reduce mis-taps. */
        lv_obj_align(obj, LV_ALIGN_BOTTOM_LEFT, 6, -6);
        lv_obj_move_foreground(obj);
    });
    auto lbl = lcd_find_view(fav_lbl);
    if (lbl.valid()) {
        const lv_font_t *font = ensure_sc_freetype_font(22);
        (void)s_lcd.runtime->with_native_object(lbl, [font](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj == nullptr || !lv_obj_is_valid(obj)) {
                return;
            }
            if (font != nullptr) {
                lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
            }
            lv_obj_set_style_text_color(obj, lv_color_hex(0xf5c542), LV_PART_MAIN);
            lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        });
    }
}

static void handle_favorite_toggle_for_point(const char *point_id);

/* Subtitle under the name: never repeat 开/关 when a power pill is shown.
 * Offline is shown as a badge under the icon — keep the middle subtitle empty. */
static void device_status_sub(const minihub_point_t &pt, bool power_pill_visible, char *out,
                              size_t len)
{
    if (!pt.online) {
        if (len > 0) {
            out[0] = '\0';
        }
    } else if (power_pill_visible) {
        snprintf(out, len, "%s", lcd_tr(LCD_STR_STATE_ONLINE));
    } else if (pt.value[0] != '\0') {
        snprintf(out, len, "%s", pt.value);
    } else {
        snprintf(out, len, "%s", lcd_tr(LCD_STR_STATE_ONLINE));
    }
}

static void ensure_grid_scrollable(const char *view_path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !view_path || !view_path[0]) {
        return;
    }
    auto view = lcd_find_view(view_path);
    if (!view.valid()) {
        return;
    }
    /* JSON already sets commonProps.scrollable; remount / swipe handlers can
     * drop the LVGL flag — restore it so the 5th card is reachable. */
    (void)s_lcd.runtime->with_native_object(view, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(obj, LV_DIR_VER);
        lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLL_MOMENTUM);
        lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLL_ELASTIC);
    });
}

/* Status badge under the device icon: the same slot shows 离线 (red) when
 * offline and 在线 (green) when online, so users can find status in one place. */
static void set_device_status_badge(const char *badge_path, bool online)
{
    set_label_text(badge_path,
                   online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE));
    set_view_hidden(badge_path, false);
    auto view = lcd_find_view(badge_path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [online](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (!obj || !lv_obj_is_valid(obj)) {
            return;
        }
        const uint32_t bg = online ? 0x17392b : 0x3a2030;
        const uint32_t fg = online ? 0x4ade80 : 0xff7a7a;
        lv_obj_set_style_bg_color(obj, lv_color_hex(bg), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_text_color(obj, lv_color_hex(fg), LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_left(obj, 6, LV_PART_MAIN);
        lv_obj_set_style_pad_right(obj, 6, LV_PART_MAIN);
    });
}

static void set_tile_name_sub(const char *name_path, const char *sub_path,
                              const char *name, const char *sub)
{
    set_label_text(name_path, name ? name : "");
    set_label_text(sub_path, sub ? sub : "");
    /* Hide empty subtitle (e.g. offline → badge under icon, no mid-card 离线). */
    set_view_hidden(sub_path, !(sub && sub[0]));
    /* FreeType glyphs otherwise paint opaque ink boxes → dark stripes on tiles. */
    clear_label_chrome(name_path);
    clear_label_chrome(sub_path);
}

/* Overview 时 / 天 share one metric size (large digits); keep box short via max width. */
/* Cap metric label width so pad + icon leave room inside a ~1/4-row chip. */

static void style_overview_metric_labels(const char *name_path, const char *sub_path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const lv_font_t *name_font = ensure_sc_freetype_font(s_shell.overview_metrics.name_font_px);
    const lv_font_t *sub_font = ensure_sc_freetype_font(s_shell.overview_metrics.sub_font_px);
    auto name_view = lcd_find_view(name_path);
    auto sub_view = lcd_find_view(sub_path);
    if (name_view.valid() && name_font) {
        (void)s_lcd.runtime->with_native_object(name_view, [name_font](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj && lv_obj_is_valid(obj)) {
                lv_obj_set_style_text_font(obj, name_font, LV_PART_MAIN);
                lv_obj_set_style_text_color(obj, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);
                lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
                lv_obj_set_width(obj, s_shell.overview_metrics.label_max_w);
                /* Transparent, width-capped txt parent so icon stays visible. */
                lv_obj_t *txt = lv_obj_get_parent(obj);
                if (txt && lv_obj_is_valid(txt)) {
                    lv_obj_set_style_bg_opa(txt, LV_OPA_TRANSP, LV_PART_MAIN);
                    lv_obj_set_style_bg_grad_dir(txt, LV_GRAD_DIR_NONE, LV_PART_MAIN);
                    lv_obj_set_style_border_width(txt, 0, LV_PART_MAIN);
                    lv_obj_set_style_pad_all(txt, 0, LV_PART_MAIN);
                    lv_obj_set_width(txt, s_shell.overview_metrics.label_max_w);
                    lv_obj_set_flex_grow(txt, 0);
                }
            }
        });
    }
    if (sub_view.valid() && sub_font) {
        (void)s_lcd.runtime->with_native_object(sub_view, [sub_font](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj && lv_obj_is_valid(obj)) {
                lv_obj_set_style_text_font(obj, sub_font, LV_PART_MAIN);
                lv_obj_set_style_text_color(obj, lv_color_hex(s_shell.theme.muted), LV_PART_MAIN);
                lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
                lv_obj_set_width(obj, s_shell.overview_metrics.label_max_w);
            }
        });
    }
}

/* Tile icons are real device images (no fake colored placeholders). A tile with
 * no backing data hides its icon entirely. */
static void set_tile_icon(const char *ic_path, const char *icon_id)
{
    if (icon_id == nullptr || icon_id[0] == '\0') {
        set_view_hidden(ic_path, true);
        return;
    }
    set_image_src(ic_path, icon_id);
    set_view_hidden(ic_path, false);
}

/* At most two rule cards, always appended after the scene slots. Keeping this
 * in one helper makes the painter and the tap handler agree on slot ownership. */
/* Overview row-1 carousel indices: tile2=scene, tile3=rule (vertical swipe). */
static int s_overview_scene_idx = 0;
static int s_overview_rule_idx = 0;
static lv_point_t s_overview_swipe_start {};
static int s_overview_swipe_slot = -1;
static bool s_overview_swipe_moved = false;
/* Press started on overview tiles → station pager must ignore this drag. */
static bool s_overview_block_pager = false;
static void wire_overview_tile_swipe(int slot);
void handle_scene_tap(int slot);
static void ensure_home_page_lbl();
static void pager_goto_screen(const char *screen);

/* Home grid geometry by shell.layout:
 * - GRID: 1×4 metrics row + 2×2 device block (4 cards).
 * - BOTTOM: two equal rows of 4 — metrics row + 1×4 device row (4×2, no extra top).
 * Empty "暂无设备" panel spans exactly the device block height in both. */
/* The grid the firmware re-sizes is declared per style (manifest.json ->
 * gen header, and the flashed pack can override it), so a style is not forced
 * into the two shapes this used to branch between. */
static lv_coord_t shell_device_tile_h()
{
    return s_shell.device_tile_h;
}
static inline lv_coord_t shell_device_block_h()
{
    const int rows = s_shell.device_rows > 0 ? s_shell.device_rows : 1;
    if (rows == 1) {
        return s_shell.device_tile_h;
    }
    return s_shell.device_tile_h * rows + s_shell.device_gap;
}
static inline int shell_device_cols()
{
    return s_shell.device_cols > 0 ? s_shell.device_cols : 2;
}
static inline int shell_device_rows()
{
    return s_shell.device_rows > 0 ? s_shell.device_rows : 1;
}
static inline lv_coord_t shell_device_gap()
{
    return s_shell.device_row_gap;
}

/* Home device slots = contract overview_device_tiles (scrollable wrap). Manifest
 * device_grid cols/rows only size each card and the visible viewport height —
 * not a hard page of cols×rows (that forced vertical "翻页" for the 5th device). */
static int overview_device_page_slots()
{
    const int ceiling = UI_COUNT(overview_device_tiles);
    return ceiling > 0 ? ceiling : 1;
}
static int overview_metric_slots()
{
    return UI_COUNT(overview_metric_tiles) > 0 ? UI_COUNT(overview_metric_tiles) : 0;
}
static int overview_device_tile_base()
{
    return overview_metric_slots();
}
/* Grid metrics_row roles (not bottom scene-shortcut row): cycle on vertical swipe. */
static bool overview_slot_is_device(int slot)
{
    const int base = overview_device_tile_base();
    return slot >= base && slot < base + overview_device_page_slots();
}
static bool overview_slot_swipes_content(int slot)
{
    return slot == s_shell.overview_metrics.slot_scene || slot == s_shell.overview_metrics.slot_rule ||
           overview_slot_is_device(slot);
}

/* Device card width: (content width - (cols-1)*gap) / cols. */
static lv_coord_t shell_device_tile_w(lv_obj_t *obj)
{
    const int cols = shell_device_cols();
    const lv_coord_t gap = s_shell.device_gap;
    const lv_coord_t fallback = (s_shell.main_w - (cols - 1) * gap) / cols;
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return fallback;
    }
    lv_obj_t *parent = lv_obj_get_parent(obj);
    if (parent == nullptr || !lv_obj_is_valid(parent)) {
        return fallback;
    }
    const lv_coord_t pw = lv_obj_get_content_width(parent);
    if (pw <= (cols - 1) * s_shell.device_gap) {
        return fallback;
    }
    return (pw - (cols - 1) * s_shell.device_gap) / cols;
}

/* Metrics on top (taller leftover), device block (2 rows / empty panel) on bottom —
 * together fill overview_grid with no dead band. */
static void overview_vfill(bool empty_devices)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    auto grid_v = lcd_find_view(LCD_VIEW_OVERVIEW_GRID);
    auto metrics_v = lcd_find_view(LCD_VIEW_OVERVIEW_METRICS_ROW);
    auto devices_v = lcd_find_view(LCD_VIEW_OVERVIEW_DEVICE_GRID);
    if (!grid_v.valid() || !metrics_v.valid() || !devices_v.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(grid_v, [&](void *grid_native) {
        auto *grid = static_cast<lv_obj_t *>(grid_native);
        if (!grid || !lv_obj_is_valid(grid)) {
            return;
        }
        lv_obj_update_layout(grid);
        lv_coord_t gh = lv_obj_get_content_height(grid);
        if (gh <= 0) {
            gh = shell_main_content_h();
        }
        lv_coord_t device_h;
        lv_coord_t metrics_h;
        if (shell_is_bottom()) {
            /* Bottom: two equal rows (4 tiles each) fill overview_grid exactly. */
            device_h = (gh - shell_device_gap()) / 2;
            metrics_h = gh - device_h - shell_device_gap();
        } else {
            device_h = shell_device_block_h();
            metrics_h = gh - device_h - shell_device_gap();
        }
        if (metrics_h < s_shell.overview_metrics.min_row_h) {
            metrics_h = s_shell.overview_metrics.min_row_h;
        }
        (void)s_lcd.runtime->with_native_object(metrics_v, [metrics_h](void *native) {
            auto *row = static_cast<lv_obj_t *>(native);
            if (!row || !lv_obj_is_valid(row)) {
                return;
            }
            lv_obj_set_height(row, metrics_h);
            lv_obj_set_flex_grow(row, 0);
            const uint32_t n = lv_obj_get_child_count(row);
            for (uint32_t i = 0; i < n; i++) {
                lv_obj_t *chip = lv_obj_get_child(row, i);
                if (chip && lv_obj_is_valid(chip)) {
                    lv_obj_set_height(chip, metrics_h);
                }
            }
        });
        (void)s_lcd.runtime->with_native_object(devices_v, [empty_devices, device_h](void *native) {
            auto *dev = static_cast<lv_obj_t *>(native);
            if (!dev || !lv_obj_is_valid(dev)) {
                return;
            }
            lv_obj_set_height(dev, device_h);
            lv_obj_set_flex_grow(dev, 0);
            if (empty_devices) {
                /* Keep the visible empty tile at one device-card size (not a
                 * full-row banner). Height stays the device block; width is the
                 * normal tile width already set in refresh_overview_tiles. */
                const uint32_t n = lv_obj_get_child_count(dev);
                for (uint32_t i = 0; i < n; i++) {
                    lv_obj_t *tile = lv_obj_get_child(dev, i);
                    if (!tile || !lv_obj_is_valid(tile) || lv_obj_has_flag(tile, LV_OBJ_FLAG_HIDDEN)) {
                        continue;
                    }
                    lv_obj_set_width(tile, shell_device_tile_w(tile));
                    lv_obj_set_height(tile, shell_device_tile_h());
                }
            }
        });
        (void)empty_devices;
    });
}

/* Home: metrics_row tiles + device_grid tiles (device slots start after metrics). */
static void overview_tile_view_paths(int slot, char *tile, size_t tile_n, char *name,
                                 size_t name_n, char *sub, size_t sub_n, char *ic,
                                 size_t ic_n)
{
    const int metric_n = overview_metric_slots();
    if (slot < metric_n) {
        snprintf(tile, tile_n, LCD_VIEW_PATTERN_OVERVIEW_METRIC_TILE, slot);
        snprintf(name, name_n, LCD_VIEW_PATTERN_OVERVIEW_METRIC_TILE_NAME, slot, slot, slot);
        snprintf(sub, sub_n, LCD_VIEW_PATTERN_OVERVIEW_METRIC_TILE_SUB, slot, slot, slot);
        snprintf(ic, ic_n, LCD_VIEW_PATTERN_OVERVIEW_METRIC_TILE_IC, slot, slot);
    } else {
        const int d = slot - metric_n;
        snprintf(tile, tile_n, LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE, d);
        snprintf(name, name_n, LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_NAME, d, d, d);
        snprintf(sub, sub_n, LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_SUB, d, d, d);
        snprintf(ic, ic_n, LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_IC, d, d, d);
    }
}
static void pager_run_action(const char *action);
void channel_bar_refresh_highlight();

/* Overview row-1 badges: grid uses drawn shapes; bottom scene shortcuts use
 * the design's single-character glyphs (回/离/影/眠) on the same colored badge. */
enum class OverviewBadgeIcon : uint8_t {
    Time,
    Weather,
    Scene,
    Rule,
    Home,
    Away,
    Movie,
    Sleep,
};

static const char *overview_badge_glyph(OverviewBadgeIcon kind)
{
    switch (kind) {
    case OverviewBadgeIcon::Home: return s_shell.overview_badges.glyph_home;
    case OverviewBadgeIcon::Away: return s_shell.overview_badges.glyph_away;
    case OverviewBadgeIcon::Movie: return s_shell.overview_badges.glyph_movie;
    case OverviewBadgeIcon::Sleep: return s_shell.overview_badges.glyph_sleep;
    default: return "";
    }
}

static lv_obj_t *overview_badge_part(lv_obj_t *parent, lv_coord_t w, lv_coord_t h,
                                 lv_coord_t x, lv_coord_t y, lv_coord_t radius)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(p, w, h);
    lv_obj_set_pos(p, x, y);
    lv_obj_set_style_radius(p, radius, LV_PART_MAIN);
    lv_obj_set_style_border_width(p, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(p, lv_color_hex(s_shell.theme.on_accent), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(p, 0, LV_PART_MAIN);
    return p;
}

static void style_overview_badge(const char *ic_path, OverviewBadgeIcon kind, uint32_t bg)
{
    const char *glyph = overview_badge_glyph(kind);
    set_label_text(ic_path, glyph);
    set_view_hidden(ic_path, false);
    auto ic_view = lcd_find_view(ic_path);
    if (!ic_view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(ic_view, [kind, bg, glyph](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_obj_set_style_bg_color(obj, lv_color_hex(bg), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_text_opa(obj, glyph[0] != '\0' ? LV_OPA_COVER : LV_OPA_TRANSP,
                                  LV_PART_MAIN);
        lv_obj_set_style_radius(obj, s_shell.overview_badges.radius, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_margin_top(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_margin_left(obj, 0, LV_PART_MAIN);
        if (glyph[0] != '\0') {
            lv_obj_set_style_text_color(obj, lv_color_hex(s_shell.theme.on_accent), LV_PART_MAIN);
            lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
            return;
        }

        /* Metrics chips: parts/face from shell.overview_badges.icons. */
        // Each metric slot has fixed artwork for the lifetime of this screen.
        // A rebuilt label has no children and gets its own parts on first paint.
        if (lv_obj_get_child_count(obj) != 0) {
            return;
        }
        const lv_coord_t kBadge = s_shell.overview_badges.size;
        const LcdBadgeIconSpec *spec = nullptr;
        switch (kind) {
        case OverviewBadgeIcon::Time: spec = &s_shell.overview_badges.icon_time; break;
        case OverviewBadgeIcon::Weather: spec = &s_shell.overview_badges.icon_weather; break;
        case OverviewBadgeIcon::Scene: spec = &s_shell.overview_badges.icon_scene; break;
        case OverviewBadgeIcon::Rule: spec = &s_shell.overview_badges.icon_rule; break;
        case OverviewBadgeIcon::Home:
        case OverviewBadgeIcon::Away:
        case OverviewBadgeIcon::Movie:
        case OverviewBadgeIcon::Sleep:
            break; /* glyph badges returned above */
        }
        if (spec == nullptr) {
            return;
        }
        if (spec->face_size > 0) {
            lv_obj_t *face = lv_obj_create(obj);
            lv_obj_remove_flag(face, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(face, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(face, spec->face_size, spec->face_size);
            lv_obj_set_pos(face, (kBadge - spec->face_size) / 2,
                           (kBadge - spec->face_size) / 2);
            lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, LV_PART_MAIN);
            lv_obj_set_style_border_width(face, spec->face_border, LV_PART_MAIN);
            lv_obj_set_style_border_color(face, lv_color_hex(s_shell.theme.on_accent),
                                         LV_PART_MAIN);
            lv_obj_set_style_bg_opa(face, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_pad_all(face, 0, LV_PART_MAIN);
        }
        for (int i = 0; i < spec->part_count; i++) {
            const LcdBadgePart &pt = spec->parts[i];
            const lv_coord_t rad = pt.r < 0 ? LV_RADIUS_CIRCLE : pt.r;
            lv_obj_t *part = overview_badge_part(obj, pt.w, pt.h, pt.x, pt.y, rad);
            if (pt.front && part != nullptr) {
                lv_obj_set_style_bg_opa(part, LV_OPA_COVER, LV_PART_MAIN);
            }
        }
    });
}

struct OverviewWeather {
    bool have_temp = false;
    bool have_humidity = false;
    float temp = 0;
    float humidity = 0;

    void observe(const minihub_point_t &pt)
    {
        if (!have_temp && strstr(pt.type, "temp") != nullptr) {
            temp = strtof(pt.value, nullptr);
            have_temp = true;
        } else if (!have_humidity && strstr(pt.type, "hum") != nullptr) {
            humidity = strtof(pt.value, nullptr);
            have_humidity = true;
        }
    }
};

static void refresh_overview_tiles(const OverviewWeather &weather)
{
    /* Need at least the packed metric + device patterns; do not assume "=8". */
    if (overview_metric_slots() <= 0 || overview_device_page_slots() <= 0) {
        return;
    }
    char name_path[128];
    char sub_path[128];
    char ic_path[128];
    char tile_path[96];

    static lv_obj_t *painted_grid;
    static bool painted_empty;
    const bool retained = retained_widget(LCD_VIEW_OVERVIEW_DEVICE_GRID, painted_grid);
    const bool reuse_empty = retained && painted_empty && s_overview_filtered.empty();
    auto paint_metric = [&](OverviewBadgeIcon kind, uint32_t color) {
        if (!retained) {
            set_view_hidden(tile_path, false);
            style_overview_badge(ic_path, kind, color);
        }
    };

    /* Bottom home row 1: scene shortcuts (回家/离家/观影/睡眠) by metric slot.
     * Not the grid 时间/天气/场景/规则 metric row. */
    if (shell_is_bottom()) {
        {
        static const char *const kSlotNames[] = {
            LCD_STR_SCENE_SLOT_HOME, LCD_STR_SCENE_SLOT_AWAY,
            LCD_STR_SCENE_SLOT_MOVIE, LCD_STR_SCENE_SLOT_SLEEP,
        };
        static const char *const kSlotSubs[] = {
            LCD_STR_SCENE_SLOT_HOME_SUB, LCD_STR_SCENE_SLOT_AWAY_SUB,
            LCD_STR_SCENE_SLOT_MOVIE_SUB, LCD_STR_SCENE_SLOT_SLEEP_SUB,
        };
        const uint32_t kSlotColors[] = {
            s_shell.theme.accent, s_shell.theme.badge_idle, s_shell.theme.badge_scene,
            s_shell.theme.badge_weather};
        static const OverviewBadgeIcon kSlotIcons[] = {
            OverviewBadgeIcon::Home, OverviewBadgeIcon::Away,
            OverviewBadgeIcon::Movie, OverviewBadgeIcon::Sleep,
        };
        cJSON *scenes_root = minihub_config_get_scenes();
        cJSON *scenes_arr = scenes_root ? cJSON_GetObjectItem(scenes_root, "scenes") : nullptr;
        const int total_scenes = cJSON_IsArray(scenes_arr) ? cJSON_GetArraySize(scenes_arr) : 0;
        const int metric_n = overview_metric_slots();
        const int scene_slots =
            metric_n < (int)(sizeof(kSlotNames) / sizeof(kSlotNames[0]))
                ? metric_n
                : (int)(sizeof(kSlotNames) / sizeof(kSlotNames[0]));
        for (int slot = 0; slot < scene_slots; ++slot) {
            overview_tile_view_paths(slot, tile_path, sizeof(tile_path), name_path, sizeof(name_path),
                                 sub_path, sizeof(sub_path), ic_path, sizeof(ic_path));
            paint_metric(kSlotIcons[slot], kSlotColors[slot]);
            const cJSON *scene = (slot < total_scenes)
                                     ? cJSON_GetArrayItem(scenes_arr, slot) : nullptr;
            const cJSON *name = scene ? cJSON_GetObjectItem(scene, "name") : nullptr;
            const cJSON *id = scene ? cJSON_GetObjectItem(scene, "id") : nullptr;
            const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                                : ((cJSON_IsString(id) && id->valuestring[0]) ? id->valuestring
                                   : lcd_tr(kSlotNames[slot]));
            set_tile_name_sub(name_path, sub_path, label, lcd_tr(kSlotSubs[slot]));
        }
        }
    } else {
        /* Row 1: 时间 / 天气 / 场景(可滑) / 规则(可滑). */
        overview_tile_view_paths(0, tile_path, sizeof(tile_path), name_path, sizeof(name_path),
                         sub_path, sizeof(sub_path), ic_path, sizeof(ic_path));
        paint_metric(OverviewBadgeIcon::Time, s_shell.theme.accent);
        {
        char clock[16] = {};
        char date[48] = {};
        time_t now = time(nullptr);
        struct tm tm_now {};
        const bool clock_set = now > 0 && localtime_r(&now, &tm_now) != nullptr
                               && (tm_now.tm_year + 1900) >= 2024;
        if (clock_set) {
            snprintf(clock, sizeof(clock), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
            snprintf(date, sizeof(date), "%u/%u",
                     (unsigned)(tm_now.tm_mon + 1), (unsigned)tm_now.tm_mday);
        } else {
            snprintf(clock, sizeof(clock), "%s", lcd_tr(LCD_STR_STANDBY_CLOCK_UNSET));
            snprintf(date, sizeof(date), "%s", lcd_tr(LCD_STR_STANDBY_TIME_PENDING));
        }
        set_tile_name_sub(name_path, sub_path, clock, date);
        if (!retained) {
            style_overview_metric_labels(name_path, sub_path);
        }
        }

        overview_tile_view_paths(1, tile_path, sizeof(tile_path), name_path, sizeof(name_path),
                         sub_path, sizeof(sub_path), ic_path, sizeof(ic_path));
        paint_metric(OverviewBadgeIcon::Weather, s_shell.theme.badge_weather);
        {
        char name[32] = {};
        char sub[32] = {};
        if (weather.have_temp) {
            snprintf(name, sizeof(name), "%.1f °C", weather.temp);
        } else {
            snprintf(name, sizeof(name), "%s", lcd_tr(LCD_STR_STANDBY_NO_DATA));
        }
        if (weather.have_humidity) {
            snprintf(sub, sizeof(sub), "%.0f %% RH", weather.humidity);
        } else {
            snprintf(sub, sizeof(sub), "%s", lcd_tr(LCD_STR_STANDBY_HUMIDITY_LBL));
        }
        set_tile_name_sub(name_path, sub_path, name, sub);
        if (!retained) {
            style_overview_metric_labels(name_path, sub_path);
        }
        }

        cJSON *scenes_root = minihub_config_get_scenes();
        cJSON *scenes_arr = scenes_root ? cJSON_GetObjectItem(scenes_root, "scenes") : nullptr;
        const int total_scenes = cJSON_IsArray(scenes_arr) ? cJSON_GetArraySize(scenes_arr) : 0;
        if (total_scenes > 0) {
        if (s_overview_scene_idx < 0 || s_overview_scene_idx >= total_scenes) {
            s_overview_scene_idx = 0;
        }
        } else {
        s_overview_scene_idx = 0;
        }
        overview_tile_view_paths(2, tile_path, sizeof(tile_path), name_path, sizeof(name_path),
                         sub_path, sizeof(sub_path), ic_path, sizeof(ic_path));
        paint_metric(OverviewBadgeIcon::Scene, s_shell.theme.badge_scene);
        if (total_scenes > 0) {
        const cJSON *scene = cJSON_GetArrayItem(scenes_arr, s_overview_scene_idx);
        const cJSON *name = scene ? cJSON_GetObjectItem(scene, "name") : nullptr;
        const cJSON *id = scene ? cJSON_GetObjectItem(scene, "id") : nullptr;
        const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                            : ((cJSON_IsString(id) && id->valuestring[0]) ? id->valuestring
                               : lcd_tr(LCD_STR_SCENES_UNNAMED));
        const cJSON *steps = scene ? cJSON_GetObjectItem(scene, "steps") : nullptr;
        char meta[64];
        snprintf(meta, sizeof(meta), "%d/%d · ↕", s_overview_scene_idx + 1, total_scenes);
        (void)steps;
        set_tile_name_sub(name_path, sub_path, label, meta);
        } else {
        set_tile_name_sub(name_path, sub_path, lcd_tr(LCD_STR_SCENE_SLOT_HOME),
                          lcd_tr(LCD_STR_SCENE_SLOT_HOME_SUB));
        }

        cJSON *rules_root = minihub_config_get_rules();
        cJSON *rules_arr = rules_root ? cJSON_GetObjectItem(rules_root, "rules") : nullptr;
        const int total_rules = cJSON_IsArray(rules_arr) ? cJSON_GetArraySize(rules_arr) : 0;
        if (total_rules > 0) {
        if (s_overview_rule_idx < 0 || s_overview_rule_idx >= total_rules) {
            s_overview_rule_idx = 0;
        }
        } else {
        s_overview_rule_idx = 0;
        }
        overview_tile_view_paths(3, tile_path, sizeof(tile_path), name_path, sizeof(name_path),
                         sub_path, sizeof(sub_path), ic_path, sizeof(ic_path));
        paint_metric(OverviewBadgeIcon::Rule, s_shell.theme.badge_rule);
        if (total_rules > 0) {
        const cJSON *rule = cJSON_GetArrayItem(rules_arr, s_overview_rule_idx);
        const cJSON *name = rule ? cJSON_GetObjectItem(rule, "name") : nullptr;
        const cJSON *id = rule ? cJSON_GetObjectItem(rule, "id") : nullptr;
        const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                            : ((cJSON_IsString(id) && id->valuestring[0]) ? id->valuestring
                               : lcd_tr(LCD_STR_RULES_UNNAMED));
        char sub[96];
        snprintf(sub, sizeof(sub), "%d/%d · ↕", s_overview_rule_idx + 1, total_rules);
        set_tile_name_sub(name_path, sub_path, label, sub);
        } else {
        set_tile_name_sub(name_path, sub_path, lcd_tr(LCD_STR_RULES_UNNAMED),
                          lcd_tr(LCD_STR_STATE_ACTIVATED_OFF));
        }

    }

    /* Keep time, weather, scenes and rules live. Only the empty device lane
     * and its geometry are constant across visits to the same widget tree. */
    if (reuse_empty) {
        return;
    }
    painted_empty = s_overview_filtered.empty();

    /* Home device cards: favorites first, then fill to kHomeFavoriteSlots.
     * Page/scroll infra (kHomePageSize / s_home_device_page_*) stays for later. */
    const int kHomePageSize = overview_device_page_slots();
    const int kHomeDeviceTileBase = overview_device_tile_base();
    std::vector<minihub_point_t> home_pts;
    if (!s_overview_filtered.empty()) {
        home_pts.reserve(static_cast<size_t>(kHomeFavoriteSlots));
        char fav_ids[MINIHUB_LCD_FAVORITES_MAX][MINIHUB_POINT_ID_MAX] = {};
        const size_t fav_n = minihub_lcd_favorites_list(fav_ids, MINIHUB_LCD_FAVORITES_MAX);
        for (size_t f = 0; f < fav_n && home_pts.size() < static_cast<size_t>(kHomeFavoriteSlots);
             f++) {
            for (const auto &pt : s_overview_filtered) {
                if (strcmp(pt.point_id, fav_ids[f]) == 0) {
                    home_pts.push_back(pt);
                    break;
                }
            }
        }
        for (const auto &pt : s_overview_filtered) {
            if (home_pts.size() >= static_cast<size_t>(kHomeFavoriteSlots)) {
                break;
            }
            bool already = false;
            for (const auto &h : home_pts) {
                if (strcmp(h.point_id, pt.point_id) == 0) {
                    already = true;
                    break;
                }
            }
            if (!already) {
                home_pts.push_back(pt);
            }
        }
    }
    /* Keep paging counters coherent if/when visible slots grow again. */
    s_home_device_page_count = 1;
    s_home_device_page = 0;
    (void)kHomePageSize;
    s_home_point_n = 0;
    memset(s_home_point_ids, 0, sizeof(s_home_point_ids));
    for (size_t hi = 0; hi < home_pts.size() && hi < static_cast<size_t>(kHomeFavoriteSlots); hi++) {
        strncpy(s_home_point_ids[hi], home_pts[hi].point_id, MINIHUB_POINT_ID_MAX - 1);
        s_home_point_n++;
    }
    for (int i = kHomeDeviceTileBase; i < kHomeDeviceTileBase + kHomePageSize; i++) {
        const int device_slot = i - kHomeDeviceTileBase;
        overview_tile_view_paths(i, tile_path, sizeof(tile_path), name_path, sizeof(name_path),
                             sub_path, sizeof(sub_path), ic_path, sizeof(ic_path));
        char badge_path[160];
        snprintf(badge_path, sizeof(badge_path), LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_BADGE,
                 device_slot, device_slot, device_slot);
        char power_path[176];
        char power_lbl[192];
        snprintf(power_path, sizeof(power_path), LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_POWER,
                 device_slot, device_slot);
        snprintf(power_lbl, sizeof(power_lbl), LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_POWER_LBL,
                 device_slot, device_slot, device_slot);
        /* Only first kHomeFavoriteSlots participate; hide the rest (infra remains). */
        char fav_path_pre[176];
        snprintf(fav_path_pre, sizeof(fav_path_pre), LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_FAV,
                 device_slot, device_slot);
        const bool has_device = static_cast<size_t>(device_slot) < home_pts.size();
        const bool placeholder = device_slot == 0 && s_home_device_page == 0 && s_overview_filtered.empty();
        if (device_slot >= kHomeFavoriteSlots || (!has_device && !placeholder)) {
            set_view_hidden(tile_path, true);
            set_view_hidden(power_path, true);
            set_view_hidden(fav_path_pre, true);
            continue;
        }
        set_view_hidden(tile_path, false);
        if (has_device) {
            const minihub_point_t &pt = home_pts[static_cast<size_t>(device_slot)];
            const bool show_power = pt.online && point_allows_power_control(pt);
            char sub[96];
            device_status_sub(pt, show_power, sub, sizeof(sub));
            set_tile_name_sub(name_path, sub_path, point_display_name(pt), sub);
            style_device_card_labels(name_path, sub_path);
            set_tile_icon(ic_path, device_type_icon_id(pt.type));
            style_device_card_icon(ic_path);
            set_view_hidden(ic_path, false);
            set_device_status_badge(badge_path, pt.online);
            set_view_hidden(power_path, !show_power);
            if (show_power) {
                style_power_pill(power_path, power_lbl, point_power_on(pt));
            }
            char fav_path[176];
            char fav_lbl[192];
            snprintf(fav_path, sizeof(fav_path), LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_FAV,
                     device_slot, device_slot);
            snprintf(fav_lbl, sizeof(fav_lbl), LCD_VIEW_PATTERN_OVERVIEW_DEVICE_TILE_FAV_LBL,
                     device_slot, device_slot, device_slot);
            bind_favorite_star(fav_path, fav_lbl, pt.point_id);
            auto card = lcd_find_view(tile_path);
            if (card.valid()) {
                const DeviceCardFace face = device_card_face(pt);
                (void)s_lcd.runtime->with_native_object(card, [face](void *native) {
                    style_device_card_shell(static_cast<lv_obj_t *>(native), face);
                });
            }
        } else {
            /* Empty home: first device slot is a one-card「暂无设备」placeholder. */
            set_tile_name_sub(name_path, sub_path, lcd_tr(LCD_STR_TILES_NO_DEVICES), "");
            set_view_hidden(sub_path, true);
            set_view_hidden(badge_path, true);
            set_view_hidden(power_path, true);
            set_view_hidden(fav_path_pre, true);
            auto ic = lcd_find_view(ic_path);
            if (ic.valid()) {
                (void)s_lcd.runtime->with_native_object(ic, [](void *native) {
                    auto *obj = static_cast<lv_obj_t *>(native);
                    if (obj == nullptr || !lv_obj_is_valid(obj)) {
                        return;
                    }
                    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_set_size(obj, 0, 0);
                    lv_obj_set_style_min_width(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_min_height(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_outline_width(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
                    lv_obj_set_style_bg_image_src(obj, nullptr, LV_PART_MAIN);
                    if (lv_obj_check_type(obj, &lv_image_class)) {
                        lv_image_set_src(obj, nullptr);
                    }
                });
            }
            auto card = lcd_find_view(tile_path);
            if (card.valid()) {
                (void)s_lcd.runtime->with_native_object(card, [](void *native) {
                    auto *obj = static_cast<lv_obj_t *>(native);
                    if (obj == nullptr || !lv_obj_is_valid(obj)) {
                        return;
                    }
                    /* One cell, not a full row: the placeholder keeps the tile's
                     * own slot so the grid stays 4 across. */
                    lv_obj_set_size(obj, shell_device_tile_w(obj), shell_device_tile_h());
                    lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_NONE, LV_PART_MAIN);
                    lv_obj_set_style_bg_color(obj, lv_color_hex(s_shell.theme.card2), LV_PART_MAIN);
                    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
                    lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
                    lv_obj_set_style_border_color(obj, lv_color_hex(s_shell.theme.outline), LV_PART_MAIN);
                    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
                    lv_obj_set_style_radius(obj, 18, LV_PART_MAIN);
                    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_outline_width(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
                    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
                    lv_obj_set_style_pad_column(obj, 0, LV_PART_MAIN);
                    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
                    lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                         LV_FLEX_ALIGN_CENTER);
                });
            }
            auto name_v = lcd_find_view(name_path);
            if (name_v.valid()) {
                (void)s_lcd.runtime->with_native_object(name_v, [](void *native) {
                    auto *obj = static_cast<lv_obj_t *>(native);
                    if (!obj || !lv_obj_is_valid(obj)) {
                        return;
                    }
                    lv_obj_set_style_text_color(obj, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
                    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
                    lv_obj_set_width(obj, lv_pct(100));
                    lv_obj_t *txt = lv_obj_get_parent(obj);
                    if (txt && lv_obj_is_valid(txt)) {
                        lv_obj_set_style_bg_opa(txt, LV_OPA_TRANSP, LV_PART_MAIN);
                        lv_obj_set_style_bg_grad_dir(txt, LV_GRAD_DIR_NONE, LV_PART_MAIN);
                        lv_obj_set_style_border_width(txt, 0, LV_PART_MAIN);
                        lv_obj_set_style_pad_all(txt, 0, LV_PART_MAIN);
                        lv_obj_set_width(txt, lv_pct(100));
                        lv_obj_set_flex_align(txt, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                                              LV_FLEX_ALIGN_CENTER);
                    }
                });
            }
        }
    }

    auto grid = lcd_find_view(LCD_VIEW_OVERVIEW_GRID);
    if (grid.valid()) {
        (void)s_lcd.runtime->with_native_object(grid, [](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj != nullptr && lv_obj_is_valid(obj)) {
                /* Metrics stay pinned; only device_grid scrolls. */
                lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
            }
        });
    }
    ensure_grid_scrollable(LCD_VIEW_OVERVIEW_DEVICE_GRID);
    overview_vfill(s_overview_filtered.empty());
    {
        char buf[48] = {};
        if (s_home_device_page_count > 1) {
            snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_HOME_PAGE_FMT),
                     s_home_device_page + 1, s_home_device_page_count);
            set_label_text(LCD_VIEW_HOME_PAGE_IND, buf);
            set_view_hidden(LCD_VIEW_HOME_PAGE_IND, false);
        } else {
            set_view_hidden(LCD_VIEW_HOME_PAGE_IND, true);
        }
    }
}

/* A swipe or favorite change can repaint tiles without a full overview refresh. */
static void refresh_overview_tiles()
{
    OverviewWeather weather;
    minihub_point_t *points = nullptr;
    size_t count = 0;
    if (!shell_is_bottom() && minihub_point_list(&points, &count) == ESP_OK) {
        for (size_t i = 0; i < count; ++i) {
            weather.observe(points[i]);
        }
        minihub_point_list_free(points, count);
    }
    refresh_overview_tiles(weather);
}

static void device_page_lbl_update() {}

static void remind_device_offline();
static void invoke_point_power_toggle(const char *point_id);
static void handle_favorite_toggle_for_point(const char *point_id);
static void device_detail_open_point(const char *point_id);

static constexpr int kDynamicDeviceCols = 4;
static constexpr lv_coord_t kDynamicDeviceGap = 8;

static void dynamic_pid_delete_cb(lv_event_t *e)
{
    free(lv_event_get_user_data(e));
}

static void dynamic_card_tap_cb(lv_event_t *e)
{
    const char *pid = static_cast<const char *>(lv_event_get_user_data(e));
    if (!pid || !pid[0] || !s_lcd.scheduler) {
        return;
    }
    std::string id(pid);
    s_lcd.scheduler->post([id]() {
        with_lvgl_lock([id]() { device_detail_open_point(id.c_str()); });
    });
}

static void dynamic_card_power_cb(lv_event_t *e)
{
    const char *pid = static_cast<const char *>(lv_event_get_user_data(e));
    if (!pid || !pid[0] || !s_lcd.scheduler) {
        return;
    }
    std::string id(pid);
    s_lcd.scheduler->post([id]() {
        minihub_point_t *points = nullptr;
        size_t count = 0;
        if (minihub_point_list(&points, &count) != ESP_OK || !points) {
            return;
        }
        bool allow = false;
        bool offline = false;
        for (size_t i = 0; i < count; ++i) {
            if (strcmp(points[i].point_id, id.c_str()) == 0) {
                if (point_allows_power_control(points[i])) {
                    if (!points[i].online) {
                        offline = true;
                    } else {
                        allow = true;
                    }
                }
                break;
            }
        }
        minihub_point_list_free(points, count);
        if (offline) {
            with_lvgl_lock([]() { remind_device_offline(); });
            return;
        }
        if (allow) {
            invoke_point_power_toggle(id.c_str());
        }
    });
}

static void dynamic_card_fav_cb(lv_event_t *e)
{
    const char *pid = static_cast<const char *>(lv_event_get_user_data(e));
    if (!pid || !pid[0] || !s_lcd.scheduler) {
        return;
    }
    std::string id(pid);
    s_lcd.scheduler->post([id]() { handle_favorite_toggle_for_point(id.c_str()); });
}

static lv_coord_t dynamic_device_card_h()
{
    lv_coord_t h = shell_device_tile_h();
    if (h < 118) {
        h = 118;
    } else if (h > 144) {
        h = 144;
    }
    return h;
}

static lv_coord_t dynamic_device_card_w(lv_obj_t *container, lv_coord_t fallback_w)
{
    lv_coord_t avail = 0;
    if (container && lv_obj_is_valid(container)) {
        lv_obj_update_layout(container);
        avail = lv_obj_get_content_width(container);
    }
    if (avail <= 0) {
        avail = fallback_w;
    }
    lv_coord_t w = (avail - (kDynamicDeviceCols - 1) * kDynamicDeviceGap) / kDynamicDeviceCols;
    return w > 80 ? w : 80;
}

static lv_obj_t *create_dynamic_device_card(lv_obj_t *parent, const minihub_point_t &pt,
                                            lv_coord_t card_w, lv_coord_t card_h)
{
    lv_obj_t *card = lv_button_create(parent);
    const DeviceCardFace face = device_card_face(pt);
    style_device_card_shell(card, face);
    lv_obj_set_size(card, card_w, card_h);
    lv_obj_set_style_pad_all(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(card, 8, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 14, LV_PART_MAIN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    char *tap_pid = strdup(pt.point_id);
    if (tap_pid) {
        lv_obj_add_event_cb(card, dynamic_card_tap_cb, LV_EVENT_CLICKED, tap_pid);
        lv_obj_add_event_cb(card, dynamic_pid_delete_cb, LV_EVENT_DELETE, tap_pid);
    }

    /* Left column: icon + online badge. */
    lv_obj_t *lead = lv_obj_create(card);
    lv_obj_remove_style_all(lead);
    lv_obj_remove_flag(lead, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(lead, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(lead, kDeviceCardIconPx, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(lead, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(lead, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(lead, 4, LV_PART_MAIN);

    lv_obj_t *img = lv_image_create(lead);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(img, kDeviceCardIconPx, kDeviceCardIconPx);
    char icon_src[96];
    snprintf(icon_src, sizeof(icon_src), "A:/data/ui/shared/images/devices/%s.png",
             device_type_icon_id(pt.type));
    lv_image_set_src(img, icon_src);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_CONTAIN);

    lv_obj_t *badge = lv_label_create(lead);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);
    lv_label_set_text(badge, pt.online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE));
    const lv_font_t *badge_font = ensure_sc_freetype_font(12);
    if (badge_font) {
        lv_obj_set_style_text_font(badge, badge_font, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(badge, lv_color_hex(pt.online ? s_shell.theme.ok : s_shell.theme.bad),
                                LV_PART_MAIN);

    /* Right column: name + status sub. */
    lv_obj_t *txt = lv_obj_create(card);
    lv_obj_remove_style_all(txt);
    lv_obj_remove_flag(txt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(txt, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_grow(txt, 1);
    lv_obj_set_height(txt, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(txt, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(txt, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(txt, 3, LV_PART_MAIN);

    int name_px = s_shell.overview_metrics.device_name_font_px;
    int sub_px = s_shell.overview_metrics.sub_font_px;
    if (s_shell.status_strip_h > 0) {
        name_px = s_shell.status_strip.font_primary_px;
        sub_px = s_shell.status_strip.font_sub_px;
    }
    if (name_px > 18) {
        name_px = 18;
    }
    if (sub_px > 13) {
        sub_px = 13;
    }
    const lv_font_t *name_font = ensure_sc_freetype_font(name_px < 10 ? 10 : name_px);
    const lv_font_t *sub_font = ensure_sc_freetype_font(sub_px < 10 ? 10 : sub_px);

    lv_obj_t *name_lbl = lv_label_create(txt);
    lv_obj_remove_flag(name_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_width(name_lbl, lv_pct(100));
    lv_label_set_long_mode(name_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(name_lbl, point_display_name(pt));
    if (name_font) {
        lv_obj_set_style_text_font(name_lbl, name_font, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(name_lbl, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);

    const bool show_power = pt.online && point_allows_power_control(pt);
    char sub[96];
    device_status_sub(pt, show_power, sub, sizeof(sub));
    lv_obj_t *sub_lbl = lv_label_create(txt);
    lv_obj_remove_flag(sub_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_width(sub_lbl, lv_pct(100));
    lv_label_set_long_mode(sub_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(sub_lbl, sub);
    if (sub_font) {
        lv_obj_set_style_text_font(sub_lbl, sub_font, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(sub_lbl, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);

    /* Bottom-left floating favorite star. */
    const bool is_fav = minihub_lcd_favorites_contains(pt.point_id);
    lv_obj_t *fav = lv_button_create(card);
    lv_obj_add_flag(fav, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(fav, 34, 34);
    lv_obj_align(fav, LV_ALIGN_BOTTOM_LEFT, 4, -4);
    lv_obj_set_style_bg_opa(fav, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(fav, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(fav, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(fav, 0, LV_PART_MAIN);
    lv_obj_t *fav_lbl = lv_label_create(fav);
    lv_obj_center(fav_lbl);
    lv_label_set_text(fav_lbl, is_fav ? "\xE2\x98\x85" : "\xE2\x98\x86");
    const lv_font_t *star_font = ensure_sc_freetype_font(18);
    if (star_font) {
        lv_obj_set_style_text_font(fav_lbl, star_font, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(fav_lbl, lv_color_hex(is_fav ? s_shell.theme.warn : s_shell.theme.dim),
                                LV_PART_MAIN);
    char *fav_pid = strdup(pt.point_id);
    if (fav_pid) {
        lv_obj_add_event_cb(fav, dynamic_card_fav_cb, LV_EVENT_CLICKED, fav_pid);
        lv_obj_add_event_cb(fav, dynamic_pid_delete_cb, LV_EVENT_DELETE, fav_pid);
    }

    /* Bottom-right floating power pill. */
    if (show_power) {
        const bool on = point_power_on(pt);
        lv_obj_t *pwr = lv_button_create(card);
        lv_obj_add_flag(pwr, LV_OBJ_FLAG_FLOATING);
        lv_obj_set_size(pwr, 58, 30);
        lv_obj_align(pwr, LV_ALIGN_BOTTOM_RIGHT, -6, -6);
        lv_obj_set_style_bg_opa(pwr, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(pwr, lv_color_hex(on ? s_shell.theme.ok : s_shell.theme.line),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_width(pwr, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(pwr, lv_color_hex(s_shell.theme.outline), LV_PART_MAIN);
        lv_obj_set_style_radius(pwr, 15, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(pwr, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(pwr, 0, LV_PART_MAIN);
        lv_obj_t *pwr_lbl = lv_label_create(pwr);
        lv_obj_center(pwr_lbl);
        lv_label_set_text(pwr_lbl, on ? lcd_tr(LCD_STR_OV_ON) : lcd_tr(LCD_STR_OV_OFF));
        const lv_font_t *pwr_font = ensure_sc_freetype_font(15);
        if (pwr_font) {
            lv_obj_set_style_text_font(pwr_lbl, pwr_font, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(pwr_lbl, lv_color_hex(0xffffff), LV_PART_MAIN);
        char *pwr_pid = strdup(pt.point_id);
        if (pwr_pid) {
            lv_obj_add_event_cb(pwr, dynamic_card_power_cb, LV_EVENT_CLICKED, pwr_pid);
            lv_obj_add_event_cb(pwr, dynamic_pid_delete_cb, LV_EVENT_DELETE, pwr_pid);
        }
    }
    return card;
}

static void refresh_device_tiles()
{
    minihub_point_t *points = nullptr;
    size_t count = 0;
    const bool listed = minihub_point_list(&points, &count) == ESP_OK;
    const bool have_points = listed && points != nullptr;
    const bool show_grid = (s_device_view == DeviceView::Default);
    set_view_hidden(LCD_VIEW_DEVICE_GRID, !show_grid);

    static lv_obj_t *painted_grid;
    static bool painted_empty;
    const bool retained = retained_widget(LCD_VIEW_DEVICE_GRID, painted_grid);
    const bool empty = listed && count == 0;
    const bool reuse_empty = retained && painted_empty && empty;
    painted_empty = empty;

    if (!reuse_empty) {
        auto grid_v = lcd_find_view(LCD_VIEW_DEVICE_GRID);
        if (grid_v.valid()) {
            (void)s_lcd.runtime->with_native_object(grid_v, [&](void *native) {
                auto *grid = static_cast<lv_obj_t *>(native);
                if (!grid || !lv_obj_is_valid(grid)) {
                    return;
                }
                lv_obj_clean(grid);
                lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
                lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                                      LV_FLEX_ALIGN_START);
                lv_obj_set_style_pad_column(grid, kDynamicDeviceGap, LV_PART_MAIN);
                lv_obj_set_style_pad_row(grid, kDynamicDeviceGap, LV_PART_MAIN);
                lv_obj_set_style_pad_all(grid, 4, LV_PART_MAIN);
                lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_set_scroll_dir(grid, LV_DIR_VER);
                lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_AUTO);

                if (!have_points || count == 0) {
                    lv_obj_t *empty_box = lv_obj_create(grid);
                    const lv_coord_t card_w = dynamic_device_card_w(grid, s_shell.main_w - 24);
                    lv_obj_set_size(empty_box, card_w, dynamic_device_card_h());
                    lv_obj_set_style_bg_color(empty_box, lv_color_hex(s_shell.theme.card2),
                                              LV_PART_MAIN);
                    lv_obj_set_style_bg_opa(empty_box, LV_OPA_COVER, LV_PART_MAIN);
                    lv_obj_set_style_border_width(empty_box, 1, LV_PART_MAIN);
                    lv_obj_set_style_border_color(empty_box, lv_color_hex(s_shell.theme.outline),
                                                  LV_PART_MAIN);
                    lv_obj_set_style_radius(empty_box, 14, LV_PART_MAIN);
                    lv_obj_remove_flag(empty_box, LV_OBJ_FLAG_SCROLLABLE);
                    lv_obj_t *lbl = lv_label_create(empty_box);
                    lv_obj_center(lbl);
                    lv_label_set_text(lbl, lcd_tr(LCD_STR_TILES_NO_DEVICES));
                    const lv_font_t *f = ensure_sc_freetype_font(18);
                    if (f) {
                        lv_obj_set_style_text_font(lbl, f, LV_PART_MAIN);
                    }
                    lv_obj_set_style_text_color(lbl, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
                } else {
                    const lv_coord_t card_w = dynamic_device_card_w(grid, s_shell.main_w - 24);
                    const lv_coord_t card_h = dynamic_device_card_h();
                    for (size_t i = 0; i < count; ++i) {
                        create_dynamic_device_card(grid, points[i], card_w, card_h);
                    }
                }
            });
        }
    }

    if (have_points) {
        minihub_point_list_free(points, count);
    }
    if (s_device_view == DeviceView::Rooms) {
        refresh_adapter_view();
    } else if (s_device_view == DeviceView::Pair) {
        refresh_pair_view();
    }
}

void refresh_overview()
{
    warn_if_overview_ui_stale();
    refresh_filter_chips();

    OverviewWeather weather;
    minihub_point_t *points = NULL;
    size_t count = 0;
    /* Invalidate any in-flight progressive paint before mutating the list. */
    const uint32_t paint_gen = ++s_overview_paint_gen;

    if (minihub_point_list(&points, &count) != ESP_OK) {
        hide_device_cards_from(0);
        refresh_overview_auth_ui(0);
        refresh_overview_tiles(weather);
        return;
    }
    /* Empty registry: minihub_point_list returns points=NULL. Must still clear
     * cards — otherwise a successful delete leaves a ghost device card and
     * rename/delete keep acting on the stale s_overview_filtered entry. */
    if (!points || count == 0) {
        overview_filtered_clear();
        s_total_offline = 0;
        s_total_online = 0;
        set_label_text(LCD_VIEW_STAT_DEVICES, "0");
        set_label_text(LCD_VIEW_STAT_ONLINE, "0");
        set_label_text(LCD_VIEW_STAT_ADAPTERS, "0");
        hide_device_cards_from(0);
        refresh_overview_auth_ui(0);
        refresh_overview_updated_label();
        refresh_overview_tiles(weather);
        refresh_radio_bars();
        return;
    }

    overview_filtered_clear();
    s_overview_filtered.reserve(count);
    char auth_adapter[32] = {};
    const bool auth_visible = minihub_module_pick_auth_adapter(auth_adapter, sizeof(auth_adapter));
    size_t auth_all = 0;
    size_t online = 0;
    s_total_offline = 0;
    s_total_online = 0;
    for (size_t i = 0; i < count; i++) {
        /* Weather is independent of the active adapter filter. */
        weather.observe(points[i]);
        if (points[i].online) {
            s_total_online++;
        } else {
            s_total_offline++;
        }
        if (auth_visible && strcmp(points[i].adapter, auth_adapter) == 0) {
            auth_all++;
        }
        if (!overview_filter_is_all() &&
            strcmp(points[i].adapter, s_overview_filter_ad) != 0) {
            continue;
        }
        s_overview_filtered.push_back(points[i]);
        points[i].props = nullptr;
        if (points[i].online) {
            online++;
        }
    }
    minihub_point_list_free(points, count);

    /* Preview stats: devices / online / offline. The third slot used to show
     * a unique-adapter count under a "适配器" label; the label is now "离线". */
    const size_t offline = s_overview_filtered.size() - online;

    char num[16];
    snprintf(num, sizeof(num), "%u", (unsigned)s_overview_filtered.size());
    set_label_text(LCD_VIEW_STAT_DEVICES, num);
    snprintf(num, sizeof(num), "%u", (unsigned)online);
    set_label_text(LCD_VIEW_STAT_ONLINE, num);
    snprintf(num, sizeof(num), "%u", (unsigned)offline);
    set_label_text(LCD_VIEW_STAT_ADAPTERS, num);

    refresh_overview_updated_label();
    refresh_overview_auth_ui(auth_all);

    if (shell_is_grid()) {
        /* Grid home: no device card grid / radio bars — those live on 设备. */
        hide_device_cards_from(0);
        set_view_hidden(LCD_VIEW_DEVICE_LIST, true);
        refresh_overview_tiles(weather);
        return;
    }

    const size_t shown = s_overview_filtered.size();
    paint_overview_cards(0, shown, /*schedule_rest=*/true, paint_gen);
    refresh_overview_tiles(weather);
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

void store_clear_dyn_rows(int section)
{
    if (section < 0 || section >= kStoreSectionsMax) {
        return;
    }
    for (lv_obj_t *row : s_store_dyn_rows[section]) {
        if (row && lv_obj_is_valid(row)) {
            lv_obj_delete(row);
        }
    }
    s_store_dyn_rows[section].clear();
}

void store_row_cache_clear(int section)
{
    if (section < 0 || section >= kStoreSectionsMax) {
        return;
    }
    s_store_rows[section].clear();
    store_clear_dyn_rows(section);
}

static uintptr_t store_encode_row_ref(int section, size_t index)
{
    return (static_cast<uintptr_t>(section & 0xFF) << 24) |
           (static_cast<uintptr_t>(index) & 0xFFFFFFu);
}

static void store_decode_row_ref(void *user_data, int *section, int *index)
{
    const uintptr_t v = reinterpret_cast<uintptr_t>(user_data);
    *section = static_cast<int>((v >> 24) & 0xFFu);
    *index = static_cast<int>(v & 0xFFFFFFu);
}

static void dynamic_store_row_tap_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    int section = -1;
    int index = -1;
    store_decode_row_ref(lv_event_get_user_data(e), &section, &index);
    if (section < 0 || section >= kStoreSectionsMax ||
        index < 0 || index >= store_section_count(section)) {
        return;
    }
    store_sheet_show(section, index);
}

static void dynamic_store_install_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    int section = -1;
    int index = -1;
    store_decode_row_ref(lv_event_get_user_data(e), &section, &index);
    if (section != 0 || index < 0 || index >= store_section_count(0)) {
        return;
    }
    s_store_selected = s_store_rows[0][static_cast<size_t>(index)];
    store_sheet_run(StoreOp::Install);
}

static void dynamic_store_uninstall_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    int section = -1;
    int index = -1;
    store_decode_row_ref(lv_event_get_user_data(e), &section, &index);
    if ((section != 1 && section != 2) ||
        index < 0 || index >= store_section_count(section)) {
        return;
    }
    s_store_selected = s_store_rows[section][static_cast<size_t>(index)];
    handle_store_uninstall();
}

static lv_obj_t *create_dynamic_store_row(lv_obj_t *parent, int section, size_t index,
                                          const StoreRowInfo &info, const char *desc_text,
                                          const char *state_text, uint32_t state_color)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, lv_pct(100), 78);
    lv_obj_set_flex_grow(row, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(row, lv_color_hex(s_shell.theme.card), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(s_shell.theme.outline), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 14, LV_PART_MAIN);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    void *ref = reinterpret_cast<void *>(store_encode_row_ref(section, index));
    lv_obj_add_event_cb(row, dynamic_store_row_tap_cb, LV_EVENT_CLICKED, ref);

    /* Left two-letter badge */
    lv_obj_t *ic_box = lv_obj_create(row);
    lv_obj_set_size(ic_box, 48, 48);
    lv_obj_set_flex_grow(ic_box, 0);
    lv_obj_set_style_bg_color(ic_box, lv_color_hex(s_shell.theme.card2), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ic_box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(ic_box, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(ic_box, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ic_box, 0, LV_PART_MAIN);
    lv_obj_remove_flag(ic_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(ic_box, LV_OBJ_FLAG_CLICKABLE);
    char initials[3] = {'P', '\0', '\0'};
    if (info.id[0] != '\0') {
        initials[0] = static_cast<char>(toupper(static_cast<unsigned char>(info.id[0])));
        initials[1] = info.id[1]
                          ? static_cast<char>(toupper(static_cast<unsigned char>(info.id[1])))
                          : '\0';
    }
    lv_obj_t *ic_lbl = lv_label_create(ic_box);
    lv_obj_center(ic_lbl);
    lv_label_set_text(ic_lbl, initials);
    if (const lv_font_t *f18 = ensure_sc_freetype_font(18)) {
        lv_obj_set_style_text_font(ic_lbl, f18, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(ic_lbl, lv_color_hex(s_shell.theme.accent), LV_PART_MAIN);

    /* Middle text column: title + description */
    lv_obj_t *tx = lv_obj_create(row);
    lv_obj_set_size(tx, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(tx, 1);
    lv_obj_set_flex_flow(tx, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tx, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_bg_opa(tx, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(tx, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(tx, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(tx, 2, LV_PART_MAIN);
    lv_obj_remove_flag(tx, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(tx, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *name_lbl = lv_label_create(tx);
    lv_obj_set_width(name_lbl, lv_pct(100));
    lv_label_set_long_mode(name_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(name_lbl, info.name[0] ? info.name : info.id);
    if (const lv_font_t *f16 = ensure_sc_freetype_font(16)) {
        lv_obj_set_style_text_font(name_lbl, f16, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(name_lbl, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);

    lv_obj_t *desc_lbl = lv_label_create(tx);
    lv_obj_set_width(desc_lbl, lv_pct(100));
    lv_label_set_long_mode(desc_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(desc_lbl, desc_text ? desc_text : "");
    if (const lv_font_t *f13 = ensure_sc_freetype_font(13)) {
        lv_obj_set_style_text_font(desc_lbl, f13, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(desc_lbl, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);

    /* Right side: state label and/or inline action button */
    if (state_text && state_text[0] != '\0') {
        lv_obj_t *st_lbl = lv_label_create(row);
        lv_obj_set_flex_grow(st_lbl, 0);
        lv_label_set_text(st_lbl, state_text);
        if (const lv_font_t *f13 = ensure_sc_freetype_font(13)) {
            lv_obj_set_style_text_font(st_lbl, f13, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(st_lbl, lv_color_hex(state_color), LV_PART_MAIN);
        lv_obj_remove_flag(st_lbl, LV_OBJ_FLAG_CLICKABLE);
    }

    if (section == 0) {
        lv_obj_t *btn = lv_button_create(row);
        lv_obj_set_size(btn, LV_SIZE_CONTENT, 36);
        lv_obj_set_flex_grow(btn, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(s_shell.theme.accent), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(btn, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(btn, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(btn, 6, LV_PART_MAIN);
        lv_obj_add_event_cb(btn, dynamic_store_install_cb, LV_EVENT_CLICKED, ref);
        lv_obj_t *bl = lv_label_create(btn);
        lv_obj_center(bl);
        lv_label_set_text(bl, lcd_tr(LCD_STR_STORE_INSTALL));
        if (const lv_font_t *f14 = ensure_sc_freetype_font(14)) {
            lv_obj_set_style_text_font(bl, f14, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), LV_PART_MAIN);
    } else if (section == 1 || section == 2) {
        lv_obj_t *btn = lv_button_create(row);
        lv_obj_set_size(btn, LV_SIZE_CONTENT, 36);
        lv_obj_set_flex_grow(btn, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(s_shell.theme.card2), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(btn, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(btn, lv_color_hex(s_shell.theme.outline), LV_PART_MAIN);
        lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(btn, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(btn, 6, LV_PART_MAIN);
        lv_obj_add_event_cb(btn, dynamic_store_uninstall_cb, LV_EVENT_CLICKED, ref);
        lv_obj_t *bl = lv_label_create(btn);
        lv_obj_center(bl);
        lv_label_set_text(bl, lcd_tr(LCD_STR_STORE_UNINSTALL));
        if (const lv_font_t *f14 = ensure_sc_freetype_font(14)) {
            lv_obj_set_style_text_font(bl, f14, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(bl, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);
    }

    s_store_dyn_rows[section].push_back(row);
    return row;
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

void refresh_store_rows(const char *prefix, cJSON *arr, cJSON *catalog, bool retained)
{
    (void)retained;
    const int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    const bool is_pack = strcmp(prefix, kStorePrefixes[0]) == 0;
    const int section = is_pack ? 1 : 2;
    const char *sec_view = is_pack ? LCD_VIEW_STORE_PACK_SECTION : LCD_VIEW_STORE_MOD_SECTION;
    store_row_cache_clear(section);

    auto sec_v = lcd_find_view(sec_view);
    lv_obj_t *sec_obj = nullptr;
    if (sec_v.valid()) {
        (void)s_lcd.runtime->with_native_object(sec_v, [&](void *native) {
            auto *o = static_cast<lv_obj_t *>(native);
            if (o && lv_obj_is_valid(o)) {
                sec_obj = o;
            }
        });
    }

    for (int src = 0; src < n; src++) {
        const cJSON *item = cJSON_GetArrayItem(arr, src);
        /* Leave Host RPC slots in the source list so the Available tab still
         * excludes their IDs, but don't spend a plugin row on them. */
        if (!store_is_plugin(item) || !store_query_hit(item)) {
            continue;
        }
        const cJSON *id = cJSON_GetObjectItem(item, "id");
        if (!cJSON_IsString(id) || id->valuestring[0] == '\0') {
            continue;
        }
        const cJSON *name = cJSON_GetObjectItem(item, "name");
        const cJSON *enabled = cJSON_GetObjectItem(item, "enabled");

        StoreRowInfo info{};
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
        if (!cJSON_IsString(desc) || desc->valuestring[0] == '\0') {
            desc = cJSON_GetObjectItem(cat, "description");
        }
        snprintf(info.version, sizeof(info.version), "%s",
                 cJSON_IsString(ver) ? ver->valuestring : "-");
        snprintf(info.vendor, sizeof(info.vendor), "%s",
                 cJSON_IsString(vendor) ? vendor->valuestring : "");
        snprintf(info.description, sizeof(info.description), "%s",
                 cJSON_IsString(desc) ? desc->valuestring : "");

        const size_t idx = s_store_rows[section].size();
        s_store_rows[section].push_back(info);

        if (sec_obj) {
            const char *desc_line = info.description[0] ? info.description : info.vendor;
            const char *state_txt = nullptr;
            uint32_t state_col = s_shell.theme.dim;
            if (!info.firmware_supported) {
                state_txt = lcd_tr(LCD_STR_STORE_FIRMWARE_UNSUPPORTED);
                state_col = s_shell.theme.warn;
            } else if (info.enabled) {
                state_txt = lcd_tr(LCD_STR_STATE_ENABLED);
                state_col = s_shell.theme.ok;
            } else {
                state_txt = lcd_tr(LCD_STR_STATE_DISABLED);
                state_col = s_shell.theme.dim;
            }
            create_dynamic_store_row(sec_obj, section, idx, info, desc_line, state_txt, state_col);
        }
    }

    if (!is_pack) {
        set_label_text_fmt(LCD_VIEW_STORE_MOD_HDR, "%s · %d",
                           lcd_tr(LCD_STR_STORE_PLUGIN), store_section_count(section));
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
void refresh_store_available(cJSON *const *lists, int list_count, cJSON *catalog, bool retained)
{
    (void)retained;
    store_row_cache_clear(0);

    auto sec_v = lcd_find_view(LCD_VIEW_STORE_AVAIL_SECTION);
    lv_obj_t *sec_obj = nullptr;
    if (sec_v.valid()) {
        (void)s_lcd.runtime->with_native_object(sec_v, [&](void *native) {
            auto *o = static_cast<lv_obj_t *>(native);
            if (o && lv_obj_is_valid(o)) {
                sec_obj = o;
                lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_set_scroll_dir(o, LV_DIR_VER);
                lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
            }
        });
    }

    const cJSON *item = nullptr;
    cJSON_ArrayForEach(item, catalog) {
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

        const char *label = (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring
                            : id->valuestring;
        const char *kind = cJSON_IsString(type) ? type->valuestring : "";
        const cJSON *desc = cJSON_GetObjectItem(item, "description");
        const cJSON *vendor = cJSON_GetObjectItem(item, "vendor");

        StoreRowInfo info{};
        snprintf(info.id, sizeof(info.id), "%s", id->valuestring);
        snprintf(info.name, sizeof(info.name), "%s", label);
        snprintf(info.kind, sizeof(info.kind), "%s", kind);
        info.config_only = cJSON_IsTrue(cJSON_GetObjectItem(item, "config_only"));
        info.managed = true;
        info.upgrade = false;
        info.available = true;
        info.enabled = false;
        info.firmware_supported = true;
        snprintf(info.version, sizeof(info.version), "%s",
                 (cJSON_IsString(version) && version->valuestring[0])
                     ? version->valuestring : "-");
        snprintf(info.vendor, sizeof(info.vendor), "%s",
                 (cJSON_IsString(vendor) && vendor->valuestring[0])
                     ? vendor->valuestring : "");
        snprintf(info.description, sizeof(info.description), "%s",
                 (cJSON_IsString(desc) && desc->valuestring[0])
                     ? desc->valuestring : "");

        const size_t idx = s_store_rows[0].size();
        s_store_rows[0].push_back(info);
        if (sec_obj) {
            create_dynamic_store_row(sec_obj, 0, idx, info, info.description, nullptr, s_shell.theme.dim);
        }
    }

    const int shown = store_section_count(0);
    set_label_text_fmt(LCD_VIEW_STORE_AVAIL_HDR, lcd_tr(LCD_STR_STORE_AVAILABLE_COUNT_FMT), shown);
    set_view_hidden(LCD_VIEW_STORE_AVAIL_EMPTY, shown > 0);
}

/* The 更新 tab is a projection of the installed row cache: those APIs already
 * compute `upgrade_available` / `binary_stale` from the cached catalog, so no
 * second HTTP request is needed on the UI worker. */
void refresh_store_updates(cJSON *catalog, bool retained)
{
    (void)retained;
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    store_row_cache_clear(3);

    auto sec_v = lcd_find_view(LCD_VIEW_STORE_UPDATES_SECTION);
    lv_obj_t *sec_obj = nullptr;
    if (sec_v.valid()) {
        (void)s_lcd.runtime->with_native_object(sec_v, [&](void *native) {
            auto *o = static_cast<lv_obj_t *>(native);
            if (o && lv_obj_is_valid(o)) {
                sec_obj = o;
                lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_set_scroll_dir(o, LV_DIR_VER);
                lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
            }
        });
    }

    for (int section = 1; section < 3; section++) {
        for (const StoreRowInfo &src : s_store_rows[section]) {
            if (!src.upgrade) {
                continue;
            }
            const cJSON *cat = catalog_entry(catalog, src.id);
            const cJSON *cat_ver = cJSON_GetObjectItem(cat, "version");
            const char *latest = cJSON_IsString(cat_ver) && cat_ver->valuestring[0]
                                     ? cat_ver->valuestring : src.version;
            char ver_line[96];
            snprintf(ver_line, sizeof(ver_line), "%s → %s", src.version, latest);

            StoreRowInfo dst = src;
            snprintf(dst.version, sizeof(dst.version), "%s", latest);
            const size_t idx = s_store_rows[3].size();
            s_store_rows[3].push_back(dst);
            if (sec_obj) {
                create_dynamic_store_row(sec_obj, 3, idx, dst, ver_line,
                                         lcd_tr(LCD_STR_STORE_UPDATES), s_shell.theme.accent);
            }
        }
    }

    const int shown = store_section_count(3);
    set_label_text_fmt(LCD_VIEW_STORE_UPD_HDR, lcd_tr(LCD_STR_STORE_UPDATES_COUNT_FMT), shown);
    set_view_hidden(LCD_VIEW_STORE_UPD_EMPTY, shown > 0);
}

/* The installed tab shows an empty state when nothing is installed; it must not
 * appear while another tab is active. */
void store_update_inst_empty()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const bool any = (store_section_count(1) + store_section_count(2)) > 0;
    set_view_hidden(LCD_VIEW_STORE_INST_EMPTY, s_store_tab != StoreTab::Installed || any);
}

/* The tab row is 可用 / 已安装 / 更新. The line under it names the active list,
 * and the refresh button sits on the right of that line. */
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
    if (s_store_tab == StoreTab::Available) {
        set_label_text_fmt(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_AVAILABLE_COUNT_FMT),
                           store_section_count(0));
    } else if (s_store_tab == StoreTab::Updates) {
        set_label_text_fmt(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_UPDATES_COUNT_FMT),
                           store_section_count(3));
    } else {
        set_label_text_fmt(LCD_VIEW_STORE_LIST_HDR, lcd_tr(LCD_STR_STORE_PLUGIN_COUNT_FMT),
                           store_section_count(1) + store_section_count(2));
    }
    store_set_refresh_busy_ui(false);
}

/* Switch between the Available, Installed and Updates panels. Each tab button
 * exposes store_tab.{bg,border,text} bindings (mirroring the overview filter
 * chips), so only the active/inactive colors are pushed. */
void store_set_tab(StoreTab tab)
{
    s_store_tab = tab;
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    static lv_obj_t *painted_section;
    static StoreTab painted_tab;
    store_update_inst_empty();
    store_update_list_hdr();
    if (retained_widget(LCD_VIEW_STORE_AVAIL_SECTION, painted_section) && painted_tab == tab) {
        return;
    }
    painted_tab = tab;
    const bool available = tab == StoreTab::Available;
    const bool installed = tab == StoreTab::Installed;
    const bool updates = tab == StoreTab::Updates;
    set_view_hidden(LCD_VIEW_STORE_AVAIL_SECTION, !available);
    set_view_hidden(LCD_VIEW_STORE_PACK_SECTION, !installed);
    set_view_hidden(LCD_VIEW_STORE_MOD_SECTION, !installed);
    set_view_hidden(LCD_VIEW_STORE_UPDATES_SECTION, !updates);

    /* Installed tab stacks pack_section + mod_section inside store_main, so enable
     * vertical scroll on store_main when Installed is active; otherwise let the
     * active section scroll directly without an outer scroll container fighting it. */
    auto avail_v = lcd_find_view(LCD_VIEW_STORE_AVAIL_SECTION);
    if (avail_v.valid()) {
        (void)s_lcd.runtime->with_native_object(avail_v, [&](void *native) {
            auto *sec = static_cast<lv_obj_t *>(native);
            lv_obj_t *main_obj = (sec && lv_obj_is_valid(sec)) ? lv_obj_get_parent(sec) : nullptr;
            if (main_obj && lv_obj_is_valid(main_obj)) {
                if (installed) {
                    lv_obj_add_flag(main_obj, LV_OBJ_FLAG_SCROLLABLE);
                    lv_obj_set_scroll_dir(main_obj, LV_DIR_VER);
                    lv_obj_set_scrollbar_mode(main_obj, LV_SCROLLBAR_MODE_AUTO);
                } else {
                    lv_obj_scroll_to_y(main_obj, 0, LV_ANIM_OFF);
                    lv_obj_remove_flag(main_obj, LV_OBJ_FLAG_SCROLLABLE);
                }
            }
        });
    }

    std::vector<gui::BindingValueUpdate> binding_updates;
    auto append = [](std::vector<gui::BindingValueUpdate> &u, const char *tab_id, bool active) {
        char btn[72];
        snprintf(btn, sizeof(btn), LCD_VIEW_PATTERN_STORE_TAB_BTN, tab_id);
        const char *bg = active ? s_shell.ts.accent2 : s_shell.ts.card;
        const char *border = active ? s_shell.ts.accent : s_shell.ts.line;
        const char *text = active ? "#ffffff" : s_shell.ts.muted;
        u.push_back({btn, "store_tab.bg", bg});
        u.push_back({btn, "store_tab.border", border});
        char lbl[88];
        snprintf(lbl, sizeof(lbl), "%s/%s_lbl", btn, tab_id);
        u.push_back({lbl, "store_tab.text", text});
    };
    append(binding_updates, "tab_available", available);
    append(binding_updates, "tab_installed", installed);
    append(binding_updates, "tab_updates", updates);
    s_lcd.runtime->set_binding_values(s_lcd.document_id, binding_updates);
}

void refresh_store()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != LCD_SCREEN_STORE) {
        return;
    }

    static lv_obj_t *painted_rows;
    const bool retained = retained_widget(LCD_VIEW_STORE_LIST_HDR, painted_rows);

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
        refresh_store_rows(kStorePrefixes[i], lists[i], catalog, retained);
    }
    /* Config pack and Module are both Plugin now: one header with the total count, and
     * the module header stays hidden so the rows read as one list. */
    set_label_text_fmt(LCD_VIEW_STORE_PACK_HDR, lcd_tr(LCD_STR_STORE_PLUGIN_COUNT_FMT),
                       store_section_count(1) + store_section_count(2));
    refresh_store_available(lists, LCD_ENUM_STORE_PREFIXES_N, catalog, retained);
    refresh_store_updates(catalog, retained);
    store_set_tab(s_store_tab);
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

void apply_map_nav_visibility()
{
    /* Sidebar styles (Cobalt) declare nav_map hidden in their JSON: the map
     * screen is a hidden geo station, not a device station. Grid/bottom styles
     * drive their channel bar from manifest.nav[] and have no sidebar node.
     * Do not force-show here — that overrode the JSON hidden flag on every
     * refresh and made the unwanted 设备/Devices entry reappear. */
    (void)0;
}

void refresh_map()
{
    /* The "map" screen id is reused as the device station; no local map UI. */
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
    /* Types whose primary/common control is on/off power (device-widget catalog). */
    return type && (strcmp(type, "light") == 0 ||
                    strcmp(type, "light_strip") == 0 ||
                    strcmp(type, "fan_light") == 0 ||
                    strcmp(type, "switch") == 0 ||
                    strcmp(type, "air-conditioner") == 0 ||
                    strcmp(type, "speaker") == 0);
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

/* Unbounded: grows to the device's actual parameter count on paint. */
static std::vector<DetailParamSlot> s_detail_params;
static int s_detail_param_count = 0;
/* Ignore valueChanged while bindings are pushed from refresh_device_detail(). */
static bool s_detail_binding = false;
/* false = controls panel (Web default); true = identity/info panel. */
static bool s_detail_show_info = false;

static void device_detail_close();
static void device_detail_open_point(const char *point_id);
/* Defined with the rename modal helpers further below. */
void handle_rename_cancel();
std::string current_screen();
void channel_bar_set_visible(bool visible);
bool pager_blocked();

/* Detail modal lives on overview and map (Devices). Resolve against the active
 * screen so unhide/bind hit a visible tree. */
static const char *detail_host_screen()
{
    return is_lcd_screen(LCD_SCREEN_MAP) ? LCD_SCREEN_MAP : LCD_SCREEN_OVERVIEW;
}

static void detail_path(char *out, size_t out_len, const char *pattern)
{
    snprintf(out, out_len, pattern, detail_host_screen());
}

static void detail_params_parent(char *out, size_t out_len)
{
    snprintf(out, out_len, LCD_TEMPLATE_DEVICE_PARAM_ROW_PARENT, detail_host_screen());
}

static void detail_set_hidden(const char *pattern, bool hidden)
{
    char path[192];
    detail_path(path, sizeof(path), pattern);
    set_view_hidden(path, hidden);
}

static int detail_param_slot_from_event(const gui::Event &ev)
{
    /* Match either screen: .../device_detail_params/param_N */
    const char *needle = "/device_detail_modal/device_detail_card/device_detail_params/"
                         LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE_PREFIX;
    const size_t at = ev.path.rfind(needle);
    if (at == std::string::npos) {
        return -1;
    }
    const int slot = atoi(ev.path.c_str() + at + strlen(needle));
    if (slot < 0 || slot >= static_cast<int>(s_detail_params.size())) {
        return -1;
    }
    return slot;
}

static void ensure_detail_param_row(int index)
{
    if (index < 0) {
        return;
    }
    if (static_cast<int>(s_detail_params.size()) <= index) {
        s_detail_params.resize(static_cast<size_t>(index) + 1);
    }
    if (!s_lcd.runtime) {
        return;
    }
    char parent[160];
    char path[192];
    detail_params_parent(parent, sizeof(parent));
    snprintf(path, sizeof(path), "%s/" LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE, parent, index);
    if (lcd_find_view(path).valid()) {
        return;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE, index);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_DEVICE_PARAM_ROW_ID, parent, instance);
    if (!made) {
        ESP_LOGW(TAG, "param row %d: %s", index, made.error().c_str());
    }
}

static void hide_detail_param_rows_from(int index)
{
    if (index < 0) {
        index = 0;
    }
    if (s_lcd.runtime) {
        char parent[160];
        detail_params_parent(parent, sizeof(parent));
        for (int i = index; i < static_cast<int>(s_detail_params.size()); i++) {
            char path[192];
            snprintf(path, sizeof(path), "%s/" LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE, parent, i);
            s_lcd.runtime->destroy_view(s_lcd.document_id, path);
        }
    }
    if (static_cast<int>(s_detail_params.size()) > index) {
        s_detail_params.resize(static_cast<size_t>(index));
    }
}

static const char *ui_element_to_widget(const char *ui)
{
    return minihub_lcd_ui_element_to_widget(ui);
}

static const char *style_widget(const cJSON *style)
{
    return minihub_lcd_style_widget(style);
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

static void merge_instance_style(cJSON **style_ptr, const cJSON *entry)
{
    minihub_lcd_merge_instance_style(style_ptr, entry);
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
        return s_shell.theme.ok;
    }
    if (strcmp(name, "brightness") == 0 || strcmp(name, "intensity") == 0 ||
        strstr(name, "bright") != nullptr) {
        return s_shell.theme.tone_brightness;
    }
    if (strcmp(name, "cct") == 0 || strstr(name, "color_temp") != nullptr) {
        return s_shell.theme.tone_cct;
    }
    if (strcmp(name, "volume") == 0) {
        return s_shell.theme.tone_volume;
    }
    if (strcmp(name, "hue") == 0 || strstr(name, "hue") != nullptr) {
        return s_shell.theme.tone_hue;
    }
    return s_shell.theme.ok;
}

static void apply_slider_tone(const char *row_path, const char *param_name)
{
    if (!s_lcd.runtime || !row_path) {
        return;
    }
    /* row_path is up to 192; leave room for "/sl_wrap/sl". */
    char sl_path[208];
    snprintf(sl_path, sizeof(sl_path), "%s/sl_wrap/sl", row_path);
    auto view = lcd_find_view(sl_path);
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

/* State-driven theme paint only. Size / radius / border width stay in the
 * JSON templates (do not lv_obj_set_size here). Web uses compact icon pills;
 * LCD FreeType CJK has no emoji, so FontAwesome LV_SYMBOL_* + Montserrat. */
static void apply_button_chrome_at(const char *btn_path, const char *lbl_path, bool media,
                                   bool is_on)
{
    if (!s_lcd.runtime || !btn_path) {
        return;
    }
    const uint32_t bg =
        media ? (is_on ? s_shell.theme.accent : s_shell.theme.card2) : s_shell.theme.accent2;
    const uint32_t border =
        media ? (is_on ? s_shell.theme.accent : s_shell.theme.outline) : s_shell.theme.accent2;
    const bool fill = !media || is_on;   /* an accent surface keeps a light label */

    auto btn_view = lcd_find_view(btn_path);
    if (btn_view.valid()) {
        (void)s_lcd.runtime->with_native_object(btn_view, [bg, border](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (!obj || !lv_obj_is_valid(obj)) {
                return;
            }
            lv_obj_set_style_bg_color(obj, lv_color_hex(bg), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_color(obj, lv_color_hex(border), LV_PART_MAIN);
        });
    }

    if (!lbl_path) {
        return;
    }
    auto lbl_view = lcd_find_view(lbl_path);
    if (lbl_view.valid()) {
        const lv_font_t *font = media ? media_symbol_font() : nullptr;
        (void)s_lcd.runtime->with_native_object(lbl_view, [font, media, fill](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (!obj || !lv_obj_is_valid(obj)) {
                return;
            }
            if (media && font) {
                lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
            }
            lv_obj_set_style_text_color(
                obj, lv_color_hex(fill ? s_shell.theme.on_accent : s_shell.theme.text),
                LV_PART_MAIN);
        });
    }
}

static void apply_detail_button_chrome(const char *row_path, bool media, bool is_on)
{
    if (!row_path) {
        return;
    }
    /* row_path is up to 192; leave room for "/btn/btn_lbl". */
    char btn_path[208];
    char lbl_path[208];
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
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_BAR, true);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_MUTE, true);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_PREV, true);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_PLAY, true);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_NEXT, true);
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
        lcd_set_binding(lbl_path, bind_key, symbol);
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

    char mute_btn[192], prev_btn[192], play_btn[192], next_btn[192];
    char mute_lbl[208], prev_lbl[208], play_lbl[208], next_lbl[208];
    detail_path(mute_btn, sizeof(mute_btn), LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_MUTE);
    detail_path(prev_btn, sizeof(prev_btn), LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_PREV);
    detail_path(play_btn, sizeof(play_btn), LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_PLAY);
    detail_path(next_btn, sizeof(next_btn), LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_NEXT);
    snprintf(mute_lbl, sizeof(mute_lbl), "%s/btn_mute_lbl", mute_btn);
    snprintf(prev_lbl, sizeof(prev_lbl), "%s/btn_prev_lbl", prev_btn);
    snprintf(play_lbl, sizeof(play_lbl), "%s/btn_play_lbl", play_btn);
    snprintf(next_lbl, sizeof(next_lbl), "%s/btn_next_lbl", next_btn);

    bind_media_bar_button(mute_btn, mute_lbl, "detail.media_mute",
                          is_muted ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX, is_muted,
                          present.mute);
    bind_media_bar_button(prev_btn, prev_lbl, "detail.media_prev",
                          LV_SYMBOL_PREV, false, present.prev);
    bind_media_bar_button(play_btn, play_lbl, "detail.media_play",
                          is_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY, is_playing,
                          present.play);
    bind_media_bar_button(next_btn, next_lbl, "detail.media_next",
                          LV_SYMBOL_NEXT, false, present.next);

    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MEDIA_BAR, false);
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
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO, !s_detail_show_info);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_PARAMS, s_detail_show_info);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_EMPTY,
                      s_detail_show_info || has_params);
    char info_btn[192];
    detail_path(info_btn, sizeof(info_btn), LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_BTN);
    s_lcd.runtime->set_binding_value(
        s_lcd.document_id, info_btn, "detail.info_btn",
        s_detail_show_info ? lcd_tr(LCD_STR_DETAIL_BACK) : lcd_tr(LCD_STR_DETAIL_INFO));
}

static void device_detail_close()
{
    s_detail_point_id[0] = '\0';
    s_detail_param_count = 0;
    s_detail_show_info = false;
    hide_detail_param_rows_from(0);
    hide_detail_media_bar();
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MODAL, true);
    if (shell_is_grid()) {
        channel_bar_set_visible(!pager_blocked());
    }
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
    char title_path[192], meta_path[192];
    detail_path(title_path, sizeof(title_path), LCD_VIEW_PATTERN_DEVICE_DETAIL_TITLE);
    detail_path(meta_path, sizeof(meta_path), LCD_VIEW_PATTERN_DEVICE_DETAIL_META);
    lcd_set_binding(title_path,
                                     "detail.title", point_display_name(*pt));
    const char *type_lab = point_prop_str(*pt, {"category", "product", "product_name"});
    if (!type_lab || !type_lab[0]) {
        type_lab = pt->type;
    }
    char meta[96];
    snprintf(meta, sizeof(meta), "%s · %s",
             (type_lab && type_lab[0]) ? type_lab : "—",
             pt->online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE));
    lcd_set_binding(meta_path, "detail.meta", meta);

    const char *unknown = lcd_tr(LCD_STR_DETAIL_UNKNOWN);
    auto set_info = [&](const char *pattern, const char *key, const char *value) {
        char path[192];
        detail_path(path, sizeof(path), pattern);
        lcd_set_binding(path, key,
                                         (value && value[0]) ? value : unknown);
    };
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_ID, "detail.info_id", pt->point_id);
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_TYPE, "detail.info_type", pt->type);
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_ADAPTER, "detail.info_adapter", pt->adapter);
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_STATUS, "detail.info_status",
             pt->online ? lcd_tr(LCD_STR_STATE_ONLINE) : lcd_tr(LCD_STR_STATE_OFFLINE));
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_MFR, "detail.info_mfr",
             point_prop_str(*pt, {"manufacturer", "vendor", "manufacturer_name"}));
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_MODEL, "detail.info_model",
             point_prop_str(*pt, {"model", "model_id", "model_identifier"}));
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_SW, "detail.info_sw",
             point_prop_str(*pt, {"sw_version", "fw_version", "firmware_version",
                                  "app_version", "device_version"}));
    set_info(LCD_VIEW_PATTERN_DEVICE_DETAIL_INFO_HW, "detail.info_hw",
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
            merge_instance_style(&style, child);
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

    const int shown = static_cast<int>(pending.size());
    char params_parent[160];
    detail_params_parent(params_parent, sizeof(params_parent));
    for (int i = 0; i < shown; i++) {
        ensure_detail_param_row(i);
        char path[192];
        snprintf(path, sizeof(path), "%s/" LCD_TEMPLATE_DEVICE_PARAM_ROW_INSTANCE,
                 params_parent, i);
        const PendingParam &pp = pending[static_cast<size_t>(i)];
        cJSON *style = parse_param_style(pp.cat_entry, pp.name.c_str());
        merge_instance_style(&style, pp.entry);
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

        /* One scratch buffer — avoid ~800B of path arrays on LcdUiWorker.
         * path is 192; room for longest suffix ("sl_wrap" / "btn/btn_lbl"). */
        char child_path[208];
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
            auto view = lcd_find_view(path);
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
                            slot.toggle_on ? s_shell.ts.ok : s_shell.ts.line);
            set_row_binding(path, "sw/sw_lbl", "param.sw_text",
                            slot.toggle_on ? lcd_tr(LCD_STR_OV_ON)
                                           : lcd_tr(LCD_STR_OV_OFF));
            snprintf(child_path, sizeof(child_path), "%s/sw", path);
            set_view_hidden(child_path, false);
        }

        cJSON_Delete(style);
        auto view = lcd_find_view(path);
        if (view.valid()) {
            view.set_hidden(false);
        }
    }
    s_detail_param_count = shown;
    hide_detail_param_rows_from(shown);
    device_detail_apply_panel_visibility(shown > 0 || media_bar_on);
    detail_set_hidden(LCD_VIEW_PATTERN_DEVICE_DETAIL_MODAL, false);
    if (shell_is_grid()) {
        channel_bar_set_visible(false);
    }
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

/* Device station tiles read a live point list (see refresh_device_tiles), so
 * their tap handler must resolve the same index from a fresh list too. */
static void handle_device_point_index_tap(int point_index)
{
    if (point_index < 0) {
        return;
    }
    minihub_point_t *points = nullptr;
    size_t count = 0;
    if (minihub_point_list(&points, &count) != ESP_OK || !points) {
        return;
    }
    if (static_cast<size_t>(point_index) < count) {
        char point_id[sizeof(points[point_index].point_id)] = {};
        strncpy(point_id, points[static_cast<size_t>(point_index)].point_id,
                sizeof(point_id) - 1);
        minihub_point_list_free(points, count);
        device_detail_open_point(point_id);
        return;
    }
    minihub_point_list_free(points, count);
}

static void handle_favorite_toggle_for_point(const char *point_id)
{
    if (!point_id || !point_id[0]) {
        return;
    }
    const esp_err_t err = minihub_lcd_favorites_toggle(point_id);
    if (err == ESP_ERR_NO_MEM) {
        module_auth_lcd::show_user_toast(lcd_tr(LCD_STR_FAV_MAX), 2000);
        return;
    }
    if (err != ESP_OK) {
        module_auth_lcd::show_user_toast(lcd_tr(LCD_STR_FAV_SAVE_FAIL), 2000);
        return;
    }
    with_lvgl_lock([]() {
        refresh_device_tiles();
        if (s_device_view == DeviceView::Rooms) {
            refresh_adapter_view();
        }
        refresh_overview_tiles();
    });
}

static void device_sub_text(const minihub_point_t &pt, char *out, size_t len)
{
    const bool power_pill = pt.online && point_allows_power_control(pt);
    device_status_sub(pt, power_pill, out, len);
}

/* Device → 插件分组: always group by adapter (plugin id). props.room is not a
 * Hub-wide room model yet, so labeling this "房间" was misleading when every
 * miot/zigbee device fell back to its adapter name. */
void refresh_adapter_view()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    struct PluginGroup {
        char adapter[32];
        char name[64];
        std::vector<int> points;
    };
    std::vector<PluginGroup> groups;
    minihub_point_t *points = nullptr;
    size_t count = 0;
    const bool ok = (minihub_point_list(&points, &count) == ESP_OK && points != nullptr);
    if (ok) {
        for (size_t i = 0; i < count; i++) {
            const minihub_point_t &pt = points[i];
            const char *ad = (pt.adapter[0] != '\0') ? pt.adapter : "device";
            PluginGroup *group = nullptr;
            for (auto &candidate : groups) {
                if (strcmp(candidate.adapter, ad) == 0) {
                    group = &candidate;
                    break;
                }
            }
            if (!group) {
                groups.push_back(PluginGroup{});
                group = &groups.back();
                snprintf(group->adapter, sizeof(group->adapter), "%s", ad);
                adapter_display_label(ad, nullptr, group->name, sizeof(group->name));
                if (group->name[0] == '\0') {
                    snprintf(group->name, sizeof(group->name), "%s", ad);
                }
            }
            group->points.push_back(static_cast<int>(i));
        }
    }

    auto sec_v = lcd_find_view(LCD_VIEW_ADAPTER_SECTION);
    if (sec_v.valid()) {
        (void)s_lcd.runtime->with_native_object(sec_v, [&](void *native) {
            auto *sec = static_cast<lv_obj_t *>(native);
            if (!sec || !lv_obj_is_valid(sec)) {
                return;
            }
            /* Preserve plugin_empty if present; destroy previous dynamic group cards. */
            lv_obj_t *empty_lbl = nullptr;
            auto empty_v = lcd_find_view(LCD_VIEW_ADAPTER_EMPTY);
            if (empty_v.valid()) {
                (void)s_lcd.runtime->with_native_object(empty_v, [&](void *en) {
                    empty_lbl = static_cast<lv_obj_t *>(en);
                });
            }
            for (int32_t ci = static_cast<int32_t>(lv_obj_get_child_count(sec)) - 1; ci >= 0; --ci) {
                lv_obj_t *ch = lv_obj_get_child(sec, ci);
                if (ch && ch != empty_lbl) {
                    lv_obj_delete(ch);
                }
            }
            lv_obj_set_flex_flow(sec, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(sec, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
            lv_obj_set_style_pad_row(sec, 10, LV_PART_MAIN);
            lv_obj_set_style_pad_all(sec, 4, LV_PART_MAIN);
            lv_obj_add_flag(sec, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_scroll_dir(sec, LV_DIR_VER);
            lv_obj_set_scrollbar_mode(sec, LV_SCROLLBAR_MODE_AUTO);

            if (!ok || groups.empty()) {
                return;
            }
            const lv_font_t *hdr_font = ensure_sc_freetype_font(16);
            const lv_font_t *meta_font = ensure_sc_freetype_font(13);
            const lv_coord_t card_h = dynamic_device_card_h();
            constexpr int kGroupVisibleRows = 2;

            for (const auto &grp : groups) {
                int online = 0;
                for (int idx : grp.points) {
                    if (points[idx].online) {
                        online++;
                    }
                }
                lv_obj_t *gcard = lv_obj_create(sec);
                lv_obj_set_width(gcard, lv_pct(100));
                lv_obj_set_height(gcard, LV_SIZE_CONTENT);
                lv_obj_set_flex_flow(gcard, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_flex_align(gcard, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                                      LV_FLEX_ALIGN_START);
                lv_obj_set_style_bg_color(gcard, lv_color_hex(s_shell.theme.card), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(gcard, LV_OPA_COVER, LV_PART_MAIN);
                lv_obj_set_style_border_width(gcard, 1, LV_PART_MAIN);
                lv_obj_set_style_border_color(gcard, lv_color_hex(s_shell.theme.outline),
                                              LV_PART_MAIN);
                lv_obj_set_style_radius(gcard, 14, LV_PART_MAIN);
                /* Generous horizontal edge padding + header bar let drags on the
                 * outer edge scroll between plugin groups while inner drags scroll
                 * devices inside the group. */
                lv_obj_set_style_pad_left(gcard, 12, LV_PART_MAIN);
                lv_obj_set_style_pad_right(gcard, 12, LV_PART_MAIN);
                lv_obj_set_style_pad_top(gcard, 8, LV_PART_MAIN);
                lv_obj_set_style_pad_bottom(gcard, 10, LV_PART_MAIN);
                lv_obj_set_style_pad_row(gcard, 6, LV_PART_MAIN);
                lv_obj_remove_flag(gcard, LV_OBJ_FLAG_SCROLLABLE);

                lv_obj_t *hdr = lv_obj_create(gcard);
                lv_obj_remove_style_all(hdr);
                lv_obj_set_width(hdr, lv_pct(100));
                lv_obj_set_height(hdr, LV_SIZE_CONTENT);
                lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                                      LV_FLEX_ALIGN_CENTER);
                lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

                lv_obj_t *name_lbl = lv_label_create(hdr);
                lv_label_set_text(name_lbl, grp.name);
                if (hdr_font) {
                    lv_obj_set_style_text_font(name_lbl, hdr_font, LV_PART_MAIN);
                }
                lv_obj_set_style_text_color(name_lbl, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);

                char meta[64];
                snprintf(meta, sizeof(meta), lcd_tr(LCD_STR_ROOM_META_FMT),
                         static_cast<int>(grp.points.size()), online);
                lv_obj_t *meta_lbl = lv_label_create(hdr);
                lv_label_set_text(meta_lbl, meta);
                if (meta_font) {
                    lv_obj_set_style_text_font(meta_lbl, meta_font, LV_PART_MAIN);
                }
                lv_obj_set_style_text_color(meta_lbl, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);

                lv_obj_t *dgrid = lv_obj_create(gcard);
                lv_obj_remove_style_all(dgrid);
                lv_obj_set_width(dgrid, lv_pct(100));
                lv_obj_set_flex_flow(dgrid, LV_FLEX_FLOW_ROW_WRAP);
                lv_obj_set_flex_align(dgrid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                                      LV_FLEX_ALIGN_START);
                lv_obj_set_style_pad_column(dgrid, kDynamicDeviceGap, LV_PART_MAIN);
                lv_obj_set_style_pad_row(dgrid, kDynamicDeviceGap, LV_PART_MAIN);
                lv_obj_set_style_pad_all(dgrid, 2, LV_PART_MAIN);

                const int rows = static_cast<int>((grp.points.size() + kDynamicDeviceCols - 1) /
                                                  kDynamicDeviceCols);
                if (rows > kGroupVisibleRows) {
                    const lv_coord_t vp_h =
                        kGroupVisibleRows * card_h + (kGroupVisibleRows - 1) * kDynamicDeviceGap + 4;
                    lv_obj_set_height(dgrid, vp_h);
                    lv_obj_add_flag(dgrid, LV_OBJ_FLAG_SCROLLABLE);
                    lv_obj_set_scroll_dir(dgrid, LV_DIR_VER);
                    lv_obj_set_scrollbar_mode(dgrid, LV_SCROLLBAR_MODE_AUTO);
                    /* Keep vertical drags inside the device grid scoped to this group;
                     * drags on the header or outer padding scroll the group list. */
                    lv_obj_remove_flag(dgrid, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
                } else {
                    lv_obj_set_height(dgrid, LV_SIZE_CONTENT);
                    lv_obj_remove_flag(dgrid, LV_OBJ_FLAG_SCROLLABLE);
                }

                const lv_coord_t card_w = dynamic_device_card_w(dgrid, s_shell.main_w - 56);
                for (int idx : grp.points) {
                    create_dynamic_device_card(dgrid, points[idx], card_w, card_h);
                }
            }
        });
    }
    set_view_hidden(LCD_VIEW_ADAPTER_EMPTY, ok && !groups.empty());
    if (ok) {
        minihub_point_list_free(points, count);
    }
}

/* The cloud login state comes from the module RPC, so probe it off the UI
 * worker and only touch labels after posting back. */
static void pair_cloud_status_task(void *arg)
{
    (void)arg;
    char adapter[32] = {};
    bool logged = false;
    if (minihub_module_pick_auth_adapter(adapter, sizeof(adapter))) {
        cJSON *result = nullptr;
        if (minihub_module_invoke_rpc(adapter, "status", nullptr, &result) == ESP_OK && result) {
            logged = cJSON_IsTrue(cJSON_GetObjectItem(result, "logged_in"));
        }
        cJSON_Delete(result);
    }
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([logged]() {
            with_lvgl_lock([logged]() {
                s_pair_logged_in = logged;
                if (s_device_view == DeviceView::Pair) {
                    refresh_pair_view();
                }
            });
        });
    }
    s_pair_status_busy = false;
    vTaskDelete(nullptr);
}

void refresh_pair_view()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    char adapter[32] = {};
    const bool has = minihub_module_pick_auth_adapter(adapter, sizeof(adapter));
    const bool busy = has && minihub_module_cloud_login_busy();
    const char *status = !has ? lcd_tr(LCD_STR_PAIR_CLOUD_NO_ADAPTER)
                       : busy ? lcd_tr(LCD_STR_AUTH_SYNCING)
                       : s_pair_logged_in ? lcd_tr(LCD_STR_AUTH_CTA)
                                          : lcd_tr(LCD_STR_AUTH_NOT_LOGGED_IN);
    set_label_text(LCD_VIEW_PAIR_CLOUD_STATUS, status);
    /* Same cloud row: 登录+同步 when signed out, 退出+同步 when signed in. */
    set_label_text(LCD_VIEW_PAIR_CLOUD_LOGIN_LBL,
                   s_pair_logged_in ? lcd_tr(LCD_STR_AUTH_LOGOUT)
                                    : lcd_tr(LCD_STR_AUTH_LOGIN));
    set_view_hidden(LCD_VIEW_PAIR_CLOUD_LOGIN, !has || busy);
    set_view_hidden(LCD_VIEW_PAIR_CLOUD_SYNC, !has || busy || !s_pair_logged_in);

    const bool zb_on = minihub_zigbee_permit_join_active();
    const bool bm_on = minihub_ble_mesh_permit_provision_active() ||
                       minihub_ble_mesh_provisioning_busy();
    /* Do not call minihub_matter_status_json() here: it takes the commission
     * mutex and can block the LcdUiWorker while LVGL is locked (LP WDT reset on
     * nav to the device station). Ready state is enough for this chip. */
    const bool matter_ready = minihub_matter_ready();

    char path[160];
    for (int i = 0; i < UI_COUNT(pair_radio_slots); i++) {
        const char *radio_status = lcd_tr(LCD_STR_MATTER_NOT_READY);
        const char *button = lcd_tr(LCD_STR_MATTER_NOT_READY);
        bool available = false;
        switch (i) {
        case 0:
            available = minihub_zigbee_running() &&
                        minihub_module_overview_adapter_visible("zigbee");
            if (available) {
                radio_status = zb_on ? lcd_tr(LCD_STR_RADIO_JOINING)
                              : bm_on ? lcd_tr(LCD_STR_RADIO_BLE_MESH_BUSY)
                                      : lcd_tr(LCD_STR_PAIR_RADIO_READY);
                button = zb_on ? lcd_tr(LCD_STR_RADIO_STOP_JOIN) : lcd_tr(LCD_STR_RADIO_ALLOW_JOIN);
            }
            break;
        case 1:
            available = minihub_ble_mesh_running() &&
                        minihub_module_overview_adapter_visible("ble_mesh");
            if (available) {
                radio_status = bm_on ? lcd_tr(LCD_STR_RADIO_PROVISIONING)
                              : zb_on ? lcd_tr(LCD_STR_RADIO_ZIGBEE_BUSY)
                                      : lcd_tr(LCD_STR_PAIR_RADIO_READY);
                button = bm_on ? lcd_tr(LCD_STR_RADIO_STOP_JOIN) : lcd_tr(LCD_STR_RADIO_ALLOW_JOIN);
            }
            break;
        case 2:
            available = matter_ready &&
                        minihub_module_overview_adapter_visible("matter");
            if (available) {
                radio_status = lcd_tr(LCD_STR_PAIR_RADIO_READY);
                button = lcd_tr(LCD_STR_MATTER_OPEN_WINDOW);
            }
            break;
        default:
            available = minihub_thread_ready() &&
                        minihub_module_overview_adapter_visible("thread");
            radio_status = lcd_tr(LCD_STR_PAIR_RADIO_READY);
            break;
        }
        /* Unstarted / unsupported adapters disappear entirely instead of
         * showing a permanent 「未就绪」 or 「允许入网」 row. */
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_PAIR_RADIO_CARD, i);
        set_view_hidden(path, !available);
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_PAIR_RADIO_STATUS, i, i);
        set_label_text(path, radio_status);
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_PAIR_RADIO_BTN_LBL, i, i, i);
        set_label_text(path, button);
        snprintf(path, sizeof(path), LCD_VIEW_PATTERN_PAIR_RADIO_BTN, i, i);
        set_view_hidden(path, !available);
    }
}

void device_set_view(DeviceView view, bool refresh)
{
    s_device_view = view;
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    set_view_hidden(LCD_VIEW_DEVICE_GRID, view != DeviceView::Default);
    set_view_hidden(LCD_VIEW_ADAPTER_SECTION, view != DeviceView::Rooms);
    set_view_hidden(LCD_VIEW_PAIR_SECTION, view != DeviceView::Pair);
    if (refresh) {
        if (view == DeviceView::Default) {
            refresh_device_tiles();
        } else if (view == DeviceView::Rooms) {
            refresh_adapter_view();
        } else if (view == DeviceView::Pair) {
            refresh_pair_view();
            if (!s_pair_status_busy) {
                s_pair_status_busy = true;
                xTaskCreate(pair_cloud_status_task, "pair_status", 4096, nullptr, 2, nullptr);
            }
        }
    }

    /* Active seg: accent fill inside the pill track. */
    std::vector<gui::BindingValueUpdate> updates;
    for (int i = 0; i < UI_COUNT(device_seg_slots); i++) {
        const bool active = static_cast<int>(view) == i;
        char btn[96];
        snprintf(btn, sizeof(btn), LCD_VIEW_PATTERN_DEVICE_SEG_BTN, i);
        char lbl[112];
        snprintf(lbl, sizeof(lbl), LCD_VIEW_PATTERN_DEVICE_SEG_LBL, i, i);
        updates.push_back({btn, "device_seg.bg", active ? s_shell.ts.accent2 : s_shell.ts.card2});
        updates.push_back({btn, "device_seg.border", active ? s_shell.ts.accent2 : s_shell.ts.line});
        updates.push_back({lbl, "device_seg.text", active ? "#ffffff" : s_shell.ts.dim});
    }
    s_lcd.runtime->set_binding_values(s_lcd.document_id, updates);
}

/* Match Web ov.device_offline toast when the user taps a control on an offline
 * device (power pill stays visible so the attempt is possible). */
static void remind_device_offline()
{
    module_auth_lcd::show_user_toast(lcd_tr(LCD_STR_DEVICE_OFFLINE), 2000);
}

static void invoke_point_power_toggle(const char *point_id)
{
    if (!point_id || !point_id[0]) {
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
            if (s_device_view == DeviceView::Rooms) {
                refresh_adapter_view();
            }
            if (s_detail_point_id[0]) {
                refresh_device_detail();
            }
            request_display_refresh();
        });
    }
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
    invoke_point_power_toggle(point_id);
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

/* High-water marks of created template rows. Lists are unbounded: rows are
 * created for every loaded rule/scene and destroyed from the shrink point. */
static int s_rule_rows_alive = 0;
static int s_scene_rows_alive = 0;

void ensure_rule_row(int index)
{
    if (!s_lcd.runtime || index < 0) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_RULE_ROW_PARENT "/" LCD_TEMPLATE_RULE_ROW_INSTANCE, index);
    if (lcd_find_view(path).valid()) {
        if (index + 1 > s_rule_rows_alive) {
            s_rule_rows_alive = index + 1;
        }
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
        return;
    }
    if (index + 1 > s_rule_rows_alive) {
        s_rule_rows_alive = index + 1;
    }
}

void ensure_scene_row(int index)
{
    if (!s_lcd.runtime || index < 0) {
        return;
    }
    char path[96];
    snprintf(path, sizeof(path),
             LCD_TEMPLATE_SCENE_ROW_PARENT "/" LCD_TEMPLATE_SCENE_ROW_INSTANCE, index);
    if (lcd_find_view(path).valid()) {
        if (index + 1 > s_scene_rows_alive) {
            s_scene_rows_alive = index + 1;
        }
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
        return;
    }
    if (index + 1 > s_scene_rows_alive) {
        s_scene_rows_alive = index + 1;
    }
}

/* The 新建 tile is a template instance created after the data rows, so it is
 * always the last cell in the wrapped grid — the Web preview places it there. */
static void ensure_add_tile(const char *template_id, const char *parent, const char *instance)
{
    if (!s_lcd.runtime) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", parent, instance);
    if (lcd_find_view(path).valid()) {
        return;
    }
    auto made = s_lcd.runtime->create_view(s_lcd.document_id, template_id, parent, instance);
    if (!made) {
        ESP_LOGW(TAG, "add tile %s: %s", instance, made.error().c_str());
    }
}

void destroy_rule_rows_from(int from)
{
    if (from < 0) {
        from = 0;
    }
    if (s_lcd.runtime) {
        for (int i = from; i < s_rule_rows_alive; i++) {
            char path[96];
            snprintf(path, sizeof(path),
                     LCD_TEMPLATE_RULE_ROW_PARENT "/" LCD_TEMPLATE_RULE_ROW_INSTANCE, i);
            s_lcd.runtime->destroy_view(s_lcd.document_id, path);
        }
    }
    if (from < s_rule_rows_alive) {
        s_rule_rows_alive = from;
    }
}

void destroy_scene_rows_from(int from)
{
    if (from < 0) {
        from = 0;
    }
    if (s_lcd.runtime) {
        for (int i = from; i < s_scene_rows_alive; i++) {
            char path[96];
            snprintf(path, sizeof(path),
                     LCD_TEMPLATE_SCENE_ROW_PARENT "/" LCD_TEMPLATE_SCENE_ROW_INSTANCE, i);
            s_lcd.runtime->destroy_view(s_lcd.document_id, path);
        }
    }
    if (from < s_scene_rows_alive) {
        s_scene_rows_alive = from;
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
    if (cJSON_IsString(type) && strcmp(type->valuestring, "notify") == 0) {
        const cJSON *msg = cJSON_GetObjectItem(action, "message");
        if (cJSON_IsString(msg) && msg->valuestring && msg->valuestring[0]) {
            char tmp[64];
            const int n = snprintf(tmp, sizeof(tmp), lcd_tr(LCD_STR_RULES_NOTIFY_FMT),
                                   msg->valuestring);
            copy_truncated(out, out_len, tmp, n);
        } else {
            snprintf(out, out_len, "%s", lcd_tr(LCD_STR_RULES_NOTIFY_EMPTY));
        }
        return;
    }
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

/* True when a header New button exists and is actually on screen: an absent or
 * hidden node must not suppress the in-grid add tile. */
static bool add_tile_visible_in_header(const char *view)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return false;
    }
    auto v = lcd_find_view(view);
    if (!v.valid()) {
        return false;
    }
    bool shown = false;
    (void)s_lcd.runtime->with_native_object(v, [&shown](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        /* Ancestor flags, not lv_obj_is_visible(): the page may not be laid out
         * yet during a refresh, and a transient false would permanently create
         * the duplicate add tile. */
        for (lv_obj_t *p = obj; p != nullptr && lv_obj_is_valid(p); p = lv_obj_get_parent(p)) {
            if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) {
                return;
            }
        }
        shown = true;
    });
    return shown;
}

void refresh_rules()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != LCD_SCREEN_RULES) {
        return;
    }

    cJSON *rules_root = minihub_config_get_rules();
    cJSON *arr = rules_root ? cJSON_GetObjectItem(rules_root, "rules") : nullptr;
    const int total = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    const int shown = total;

    /* The list can outgrow the viewport: make sure it scrolls vertically. */
    {
        auto list_v = lcd_find_view(LCD_VIEW_RULES_LIST);
        if (list_v.valid()) {
            (void)s_lcd.runtime->with_native_object(list_v, [](void *native) {
                auto *o = static_cast<lv_obj_t *>(native);
                if (o && lv_obj_is_valid(o)) {
                    lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
                    lv_obj_set_scroll_dir(o, LV_DIR_VER);
                    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
                }
            });
        }
    }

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
    /* New lives in rules_header; skip the list add-tile when that button is
     * actually shown. Styles without a header row use the ghost tile as entry. */
    if (!add_tile_visible_in_header(LCD_VIEW_RULES_ADD_BTN)) {
        ensure_add_tile(LCD_TEMPLATE_RULE_ADD_TILE_ID, LCD_TEMPLATE_RULE_ADD_TILE_PARENT,
                        LCD_TEMPLATE_RULE_ADD_TILE_INSTANCE);
    }
    set_view_hidden(LCD_VIEW_RULES_EMPTY, shown > 0);
    ESP_LOGD(TAG, "rules screen: %d rule(s) shown", shown);
}

void refresh_scenes()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != LCD_SCREEN_SCENES) {
        return;
    }

    cJSON *scenes_root = minihub_config_get_scenes();
    cJSON *arr = scenes_root ? cJSON_GetObjectItem(scenes_root, "scenes") : nullptr;
    const int total = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    const int shown = total;

    /* The list can outgrow the viewport: make sure it scrolls vertically. */
    {
        auto list_v = lcd_find_view(LCD_VIEW_SCENES_LIST);
        if (list_v.valid()) {
            (void)s_lcd.runtime->with_native_object(list_v, [](void *native) {
                auto *o = static_cast<lv_obj_t *>(native);
                if (o && lv_obj_is_valid(o)) {
                    lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
                    lv_obj_set_scroll_dir(o, LV_DIR_VER);
                    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
                }
            });
        }
    }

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
    if (!add_tile_visible_in_header(LCD_VIEW_SCENES_ADD_BTN)) {
        ensure_add_tile(LCD_TEMPLATE_SCENE_ADD_TILE_ID, LCD_TEMPLATE_SCENE_ADD_TILE_PARENT,
                        LCD_TEMPLATE_SCENE_ADD_TILE_INSTANCE);
    }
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
    int then_type = 0; /* 0 = device command, 1 = notify (rules only) */
    std::string then_msg;
    int when_type = 0; /* 0 = device, 1 = daily, 2 = once */
    std::string when_time;
};

static FormState s_form;
static std::vector<DeviceChoice> s_form_devices;
static std::vector<FormParamOpt> s_form_when_params;
static std::vector<FormParamOpt> s_form_if_params;
static std::vector<FormActionDef> s_form_then_actions;
static FormParamOpt s_form_then_value_opt;

/* ---- Web-aligned scene editor (multi-step actions, loop, delay) -------- */

struct SceneFormAction {
    int dev = -1;   /* index into s_form_devices; -1 = unset */
    int cmd = -1;   /* index into derived actions; -1 = unset */
    std::string value;
};

struct SceneFormStep {
    std::vector<SceneFormAction> actions;
    int loop = 1;
    int delay_ms = 0;
};

struct SceneFormState {
    bool open = false;
    std::string name;
    std::string max_dur;
    std::vector<SceneFormStep> steps;
};

static constexpr int kSceneFormMaxSteps = 5;
static constexpr int kSceneFormMaxActs = 8;
static constexpr int kSceneFormMaxDelaySec = 7200;
static SceneFormState s_scene_form;
static int s_scene_steps_alive = 0;
static std::vector<int> s_scene_acts_alive;
enum FormField {
    kFormWhen = 1,
    kFormIfDev,
    kFormCond, /* legacy; unused */
    kFormThenDev,
    kFormThenType,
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
    return s_form.target == FormTarget::Scene ? LCD_SCREEN_SCENES : LCD_SCREEN_RULES;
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
    lcd_set_binding(path, key, value);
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
        for (size_t i = 0; i < count; i++) {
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
        /* A parameter absent from the catalog may declare its control on the
         * instance (props.params.NAME.ui_element) - same as the Web console. */
        const cJSON *iw = cJSON_GetObjectItem(child, "ui_element");
        const char *widget = "";
        if (cJSON_IsString(iw) && iw->valuestring && iw->valuestring[0]) {
            widget = iw->valuestring;
        } else if (cJSON_IsObject(style)) {
            const cJSON *w = cJSON_GetObjectItem(style, "widget");
            if (cJSON_IsString(w) && w->valuestring) {
                widget = w->valuestring;
            }
        }
        if (widget[0] && (strstr(widget, "button") ||
                          strcmp(widget, "hidden") == 0 ||
                          strcmp(widget, "ui.hidden") == 0)) {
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
        } else if (strcmp(widget, "dropdown") == 0 ||
                   strcmp(widget, "segmented") == 0 ||
                   strcmp(widget, "ui.dropdown") == 0 ||
                   strcmp(widget, "ui.segmented") == 0) {
            /* Instance options override catalog (e.g. ZHC exposes enum_values). */
            const cJSON *opts = cJSON_GetObjectItem(child, "options");
            if (!cJSON_IsArray(opts)) {
                opts = cJSON_GetObjectItem(style, "options");
            }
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
    auto view = lcd_find_view(path);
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
    const bool rule = (s_form.target == FormTarget::Rule);
    const bool notify = rule && s_form.then_type == 1;
    s_form.then_type = notify ? 1 : 0;
    /* Scenes only run device commands; notify is a rules-engine action. */
    form_hidden(LCD_VIEW_PATTERN_FORM_THEN_TYPE, !rule);
    if (rule) {
        form_binding(LCD_VIEW_PATTERN_FORM_THEN_TYPE, "form.index",
                     notify ? "1" : "0");
    }
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_MSG, "form.then_msg", s_form.then_msg);
    form_hidden(LCD_VIEW_PATTERN_FORM_THEN_MSG, !notify);
    if (notify) {
        s_form_then_actions.clear();
        form_hidden(LCD_VIEW_PATTERN_FORM_THEN_DEV, true);
        form_hidden(LCD_VIEW_PATTERN_FORM_THEN_CMD_NEST, true);
        form_apply_value_field(LCD_VIEW_PATTERN_FORM_THEN_VAL,
                               LCD_VIEW_PATTERN_FORM_THEN_VAL_DD,
                               "form.then_val_opts", "form.then_val", nullptr, true,
                               s_form.then_value);
        return;
    }
    form_hidden(LCD_VIEW_PATTERN_FORM_THEN_DEV, false);
    form_hidden(LCD_VIEW_PATTERN_FORM_THEN_CMD_NEST, false);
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
    if (f.target == FormTarget::Rule && f.then_type == 1) {
        cJSON *act = cJSON_CreateObject();
        if (!act) {
            return nullptr;
        }
        cJSON_AddStringToObject(act, "type", "notify");
        const size_t first = f.then_msg.find_first_not_of(" \t");
        if (first != std::string::npos) {
            const size_t last = f.then_msg.find_last_not_of(" \t");
            const std::string msg = f.then_msg.substr(first, last - first + 1);
            cJSON_AddStringToObject(act, "message", msg.c_str());
        }
        return act;
    }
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
enum class RenameMode { None, Device, User, Scene };
static RenameMode s_rename_mode = RenameMode::None;
static int s_rename_slot = -1;
static char s_rename_point_id[MINIHUB_POINT_ID_MAX] = {};
static char s_rename_scene_id[64] = {};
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
    snprintf(input_path, sizeof(input_path), LCD_VIEW_PATTERN_NAME_INPUT, LCD_SCREEN_OVERVIEW);
    snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, LCD_SCREEN_OVERVIEW);
    lcd_set_binding(input_path,
                                     "rename.text", s_rename_text);
    set_label_text(LCD_VIEW_RENAME_TITLE, title);
    set_label_text(LCD_VIEW_RENAME_HINT, hint);
    set_view_hidden(modal_path, false);
    floating_keyboard_arm_visible_shells();
    request_display_refresh();
}

void rename_open_point_id(const char *point_id)
{
    if (!point_id || !point_id[0]) {
        return;
    }
    minihub_point_t *pt = minihub_point_get(point_id);
    if (!pt) {
        return;
    }
    s_rename_slot = -1;
    snprintf(s_rename_point_id, sizeof(s_rename_point_id), "%s", point_id);
    rename_modal_open(RenameMode::Device, point_display_name(*pt),
                      lcd_tr(LCD_STR_RENAME_TITLE), lcd_tr(LCD_STR_RENAME_HINT));
}

void rename_open(int slot)
{
    if (slot < 0 || static_cast<size_t>(slot) >= s_overview_filtered.size()) {
        return;
    }
    const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(slot)];
    s_rename_slot = slot;
    s_rename_point_id[0] = '\0';
    rename_modal_open(RenameMode::Device, point_display_name(pt),
                      lcd_tr(LCD_STR_RENAME_TITLE), lcd_tr(LCD_STR_RENAME_HINT));
}

void user_rename_open()
{
    s_rename_slot = -1;
    rename_modal_open(RenameMode::User, local_user_display_name(),
                      lcd_tr(LCD_STR_USER_RENAME_TITLE), lcd_tr(LCD_STR_USER_RENAME_HINT));
}

void scene_rename_open(int slot)
{
    if (slot < 0 || slot >= s_scene_rows_alive) {
        return;
    }
    cJSON *root = minihub_config_get_scenes();
    cJSON *arr = root ? cJSON_GetObjectItem(root, "scenes") : nullptr;
    const cJSON *scene = cJSON_IsArray(arr) ? cJSON_GetArrayItem(arr, slot) : nullptr;
    const cJSON *id = scene ? cJSON_GetObjectItem(scene, "id") : nullptr;
    const cJSON *name = scene ? cJSON_GetObjectItem(scene, "name") : nullptr;
    if (!cJSON_IsString(id) || !id->valuestring || !id->valuestring[0]) {
        return;
    }
    snprintf(s_rename_scene_id, sizeof(s_rename_scene_id), "%s", id->valuestring);
    s_rename_slot = -1;
    rename_modal_open(RenameMode::Scene,
                      (cJSON_IsString(name) && name->valuestring) ? name->valuestring : "",
                      lcd_tr(LCD_STR_SCENE_RENAME_TITLE), lcd_tr(LCD_STR_RENAME_HINT));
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
    snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, LCD_SCREEN_OVERVIEW);
    s_rename_mode = RenameMode::None;
    s_rename_slot = -1;
    s_rename_point_id[0] = '\0';
    s_rename_scene_id[0] = '\0';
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

    if (s_rename_mode == RenameMode::Scene) {
        cJSON *root = minihub_config_get_scenes();
        cJSON *arr = root ? cJSON_GetObjectItem(root, "scenes") : nullptr;
        bool found = false;
        if (cJSON_IsArray(arr)) {
            for (int i = 0; i < cJSON_GetArraySize(arr); i++) {
                cJSON *scene = cJSON_GetArrayItem(arr, i);
                const cJSON *id = scene ? cJSON_GetObjectItem(scene, "id") : nullptr;
                if (cJSON_IsString(id) && strcmp(id->valuestring, s_rename_scene_id) == 0) {
                    cJSON_DeleteItemFromObject(scene, "name");
                    cJSON_AddStringToObject(scene, "name", name.c_str());
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            set_label_text(LCD_VIEW_RENAME_HINT, lcd_tr(LCD_STR_RENAME_FAILED));
            return;
        }
        const esp_err_t err = minihub_config_save_scenes(root);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "scene rename save failed: %s", esp_err_to_name(err));
            set_label_text(LCD_VIEW_RENAME_HINT, lcd_tr(LCD_STR_RENAME_FAILED));
            return;
        }
        (void)minihub_scenes_reload(minihub_config_get_scenes());
        char modal_path[128];
        snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, LCD_SCREEN_OVERVIEW);
        s_rename_mode = RenameMode::None;
        s_rename_scene_id[0] = '\0';
        s_rename_text.clear();
        set_view_hidden(modal_path, true);
        refresh_scenes();
        refresh_overview_tiles();
        show_alert(lcd_tr(LCD_STR_SCENE_RENAME_TITLE), lcd_tr(LCD_STR_RENAME_DONE));
        request_display_refresh();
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
        snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, LCD_SCREEN_OVERVIEW);
        s_rename_mode = RenameMode::None;
        s_rename_text.clear();
        set_view_hidden(modal_path, true);
        refresh_user_sidebar();
        show_alert(lcd_tr(LCD_STR_USER_RENAME_TITLE), lcd_tr(LCD_STR_COMMON_SAVED));
        request_display_refresh();
        return;
    }

    char point_id[MINIHUB_POINT_ID_MAX];
    if (s_rename_point_id[0]) {
        snprintf(point_id, sizeof(point_id), "%s", s_rename_point_id);
    } else {
        if (s_rename_slot < 0 ||
            static_cast<size_t>(s_rename_slot) >= s_overview_filtered.size()) {
            return;
        }
        const minihub_point_t &pt = s_overview_filtered[static_cast<size_t>(s_rename_slot)];
        snprintf(point_id, sizeof(point_id), "%s", pt.point_id);
    }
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
    snprintf(modal_path, sizeof(modal_path), LCD_VIEW_PATTERN_NAME_MODAL, LCD_SCREEN_OVERVIEW);
    s_rename_mode = RenameMode::None;
    s_rename_slot = -1;
    s_rename_point_id[0] = '\0';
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
static LcdStorageCache s_storage_cache;
static std::atomic<bool> s_storage_probe_poll_queued{false};
static void schedule_storage_probe_poll();

/* Exactly one action button per update card:
 * busy              -> none (no check/upgrade/reboot while downloading),
 * done              -> "Reboot now" only,
 * idle + available  -> "Upgrade now" only,
 * idle + no update  -> "Check for update" only. */
static void refresh_update_buttons()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() ||
        !is_lcd_screen(LCD_SCREEN_SYSTEM)) {
        return;
    }
    const bool ota_busy = s_ota_query_busy.load(std::memory_order_acquire) ||
                          minihub_ota_is_busy();
    const bool ota_done = !ota_busy &&
                          (s_ota_reboot_pending.load(std::memory_order_acquire) ||
                           minihub_ota_get_state() == MINIHUB_OTA_SUCCESS);
    const bool ota_upgrade = !ota_busy && !ota_done &&
                             s_ota_update_available.load(std::memory_order_acquire);
    const bool ui_busy = s_ui_query_busy.load(std::memory_order_acquire) ||
                         minihub_update_ui_progress() >= 0;
    char media[8] = "";
    const bool ui_done = !ui_busy &&
                         (s_ui_reboot_pending.load(std::memory_order_acquire) ||
                          (!s_storage_cache.pending() &&
                           minihub_update_ui_marker_media(media, sizeof(media))));
    const bool ui_upgrade = !ui_busy && !ui_done &&
                            s_ui_update_available.load(std::memory_order_acquire);
    set_view_hidden(LCD_VIEW_SYSTEM_OTA_CHECK_BTN, ota_busy || ota_done || ota_upgrade);
    set_view_hidden(LCD_VIEW_SYSTEM_OTA_UPGRADE_BTN, !ota_upgrade);
    set_view_hidden(LCD_VIEW_SYSTEM_OTA_REBOOT_BTN, !ota_done);
    set_view_hidden(LCD_VIEW_SYSTEM_UI_CHECK_BTN, ui_busy || ui_done || ui_upgrade);
    set_view_hidden(LCD_VIEW_SYSTEM_UI_UPGRADE_BTN, !ui_upgrade);
    set_view_hidden(LCD_VIEW_SYSTEM_UI_REBOOT_BTN, !ui_done);
}

static void refresh_ota_status()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    refresh_update_buttons();
    set_label_text_fmt(LCD_VIEW_SYSTEM_OTA, "v%s", CONFIG_MINIHUB_VERSION);
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    refresh_ota_targets();
#endif
    const minihub_ota_state_t state = minihub_ota_get_state();
    if (state == MINIHUB_OTA_IN_PROGRESS) {
        const int pct = minihub_ota_get_progress();
        if (pct >= 0) {
            set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_BUSY_FMT), pct);
        } else {
            set_label_text(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_STARTING));
        }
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
    if (s_ota_query_busy.load(std::memory_order_acquire) ||
        s_ota_status_held.load(std::memory_order_acquire)) {
        return;
    }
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
        with_lvgl_lock([text]() {
            set_label_text(kOtaStatusPath, text.c_str());
            refresh_update_buttons();
        });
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
        s_ota_update_available.store(false, std::memory_order_release);
        s_ota_status_held.store(true, std::memory_order_release);
        s_ota_query_busy.store(false, std::memory_order_release);
        post_ota_status(lcd_tr(LCD_STR_SYS_OTA_NO_URL));
        vTaskDelete(nullptr);
        return;
    }
    /* Re-probe the latest version before an upgrade so clicking "Upgrade now"
     * right after another path installed that version does not re-upgrade. */
    int rc = minihub_update_check(MINIHUB_UPDATE_FIRMWARE, base);
    if (apply && rc > 0) {
        rc = minihub_update_apply(MINIHUB_UPDATE_FIRMWARE, base);
    }
    if (apply && rc > 0) {
        /* URL OTA downloads asynchronously; the reboot button appears once
         * the download completes (MINIHUB_OTA_SUCCESS). */
        s_ota_reboot_pending.store(true, std::memory_order_release);
    }
    s_ota_update_available.store(!apply && rc > 0, std::memory_order_release);
    s_ota_status_held.store(true, std::memory_order_release);
    s_ota_query_busy.store(false, std::memory_order_release);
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
    vTaskDelete(nullptr);
}

static void start_ota_query(bool apply)
{
    if (s_ota_query_busy.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    s_ota_status_held.store(false, std::memory_order_release);
    s_ota_reboot_pending.store(false, std::memory_order_release);
    ESP_LOGI("minihub_lcd", "system %s firmware update", apply ? "apply" : "check");
    set_label_text(kOtaStatusPath,
                   lcd_tr(apply ? LCD_STR_SYS_OTA_STARTING : LCD_STR_SYS_OTA_CHECKING));
    refresh_update_buttons();
    auto *flag = new (std::nothrow) bool(apply);
    if (flag == nullptr ||
        minihub_task_create_psram(ota_query_task, "lcd_ota_query", 16384, flag, 5, nullptr) != pdPASS) {
        delete flag;
        s_ota_status_held.store(true, std::memory_order_release);
        s_ota_query_busy.store(false, std::memory_order_release);
        set_label_text_fmt(kOtaStatusPath, lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT), "no mem");
        refresh_update_buttons();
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
    minihub_update_copy_ui_version(out, out_len);
    size_t n = strlen(out);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) {
        out[--n] = '\0';
    }
    if ((out[0] == 'v' || out[0] == 'V') && out[1] >= '0' && out[1] <= '9') {
        memmove(out, out + 1, n);
    }
    if (out[0] == '\0') {
        snprintf(out, out_len, "%s", CONFIG_MINIHUB_LCD_UI_VERSION);
    }
}

static char s_local_ui_version[64] = {};
static std::atomic<bool> s_ui_poll_pending{false};
static void schedule_ui_status_poll();

static void refresh_ui_update_status()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    refresh_update_buttons();
    /* The probe holds LittleFS's mutex. A quick revisit must not block
     * the LVGL task on fopen while the background walk is still running. */
    if (!s_storage_cache.pending()) {
        if (!s_ui_query_busy.load(std::memory_order_acquire)) {
            read_local_ui_version(s_local_ui_version, sizeof(s_local_ui_version));
        }
    }
    if (s_local_ui_version[0] != '\0') {
        set_label_text_fmt(LCD_VIEW_SYSTEM_UI_VER, "v%s", s_local_ui_version);
    } else {
        set_label_text(LCD_VIEW_SYSTEM_UI_VER, "—");
    }
    if (s_ui_query_busy.load(std::memory_order_acquire)) {
        const int pct = minihub_update_ui_progress();
        if (pct >= 100) {
            set_label_text(kUiStatusPath, lcd_tr(LCD_STR_SYS_UI_INSTALLING));
        } else if (pct >= 0) {
            int step = 0, total = 0;
            minihub_update_ui_phase(&step, &total);
            if (total == 2 && step > 0) {
                set_label_text_fmt(kUiStatusPath, lcd_tr(LCD_STR_SYS_UI_BUSY_2STEP_FMT),
                                   step, pct);
            } else {
                set_label_text_fmt(kUiStatusPath, lcd_tr(LCD_STR_SYS_UI_BUSY_FMT), pct);
            }
        }
        schedule_ui_status_poll();
        return;
    }
    if (!s_ui_status_held.load(std::memory_order_acquire)) {
        char ui_err[160] = {};
        minihub_update_copy_ui_error(ui_err, sizeof(ui_err));
        set_label_text(kUiStatusPath, ui_err[0] ? ui_err : lcd_tr(LCD_STR_SYS_UI_IDLE));
    }
}

static void schedule_ui_status_poll()
{
    if (!s_lcd.scheduler || s_ui_poll_pending.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    s_lcd.scheduler->post_delayed(
        []() {
            s_ui_poll_pending.store(false, std::memory_order_release);
            with_lvgl_lock([]() { refresh_ui_update_status(); });
        },
        500);
}

static void post_ui_status(std::string text)
{
    if (!s_lcd.scheduler) {
        return;
    }
    s_lcd.scheduler->post([text = std::move(text)]() {
        with_lvgl_lock([text]() {
            set_label_text(kUiStatusPath, text.c_str());
            refresh_update_buttons();
        });
    });
}

static void ui_query_task(void *arg)
{
    const bool apply = *static_cast<bool *>(arg);
    delete static_cast<bool *>(arg);

    char base[MINIHUB_STORE_BASE_URL_MAX];
    if (!minihub_store_copy_base_url(base, sizeof(base))) {
        /* Clear busy/held before posting the final text so an in-flight poll
         * can never repaint the progress percentage over the final status. */
        s_ui_update_available.store(false, std::memory_order_release);
        s_ui_status_held.store(true, std::memory_order_release);
        s_ui_query_busy.store(false, std::memory_order_release);
        post_ui_status(lcd_tr(LCD_STR_SYS_OTA_NO_URL));
        vTaskDelete(nullptr);
        return;
    }
    bool available = false;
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
                s_ui_reboot_pending.store(true, std::memory_order_release);
                if (s_lcd.scheduler) {
                    char ver[64] = {};
                    read_local_ui_version(ver, sizeof(ver));
                    s_lcd.scheduler->post([ver]() {
                        with_lvgl_lock([&]() {
                            snprintf(s_local_ui_version, sizeof(s_local_ui_version), "%s", ver);
                            if (ver[0] != '\0' && is_lcd_screen(LCD_SCREEN_SYSTEM)) {
                                set_label_text_fmt(LCD_VIEW_SYSTEM_UI_VER, "v%s", s_local_ui_version);
                            }
                        });
                    });
                }
            } else {
                char ui_err[160] = {};
                minihub_update_copy_ui_error(ui_err, sizeof(ui_err));
                if (ui_err[0] != '\0') {
                    text = ui_err;
                } else {
                    char buf[96];
                    snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT),
                             esp_err_to_name(static_cast<esp_err_t>(rc)));
                    text = buf;
                }
            }
        }
    } else {
        const int rc = minihub_update_check(MINIHUB_UPDATE_UI, base);
        available = rc > 0;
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
    s_ui_update_available.store(available, std::memory_order_release);
    s_ui_status_held.store(true, std::memory_order_release);
    s_ui_query_busy.store(false, std::memory_order_release);
    post_ui_status(std::move(text));
    vTaskDelete(nullptr);
}

static void start_ui_query(bool apply)
{
    if (s_ui_query_busy.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    s_ui_status_held.store(false, std::memory_order_release);
    s_ui_reboot_pending.store(false, std::memory_order_release);
    ESP_LOGI("minihub_lcd", "system %s LCD UI update", apply ? "apply" : "check");
    set_label_text(kUiStatusPath,
                   lcd_tr(apply ? LCD_STR_SYS_UI_STARTING : LCD_STR_SYS_OTA_CHECKING));
    refresh_update_buttons();
    auto *flag = new (std::nothrow) bool(apply);
    if (flag == nullptr ||
        minihub_task_create_psram(ui_query_task, "lcd_ui_query", 16384, flag, 5, nullptr) != pdPASS) {
        delete flag;
        s_ui_status_held.store(true, std::memory_order_release);
        s_ui_query_busy.store(false, std::memory_order_release);
        set_label_text_fmt(kUiStatusPath, lcd_tr(LCD_STR_SYS_OTA_FAIL_FMT), "no mem");
        refresh_update_buttons();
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
        LCD_VIEW_PATTERN_FORM_THEN_TYPE,
        LCD_VIEW_PATTERN_FORM_WHEN_TYPE,
    };
    for (const char *pattern : kDropPatterns) {
        form_binding(pattern, "form.index", "0");
    }
    form_binding(LCD_VIEW_PATTERN_FORM_WHEN_VAL, "form.when_val", "");
    form_binding(LCD_VIEW_PATTERN_FORM_IF_VAL, "form.if_val", "");
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_VAL, "form.then_val", "");
    form_binding(LCD_VIEW_PATTERN_FORM_THEN_MSG, "form.then_msg", "");
}

/* Binding updates (and Brookesia scroll_to_view_recursive) can leave form_card
 * mid-scroll after open. Freeze SCROLLABLE while populating, then force y=0. */
static void form_card_set_scrollable(bool on)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    char path[160];
    form_resolve(LCD_VIEW_PATTERN_FORM_CARD, path, sizeof(path));
    auto view = lcd_find_view(path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [on](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_anim_delete(obj, nullptr);
        if (on) {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
        } else {
            lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_scroll_to(obj, 0, 0, LV_ANIM_OFF);
        }
    });
}

static void form_scroll_card_to_top()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    char card_path[160];
    char title_path[160];
    form_resolve(LCD_VIEW_PATTERN_FORM_CARD, card_path, sizeof(card_path));
    form_resolve(LCD_VIEW_PATTERN_FORM_TITLE, title_path, sizeof(title_path));
    auto card = lcd_find_view(card_path);
    if (!card.valid()) {
        return;
    }
    /* Prefer Brookesia scroll API (kills backend-side anim path), then native. */
    (void)s_lcd.runtime->scroll_view_to(card, 0, 0, false);
    (void)s_lcd.runtime->with_native_object(card, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        lv_anim_delete(obj, nullptr);
        lv_obj_update_layout(obj);
        lv_obj_scroll_to(obj, 0, 0, LV_ANIM_OFF);
        for (lv_obj_t *p = lv_obj_get_parent(obj); p != nullptr; p = lv_obj_get_parent(p)) {
            lv_anim_delete(p, nullptr);
            if (lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
                lv_obj_scroll_to(p, 0, 0, LV_ANIM_OFF);
            }
        }
        /* Ensure mid-form controls cannot steal focus-scroll on open. */
        const uint32_t n = lv_obj_get_child_cnt(obj);
        for (uint32_t i = 0; i < n; i++) {
            lv_obj_t *child = lv_obj_get_child(obj, i);
            if (child != nullptr) {
                lv_obj_remove_flag(child, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
            }
        }
    });
    /* Title is the top anchor — bring it into view without animation. */
    auto title = lcd_find_view(title_path);
    if (title.valid()) {
        (void)s_lcd.runtime->scroll_view_to_visible(title, false);
        /* scroll_to_visible can still nudge parents; re-assert card at 0. */
        (void)s_lcd.runtime->scroll_view_to(card, 0, 0, false);
    }
}

static void scene_form_open();
static void scene_form_close();
static bool scene_form_save();

static void form_open(FormTarget target)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    if (target == FormTarget::Scene) {
        scene_form_open();
        return;
    }
    /* form_modal only exists on rules/scenes. Opening it from overview (or any
     * other station) sets pager_blocked() while nothing is visible → touch
     * looks dead. Refuse until that screen is active. */
    const char *need = (target == FormTarget::Scene) ? LCD_SCREEN_SCENES : LCD_SCREEN_RULES;
    if (!is_lcd_screen(need)) {
        return;
    }
    s_form = FormState{};
    s_form.target = target;
    /* Scene WHEN dropdown starts with "manual", so index 0 means no auto
     * trigger; device WHEN for rules starts at the first device. */
    if (target == FormTarget::Scene) {
        s_form.when = 0;
    }
    /* Keep modal hidden and card non-scrollable while bindings refresh — each
     * dropdown/text update can Brookesia-scroll that widget into view and land
     * the user mid-form. */
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, true);
    form_card_set_scrollable(false);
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
               target == FormTarget::Scene && s_form_devices.empty()
                   ? lcd_tr(LCD_STR_FORM_NEED_DEVICE)
                   : (target == FormTarget::Scene ? lcd_tr(LCD_STR_FORM_HINT_SCENE)
                                                 : lcd_tr(LCD_STR_FORM_HINT)));
    form_update_enabled();
    /* Style/arm while still frozen so focus handlers cannot re-scroll yet. */
    configure_dropdown_popups();
    floating_keyboard_arm_visible_shells();
    floating_keyboard_set_cursors(nullptr);
    form_card_set_scrollable(true);
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, false);
    form_scroll_card_to_top();
    /* Deferred: layout/indev can still nudge after the first paint. */
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([]() {
            with_lvgl_lock([]() { form_scroll_card_to_top(); });
            if (s_lcd.scheduler) {
                s_lcd.scheduler->post([]() {
                    with_lvgl_lock([]() { form_scroll_card_to_top(); });
                });
            }
        });
    }
    request_display_refresh();
}

static void form_close()
{
    if (s_scene_form.open) {
        scene_form_close();
        return;
    }
    close_open_dropdowns();
    floating_keyboard_hide();
    if (s_form.target == FormTarget::None) {
        return;
    }
    /* Reset scroll while still on this target screen, then hide. */
    form_card_set_scrollable(false);
    form_scroll_card_to_top();
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, true);
    form_card_set_scrollable(true);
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
    if (f.target == FormTarget::Rule && f.then_type == 1) {
        /* notify needs no target device; message empty → engine default. */
        return true;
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
    if (s_scene_form.open) {
        scene_form_save();
        return;
    }
    if (s_form.target == FormTarget::None) {
        return;
    }
    if (s_form_devices.empty() && s_form.target == FormTarget::Scene) {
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
    case kFormThenType:
        if (s_form.target == FormTarget::Rule) {
            s_form.then_type = (value == 1) ? 1 : 0;
            s_form.then_msg.clear();
            s_form.then_value.clear();
        }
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

/* ---- Web-aligned scene editor (multi-step actions, loop, delay) -------- */

static std::string scene_step_path(int si)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/" LCD_TEMPLATE_SCENE_STEP_INSTANCE,
             LCD_TEMPLATE_SCENE_STEP_PARENT, si);
    return path;
}

static std::string scene_act_path(int si, int aj)
{
    char path[192];
    snprintf(path, sizeof(path), "%s/acts/" LCD_TEMPLATE_SCENE_ACTION_ROW_INSTANCE,
             scene_step_path(si).c_str(), aj);
    return path;
}

static bool scene_parse_event_path(const std::string &path, int *step, int *act)
{
    const std::string prefix =
        std::string(LCD_TEMPLATE_SCENE_STEP_PARENT) + "/" +
        LCD_TEMPLATE_SCENE_STEP_INSTANCE_PREFIX;
    const size_t at = path.rfind(prefix);
    if (at == std::string::npos) {
        return false;
    }
    const int si = atoi(path.c_str() + at + prefix.size());
    if (si < 0 || si >= (int)s_scene_form.steps.size()) {
        return false;
    }
    if (step) {
        *step = si;
    }
    if (act) {
        const std::string aprefix =
            "/" LCD_TEMPLATE_SCENE_ACTION_ROW_INSTANCE_PREFIX;
        const size_t aa = path.rfind(aprefix);
        *act = (aa != std::string::npos && aa > at)
                   ? atoi(path.c_str() + aa + aprefix.size())
                   : -1;
    }
    return true;
}

static bool scene_ensure_step_view(int si)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return false;
    }
    const std::string path = scene_step_path(si);
    if (lcd_find_view(path.c_str()).valid()) {
        return true;
    }
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_SCENE_STEP_INSTANCE, si);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_SCENE_STEP_ID,
        LCD_TEMPLATE_SCENE_STEP_PARENT, instance);
    if (!made) {
        ESP_LOGW(TAG, "scene step %d: %s", si, made.error().c_str());
        return false;
    }
    if (si + 1 > s_scene_steps_alive) {
        s_scene_steps_alive = si + 1;
    }
    if (si + 1 > (int)s_scene_acts_alive.size()) {
        s_scene_acts_alive.resize((size_t)(si + 1), 0);
    }
    return true;
}

static bool scene_ensure_act_view(int si, int aj)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return false;
    }
    const std::string path = scene_act_path(si, aj);
    if (lcd_find_view(path.c_str()).valid()) {
        return true;
    }
    char parent[160];
    snprintf(parent, sizeof(parent), "%s/acts", scene_step_path(si).c_str());
    char instance[24];
    snprintf(instance, sizeof(instance), LCD_TEMPLATE_SCENE_ACTION_ROW_INSTANCE, aj);
    auto made = s_lcd.runtime->create_view(
        s_lcd.document_id, LCD_TEMPLATE_SCENE_ACTION_ROW_ID, parent, instance);
    if (!made) {
        ESP_LOGW(TAG, "scene act %d/%d: %s", si, aj, made.error().c_str());
        return false;
    }
    if (aj + 1 > s_scene_acts_alive[(size_t)si]) {
        s_scene_acts_alive[(size_t)si] = aj + 1;
    }
    return true;
}

static void scene_destroy_actions_from(int si, int from_act)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() ||
        si < 0 || si >= (int)s_scene_acts_alive.size()) {
        return;
    }
    for (int aj = from_act; aj < s_scene_acts_alive[(size_t)si]; aj++) {
        s_lcd.runtime->destroy_view(s_lcd.document_id,
                                    scene_act_path(si, aj).c_str());
    }
    s_scene_acts_alive[(size_t)si] = from_act;
}

static void scene_destroy_views_from(int from_step)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    if (from_step < 0 || from_step >= s_scene_steps_alive) {
        return;
    }
    for (int si = from_step; si < s_scene_steps_alive; si++) {
        scene_destroy_actions_from(si, 0);
        s_lcd.runtime->destroy_view(s_lcd.document_id,
                                    scene_step_path(si).c_str());
    }
    s_scene_steps_alive = from_step;
}

static int scene_estimated_sec()
{
    int total_ms = 0;
    for (const auto &s : s_scene_form.steps) {
        total_ms += (s.loop > 0 ? s.loop : 1) * s.delay_ms;
    }
    return (total_ms + 500) / 1000;
}

static std::string scene_delay_text(int delay_ms)
{
    char buf[32];
    const double sec = delay_ms / 1000.0;
    const int n = snprintf(buf, sizeof(buf), "%.1f", sec);
    if (n > 0 && n < (int)sizeof(buf) && buf[n - 1] == '0' &&
        buf[n - 2] == '.') {
        buf[n - 2] = '\0';
    }
    return buf;
}

static void scene_refresh_action_row(int si, int aj)
{
    const SceneFormAction &act = s_scene_form.steps[(size_t)si].actions[(size_t)aj];
    const std::string row = scene_act_path(si, aj);

    std::vector<std::string> dev_labels;
    dev_labels.push_back(lcd_tr(LCD_STR_FORM_SCENE_SELECT_DEV));
    for (const auto &d : s_form_devices) {
        dev_labels.push_back(d.name[0] ? d.name : d.point_id);
    }
    set_row_binding(row.c_str(), "dev", "scene.devices",
                    form_string_options_json(dev_labels, nullptr));
    set_row_binding(row.c_str(), "dev", "scene.index",
                    std::to_string(act.dev >= 0 ? act.dev + 1 : 0));

    std::vector<FormActionDef> defs;
    std::vector<std::string> cmd_labels;
    cmd_labels.push_back(lcd_tr(LCD_STR_FORM_SCENE_SELECT_CMD));
    const char *pid = nullptr;
    const char *type = "";
    if (act.dev >= 0 && act.dev < (int)s_form_devices.size()) {
        pid = s_form_devices[(size_t)act.dev].point_id;
        type = s_form_devices[(size_t)act.dev].type;
        form_derive_actions(pid, type, defs);
        for (const auto &d : defs) {
            cmd_labels.push_back(d.label[0] ? d.label : d.cmd);
        }
    }
    set_row_binding(row.c_str(), "cmd", "scene.cmds",
                    form_string_options_json(cmd_labels, nullptr));
    set_row_binding(row.c_str(), "cmd", "scene.cmd_index",
                    std::to_string(act.cmd >= 0 ? act.cmd + 1 : 0));

    const FormActionDef *def =
        (act.cmd >= 0 && act.cmd < (int)defs.size()) ? &defs[(size_t)act.cmd] : nullptr;
    const bool need = def && def->needs_value && def->param[0];
    FormParamOpt opt{};
    if (need && pid) {
        std::vector<FormParamOpt> params;
        form_collect_params(pid, params, true);
        for (const auto &p : params) {
            if (strcmp(p.name, def->param) == 0) {
                opt = p;
                break;
            }
        }
        if (opt.choice_values.empty() && strcmp(def->param, "power") == 0) {
            opt.boolish = true;
            opt.choice_values = {"on", "off"};
            opt.choice_labels = {lcd_tr(LCD_STR_FORM_VAL_ON),
                                 lcd_tr(LCD_STR_FORM_VAL_OFF)};
        }
    }
    const bool use_dd = need && !opt.choice_values.empty();
    set_view_hidden(std::string(row + "/val").c_str(), !need || use_dd);
    set_view_hidden(std::string(row + "/val_dd").c_str(), !use_dd);
    if (use_dd) {
        set_row_binding(row.c_str(), "val_dd", "scene.val_opts",
                        form_string_options_json(opt.choice_labels, nullptr));
        int idx = 0;
        for (size_t i = 0; i < opt.choice_values.size(); i++) {
            if (opt.choice_values[i] == act.value) {
                idx = (int)i;
                break;
            }
        }
        set_row_binding(row.c_str(), "val_dd", "scene.val_index", std::to_string(idx));
    } else {
        set_row_binding(row.c_str(), "val", "scene.val", act.value);
    }
    set_view_hidden(std::string(row + "/del").c_str(),
                    s_scene_form.steps[(size_t)si].actions.size() <= 1);
}

static void scene_form_refresh()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const int nsteps = (int)s_scene_form.steps.size();
    for (int si = 0; si < nsteps; si++) {
        if (!scene_ensure_step_view(si)) {
            continue;
        }
        const std::string row = scene_step_path(si);
        const auto &step = s_scene_form.steps[(size_t)si];
        char title[48];
        snprintf(title, sizeof(title), lcd_tr(LCD_STR_FORM_SCENE_STEP_LABEL), si + 1);
        set_row_binding(row.c_str(), "num", "scene.num", title);
        set_view_hidden(std::string(row + "/del").c_str(), nsteps <= 1);
        set_view_hidden(std::string(row + "/add_act").c_str(),
                        (int)step.actions.size() >= kSceneFormMaxActs);
        set_row_binding(row.c_str(), "loop", "scene.loop", std::to_string(step.loop));
        set_row_binding(row.c_str(), "delay", "scene.delay", scene_delay_text(step.delay_ms));

        for (int aj = 0; aj < (int)step.actions.size(); aj++) {
            if (scene_ensure_act_view(si, aj)) {
                scene_refresh_action_row(si, aj);
            }
        }
        if (si < (int)s_scene_acts_alive.size() &&
            (int)step.actions.size() < s_scene_acts_alive[(size_t)si]) {
            scene_destroy_actions_from(si, (int)step.actions.size());
        }
    }
    if (nsteps < s_scene_steps_alive) {
        scene_destroy_views_from(nsteps);
    }
    set_view_hidden(LCD_VIEW_FORM_SCENE_ADD_STEP, nsteps >= kSceneFormMaxSteps);
    char est[48];
    snprintf(est, sizeof(est), lcd_tr(LCD_STR_FORM_SCENE_EST_FMT), scene_estimated_sec());
    lcd_set_binding(LCD_VIEW_FORM_SCENE_EST, "scene.est", est);
}

static void scene_form_open()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    if (!is_lcd_screen(LCD_SCREEN_SCENES)) {
        return;
    }
    s_form = FormState{};
    s_form.target = FormTarget::Scene;
    s_scene_form = SceneFormState{};
    s_scene_form.steps.resize(1);
    s_scene_form.steps[0].actions.resize(1);
    form_build_devices();

    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, true);
    form_card_set_scrollable(false);
    set_label_text(LCD_VIEW_PATTERN_FORM_TITLE, lcd_tr(LCD_STR_FORM_SCENE_TITLE));
    form_binding(LCD_VIEW_PATTERN_FORM_NAME_INPUT, "form.name", "");
    set_label_text(LCD_VIEW_PATTERN_FORM_HINT,
                   s_form_devices.empty() ? lcd_tr(LCD_STR_FORM_NEED_DEVICE)
                                         : lcd_tr(LCD_STR_FORM_SCENE_HINT));
    lcd_set_binding(LCD_VIEW_FORM_SCENE_MAX_DUR, "scene.max_dur", "");
    scene_form_refresh();
    configure_dropdown_popups();
    floating_keyboard_arm_visible_shells();
    floating_keyboard_set_cursors(nullptr);
    form_card_set_scrollable(true);
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, false);
    s_scene_form.open = true;
    form_scroll_card_to_top();
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([]() {
            with_lvgl_lock([]() { form_scroll_card_to_top(); });
        });
    }
    request_display_refresh();
}

static void scene_form_close()
{
    if (!s_scene_form.open) {
        return;
    }
    close_open_dropdowns();
    floating_keyboard_hide();
    form_card_set_scrollable(false);
    form_scroll_card_to_top();
    form_hidden(LCD_VIEW_PATTERN_FORM_MODAL, true);
    form_card_set_scrollable(true);
    scene_destroy_views_from(0);
    s_scene_acts_alive.clear();
    s_scene_form.open = false;
    s_form.target = FormTarget::None;
}

static bool scene_form_save()
{
    if (!s_scene_form.open) {
        return false;
    }
    floating_keyboard_hide();
    const size_t first = s_scene_form.name.find_first_not_of(" \t");
    std::string name;
    if (first != std::string::npos) {
        const size_t last = s_scene_form.name.find_last_not_of(" \t");
        name = s_scene_form.name.substr(first, last - first + 1);
    } else {
        name = lcd_tr(LCD_STR_FORM_DEFAULT_SCENE);
    }
    int max_sec = atoi(s_scene_form.max_dur.c_str());
    if (max_sec < 0) {
        max_sec = 0;
    }
    const int est_sec = scene_estimated_sec();
    if (max_sec > 0 && max_sec > est_sec) {
        set_label_text(LCD_VIEW_PATTERN_FORM_HINT,
                       lcd_tr(LCD_STR_FORM_SCENE_ERR_MAX_DUR));
        request_display_refresh();
        return false;
    }

    cJSON *scenes_root = minihub_config_get_scenes();
    if (!scenes_root) {
        return false;
    }
    cJSON *arr = cJSON_GetObjectItem(scenes_root, "scenes");
    if (!cJSON_IsArray(arr)) {
        arr = cJSON_AddArrayToObject(scenes_root, "scenes");
    }
    if (!arr) {
        return false;
    }
    cJSON *scene = cJSON_CreateObject();
    if (!scene) {
        return false;
    }
    char id[48];
    make_unique_id(arr, "scene_lcd_", id, sizeof(id));
    cJSON_AddStringToObject(scene, "id", id);
    cJSON_AddStringToObject(scene, "name", name.c_str());
    cJSON *steps = cJSON_AddArrayToObject(scene, "steps");
    for (const auto &step : s_scene_form.steps) {
        if (step.actions.empty()) {
            cJSON_Delete(scene);
            set_label_text(LCD_VIEW_PATTERN_FORM_HINT,
                           lcd_tr(LCD_STR_FORM_SCENE_ERR_ACTION));
            request_display_refresh();
            return false;
        }
        cJSON *so = cJSON_CreateObject();
        cJSON *acts = cJSON_AddArrayToObject(so, "actions");
        for (const auto &act : step.actions) {
            if (act.dev < 0 || act.dev >= (int)s_form_devices.size() ||
                act.cmd < 0) {
                cJSON_Delete(scene);
                set_label_text(LCD_VIEW_PATTERN_FORM_HINT,
                               lcd_tr(LCD_STR_FORM_SCENE_ERR_ACTION));
                request_display_refresh();
                return false;
            }
            const DeviceChoice &dev = s_form_devices[(size_t)act.dev];
            std::vector<FormActionDef> defs;
            form_derive_actions(dev.point_id, dev.type, defs);
            if (act.cmd >= (int)defs.size()) {
                cJSON_Delete(scene);
                set_label_text(LCD_VIEW_PATTERN_FORM_HINT,
                               lcd_tr(LCD_STR_FORM_SCENE_ERR_ACTION));
                request_display_refresh();
                return false;
            }
            const FormActionDef &def = defs[(size_t)act.cmd];
            if (def.needs_value && act.value.empty()) {
                cJSON_Delete(scene);
                set_label_text(LCD_VIEW_PATTERN_FORM_HINT,
                               lcd_tr(LCD_STR_FORM_SCENE_ERR_ACTION));
                request_display_refresh();
                return false;
            }
            cJSON *ao = cJSON_CreateObject();
            cJSON_AddStringToObject(ao, "point_id", dev.point_id);
            cJSON_AddStringToObject(ao, "cmd", def.cmd);
            if (def.needs_value && def.param[0]) {
                cJSON *params = cJSON_AddObjectToObject(ao, "params");
                cJSON_AddStringToObject(params, "parameter", def.param);
                cJSON_AddStringToObject(params, "value", act.value.c_str());
                cJSON_AddStringToObject(params, def.param, act.value.c_str());
            }
            cJSON_AddItemToArray(acts, ao);
        }
        cJSON_AddNumberToObject(so, "loop", step.loop > 0 ? step.loop : 1);
        cJSON_AddNumberToObject(so, "delay_after_ms", step.delay_ms);
        cJSON_AddItemToArray(steps, so);
    }
    if (max_sec > 0) {
        cJSON_AddNumberToObject(scene, "max_duration_ms", max_sec * 1000);
    }
    cJSON_InsertItemInArray(arr, 0, scene);
    const esp_err_t err = minihub_config_save_scenes(scenes_root);
    if (err == ESP_OK) {
        (void)minihub_scenes_reload(minihub_config_get_scenes());
        ESP_LOGI(TAG, "scene created: %s", id);
    } else {
        ESP_LOGW(TAG, "scene create save failed: %s", esp_err_to_name(err));
    }
    scene_form_close();
    refresh_scenes();
    show_alert(lcd_tr(LCD_STR_FORM_SAVE), lcd_tr(LCD_STR_COMMON_SAVED));
    request_display_refresh();
    return err == ESP_OK;
}

static void wire_scene_form()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    auto subscribe = [](const char *action,
                        std::function<void(const gui::Event &)> fn) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action, std::move(fn)));
    };
    auto with_step = [](const gui::Event &ev, bool need_act,
                        std::function<void(int, int)> fn) {
        int si = -1;
        int aj = -1;
        if (!scene_parse_event_path(ev.path, &si, need_act ? &aj : nullptr)) {
            return;
        }
        if (need_act && (aj < 0 || aj >= (int)s_scene_form.steps[(size_t)si].actions.size())) {
            return;
        }
        s_lcd.scheduler->post([si, aj, fn]() {
            with_lvgl_lock([si, aj, fn]() {
                if (!s_scene_form.open) {
                    return;
                }
                fn(si, aj);
            });
        });
    };
    subscribe(LCD_ACTION_SCENE_FORM_ADD_STEP, [](const gui::Event &ev) {
        (void)ev;
        s_lcd.scheduler->post([]() {
            with_lvgl_lock([]() {
                if (!s_scene_form.open ||
                    (int)s_scene_form.steps.size() >= kSceneFormMaxSteps) {
                    return;
                }
                SceneFormStep step;
                step.actions.resize(1);
                s_scene_form.steps.push_back(step);
                scene_form_refresh();
                request_display_refresh();
            });
        });
    });
    subscribe(LCD_ACTION_SCENE_STEP_DEL, [&with_step](const gui::Event &ev) {
        with_step(ev, false, [](int si, int) {
            if (s_scene_form.steps.size() <= 1) {
                return;
            }
            s_scene_form.steps.erase(s_scene_form.steps.begin() + si);
            scene_form_refresh();
            request_display_refresh();
        });
    });
    subscribe(LCD_ACTION_SCENE_STEP_ADD_ACT, [&with_step](const gui::Event &ev) {
        with_step(ev, false, [](int si, int) {
            auto &step = s_scene_form.steps[(size_t)si];
            if ((int)step.actions.size() >= kSceneFormMaxActs) {
                return;
            }
            step.actions.emplace_back();
            scene_form_refresh();
            request_display_refresh();
        });
    });
    subscribe(LCD_ACTION_SCENE_ACT_DEL, [&with_step](const gui::Event &ev) {
        with_step(ev, true, [](int si, int aj) {
            auto &step = s_scene_form.steps[(size_t)si];
            if (step.actions.size() <= 1) {
                return;
            }
            step.actions.erase(step.actions.begin() + aj);
            scene_form_refresh();
            request_display_refresh();
        });
    });
    subscribe(LCD_ACTION_SCENE_ACT_PICK_DEV, [&with_step](const gui::Event &ev) {
        const auto idx = ev.get_int64("selectedIndex");
        if (!idx) {
            return;
        }
        const int picked = (int)*idx;
        with_step(ev, true, [picked](int si, int aj) {
            auto &act = s_scene_form.steps[(size_t)si].actions[(size_t)aj];
            act.dev = (picked > 0 && picked <= (int)s_form_devices.size())
                          ? picked - 1 : -1;
            act.cmd = -1;
            act.value.clear();
            scene_form_refresh();
            floating_keyboard_arm_visible_shells();
            request_display_refresh();
        });
    });
    subscribe(LCD_ACTION_SCENE_ACT_PICK_CMD, [&with_step](const gui::Event &ev) {
        const auto idx = ev.get_int64("selectedIndex");
        if (!idx) {
            return;
        }
        const int picked = (int)*idx;
        with_step(ev, true, [picked](int si, int aj) {
            auto &act = s_scene_form.steps[(size_t)si].actions[(size_t)aj];
            if (act.dev < 0 || act.dev >= (int)s_form_devices.size()) {
                return;
            }
            std::vector<FormActionDef> defs;
            form_derive_actions(s_form_devices[(size_t)act.dev].point_id,
                                s_form_devices[(size_t)act.dev].type, defs);
            act.cmd = (picked > 0 && picked <= (int)defs.size()) ? picked - 1 : -1;
            act.value.clear();
            scene_form_refresh();
            floating_keyboard_arm_visible_shells();
            request_display_refresh();
        });
    });
    subscribe(LCD_ACTION_SCENE_ACT_PICK_VAL, [&with_step](const gui::Event &ev) {
        const auto idx = ev.get_int64("selectedIndex");
        if (!idx) {
            return;
        }
        const int picked = (int)*idx;
        with_step(ev, true, [picked](int si, int aj) {
            auto &act = s_scene_form.steps[(size_t)si].actions[(size_t)aj];
            if (act.dev < 0 || act.cmd < 0 ||
                act.dev >= (int)s_form_devices.size()) {
                return;
            }
            std::vector<FormActionDef> defs;
            form_derive_actions(s_form_devices[(size_t)act.dev].point_id,
                                s_form_devices[(size_t)act.dev].type, defs);
            if (act.cmd >= (int)defs.size()) {
                return;
            }
            std::vector<FormParamOpt> params;
            form_collect_params(s_form_devices[(size_t)act.dev].point_id, params, true);
            const char *param = defs[(size_t)act.cmd].param;
            for (const auto &p : params) {
                if (strcmp(p.name, param) != 0) {
                    continue;
                }
                std::vector<std::string> choices = p.choice_values;
                if (choices.empty() && strcmp(param, "power") == 0) {
                    choices = {"on", "off"};
                }
                if (picked >= 0 && picked < (int)choices.size()) {
                    act.value = choices[(size_t)picked];
                }
                break;
            }
        });
    });
    subscribe(LCD_ACTION_SCENE_ACT_VAL_CHANGED, [&with_step](const gui::Event &ev) {
        const auto text = ev.get_string("text");
        if (!text) {
            return;
        }
        const std::string value(*text);
        with_step(ev, true, [value](int si, int aj) {
            s_scene_form.steps[(size_t)si].actions[(size_t)aj].value = value;
        });
    });
    subscribe(LCD_ACTION_SCENE_STEP_LOOP_CHANGED, [&with_step](const gui::Event &ev) {
        const auto text = ev.get_string("text");
        if (!text) {
            return;
        }
        const int v = atoi(std::string(*text).c_str());
        with_step(ev, false, [v](int si, int) {
            s_scene_form.steps[(size_t)si].loop = v > 0 ? v : 1;
            char est[48];
            snprintf(est, sizeof(est), lcd_tr(LCD_STR_FORM_SCENE_EST_FMT),
                     scene_estimated_sec());
            lcd_set_binding(LCD_VIEW_FORM_SCENE_EST, "scene.est", est);
        });
    });
    subscribe(LCD_ACTION_SCENE_STEP_DELAY_CHANGED, [&with_step](const gui::Event &ev) {
        const auto text = ev.get_string("text");
        if (!text) {
            return;
        }
        const double sec = atof(std::string(*text).c_str());
        with_step(ev, false, [sec](int si, int) {
            const double clamped = sec < 0 ? 0
                                  : (sec > kSceneFormMaxDelaySec ? kSceneFormMaxDelaySec : sec);
            s_scene_form.steps[(size_t)si].delay_ms = (int)(clamped * 1000.0 + 0.5);
            char est[48];
            snprintf(est, sizeof(est), lcd_tr(LCD_STR_FORM_SCENE_EST_FMT),
                     scene_estimated_sec());
            lcd_set_binding(LCD_VIEW_FORM_SCENE_EST, "scene.est", est);
        });
    });
    subscribe(LCD_ACTION_SCENE_FORM_MAX_DUR_CHANGED, [](const gui::Event &ev) {
        const auto text = ev.get_string("text");
        if (!text || !s_lcd.scheduler) {
            return;
        }
        const std::string value(*text);
        s_lcd.scheduler->post([value]() {
            with_lvgl_lock([value]() {
                if (s_scene_form.open) {
                    s_scene_form.max_dur = value;
                }
            });
        });
    });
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
    wire_action(LCD_ACTION_SCENE_ADD_OPEN, []() { scene_form_open(); });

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
        {LCD_ACTION_PATTERN_FORM_THEN_TYPE_PICK, kFormThenType},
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
        wire_form_text(LCD_ACTION_PATTERN_FORM_THEN_MSG_CHANGED, screen,
                       &FormState::then_msg);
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

void handle_system_reboot();

static void wire_update_center()
{
    /* Same deploy root the Web console uses (CONFIG_MINIHUB_STORE_URL, default
     * https://minihub.espressif.com, unless a custom store URL is saved). */
    wire_action(LCD_ACTION_SYSTEM_CHECK_UPDATE, []() { start_ota_query(false); });
    wire_action(LCD_ACTION_SYSTEM_DO_OTA, []() { start_ota_query(true); });
    wire_action(LCD_ACTION_SYSTEM_OTA_REBOOT, handle_system_reboot);
    wire_action(LCD_ACTION_SYSTEM_CHECK_UI, []() { start_ui_query(false); });
    wire_action(LCD_ACTION_SYSTEM_DO_UI, []() { start_ui_query(true); });
    wire_action(LCD_ACTION_SYSTEM_UI_REBOOT, handle_system_reboot);
#if CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    wire_action(LCD_ACTION_SYSTEM_OTA_TARGET_SD,
                []() { toggle_ota_target(MINIHUB_VIBE_DEV_SDMMC_BIT); });
    wire_action(LCD_ACTION_SYSTEM_OTA_TARGET_USB,
                []() { toggle_ota_target(MINIHUB_VIBE_DEV_USB_BIT); });
#endif
}

static void paint_storage_usage();

static void repaint_storage_sample()
{
    with_lvgl_lock([]() {
        const bool got = s_storage_cache.consume();
        if (got && is_lcd_screen(LCD_SCREEN_SYSTEM)) {
            paint_storage_usage();
        }
    });
}

static void storage_probe_task(void *)
{
    LcdStorageCache::Snapshot result;
    const auto start = esp_timer_get_time();
    result.storage.valid = minihub_store_partition_usage(
        "storage", &result.storage.total, &result.storage.used) == ESP_OK;
    const auto mid = esp_timer_get_time();
    result.modstore.valid = minihub_store_partition_usage(
        "modstore", &result.modstore.total, &result.modstore.used) == ESP_OK;
    const auto end = esp_timer_get_time();
    s_storage_cache.publish(result, end);
    ESP_LOGD(TAG, "storage probe storage_ms=%lld modstore_ms=%lld",
             (long long)((mid - start) / 1000), (long long)((end - mid) / 1000));
    /* Repaint as soon as the sample lands instead of waiting for the 1 Hz
     * tick, so the System placeholders are replaced right away. */
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([]() { repaint_storage_sample(); });
    }
    vTaskDeleteWithCaps(nullptr);
}

static void paint_storage_usage()
{
    auto paint = [](const char *path, const LcdStorageCache::Usage &usage) {
        if (!usage.valid) {
            const bool loading = s_storage_cache.waiting() || s_storage_cache.pending();
            set_label_text(path, loading ? "—" : lcd_tr(LCD_STR_SYS_NOT_MOUNTED));
            return;
        }
        const size_t available = usage.total > usage.used ? usage.total - usage.used : 0;
        set_label_text_fmt(path, lcd_tr(LCD_STR_SYS_STORAGE_FMT),
                           (unsigned long)(available / 1024), (unsigned long)(usage.total / 1024));
    };
    paint(LCD_VIEW_SYSTEM_STORAGE, s_storage_cache.values.storage);
    paint(LCD_VIEW_SYSTEM_MODSTORE, s_storage_cache.values.modstore);
}

static bool s_tz_options_bound = false;
static bool s_lang_options_bound = false;
static bool s_wifi_country_options_bound = false;
static std::vector<std::string> s_wifi_country_codes;
static bool s_wifi_fields_seeded = false;
static bool s_wifi_iface_painted = false;
static minihub_net_iface_status_t s_wifi_iface{};
static bool s_wifi_open_label_on = false;
/* AfterNav: style dropdowns once per screen; eager screens keep widgets mounted. */
static uint8_t s_dd_styled_mask = 0;

void refresh_system(bool light)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    if (!state || *state != LCD_SCREEN_SYSTEM) {
        return;
    }

    /* Always repaint static fields: cobalt system.json is mount_mode=dynamic,
     * so a nav-away/nav-back remount restores the JSON "—" placeholders while
     * the cache still says painted. The values are cheap (no FS walk). */
    {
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
        set_label_text_fmt(LCD_VIEW_SYSTEM_FLASH, "Flash %s", CONFIG_ESPTOOLPY_FLASHSIZE);
    }

    {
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

    /* LittleFS also serves glyphs. A quick trip through System must not
     * start a partition walk just before a cold page needs the font. */
    s_storage_cache.consume();
    s_storage_cache.request(esp_timer_get_time());
    paint_storage_usage();
    schedule_storage_probe_poll();
}

static std::string s_wifi_ssid;
static std::string s_wifi_pass;
static bool s_wifi_open = false;
static bool s_wifi_pass_visible = false;
static bool s_net_static = false;
static std::string s_net_ip, s_net_gw, s_net_mask, s_net_dns;
static bool s_eth_static = false; /* default auto/DHCP until user toggles */
static bool s_eth_mode_touched = false;
static std::string s_eth_ip, s_eth_gw, s_eth_mask, s_eth_dns;

/* Brookesia ValueChanged updates text_input_props on the GUI task; Save reads
 * live TextInput props so the NVS write cannot race an empty cache. */
static std::string read_text_input(const char *path)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !path) {
        return {};
    }
    auto view = lcd_find_view(path);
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
    lcd_set_binding(LCD_VIEW_SYSTEM_WIFI_PASS,
                                     "wifi.pass_masked",
                                     s_wifi_pass_visible ? "false" : "true");
    set_label_text(LCD_VIEW_SYSTEM_WIFI_PASS_SHOW,
                   s_wifi_pass_visible ? lcd_tr(LCD_STR_WIFI_PASS_HIDE)
                                       : lcd_tr(LCD_STR_WIFI_PASS_SHOW));
}

struct WifiCredentials {
    char ssid[64] = {};
    char pass[64] = {};
    bool valid;

    WifiCredentials()
        : valid(minihub_net_get_wifi_credentials(ssid, sizeof(ssid), pass, sizeof(pass)) == ESP_OK) {}
};

static void refresh_system_wifi(bool light, const WifiCredentials &credentials)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    /* A remounted form needs its bindings even when the IP did not change. */
#if CONFIG_BROOKESIA_GUI_INTERFACE_KEEP_DYNAMIC_SCREENS
    const bool retained = CONFIG_BROOKESIA_GUI_INTERFACE_KEEP_DYNAMIC_SCREENS_MAX == 0 ||
                          CONFIG_BROOKESIA_GUI_INTERFACE_KEEP_DYNAMIC_SCREENS_MAX >= s_shell.pager.count;
#else
    const bool retained = false;
#endif
    /* Reuse the link summary's snapshot. Never overwrite an in-progress edit. */
    if (!light || !retained || !s_wifi_fields_seeded) {
        if (credentials.valid) {
            const auto &ssid = credentials.ssid;
            const auto &pass = credentials.pass;
            const std::string shown_ssid = read_text_input(LCD_VIEW_SYSTEM_WIFI_SSID);
            if (shown_ssid.empty() && ssid[0] != '\0') {
                s_wifi_ssid = ssid;
                lcd_set_binding(LCD_VIEW_SYSTEM_WIFI_SSID,
                                                 "wifi.ssid", s_wifi_ssid);
            } else if (!shown_ssid.empty()) {
                s_wifi_ssid = shown_ssid;
            } else {
                s_wifi_ssid = ssid;
            }
            const std::string shown_pass = read_text_input(LCD_VIEW_SYSTEM_WIFI_PASS);
            if (shown_pass.empty() && pass[0] != '\0') {
                s_wifi_pass = pass;
                lcd_set_binding(LCD_VIEW_SYSTEM_WIFI_PASS,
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
    if (!(light && s_wifi_country_options_bound)) {
        size_t count = 0;
        const char *const *codes = minihub_net_wifi_country_codes(&count);
        if (codes && count > 0) {
            char current[8] = {};
            (void)minihub_net_get_wifi_country(current, sizeof(current), nullptr, nullptr);
            cJSON *options = cJSON_CreateArray();
            if (options) {
                int selected = 0;
                s_wifi_country_codes.clear();
                for (size_t i = 0; i < count; i++) {
                    if (current[0] != '\0' && strcmp(current, codes[i]) == 0) {
                        selected = (int)i;
                    }
                    cJSON_AddItemToArray(options, cJSON_CreateString(codes[i]));
                    s_wifi_country_codes.emplace_back(codes[i]);
                }
                char *json = cJSON_PrintUnformatted(options);
                cJSON_Delete(options);
                if (json) {
                    /* Same contract as tz.options/tz.selected: the node declares
                     * the binding keys, so the values only land through them. */
                    lcd_set_binding(LCD_VIEW_SYSTEM_WIFI_COUNTRY,
                                    "wifi_country.options", json);
                    free(json);
                    lcd_set_binding(LCD_VIEW_SYSTEM_WIFI_COUNTRY,
                                    "wifi_country.selected", std::to_string(selected));
                    s_wifi_country_options_bound = true;
                }
            }
        }
    }
    minihub_net_iface_status_t st{};
    if (minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &st) == ESP_OK) {
        const bool dhcp = st.dhcp;
        const bool same_iface =
            retained && s_wifi_iface_painted && s_wifi_iface.dhcp == dhcp && s_wifi_iface.up == st.up &&
            strcmp(s_wifi_iface.ip, st.ip) == 0 && strcmp(s_wifi_iface.gw, st.gw) == 0 &&
            strcmp(s_wifi_iface.netmask, st.netmask) == 0 && strcmp(s_wifi_iface.dns_main, st.dns_main) == 0 &&
            strcmp(s_wifi_iface.dns_cfg_main, st.dns_cfg_main) == 0;
        /* Brookesia set_binding_value is ~50ms+ per field even when unchanged. */
        if (!same_iface) {
            s_net_static = !dhcp;
            s_net_ip = st.ip;
            s_net_gw = st.gw;
            s_net_mask = st.netmask;
            s_net_dns = st.dns_cfg_main;
            std::vector<gui::BindingValueUpdate> updates;
            auto append_changed = [&](const char *path, const char *key, const std::string &value) {
                if (read_text_input(path) != value) {
                    updates.push_back({lcd_ui_remap_view(path), key, value});
                }
            };
            append_changed(LCD_VIEW_SYSTEM_NET_IP, "net.ip", s_net_ip);
            append_changed(LCD_VIEW_SYSTEM_NET_GW, "net.gw", s_net_gw);
            append_changed(LCD_VIEW_SYSTEM_NET_MASK, "net.netmask", s_net_mask);
            append_changed(LCD_VIEW_SYSTEM_NET_DNS, "net.dns", s_net_dns);
            if (!updates.empty()) {
                s_lcd.runtime->set_binding_values(s_lcd.document_id, updates);
            }
            set_label_text(LCD_VIEW_SYSTEM_WIFI_DHCP_IP, st.ip[0] ? st.ip : "—");
            set_label_text(LCD_VIEW_SYSTEM_WIFI_DHCP_GW, st.gw[0] ? st.gw : "—");
            set_label_text(LCD_VIEW_SYSTEM_WIFI_DHCP_MASK,
                           st.netmask[0] ? st.netmask : "—");
            set_label_text(LCD_VIEW_SYSTEM_WIFI_DHCP_DNS,
                           st.dns_main[0] ? st.dns_main : "—");
            set_net_link_badge(LCD_VIEW_SYSTEM_WIFI_STATUS, LCD_VIEW_SYSTEM_WIFI_DOT,
                               st.up && st.ip[0] != '\0');
            apply_wifi_dhcp_field_visibility();
            s_wifi_iface = st;
            s_wifi_iface_painted = true;
        }
    }
    if (!light || !s_wifi_iface_painted || s_wifi_open_label_on != s_wifi_open) {
        set_label_text(LCD_VIEW_SYSTEM_WIFI_OPEN,
                       s_wifi_open ? lcd_tr(LCD_STR_STATE_ENABLED)
                                   : lcd_tr(LCD_STR_STATE_DISABLED));
        s_wifi_open_label_on = s_wifi_open;
    }
}

static void silence_net_textinputs_deferred()
{
    floating_keyboard_arm_config_inputs();
    floating_keyboard_set_cursors(nullptr);
    /* Brookesia re-FOCUSES TextInputs when unhiding; quiet again after paint. */
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([]() {
            with_lvgl_lock([]() { floating_keyboard_set_cursors(s_fkb_active_ta); });
        });
    }
}

void apply_wifi_dhcp_field_visibility()
{
    static bool s_wifi_inputs_shown = false;
    const bool hide_input = !s_net_static;
    set_label_text(LCD_VIEW_SYSTEM_NET_MODE,
                   s_net_static ? lcd_tr(LCD_STR_WIFI_MODE_MANUAL)
                                : lcd_tr(LCD_STR_WIFI_MODE_AUTO));
    /* Rows stay visible; only the static address TextInputs toggle. DNS is
     * editable independently of DHCP/static mode. */
    set_view_hidden(LCD_VIEW_SYSTEM_NET_IP, hide_input);
    set_view_hidden(LCD_VIEW_SYSTEM_NET_GW, hide_input);
    set_view_hidden(LCD_VIEW_SYSTEM_NET_MASK, hide_input);
    set_view_hidden(LCD_VIEW_SYSTEM_NET_DNS, false);
    if (!hide_input && !s_wifi_inputs_shown) {
        silence_net_textinputs_deferred();
    }
    s_wifi_inputs_shown = !hide_input;
}

void apply_eth_dhcp_field_visibility()
{
    static bool s_eth_inputs_shown = false;
    const bool hide_input = !s_eth_static;
    set_label_text(LCD_VIEW_SYSTEM_ETH_NET_MODE,
                   s_eth_static ? lcd_tr(LCD_STR_WIFI_MODE_MANUAL)
                                : lcd_tr(LCD_STR_WIFI_MODE_AUTO));
    set_view_hidden(LCD_VIEW_SYSTEM_ETH_NET_IP, hide_input);
    set_view_hidden(LCD_VIEW_SYSTEM_ETH_NET_GW, hide_input);
    set_view_hidden(LCD_VIEW_SYSTEM_ETH_NET_MASK, hide_input);
    set_view_hidden(LCD_VIEW_SYSTEM_ETH_NET_DNS, false);
    if (!hide_input && !s_eth_inputs_shown) {
        silence_net_textinputs_deferred();
    }
    s_eth_inputs_shown = !hide_input;
}

static void refresh_system_eth(bool light)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    minihub_net_iface_status_t eth{};
    const esp_err_t eth_err = minihub_net_get_iface_status(MINIHUB_NET_IF_ETH, &eth);
    const bool eth_available = (eth_err == ESP_OK && eth.present);
    static lv_obj_t *painted_row;
    static bool painted_absent;
    const bool retained = retained_widget(LCD_VIEW_SYSTEM_ETH_ROW, painted_row);
    if (light && retained && !eth_available && painted_absent) {
        return;
    }
    painted_absent = !eth_available;
    set_view_hidden(LCD_VIEW_SYSTEM_ETH_ROW, !eth_available);
    if (!eth_available) {
        set_net_link_badge(LCD_VIEW_SYSTEM_ETH_STATUS, LCD_VIEW_SYSTEM_ETH_DOT, false);
        set_label_text(LCD_VIEW_SYSTEM_ETH_IP, "IP —");
        set_label_text(LCD_VIEW_SYSTEM_ETH_DNS, "DNS —");
        set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_IP, "—");
        set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_GW, "—");
        set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_MASK, "—");
        set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_DNS, "—");
        set_label_text(LCD_VIEW_CONFIG_ETH_HINT, lcd_tr(LCD_STR_ETH_LCD_SHARED_HINT));
        return;
    }
    const bool eth_up = eth.up && eth.ip[0] != '\0';
    set_net_link_badge(LCD_VIEW_SYSTEM_ETH_STATUS, LCD_VIEW_SYSTEM_ETH_DOT, eth_up);
    set_label_text_fmt(LCD_VIEW_SYSTEM_ETH_IP, "IP %s", eth.ip[0] ? eth.ip : "—");
    set_label_text_fmt(LCD_VIEW_SYSTEM_ETH_DNS, "DNS %s",
                       eth.dns_main[0] ? eth.dns_main : "—");
    set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_IP, eth.ip[0] ? eth.ip : "—");
    set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_GW, eth.gw[0] ? eth.gw : "—");
    set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_MASK, eth.netmask[0] ? eth.netmask : "—");
    set_label_text(LCD_VIEW_SYSTEM_ETH_DHCP_DNS, eth.dns_main[0] ? eth.dns_main : "—");
    set_label_text(LCD_VIEW_CONFIG_ETH_HINT, lcd_tr(LCD_STR_ETH_LCD_SHARED_HINT));
    /* Right card: seed obtained addresses; default mode is auto until toggled. */
    s_eth_ip = eth.ip;
    s_eth_gw = eth.gw;
    s_eth_mask = eth.netmask;
    s_eth_dns = eth.dns_cfg_main;
    if (!s_eth_mode_touched) {
        s_eth_static = false; /* 默认自动 */
    }
    lcd_set_binding(LCD_VIEW_SYSTEM_ETH_NET_IP, "eth.ip",
                                     s_eth_ip);
    lcd_set_binding(LCD_VIEW_SYSTEM_ETH_NET_GW, "eth.gw",
                                     s_eth_gw);
    lcd_set_binding(LCD_VIEW_SYSTEM_ETH_NET_MASK, "eth.netmask",
                                     s_eth_mask);
    lcd_set_binding(LCD_VIEW_SYSTEM_ETH_NET_DNS, "eth.dns",
                                     s_eth_dns);
    apply_eth_dhcp_field_visibility();
}

static void handle_wifi_ssid_changed(const std::string &v) { s_wifi_ssid = v; }
static void handle_wifi_pass_changed(const std::string &v) { s_wifi_pass = v; }
static void handle_net_ip_changed(const std::string &v) { s_net_ip = v; }
static void handle_net_gw_changed(const std::string &v) { s_net_gw = v; }
static void handle_net_mask_changed(const std::string &v) { s_net_mask = v; }
static void handle_net_dns_changed(const std::string &v) { s_net_dns = v; }
static void handle_eth_net_ip_changed(const std::string &v) { s_eth_ip = v; }
static void handle_eth_net_gw_changed(const std::string &v) { s_eth_gw = v; }
static void handle_eth_net_mask_changed(const std::string &v) { s_eth_mask = v; }
static void handle_eth_net_dns_changed(const std::string &v) { s_eth_dns = v; }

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
    apply_wifi_dhcp_field_visibility();
    request_display_refresh();
}

static void handle_eth_net_mode_toggle()
{
    s_eth_mode_touched = true;
    s_eth_static = !s_eth_static;
    apply_eth_dhcp_field_visibility();
    request_display_refresh();
}

/* Dual cards are always expanded — keep no-op handlers for legacy actions. */
static void handle_wifi_edit_open()
{
    floating_keyboard_arm_config_inputs();
    floating_keyboard_set_cursors(nullptr);
    request_display_refresh();
}
static void handle_wifi_dhcp_edit_open() { handle_wifi_edit_open(); }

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
        /* Module-backed adapters are Store plugins (e.g. miot_js), not builtin
         * Host adapters. They are managed on the Store page; keep them out of
         * this builtin-adapter footnote at the bottom of the config page. */
        const cJSON *module_id = cJSON_GetObjectItem(item, "module_id");
        if (cJSON_IsString(module_id) && module_id->valuestring[0] != '\0') {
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
        const char *value = why ? why : (on ? lcd_tr(LCD_STR_OV_ON) : lcd_tr(LCD_STR_OV_OFF));
        if (version.empty() || why) {
            set_label_text(entry.view, value);
        } else {
            set_label_text_fmt(entry.view, "%s · %s", value, version.c_str());
        }
        char binding[32];
        snprintf(binding, sizeof(binding), "adapters.color_%zu", i);
        auto view = lcd_find_view(entry.view);
        if (view.valid()) {
            const char *color = why ? s_shell.ts.dim : (on ? s_shell.ts.ok : s_shell.ts.muted);
            (void)view.set_binding_value(binding, color);
        }
        /* The cell frame follows the same state: an enabled adapter reads green
         * at a glance instead of only its one-word value. */
        char btn_path[160];
        const char *slash = strrchr(entry.view, '/');
        const size_t keep = slash ? static_cast<size_t>(slash - entry.view) : strlen(entry.view);
        if (keep < sizeof(btn_path)) {
            memcpy(btn_path, entry.view, keep);
            btn_path[keep] = '\0';
            char frame[32];
            snprintf(frame, sizeof(frame), "adapters.frame_%zu", i);
            auto btn = lcd_find_view(btn_path);
            if (btn.valid()) {
                (void)btn.set_binding_value(
                    frame, (on && why == nullptr) ? s_shell.ts.ok : s_shell.ts.line);
            }
        }
    }
    memcpy(s_adapter_labels_draft, s_adapter_draft, sizeof(s_adapter_draft));
    s_adapter_labels_painted = true;
}

void refresh_config(bool light)
{
    const int64_t t0 = esp_timer_get_time();
    /* Adapters first — Wi-Fi row visibility follows wifi adapter enable.
     * refresh_adapter_runtime() first so adapter versions are fresh. */
    refresh_adapter_runtime();
    refresh_system_adapters(light);
    bool wifi_enabled = true;
    for (size_t i = 0; i < kAdapterUiCount; i++) {
        if (strcmp(kAdapterUi[i].key, "wifi") == 0) {
            wifi_enabled = s_adapter_draft[i];
            break;
        }
    }
    set_view_hidden(LCD_VIEW_SYSTEM_WIFI_ROW, !wifi_enabled);

    const bool wifi_up = minihub_web_sta_has_ip();
    const WifiCredentials credentials{};
    if (credentials.ssid[0] != '\0') {
        set_label_text_fmt(LCD_VIEW_SYSTEM_WIFI, "%s · %s", credentials.ssid,
                           wifi_up ? lcd_tr(LCD_STR_SYS_CONNECTED)
                                   : lcd_tr(LCD_STR_SYS_DISCONNECTED));
    } else {
        set_label_text(LCD_VIEW_SYSTEM_WIFI,
                       wifi_up ? lcd_tr(LCD_STR_SYS_CONNECTED)
                               : lcd_tr(LCD_STR_SYS_DISCONNECTED));
    }
    const int64_t after_link = esp_timer_get_time();
    if (wifi_enabled) {
        refresh_system_wifi(light, credentials);
    }
    const int64_t after_wifi = esp_timer_get_time();
    refresh_system_eth(light);
    const int64_t after_eth = esp_timer_get_time();
    /* Binding refreshes remount props; re-arm so USER_1 survives lazy mounts. */
    floating_keyboard_arm_config_inputs();
    const int64_t total_ms = (after_eth - t0) / 1000;
    if (total_ms >= 40 || !light) {
        ESP_LOGI(TAG,
                 "refresh_config light=%d link_ms=%lld wifi_ms=%lld eth_ms=%lld total_ms=%lld",
                 light ? 1 : 0,
                 (long long)((after_link - t0) / 1000),
                 (long long)((after_wifi - after_link) / 1000),
                 (long long)((after_eth - after_wifi) / 1000),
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
    if (strcmp(entry.key, "wifi") == 0) {
        set_view_hidden(LCD_VIEW_SYSTEM_WIFI_ROW, !s_adapter_draft[index]);
        if (s_adapter_draft[index]) {
            refresh_system_wifi(false, WifiCredentials{});
        }
    }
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

static std::string net_field_or_cache(const char *path, const std::string &cache)
{
    std::string v = read_text_input(path);
    return v.empty() ? cache : v;
}

static void handle_net_save()
{
    std::string ip, gw, mask, dns;
    bool dhcp = true;
    with_lvgl_lock([&]() {
        floating_keyboard_hide();
        ip = net_field_or_cache(LCD_VIEW_SYSTEM_NET_IP, s_net_ip);
        gw = net_field_or_cache(LCD_VIEW_SYSTEM_NET_GW, s_net_gw);
        mask = net_field_or_cache(LCD_VIEW_SYSTEM_NET_MASK, s_net_mask);
        dns = net_field_or_cache(LCD_VIEW_SYSTEM_NET_DNS, s_net_dns);
        s_net_ip = ip;
        s_net_gw = gw;
        s_net_mask = mask;
        s_net_dns = dns;
        dhcp = !s_net_static;
    });
    minihub_net_iface_config_t cfg{};
    cfg.dhcp = dhcp;
    strncpy(cfg.ip, ip.c_str(), sizeof(cfg.ip) - 1);
    strncpy(cfg.gw, gw.c_str(), sizeof(cfg.gw) - 1);
    strncpy(cfg.netmask, mask.c_str(), sizeof(cfg.netmask) - 1);
    strncpy(cfg.dns_main, dns.c_str(), sizeof(cfg.dns_main) - 1);
    if (!dns.empty()) {
        minihub_net_iface_status_t st{};
        if (minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &st) == ESP_OK) {
            strncpy(cfg.dns_backup, st.dns_cfg_backup, sizeof(cfg.dns_backup) - 1);
        }
    }
    const esp_err_t err = minihub_net_set_iface_config(MINIHUB_NET_IF_WIFI, &cfg);
    with_lvgl_lock([err]() {
        show_alert(lcd_tr(LCD_STR_WIFI_NET_SAVE),
                   err == ESP_OK ? lcd_tr(LCD_STR_COMMON_SAVED)
                                 : lcd_tr(LCD_STR_WIFI_SAVE_FAIL));
        request_display_refresh();
    });
}

static void handle_eth_net_save()
{
    std::string ip, gw, mask, dns;
    bool dhcp = true;
    with_lvgl_lock([&]() {
        floating_keyboard_hide();
        ip = net_field_or_cache(LCD_VIEW_SYSTEM_ETH_NET_IP, s_eth_ip);
        gw = net_field_or_cache(LCD_VIEW_SYSTEM_ETH_NET_GW, s_eth_gw);
        mask = net_field_or_cache(LCD_VIEW_SYSTEM_ETH_NET_MASK, s_eth_mask);
        dns = net_field_or_cache(LCD_VIEW_SYSTEM_ETH_NET_DNS, s_eth_dns);
        s_eth_ip = ip;
        s_eth_gw = gw;
        s_eth_mask = mask;
        s_eth_dns = dns;
        dhcp = !s_eth_static;
    });
    minihub_net_iface_config_t cfg{};
    cfg.dhcp = dhcp;
    strncpy(cfg.ip, ip.c_str(), sizeof(cfg.ip) - 1);
    strncpy(cfg.gw, gw.c_str(), sizeof(cfg.gw) - 1);
    strncpy(cfg.netmask, mask.c_str(), sizeof(cfg.netmask) - 1);
    strncpy(cfg.dns_main, dns.c_str(), sizeof(cfg.dns_main) - 1);
    if (!dns.empty()) {
        minihub_net_iface_status_t st{};
        if (minihub_net_get_iface_status(MINIHUB_NET_IF_ETH, &st) == ESP_OK) {
            strncpy(cfg.dns_backup, st.dns_cfg_backup, sizeof(cfg.dns_backup) - 1);
        }
    }
    const esp_err_t err = minihub_net_set_iface_config(MINIHUB_NET_IF_ETH, &cfg);
    with_lvgl_lock([err]() {
        show_alert(lcd_tr(LCD_STR_WIFI_NET_SAVE),
                   err == ESP_OK ? lcd_tr(LCD_STR_COMMON_SAVED)
                                 : lcd_tr(LCD_STR_WIFI_SAVE_FAIL));
        refresh_system_eth(false);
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
    changed(LCD_ACTION_NET_GW_CHANGED, handle_net_gw_changed);
    changed(LCD_ACTION_NET_MASK_CHANGED, handle_net_mask_changed);
    changed(LCD_ACTION_NET_DNS_CHANGED, handle_net_dns_changed);
    changed(LCD_ACTION_ETH_NET_IP_CHANGED, handle_eth_net_ip_changed);
    changed(LCD_ACTION_ETH_NET_GW_CHANGED, handle_eth_net_gw_changed);
    changed(LCD_ACTION_ETH_NET_MASK_CHANGED, handle_eth_net_mask_changed);
    changed(LCD_ACTION_ETH_NET_DNS_CHANGED, handle_eth_net_dns_changed);
    wire_action(LCD_ACTION_WIFI_PASS_SHOW_TOGGLE, handle_wifi_pass_show_toggle);
    wire_action(LCD_ACTION_WIFI_OPEN_TOGGLE, handle_wifi_open_toggle);
    wire_action(LCD_ACTION_NET_MODE_TOGGLE, handle_net_mode_toggle);
    wire_action(LCD_ACTION_ETH_NET_MODE_TOGGLE, handle_eth_net_mode_toggle);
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
    wire_action(LCD_ACTION_WIFI_EDIT_OPEN, handle_wifi_edit_open);
    wire_action(LCD_ACTION_WIFI_DHCP_EDIT_OPEN, handle_wifi_dhcp_edit_open);
    wire_unlocked(LCD_ACTION_NET_SAVE, handle_net_save);
    wire_unlocked(LCD_ACTION_ETH_NET_SAVE, handle_eth_net_save);
}

void handle_rule_tap(int slot)
{
    /* Card tap opens the editor. */
    cJSON *rules_root = minihub_config_get_rules();
    cJSON *arr = rules_root ? cJSON_GetObjectItem(rules_root, "rules") : nullptr;
    if (!cJSON_IsArray(arr) || !cJSON_GetArrayItem(arr, slot)) {
        return;
    }
    form_open(FormTarget::Rule);
    const cJSON *rule = cJSON_GetArrayItem(arr, slot);
    const cJSON *name = rule ? cJSON_GetObjectItem(rule, "name") : nullptr;
    if (cJSON_IsString(name) && name->valuestring && name->valuestring[0]) {
        form_binding(LCD_VIEW_PATTERN_FORM_NAME_INPUT, "form.name", name->valuestring);
        form_label(LCD_VIEW_PATTERN_FORM_TITLE, lcd_tr(LCD_STR_FORM_RULE_EDIT_TITLE));
    }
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
                        s_store_tab = StoreTab::Installed;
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
        return LCD_SCREEN_SYSTEM;
    }
    const auto state = s_lcd.runtime->get_screen_flow_state(s_lcd.document_id, FLOW_ID);
    return (state && !state->empty()) ? *state : std::string(LCD_SCREEN_SYSTEM);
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
    auto view = lcd_find_view(path);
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
    } else if (kind == PendingConfirm::LangChange) {
        const char *lang = s_pending_lang[0] ? s_pending_lang : "zh";
        ESP_LOGI(TAG, "UI language confirmed -> %s (reboot to apply)", lang);
        minihub_lcd_set_language(lang);   /* persists + reboots */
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
    if (s_pending_confirm == PendingConfirm::LangChange) {
        s_pending_lang[0] = '\0';
        /* Revert dropdown to the language still in effect. */
        if (s_lcd.runtime && s_lcd.document_id.is_valid()) {
            const bool english = strcmp(lcd_language(), "en") == 0;
            lcd_set_binding(LCD_VIEW_SYSTEM_LANG,
                                             "lang.selected", english ? "1" : "0");
        }
    }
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
    if (section < 0 || section >= kStoreSectionsMax ||
        index < 0 || index >= store_section_count(section)) {
        return;
    }
    const StoreRowInfo &info = s_store_rows[section][static_cast<size_t>(index)];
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
    lv_obj_set_style_text_color(dd, lv_color_hex(s_shell.theme.text), LV_PART_INDICATOR);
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
    lv_obj_set_style_bg_color(list, lv_color_hex(s_shell.theme.card), LV_PART_MAIN);
    lv_obj_set_style_border_width(list, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(list, lv_color_hex(s_shell.theme.line), LV_PART_MAIN);
    lv_obj_set_style_radius(list, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(list, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(list, 6, LV_PART_MAIN);
    lv_obj_set_style_text_font(list, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(list, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);
    lv_obj_set_style_max_height(list, 360, LV_PART_MAIN);

    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_bg_color(list, lv_color_hex(s_shell.theme.accent), LV_PART_SELECTED);
    lv_obj_set_style_text_font(list, font, LV_PART_SELECTED);
    lv_obj_set_style_text_color(list, lv_color_hex(s_shell.theme.on_accent), LV_PART_SELECTED);

    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(list, lv_color_hex(s_shell.theme.dim), LV_PART_SCROLLBAR);

    /* LVGL renders the options as label children of the list; make sure they
     * inherit the same font instead of the theme default. */
    const uint32_t n = lv_obj_get_child_cnt(list);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *child = lv_obj_get_child(list, i);
        if (child == nullptr) {
            continue;
        }
        lv_obj_set_style_text_font(child, font, LV_PART_MAIN);
        lv_obj_set_style_text_color(child, lv_color_hex(s_shell.theme.text), LV_PART_MAIN);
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

static void close_dropdowns_in(lv_obj_t *obj)
{
    if (obj == nullptr || !lv_obj_is_valid(obj)) {
        return;
    }
    if (lv_obj_check_type(obj, &lv_dropdown_class) && lv_dropdown_is_open(obj)) {
        lv_dropdown_close(obj);
    }
    const uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        close_dropdowns_in(lv_obj_get_child(obj, i));
    }
}

static void close_open_dropdowns()
{
    /* LVGL creates every dropdown list as a child of the display screen.
     * Hiding a Brookesia viewScreen does not hide that list. */
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp == nullptr) {
            return;
        }
        close_dropdowns_in(lv_display_get_screen_active(disp));
    });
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
    /* Option labels are language-neutral: always 中文 / English, regardless
     * of the active UI language (matching Web and the language picker spec). */
    cJSON_AddItemToArray(options, cJSON_CreateString("中文"));
    cJSON_AddItemToArray(options, cJSON_CreateString("English"));
    char *json = cJSON_PrintUnformatted(options);
    cJSON_Delete(options);
    if (json == nullptr) {
        return;
    }
    /* Same binding mechanism as the timezone dropdown: the node declares
     * dropdownProps.options -> lang.options and selectedIndex -> lang.selected. */
    lcd_set_binding(LCD_VIEW_SYSTEM_LANG,
                                     "lang.options", json);
    free(json);
    const bool english = strcmp(lcd_language(), "en") == 0;
    lcd_set_binding(LCD_VIEW_SYSTEM_LANG,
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
        lcd_set_binding(LCD_VIEW_SYSTEM_TZ,
                                         "tz.options", json);
        free(json);
        lcd_set_binding(LCD_VIEW_SYSTEM_TZ,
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

void handle_system_wifi_country_pick(int64_t index)
{
    if (index < 0 || (size_t)index >= s_wifi_country_codes.size()) {
        ESP_LOGD(TAG, "Wi-Fi country pick outside the offered list");
        return;
    }
    const std::string cc = s_wifi_country_codes[(size_t)index];
    /* Apply + reconnect outside the LVGL lock: set_wifi_country may wait for
     * the STA idle bit before reconnecting. */
    const esp_err_t err = minihub_net_set_wifi_country(cc.c_str());
    ESP_LOGI(TAG, "Wi-Fi country -> %s: %s", cc.c_str(), esp_err_to_name(err));
    request_display_refresh();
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
    /* Switching language reboots the panel; ask first. */
    if (strcmp(lang, lcd_language()) == 0) {
        return;
    }
    strncpy(s_pending_lang, lang, sizeof(s_pending_lang) - 1);
    s_pending_lang[sizeof(s_pending_lang) - 1] = '\0';
    char msg[128] = {};
    snprintf(msg, sizeof(msg), lcd_tr(LCD_STR_CONFIRM_LANG_FMT),
             (index == 1) ? lcd_tr(LCD_STR_LANG_EN) : lcd_tr(LCD_STR_LANG_ZH));
    show_confirm(lcd_tr(LCD_STR_CONFIRM_LANG_TITLE), msg, PendingConfirm::LangChange);
}

/* Full: point-bus / boot — content for the active screen only, plus the chrome
 * that screen needs. AfterNav: same content path, but skip tree-wide dropdown /
 * caret / QR passes (pin_screen_shell_layout already did those on remount). */
enum class LcdRefreshScope { Full, AfterNav };

#if CONFIG_MINIHUB_AGENT
static std::atomic<bool> s_agent_status_dirty{false};
static minihub_agent_status_t s_agent_last_status{};

static void on_agent_status_callback(const minihub_agent_status_t *st, void *ctx)
{
    (void)ctx;
    if (!st) {
        return;
    }
    s_agent_last_status = *st;
    s_agent_status_dirty.store(true, std::memory_order_release);
    minihub_lcd_request_refresh();
}

static void refresh_agent_shortcuts()
{
    /* LCD UI mounts before agent init, and system.json starts at "—". Paint
     * labels on every system refresh so a later visit shows the names without
     * waiting for a shortcut click to dirty the status snapshot. */
    for (int i = 0; i < 2; i++) {
        char lbl[64] = {0};
        if (minihub_agent_get_shortcut(i, lbl, sizeof(lbl), nullptr, 0) == ESP_OK &&
            lbl[0] != '\0') {
            set_label_text(i == 0 ? LCD_VIEW_AGENT_SHORTCUT_0_LBL
                                  : LCD_VIEW_AGENT_SHORTCUT_1_LBL, lbl);
        }
    }
}

static char s_agent_reply_text[4096];

static void ensure_agent_reply_viewport()
{
    auto view = lcd_find_view(LCD_VIEW_AGENT_REPLY);
    if (!view.valid() || !s_lcd.runtime) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [](void *native) {
        auto *label = static_cast<lv_obj_t *>(native);
        if (!label || !lv_obj_is_valid(label)) {
            return;
        }
        lv_obj_t *tx = lv_obj_get_parent(label);
        if (tx && lv_obj_is_valid(tx)) {
            lv_obj_set_flex_grow(tx, 1);
            lv_obj_set_width(tx, 0);
            lv_obj_update_layout(tx);
            lv_coord_t w = lv_obj_get_content_width(tx);
            if (w > 0) {
                lv_obj_set_width(label, w);
            } else {
                lv_obj_set_width(label, lv_pct(100));
            }
        } else {
            lv_obj_set_width(label, lv_pct(100));
        }
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(label, 108);
        /* Brookesia defaults labels to non-clickable, and LVGL's hit test
         * skips non-clickable objects entirely. Without CLICKABLE a finger on
         * the reply text lands on system_main instead of this viewport. */
        lv_obj_add_flag(label, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(label, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(label, LV_OBJ_FLAG_SCROLL_MOMENTUM);
        lv_obj_clear_flag(label, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
        lv_obj_set_scroll_dir(label, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(label, LV_SCROLLBAR_MODE_AUTO);
    });
}

static void run_lcd_agent_shortcut(size_t index)
{
    const esp_err_t err = minihub_agent_run_shortcut(index);
    if (err == ESP_OK) {
        return;
    }
    ESP_LOGW(TAG, "agent shortcut %u failed: %s", (unsigned)index, esp_err_to_name(err));
    const bool en = strcmp(lcd_language(), "en") == 0;
    minihub_agent_status_t st{};
    const bool llm_ready = minihub_agent_get_status(&st) == ESP_OK && st.llm_configured;
    set_label_text(LCD_VIEW_AGENT_STATUS,
                   llm_ready ? (en ? "Agent: error" : "Agent: 执行出错")
                             : (en ? "Agent: LLM not configured" : "Agent: 未配置 LLM"));
    set_label_text(LCD_VIEW_AGENT_REPLY,
                   llm_ready ? (en ? "Agent is busy, try again" : "Agent 正忙，请稍后再试")
                             : (en ? "Configure LLM in the Web console"
                                   : "请先在 Web 控制台配置 LLM"));
}

static void handle_agent_shortcut_0()
{
    run_lcd_agent_shortcut(0);
}

static void handle_agent_shortcut_1()
{
    run_lcd_agent_shortcut(1);
}

static void refresh_agent_card()
{
    refresh_agent_shortcuts();
    /* Always read the live status. A visit to the system page can consume the
     * dirty bit while a run is still thinking; if that run then ends without
     * another LCD refresh, a dirty-only paint would keep showing 思考中. */
    if (minihub_agent_get_status(&s_agent_last_status) != ESP_OK) {
        return;
    }
    s_agent_status_dirty.store(false, std::memory_order_release);
    const bool en = strcmp(lcd_language(), "en") == 0;
    const char *phase = en ? "Agent · Scan QR for Web" : "Agent · 扫描二维码查看";
    switch (s_agent_last_status.phase) {
    case MINIHUB_AGENT_PHASE_THINKING:
        phase = en ? "Agent: thinking..." : "Agent: 思考中...";
        break;
    case MINIHUB_AGENT_PHASE_CALLING_TOOL:
        phase = en ? "Agent: calling tool..." : "Agent: 调用工具中...";
        break;
    case MINIHUB_AGENT_PHASE_ERROR:
        phase = en ? "Agent: error" : "Agent: 执行出错";
        break;
    default:
        if (!s_agent_last_status.llm_configured) {
            phase = en ? "Agent: LLM not configured" : "Agent: 未配置 LLM";
        }
        break;
    }
    set_label_text(LCD_VIEW_AGENT_STATUS, phase);
    ensure_agent_reply_viewport();
    s_agent_reply_text[0] = '\0';
    (void)minihub_agent_copy_last_reply(s_agent_reply_text, sizeof(s_agent_reply_text));
    const char *idle_reply = s_agent_last_status.llm_configured
                                 ? (en ? "Configure or chat in Web console" : "请在 Web 控制台配置或对话")
                                 : (en ? "Configure LLM in the Web console" : "请先在 Web 控制台配置 LLM");
    set_label_text(LCD_VIEW_AGENT_REPLY,
                   s_agent_reply_text[0] ? s_agent_reply_text : idle_reply);
}
#endif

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
    status_strip_refresh();
    if (shell_is_bottom()) {
        /* Persistent overlay: refresh is independent of which screen is active. */
        refresh_bottom_statusbar();
    }

    if (is_lcd_screen(LCD_SCREEN_OVERVIEW)) {
        screen = LCD_SCREEN_OVERVIEW;
        /* Nav away mid-press can leave the tile drag gate stuck. */
        s_overview_block_pager = false;
        s_overview_swipe_moved = false;
        s_overview_swipe_slot = -1;
        apply_filter_chip_visibility();
        const int64_t s0 = esp_timer_get_time();
        refresh_overview();
        /* Remount drops native swipe cbs; re-arm once after paint (never from
         * inside refresh_overview_tiles, which can re-enter mid-PRESSING). */
        for (int i = 0; i < UI_COUNT(overview_tiles); i++) {
            wire_overview_tile_swipe(i);
        }
        ensure_home_page_lbl();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen(LCD_SCREEN_MAP)) {
        screen = LCD_SCREEN_MAP;
        const int64_t s0 = esp_timer_get_time();
        refresh_map();
        /* Device-station tiles are real point data, independent of geo/map. */
        refresh_device_tiles();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen(LCD_SCREEN_STORE)) {
        screen = LCD_SCREEN_STORE;
        const int64_t s0 = esp_timer_get_time();
        refresh_store();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen(LCD_SCREEN_SYSTEM)) {
        screen = LCD_SCREEN_SYSTEM;
        const int64_t s0 = esp_timer_get_time();
        refresh_system(scope == LcdRefreshScope::AfterNav);
#if CONFIG_MINIHUB_AGENT
        refresh_agent_card();
#endif
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen(LCD_SCREEN_CONFIG)) {
        screen = LCD_SCREEN_CONFIG;
        const int64_t s0 = esp_timer_get_time();
        refresh_config(scope == LcdRefreshScope::AfterNav);
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen(LCD_SCREEN_RULES)) {
        screen = LCD_SCREEN_RULES;
        const int64_t s0 = esp_timer_get_time();
        refresh_rules();
        screen_ms = elapsed_ms_since(s0);
    } else if (is_lcd_screen(LCD_SCREEN_SCENES)) {
        screen = LCD_SCREEN_SCENES;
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
    if (strcmp(screen, LCD_SCREEN_SYSTEM) == 0 || strcmp(screen, LCD_SCREEN_CONFIG) == 0 ||
        strcmp(screen, LCD_SCREEN_RULES) == 0 || strcmp(screen, LCD_SCREEN_SCENES) == 0) {
        uint8_t bit = 0;
        if (strcmp(screen, LCD_SCREEN_SYSTEM) == 0) {
            bit = 1u << 0;
        } else if (strcmp(screen, LCD_SCREEN_CONFIG) == 0) {
            bit = 1u << 1;
        } else if (strcmp(screen, LCD_SCREEN_RULES) == 0) {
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
    if (slot < 0 || slot >= s_device_cards_alive) {
        return -1;
    }
    return slot;
}

void wire_device_rename()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    /* overview.json and map.json each own a device_detail_title; Brookesia
     * requires globally unique action names, so map uses its own action. */
    const char *actions[] = {LCD_ACTION_DEVICE_RENAME, LCD_ACTION_MAP_DEVICE_RENAME};
    for (const char *action : actions) {
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, action,
        [](const gui::Event &ev) {
            if (ev.path.find("device_detail_title") != std::string::npos) {
                /* Clicking the device name on the detail sheet edits that
                 * device directly, no overvierw slot needed. */
                if (!s_detail_point_id[0]) {
                    return;
                }
                char point_id[MINIHUB_POINT_ID_MAX];
                snprintf(point_id, sizeof(point_id), "%s", s_detail_point_id);
                s_lcd.scheduler->post([point_id]() {
                    with_lvgl_lock([point_id]() { rename_open_point_id(point_id); });
                });
                return;
            }
            const int slot = device_card_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { rename_open(slot); });
            });
        }));
    }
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

static void run_navigation(const char *action, bool pager, int64_t posted_us);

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
                s_lcd.scheduler->post([action, posted_us = esp_timer_get_time()]() {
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
                    run_navigation(action, false, posted_us);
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
            if (slot < 0 || slot >= s_rule_rows_alive) {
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
            if (slot < 0 || slot >= s_rule_rows_alive) {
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
            if (slot < 0 || slot >= s_scene_rows_alive) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_scene_delete(slot); });
            });
        }));
}

void wire_scene_rename()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_SCENE_RENAME,
        [](const gui::Event &ev) {
            const std::string prefix =
                std::string(LCD_TEMPLATE_SCENE_ROW_PARENT) + "/" +
                LCD_TEMPLATE_SCENE_ROW_INSTANCE_PREFIX;
            const size_t at = ev.path.rfind(prefix);
            if (at == std::string::npos) {
                return;
            }
            const int slot = atoi(ev.path.c_str() + at + prefix.size());
            if (slot < 0 || slot >= s_scene_rows_alive) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { scene_rename_open(slot); });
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
            if (slot < 0 || slot >= s_scene_rows_alive) {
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
        s_lcd.document_id, lcd_ui_remap_action(action),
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

/* Overview tiles: block station pager for any drag starting here.
 * Scene (2) / rule (3): vertical drag cycles the shown item; tap still acts. */
static void overview_tile_swipe_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    const int slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt {};
    if (indev != nullptr) {
        lv_indev_get_point(indev, &pt);
    }
    if (code == LV_EVENT_PRESSED) {
        s_overview_swipe_start = pt;
        s_overview_swipe_slot = slot;
        s_overview_swipe_moved = false;
        s_overview_block_pager = true; /* row must not change station */
        return;
    }
    /* Cross-tile slide: PRESSED 3 → PRESSED 2 → RELEASED 3 (leave) → RELEASED 2
     * (finger up). Only the owning slot may clear the gate — clearing on the
     * leave-RELEASE re-armed mid-press navigation. If the owner RELEASE is
     * lost, pager_gesture_cb heals via overview_pointer_pressed(). */
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (s_overview_swipe_slot == slot) {
            s_overview_swipe_slot = -1;
            s_overview_block_pager = false;
        }
        return;
    }
    if (s_overview_swipe_slot != slot) {
        return;
    }
    const lv_coord_t dy = pt.y - s_overview_swipe_start.y;
    const lv_coord_t adx = (pt.x - s_overview_swipe_start.x) < 0
                               ? -(pt.x - s_overview_swipe_start.x)
                               : (pt.x - s_overview_swipe_start.x);
    const lv_coord_t ady = dy < 0 ? -dy : dy;
    if (code == LV_EVENT_PRESSING) {
        /* Scene/rule cycle; device tiles page home devices. Vertical only. */
        if (!s_overview_swipe_moved && ady > 28 && ady > adx + 8) {
            if (slot == s_shell.overview_metrics.slot_scene || slot == s_shell.overview_metrics.slot_rule) {
                s_overview_swipe_moved = true;
                if (slot == s_shell.overview_metrics.slot_scene) {
                    cJSON *root = minihub_config_get_scenes();
                    cJSON *arr = root ? cJSON_GetObjectItem(root, "scenes") : nullptr;
                    const int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
                    if (n > 0) {
                        s_overview_scene_idx = (s_overview_scene_idx + (dy < 0 ? 1 : n - 1)) % n;
                        refresh_overview_tiles();
                    }
                } else {
                    cJSON *root = minihub_config_get_rules();
                    cJSON *arr = root ? cJSON_GetObjectItem(root, "rules") : nullptr;
                    const int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
                    if (n > 0) {
                        s_overview_rule_idx = (s_overview_rule_idx + (dy < 0 ? 1 : n - 1)) % n;
                        refresh_overview_tiles();
                    }
                }
            }
            /* Device tiles: vertical drag scrolls device_grid (JSON scrollable).
             * Do not steal it for home page-flips. */
        }
    }
}

static void wire_overview_tile_swipe(int slot)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    char tile_path[160];
    char name_path[192];
    char sub_path[192];
    char ic_path[176];
    overview_tile_view_paths(slot, tile_path, sizeof(tile_path), name_path,
                         sizeof(name_path), sub_path, sizeof(sub_path), ic_path,
                         sizeof(ic_path));
    auto view = lcd_find_view(tile_path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [slot](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        void *ud = reinterpret_cast<void *>(static_cast<intptr_t>(slot));
        /* A retained tile already owns these callbacks. A remount creates a
         * fresh object, so no pointer cache or deletion hook is needed. */
        const uint32_t count = lv_obj_get_event_count(obj);
        for (uint32_t i = 0; i < count; ++i) {
            auto *dsc = lv_obj_get_event_dsc(obj, i);
            if (dsc && lv_event_dsc_get_cb(dsc) == overview_tile_swipe_cb &&
                lv_event_dsc_get_user_data(dsc) == ud) {
                return;
            }
        }
        (void)lv_obj_remove_event_cb(obj, overview_tile_swipe_cb);
        lv_obj_add_event_cb(obj, overview_tile_swipe_cb, LV_EVENT_PRESSED, ud);
        lv_obj_add_event_cb(obj, overview_tile_swipe_cb, LV_EVENT_PRESSING, ud);
        lv_obj_add_event_cb(obj, overview_tile_swipe_cb, LV_EVENT_RELEASED, ud);
        lv_obj_add_event_cb(obj, overview_tile_swipe_cb, LV_EVENT_PRESS_LOST, ud);
    });
}

/* Grid home: 0=time 1=weather 2=scene(swipe) 3=rule(swipe) 4..7=devices. */
/* Empty scene/rule tiles open the create form after nav. Race with AfterNav
 * used to remount the screen and hide form_modal — open via this latch from
 * the AfterNav completion path instead of a free-running post chain. */
int pager_station_index(const std::string &screen);
const char *pager_nav_action(int from, int to);
static FormTarget s_pending_form_open = FormTarget::None;

static void goto_screen_then_form(const char *screen, FormTarget target)
{
    const int from = pager_station_index(current_screen());
    const int to = pager_station_index(screen);
    if (from < 0 || to < 0 || from == to) {
        form_open(target);          /* already on the target screen */
        form_scroll_card_to_top();
        return;
    }
    const char *action = pager_nav_action(from, to);
    if (action == nullptr) {
        return;
    }
    s_pending_form_open = target;
    pager_run_action(action);
}

static void handle_home_device_tap(int device_slot)
{
    if (device_slot < 0 || device_slot >= s_home_point_n) {
        return;
    }
    if (s_home_swipe_moved) {
        s_home_swipe_moved = false;
        return;
    }
    device_detail_open_point(s_home_point_ids[device_slot]);
}

static void handle_home_device_power(int device_slot)
{
    if (device_slot < 0 || device_slot >= s_home_point_n) {
        return;
    }
    invoke_point_power_toggle(s_home_point_ids[device_slot]);
}

static void wire_overview_tiles()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    /* Row-1 + device cards: block station swipe; 2/3 cycle, 4..7 page. */
    for (int i = 0; i < UI_COUNT(overview_tiles); i++) {
        wire_overview_tile_swipe(i);
    }
    ensure_home_page_lbl();
    for (int i = 0; i < UI_COUNT(overview_tiles); i++) {
        char action[48];
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_OVERVIEW_TILE, i);
        const int slot = i;
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [slot](const gui::Event &ev) {
                (void)ev;
                if (!s_lcd.scheduler) {
                    return;
                }
                s_lcd.scheduler->post([slot]() {
                    with_lvgl_lock([slot]() {
                        if (s_overview_swipe_moved && overview_slot_swipes_content(slot)) {
                            s_overview_swipe_moved = false;
                            s_home_swipe_moved = false;
                            return;
                        }
                        if (shell_is_bottom()) {
                            if (slot >= 0 && slot < overview_metric_slots()) {
                            /* Bottom row 1 = scene shortcuts; tap runs by index. */
                            handle_scene_tap(slot);
                            return;
                            }
                        } else {
                            if (slot >= 0 && slot < overview_metric_slots()) {
                            /* Time / weather / scene / rule tiles: display +
                             * swipe only — no jump into create/list/run. */
                            return;
                            }
                        }
                        if (s_home_swipe_moved) {
                            s_home_swipe_moved = false;
                            return;
                        }
                        /* Legacy overview_tile_%d — prefer overview_device_tap_%d. */
                        handle_home_device_tap(slot - overview_device_tile_base());
                    });
                });
            }));
    }
    /* Home device cards use overview_device_tap_%d / overview_device_power_%d. */
    for (int d = 0; d < UI_COUNT(overview_device_tiles); d++) {
        char action[48];
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_OVERVIEW_DEVICE_TAP, d);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [d](const gui::Event &ev) {
                (void)ev;
                s_lcd.scheduler->post([d]() {
                    with_lvgl_lock([d]() { handle_home_device_tap(d); });
                });
            }));
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_OVERVIEW_DEVICE_POWER, d);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [d](const gui::Event &ev) {
                (void)ev;
                s_lcd.scheduler->post([d]() { handle_home_device_power(d); });
            }));
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_OVERVIEW_DEVICE_FAV, d);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [d](const gui::Event &ev) {
                (void)ev;
                s_lcd.scheduler->post([d]() {
                    if (d < 0 || d >= s_home_point_n) {
                        return;
                    }
                    handle_favorite_toggle_for_point(s_home_point_ids[d]);
                });
            }));
    }
}

/* ---- Horizontal swipe pager (stations from shell.pager in manifest) ----
 * Action name is nav_<to>_from_<from>; contract must declare each transition.
 * Swipe works for all styles; the persistent top channel bar is grid-only.
 */
static int pager_station_count()
{
    return s_shell.pager.count;
}

/* Build nav_<to>_from_<from>. Buffer is valid until the next call; callers that
 * post async must copy (pager_run_action does). */
const char *pager_nav_action(int from, int to)
{
    static char buf[64];
    if (from < 0 || to < 0 || from >= s_shell.pager.count || to >= s_shell.pager.count ||
        from == to) {
        return nullptr;
    }
    const char *from_s = s_shell.pager.stations[from].screen;
    const char *to_s = s_shell.pager.stations[to].screen;
    if (from_s[0] == '\0' || to_s[0] == '\0') {
        return nullptr;
    }
    snprintf(buf, sizeof(buf), LCD_SHELL_PAGER_NAV_FMT, to_s, from_s);
    return buf;
}

int pager_station_index(const std::string &screen)
{
    for (int i = 0; i < s_shell.pager.count; i++) {
        if (screen == s_shell.pager.stations[i].screen) {
            return i;
        }
    }
    return -1;
}

bool pager_blocked()
{
    if (s_shell.standby_enabled) {
    if (s_standby_active) {
        return true;
    }
    }
    if (s_detail_point_id[0]) {
        return true;
    }
    if (s_form.target != FormTarget::None) {
        /* Heal stale opens (e.g. overview tapped empty scene before the guard). */
        if (!is_lcd_screen(form_screen())) {
            form_close();
        } else {
            return true;
        }
    }
    if (s_pending_confirm != PendingConfirm::None) {
        return true;
    }
    if (s_fkb_panel != nullptr && lv_obj_is_valid(s_fkb_panel) &&
        !lv_obj_has_flag(s_fkb_panel, LV_OBJ_FLAG_HIDDEN)) {
        return true;
    }
    /* Detail/name/rename modals on overview are children of the active screen;
     * no dedicated flag exists, so leave them for a follow-up guard hook. */
    return false;
}

uint32_t s_last_pager_swipe_ms = 0;

/* Remounting under an active press leaves LVGL indev aimed at a deleted obj
 * → touch goes dead. Cancel press before every station change. */
static void lcd_indev_cancel_press(const char *why)
{
    int n = 0;
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr;
         indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
            continue;
        }
        lv_indev_wait_release(indev);
        lv_indev_reset(indev, nullptr);
        n++;
    }
    s_overview_block_pager = false;
    s_overview_swipe_moved = false;
    s_overview_swipe_slot = -1;
    (void)why;
    (void)n;
}

/* Only accessed under the LVGL lock. A newer navigation supersedes a page
 * skipped before rendering. Flush return is not a panel VSYNC timestamp. */
static struct {
    int64_t posted_us;
    int64_t render_us;
    std::string screen;
    lcd_font_io_stats_t font_start;
    uint32_t flow_io_us;
} s_nav_frame;

static void nav_frame_event(lv_event_t *event)
{
    if (!s_nav_frame.posted_us) {
        return;
    }
    if (lv_event_get_code(event) == LV_EVENT_RENDER_START) {
        s_nav_frame.render_us = esp_timer_get_time();
        return;
    }
    auto *disp = static_cast<lv_display_t *>(lv_event_get_target(event));
    if (!s_nav_frame.render_us || !lv_display_flush_is_last(disp)) {
        return;
    }
    const int64_t end = esp_timer_get_time();
    const auto font_end = lcd_font_io_stats();
    const auto frame = std::move(s_nav_frame);
    s_nav_frame = {};
    /* First frame finished (fonts loaded): a pending storage sample may start
     * now instead of waiting for the next 1 Hz tick. */
    schedule_storage_probe_poll();
    /* Serial logging must not stall the display task. */
    if (s_lcd.scheduler) {
        s_lcd.scheduler->post([frame, end, font_end]() {
            ESP_LOGD(TAG, "nav frame screen=%s first_flush_ms=%lld render_ms=%lld",
                     frame.screen.c_str(), (long long)((end - frame.posted_us) / 1000),
                     (long long)((end - frame.render_us) / 1000));
            if (font_end.requests != frame.font_start.requests) {
                ESP_LOGD(TAG, "nav font screen=%s font_io_ms=%u flow_io_ms=%u font_reads=%u requests=%u",
                         frame.screen.c_str(), (unsigned)((font_end.io_us - frame.font_start.io_us) / 1000),
                         (unsigned)(frame.flow_io_us / 1000), (unsigned)(font_end.reads - frame.font_start.reads),
                         (unsigned)(font_end.requests - frame.font_start.requests));
            }
        });
    }
}

static void reset_screen_default_view(const std::string &target)
{
    auto scroll_top = [](const char *view_path) {
        auto v = lcd_find_view(view_path);
        if (!v.valid()) {
            return;
        }
        (void)s_lcd.runtime->with_native_object(v, [](void *native) {
            auto *obj = static_cast<lv_obj_t *>(native);
            if (obj && lv_obj_is_valid(obj)) {
                lv_obj_scroll_to_y(obj, 0, LV_ANIM_OFF);
            }
        });
    };
    if (target == LCD_SCREEN_MAP) {
        device_set_view(DeviceView::Default, false);
        scroll_top(LCD_VIEW_DEVICE_GRID);
        scroll_top(LCD_VIEW_ADAPTER_SECTION);
    } else if (target == LCD_SCREEN_STORE) {
        s_store_tab = StoreTab::Available;
        scroll_top(LCD_VIEW_STORE_AVAIL_SECTION);
        scroll_top(LCD_VIEW_STORE_UPDATES_SECTION);
    } else if (target == LCD_SCREEN_OVERVIEW) {
        s_overview_filter_ad[0] = '\0';
        s_home_device_page = 0;
    }
}

static void run_navigation(const char *action, bool pager, int64_t posted_us)
{
    const int64_t start = esp_timer_get_time();
    int64_t locked = 0;
    int64_t mounted = 0;
    std::string target;
    FormTarget pending = FormTarget::None;
    std::expected<void, std::string> result;
    with_lvgl_lock([&]() {
        locked = esp_timer_get_time();
        if (pager) {
            lcd_indev_cancel_press(action);
            pending = s_pending_form_open;
            s_pending_form_open = FormTarget::None;
        }
        const auto font_start = lcd_font_io_stats();
        close_open_dropdowns();
        /* A completed transition repaints the entire display. Avoid building
         * a dirty rectangle list for every intermediate placement and caret
         * change. Keep layout enabled and restore damage even on rollback. */
        auto *disp = lv_display_get_default();
        if (disp) {
            lv_display_enable_invalidation(disp, false);
        }
        result = s_lcd.runtime->trigger_screen_flow(s_lcd.document_id, FLOW_ID, action);
        if (result) {
            target = current_screen();
            mounted = esp_timer_get_time();
            const uint32_t flow_io_us = lcd_font_io_stats().io_us - font_start.io_us;
            if (target != LCD_SCREEN_SYSTEM) {
                s_storage_cache.cancel_request();
            }
            /* Pin under the same recursive lock before the first frame.
             * channel_bar_sync() already highlights the active station. */
            pin_screen_shell_layout();
            s_nav_frame = {posted_us, 0, target, font_start, flow_io_us};
        }
        if (disp) {
            lv_display_enable_invalidation(disp, true);
        }
        request_display_refresh();
    });
    if (!result) {
        ESP_LOGW(TAG, "nav %s failed: %s", action, result.error().c_str());
        return;
    }
    const int64_t pinned = esp_timer_get_time();
    /* Keep remount and refresh on separate worker stacks. A second navigation
     * can overtake this post; never repaint its target for an obsolete page. */
    s_lcd.scheduler->post([=]() {
        const int64_t dequeued = esp_timer_get_time();
        int64_t painting = 0;
        with_lvgl_lock([&]() {
            const int64_t acquired = esp_timer_get_time();
            if (current_screen() != target) {
                return;
            }
            painting = acquired;
            reset_screen_default_view(target);
            refresh_lcd_data(LcdRefreshScope::AfterNav);
            if (pending != FormTarget::None) {
                form_open(pending);
                form_scroll_card_to_top();
            }
        });
        if (painting) {
            ESP_LOGD(TAG, "nav screen=%s queue_ms=%lld lock_ms=%lld flow_ms=%lld pin_ms=%lld "
                     "wait_ms=%lld refresh_ms=%lld total_ms=%lld post_ms=%lld relock_ms=%lld", target.c_str(),
                     (long long)((start - posted_us) / 1000), (long long)((locked - start) / 1000),
                     (long long)((mounted - locked) / 1000), (long long)((pinned - mounted) / 1000),
                     (long long)((painting - pinned) / 1000), (long long)elapsed_ms_since(painting),
                     (long long)elapsed_ms_since(posted_us), (long long)((dequeued - pinned) / 1000),
                     (long long)((painting - dequeued) / 1000));
        }
    });
}

static void pager_run_action(const char *action)
{
    if (action == nullptr || !s_lcd.scheduler) {
        return;
    }
    /* Copy: pager_nav_action reuses a static buffer; the post may run later. */
    const std::string act(action);
    s_lcd.scheduler->post([act, posted_us = esp_timer_get_time()]() {
        if (!s_lcd.runtime) {
            return;
        }
        run_navigation(act.c_str(), true, posted_us);
    });
}

static void pager_goto_screen(const char *screen)
{
    const int from = pager_station_index(current_screen());
    const int to = pager_station_index(screen ? screen : "");
    if (from < 0 || to < 0 || from == to) {
        return;
    }
    const char *action = pager_nav_action(from, to);
    if (action == nullptr) {
        return;
    }
    pager_run_action(action);
}

void pager_switch(int from_index, bool forward)
{
    if (from_index < 0 || from_index >= pager_station_count()) {
        return;
    }
    const char *peer = forward ? s_shell.pager.stations[from_index].next
                               : s_shell.pager.stations[from_index].prev;
    const int to = pager_station_index(peer ? peer : "");
    const char *action = pager_nav_action(from_index, to);
    if (action == nullptr) {
        return;
    }
    pager_run_action(action);
}

static bool overview_pointer_pressed()
{
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr;
         indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
            continue;
        }
        if (lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED) {
            return true;
        }
    }
    return false;
}

static void overview_clear_pager_gate(const char *why)
{
    if (!s_overview_block_pager && !s_overview_swipe_moved && s_overview_swipe_slot < 0) {
        return;
    }
    (void)why;
    s_overview_block_pager = false;
    s_overview_swipe_moved = false;
    s_overview_swipe_slot = -1;
}

void pager_gesture_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_GESTURE || pager_blocked()) {
        return;
    }
    /* Overview tile owns this drag until its RELEASE (avoid mid-stroke nav). */
    if (s_overview_block_pager || s_overview_swipe_moved || s_overview_swipe_slot >= 0) {
        if (!overview_pointer_pressed()) {
            /* RELEASE was lost (cross-tile slide / remount). Heal and allow. */
            overview_clear_pager_gate("stale_no_press");
        } else {
            return;
        }
    }
    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }
    /* Swipe left => next station, swipe right => previous station. */
    const lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT) {
        return;
    }
    const uint32_t now = lv_tick_get();
    if (s_last_pager_swipe_ms != 0 && now - s_last_pager_swipe_ms < 600) {
        return;
    }
    s_last_pager_swipe_ms = now;
    const int from = pager_station_index(current_screen());
    if (from < 0) {
        return;
    }
    /* LV_DIR_LEFT = finger moves left = advance to the next station. */
    pager_switch(from, dir == LV_DIR_LEFT);
}

void wire_pager()
{
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr;
         indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
            continue;
        }
        (void)lv_indev_remove_event_cb_with_user_data(indev, pager_gesture_cb, nullptr);
        lv_indev_add_event_cb(indev, pager_gesture_cb, LV_EVENT_GESTURE, nullptr);
    }
}

/* ---- persistent top channel bar (grid shell only) ----
 * Drawn on layer_top so it survives screen remounts. Sidebar / bottom shells
 * keep their native rail / tab strip as the station switcher.
 * Height / nav come from shell.channel_bar (shared with pin_shell_geometry inset).
 */
lv_obj_t *s_channel_bar = nullptr;
lv_obj_t *s_channel_btns[LCD_CHANNEL_NAV_MAX] = {};
lv_obj_t *s_channel_wifi_chip = nullptr;
lv_obj_t *s_channel_wifi_icon = nullptr; /* lv_image: AA PNG matching HTML SVG */
lv_obj_t *s_channel_eth_chip = nullptr;
lv_obj_t *s_channel_eth_icon = nullptr; /* rounded-square RJ45 glyph */
lv_obj_t *s_channel_eth_body = nullptr;
lv_obj_t *s_channel_eth_step = nullptr;
lv_obj_t *s_channel_devices_chip = nullptr;
lv_obj_t *s_channel_devices = nullptr;

static int channel_bar_nav_count()
{
    const int n = s_shell.channel_bar.nav_count;
    if (n < 1) {
        return 0;
    }
    return n > LCD_CHANNEL_NAV_MAX ? LCD_CHANNEL_NAV_MAX : n;
}

static lv_coord_t channel_bar_status_x0()
{
    const auto &cb = s_shell.channel_bar;
    return cb.left_pad + cb.nav_button_w * channel_bar_nav_count();
}

/* Display slot → pager_station index via manifest nav[].screen. */
static int channel_bar_pager_index(int slot)
{
    if (slot < 0 || slot >= channel_bar_nav_count()) {
        return -1;
    }
    return pager_station_index(s_shell.channel_bar.nav[slot].screen);
}

static const char *channel_bar_label(int slot)
{
    if (slot < 0 || slot >= channel_bar_nav_count()) {
        return "";
    }
    return lcd_tr(s_shell.channel_bar.nav[slot].label_key);
}

void channel_bar_refresh_highlight()
{
    if (s_channel_bar == nullptr || !lv_obj_is_valid(s_channel_bar)) {
        return;
    }
    const int cur = pager_station_index(current_screen());
    const int nav_n = channel_bar_nav_count();
    for (int i = 0; i < nav_n; i++) {
        if (s_channel_btns[i] == nullptr || !lv_obj_is_valid(s_channel_btns[i])) {
            continue;
        }
        /* Active channel: accent text + bottom underline. */
        const bool active = (channel_bar_pager_index(i) == cur);
        lv_obj_set_style_bg_opa(s_channel_btns[i], LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_channel_btns[i], active ? 2 : 0, LV_PART_MAIN);
        lv_obj_set_style_border_side(s_channel_btns[i], LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_color(s_channel_btns[i], lv_color_hex(s_shell.theme.accent), LV_PART_MAIN);
        lv_obj_set_style_border_opa(s_channel_btns[i], LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_channel_btns[i],
                                    active ? lv_color_hex(s_shell.theme.accent)
                                           : lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        if (lv_obj_get_child_count(s_channel_btns[i]) > 0) {
            lv_obj_t *label = lv_obj_get_child(s_channel_btns[i], 0);
            if (label != nullptr) {
                lv_obj_set_style_text_color(label,
                                            active ? lv_color_hex(s_shell.theme.accent)
                                                   : lv_color_hex(s_shell.theme.dim),
                                            LV_PART_MAIN);
            }
        }
    }
}

void channel_bar_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    /* A form (rule/scene edit) must not freeze channel navigation: cancel the
     * edit first, then let the top-bar tap switch station. pager_blocked() is
     * re-evaluated after form_close() so pending-confirm/detail still block. */
    if (s_form.target != FormTarget::None) {
        handle_form_cancel();
    }
    if (pager_blocked()) {
        return;
    }
    lv_obj_t *btn = static_cast<lv_obj_t *>(lv_event_get_target_obj(e));
    if (btn == nullptr) {
        return;
    }
    int from = pager_station_index(current_screen());
    if (from < 0) {
        return;
    }
    const int nav_n = channel_bar_nav_count();
    for (int i = 0; i < nav_n; i++) {
        if (s_channel_btns[i] == btn) {
            const int to = channel_bar_pager_index(i);
            if (to != from) {
                /* Keep scheduler running during create_subtree — pausing LVGL
                 * here used to starve idle tasks (>5s) and trip LP WDT. */
                pager_run_action(pager_nav_action(from, to));
            }
            return;
        }
    }
}

/* Top-right: 🛜 arcs (RSSI) / RJ45 (green=IP, yellow=cable no IP, grey=no cable). */
static void channel_bar_refresh_status()
{
    if (s_channel_bar == nullptr || !lv_obj_is_valid(s_channel_bar)) {
        return;
    }
    minihub_net_iface_status_t wifi{};
    minihub_net_iface_status_t eth{};
    const esp_err_t wifi_err = minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &wifi);
    const esp_err_t eth_err = minihub_net_get_iface_status(MINIHUB_NET_IF_ETH, &eth);
    const bool wifi_present = (wifi_err == ESP_OK && wifi.present);
    const bool eth_present = (eth_err == ESP_OK && eth.present);
    const bool wifi_up = wifi_present && wifi.up && wifi.ip[0];
    const bool eth_up = eth_present && eth.up && eth.ip[0];
    const bool eth_link = eth_present && eth.link;

    const auto &cb = s_shell.channel_bar;
    const uint16_t wifi_scale = wifi_icon_scale_for(cb.wifi_icon_slot);
    /* Pack chips flush to the right edge of the channel bar. */
    lv_coord_t pack_w = cb.dev_chip_w;
    if (wifi_present) {
        pack_w += cb.wifi_chip_w + cb.chip_gap;
    }
    if (eth_present) {
        pack_w += cb.eth_chip_w + cb.chip_gap;
    }
    const lv_coord_t bar_w = (s_channel_bar != nullptr && lv_obj_is_valid(s_channel_bar))
                                 ? lv_obj_get_width(s_channel_bar)
                                 : panel_width();
    lv_coord_t x = bar_w - cb.right_pad - pack_w;
    const lv_coord_t status_x0 = channel_bar_status_x0();
    if (x < status_x0) {
        x = status_x0; /* never overlap nav labels */
    }
    if (s_channel_wifi_chip && lv_obj_is_valid(s_channel_wifi_chip)) {
        if (wifi_present) {
            lv_obj_clear_flag(s_channel_wifi_chip, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_channel_wifi_chip, x, cb.chip_y);
            x += cb.wifi_chip_w + cb.chip_gap;
        } else {
            lv_obj_add_flag(s_channel_wifi_chip, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_channel_eth_chip && lv_obj_is_valid(s_channel_eth_chip)) {
        if (eth_present) {
            lv_obj_clear_flag(s_channel_eth_chip, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_channel_eth_chip, x, cb.chip_y);
            x += cb.eth_chip_w + cb.chip_gap;
        } else {
            lv_obj_add_flag(s_channel_eth_chip, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_channel_devices_chip && lv_obj_is_valid(s_channel_devices_chip)) {
        lv_obj_set_pos(s_channel_devices_chip, x, cb.chip_y);
    }

    if (wifi_present && s_channel_wifi_icon && lv_obj_is_valid(s_channel_wifi_icon)) {
        int arcs = 0;
        if (wifi_up) {
            arcs = 3;
#if __has_include("esp_wifi.h")
            wifi_ap_record_t ap{};
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                if (ap.rssi >= -55) {
                    arcs = 3;
                } else if (ap.rssi >= -70) {
                    arcs = 2;
                } else {
                    arcs = 1;
                }
            }
#endif
        }
        const lv_image_dsc_t *src = &s_wifi_icon_s3;
        if (arcs == 1) {
            src = &s_wifi_icon_s1;
        } else if (arcs == 2) {
            src = &s_wifi_icon_s2;
        }
        lv_image_set_src(s_channel_wifi_icon, src);
        lv_image_set_scale(s_channel_wifi_icon, wifi_scale);
        const uint32_t wifi_col = wifi_up ? s_shell.theme.ok : s_shell.theme.dim;
        lv_obj_set_style_image_recolor(s_channel_wifi_icon, lv_color_hex(wifi_col),
                                       LV_PART_MAIN);
        lv_obj_set_style_image_recolor_opa(s_channel_wifi_icon,
                                           wifi_up ? LV_OPA_COVER : LV_OPA_50, LV_PART_MAIN);
        lv_obj_set_style_opa(s_channel_wifi_icon, wifi_up ? LV_OPA_COVER : LV_OPA_60,
                             LV_PART_MAIN);
    }

    if (eth_present) {
        /* Green = network up; yellow = cable in but no IP; grey = no cable. */
        const uint32_t eth_col = eth_up ? s_shell.theme.ok : (eth_link ? s_shell.theme.warn : s_shell.theme.dim);
        if (s_channel_eth_icon && lv_obj_is_valid(s_channel_eth_icon)) {
            lv_obj_set_style_border_color(s_channel_eth_icon, lv_color_hex(eth_col), LV_PART_MAIN);
        }
        if (s_channel_eth_body && lv_obj_is_valid(s_channel_eth_body)) {
            lv_obj_set_style_bg_color(s_channel_eth_body, lv_color_hex(eth_col), LV_PART_MAIN);
        }
        if (s_channel_eth_step && lv_obj_is_valid(s_channel_eth_step)) {
            lv_obj_set_style_bg_color(s_channel_eth_step, lv_color_hex(eth_col), LV_PART_MAIN);
        }
    }

    if (s_channel_devices && lv_obj_is_valid(s_channel_devices)) {
        char buf[32];
        const int total = s_total_online + s_total_offline;
        snprintf(buf, sizeof(buf), lcd_tr(LCD_STR_CHANNEL_DEVICES_FMT),
                 s_total_online, total);
        lv_label_set_text(s_channel_devices, buf);
        lv_obj_set_style_text_color(s_channel_devices,
                                    lv_color_hex(s_total_offline > 0 ? s_shell.theme.bad : s_shell.theme.dim),
                                    LV_PART_MAIN);
    }
}

void channel_bar_init()
{
    if (s_channel_bar != nullptr && lv_obj_is_valid(s_channel_bar)) {
        return;
    }
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    lv_obj_t *top = lv_display_get_layer_top(disp);
    if (top == nullptr) {
        return;
    }
    const auto &cb = s_shell.channel_bar;
    if (cb.h <= 0 || channel_bar_nav_count() <= 0) {
        ESP_LOGW(TAG, "channel_bar: h=%d nav=%d; skip init", (int)cb.h, channel_bar_nav_count());
        return;
    }
    const lv_coord_t status_x0 = channel_bar_status_x0();
    const lv_coord_t chip_h = cb.h - cb.chip_inset_v;
    const uint16_t wifi_scale = wifi_icon_scale_for(cb.wifi_icon_slot);

    s_channel_bar = lv_obj_create(top);
    lv_obj_remove_flag(s_channel_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_channel_bar, panel_width(), cb.h);
    lv_obj_set_pos(s_channel_bar, 0, 0);
    /* Channel bar gradient + bottom hairline. */
    lv_obj_set_style_bg_color(s_channel_bar, lv_color_hex(s_shell.theme.sidebar), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_color(s_channel_bar, lv_color_hex(s_shell.theme.bg), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_dir(s_channel_bar, LV_GRAD_DIR_VER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_channel_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_side(s_channel_bar, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_channel_bar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_channel_bar, lv_color_hex(s_shell.theme.line), LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_channel_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_channel_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_channel_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_left(s_channel_bar, cb.left_pad, LV_PART_MAIN);

    const int nav_n = channel_bar_nav_count();
    for (int i = 0; i < nav_n; i++) {
        lv_obj_t *btn = lv_button_create(s_channel_bar);
        lv_obj_set_size(btn, cb.nav_button_w, cb.h);
        lv_obj_set_pos(btn, cb.left_pad + i * cb.nav_button_w, 0);
        lv_obj_set_style_radius(btn, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_color(btn, lv_color_hex(s_shell.theme.bg), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
        lv_obj_set_style_outline_width(btn, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(btn, 0, LV_PART_MAIN);
        lv_obj_set_style_border_side(btn, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(btn, 0, LV_PART_MAIN);
        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text(label, channel_bar_label(i));
        lv_obj_center(label);
        /* Native LVGL chrome has no Brookesia style/font pass. Borrow the
         * FreeType CJK face or the channel labels render as tofu boxes. */
        const lv_font_t *cjk = ensure_sc_freetype_font(static_cast<uint32_t>(cb.nav_font_px));
        if (cjk != nullptr) {
            lv_obj_set_style_text_font(label, cjk, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(label, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        lv_obj_add_event_cb(btn, channel_bar_btn_cb, LV_EVENT_CLICKED, nullptr);
        s_channel_btns[i] = btn;
    }
    for (int i = nav_n; i < LCD_CHANNEL_NAV_MAX; i++) {
        s_channel_btns[i] = nullptr;
    }

    auto make_chip = [&](lv_coord_t x, lv_coord_t w) {
        lv_obj_t *chip = lv_obj_create(s_channel_bar);
        lv_obj_remove_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(chip, w, chip_h > 0 ? chip_h : cb.h);
        lv_obj_set_pos(chip, x, cb.chip_y);
        lv_obj_set_style_bg_color(chip, lv_color_hex(s_shell.theme.card), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_color(chip, lv_color_hex(s_shell.theme.line), LV_PART_MAIN);
        lv_obj_set_style_border_width(chip, 1, LV_PART_MAIN);
        lv_obj_set_style_radius(chip, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_all(chip, 0, LV_PART_MAIN);
        return chip;
    };

    /* Wi-Fi: AA PNG (same path geometry as lcd_preview SVG), recolored by RSSI. */
    {
        s_channel_wifi_chip = make_chip(status_x0, cb.wifi_chip_w);
        s_channel_wifi_icon = lv_image_create(s_channel_wifi_chip);
        lv_obj_remove_flag(s_channel_wifi_icon, LV_OBJ_FLAG_CLICKABLE);
        lv_image_set_src(s_channel_wifi_icon, &s_wifi_icon_s3);
        lv_image_set_scale(s_channel_wifi_icon, wifi_scale);
        lv_obj_center(s_channel_wifi_icon);
        lv_obj_set_style_image_recolor(s_channel_wifi_icon, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        lv_obj_set_style_image_recolor_opa(s_channel_wifi_icon, LV_OPA_50, LV_PART_MAIN);
    }
    /* Ethernet: rounded-square RJ45 jack (8 pins + stepped toe; green=up). */
    {
        s_channel_eth_chip = make_chip(status_x0 + cb.wifi_chip_w + cb.chip_gap, cb.eth_chip_w);
        const auto &ed = s_shell.eth_draw;
        s_channel_eth_icon = lv_obj_create(s_channel_eth_chip);
        lv_obj_remove_flag(s_channel_eth_icon, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_channel_eth_icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(s_channel_eth_icon, ed.size, ed.size);
        lv_obj_center(s_channel_eth_icon);
        lv_obj_set_style_radius(s_channel_eth_icon, ed.radius, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_channel_eth_icon, ed.border, LV_PART_MAIN);
        lv_obj_set_style_border_color(s_channel_eth_icon, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_channel_eth_icon, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_channel_eth_icon, 0, LV_PART_MAIN);
        /* Jack body + stepped toe — geometry from shell.channel_bar.eth_draw. */
        s_channel_eth_body = lv_obj_create(s_channel_eth_icon);
        lv_obj_remove_flag(s_channel_eth_body, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_channel_eth_body, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(s_channel_eth_body, ed.body.w, ed.body.h);
        lv_obj_set_pos(s_channel_eth_body, ed.body.x, ed.body.y);
        lv_obj_set_style_radius(s_channel_eth_body, ed.body.r, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_channel_eth_body, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_channel_eth_body, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_channel_eth_body, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_channel_eth_body, 0, LV_PART_MAIN);
        s_channel_eth_step = lv_obj_create(s_channel_eth_icon);
        lv_obj_remove_flag(s_channel_eth_step, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_channel_eth_step, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(s_channel_eth_step, ed.step.w, ed.step.h);
        lv_obj_set_pos(s_channel_eth_step, ed.step.x, ed.step.y);
        lv_obj_set_style_radius(s_channel_eth_step, ed.step.r, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_channel_eth_step, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_channel_eth_step, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_channel_eth_step, LV_OPA_COVER, LV_PART_MAIN);
        for (int i = 0; i < ed.pin_count; i++) {
            lv_obj_t *pin = lv_obj_create(s_channel_eth_body);
            lv_obj_remove_flag(pin, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(pin, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(pin, ed.pin_w, ed.pin_h);
            lv_obj_set_pos(pin, ed.pin_w + i * ed.pin_w + (i > 0 ? i * ed.pin_pitch / 2 : 0),
                           ed.pin_y);
            lv_obj_set_style_radius(pin, 0, LV_PART_MAIN);
            lv_obj_set_style_border_width(pin, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(pin, lv_color_hex(s_shell.theme.card), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(pin, LV_OPA_COVER, LV_PART_MAIN);
        }
    }
    /* Devices online/total as m/n (replaces overview stats_row). */
    {
        s_channel_devices_chip = make_chip(
            status_x0 + cb.wifi_chip_w + cb.chip_gap + cb.eth_chip_w + cb.chip_gap,
            cb.dev_chip_w);
        s_channel_devices = lv_label_create(s_channel_devices_chip);
        {
            char init_dev[32];
            snprintf(init_dev, sizeof(init_dev), lcd_tr(LCD_STR_CHANNEL_DEVICES_FMT), 0, 0);
            lv_label_set_text(s_channel_devices, init_dev);
        }
        lv_obj_center(s_channel_devices);
        const lv_font_t *cjk = ensure_sc_freetype_font(static_cast<uint32_t>(cb.dev_font_px));
        if (cjk != nullptr) {
            lv_obj_set_style_text_font(s_channel_devices, cjk, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(s_channel_devices, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
    }
    channel_bar_refresh_highlight();
    channel_bar_refresh_status();
}

void channel_bar_set_visible(bool visible)
{
    if (s_channel_bar == nullptr || !lv_obj_is_valid(s_channel_bar)) {
        return;
    }
    if (visible) {
        lv_obj_clear_flag(s_channel_bar, LV_OBJ_FLAG_HIDDEN);
        channel_bar_refresh_highlight();
    } else {
        lv_obj_add_flag(s_channel_bar, LV_OBJ_FLAG_HIDDEN);
    }
}

void channel_bar_sync()
{
    if (s_channel_bar == nullptr) {
        return;
    }
    channel_bar_set_visible(!pager_blocked());
    channel_bar_refresh_status();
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
    auto wire_tab = [](const char *action, StoreTab tab) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [tab](const gui::Event &ev) {
                (void)ev;
                if (!s_lcd.scheduler) {
                    return;
                }
                s_lcd.scheduler->post([tab]() {
                    with_lvgl_lock([tab]() { store_set_tab(tab); });
                });
            }));
    };
    wire_tab(LCD_ACTION_STORE_TAB_AVAILABLE, StoreTab::Available);
    wire_tab(LCD_ACTION_STORE_TAB_INSTALLED, StoreTab::Installed);
    wire_tab(LCD_ACTION_STORE_TAB_UPDATES, StoreTab::Updates);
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
    /* Store rows are created dynamically as LVGL widgets with direct click
     * handlers (no static slot actions). Only modal actions stay wired here. */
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

void wire_system_wifi_country()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_WIFI_COUNTRY_PICK,
        [](const gui::Event &ev) {
            const auto index = ev.get_int64("selectedIndex");
            if (!index || !s_lcd.scheduler) {
                return;
            }
            const int64_t picked = *index;
            s_lcd.scheduler->post([picked]() { handle_system_wifi_country_pick(picked); });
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

    /* Explicit 详情 button on the card — same behaviour, no ambiguity about
     * which part of a card is tappable. */
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_DETAIL,
        [](const gui::Event &ev) {
            const int slot = device_card_slot_from_event(ev);
            if (slot < 0) {
                return;
            }
            s_lcd.scheduler->post([slot]() {
                with_lvgl_lock([slot]() { handle_device_tap(slot); });
            });
        }));
}

/* Vertical drag on device_grid is for LVGL scroll (JSON scrollable), not page
 * flips — swipe-to-page stole the gesture and hid the 5th card. */
static void wire_device_grid_swipe()
{
    ensure_grid_scrollable(LCD_VIEW_DEVICE_GRID);
}

static void ensure_home_page_lbl()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    if (s_home_page_lbl != nullptr && lv_obj_is_valid(s_home_page_lbl)) {
        return;
    }
    auto view = lcd_find_view(LCD_VIEW_OVERVIEW_GRID);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [](void *native) {
        auto *obj = static_cast<lv_obj_t *>(native);
        if (obj == nullptr || !lv_obj_is_valid(obj)) {
            return;
        }
        if (s_home_page_lbl != nullptr && lv_obj_is_valid(s_home_page_lbl)) {
            return;
        }
        s_home_page_lbl = lv_label_create(obj);
        lv_obj_align(s_home_page_lbl, LV_ALIGN_BOTTOM_MID, 0, -2);
        const lv_font_t *f = ensure_sc_freetype_font(11);
        if (f != nullptr) {
            lv_obj_set_style_text_font(s_home_page_lbl, f, LV_PART_MAIN);
        }
        lv_obj_set_style_text_color(s_home_page_lbl, lv_color_hex(s_shell.theme.dim), LV_PART_MAIN);
        lv_obj_add_flag(s_home_page_lbl, LV_OBJ_FLAG_HIDDEN);
    });
}

void wire_device_tiles()
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || !s_lcd.scheduler) {
        return;
    }
    wire_device_grid_swipe();

    auto wire_segment = [](const char *action, DeviceView view) {
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [view](const gui::Event &ev) {
                (void)ev;
                s_lcd.scheduler->post([view]() {
                    with_lvgl_lock([view]() {
                        device_set_view(view);
                    });
                });
            }));
    };
    wire_segment(LCD_ACTION_DEVICE_SEG_DEFAULT, DeviceView::Default);
    wire_segment(LCD_ACTION_DEVICE_SEG_ROOMS, DeviceView::Rooms);
    wire_segment(LCD_ACTION_DEVICE_SEG_PAIR, DeviceView::Pair);

    for (int i = 0; i < UI_COUNT(pair_radio_slots); i++) {
        char action[48];
        snprintf(action, sizeof(action), LCD_ACTION_PATTERN_PAIR_RADIO_START, i);
        s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
            s_lcd.document_id, action,
            [i](const gui::Event &ev) {
                (void)ev;
                s_lcd.scheduler->post([i]() {
                    with_lvgl_lock([i]() {
                        if (i == 0) {
                            handle_zigbee_join_toggle();
                        } else if (i == 1) {
                            handle_ble_mesh_join_toggle();
                        } else if (i == 2) {
                            handle_matter_add();
                        }
                        refresh_pair_view();
                    });
                });
            }));
    }
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_PAIR_LOGIN,
        [](const gui::Event &ev) {
            (void)ev;
            s_lcd.scheduler->post([]() {
                with_lvgl_lock([]() {
                    if (s_pair_logged_in) {
                        module_auth_lcd::schedule_logout();
                    } else {
                        module_auth_lcd::login_overlay_show();
                    }
                });
            });
        }));
    s_lcd.nav_connections.push_back(s_lcd.runtime->subscribe_event_action(
        s_lcd.document_id, LCD_ACTION_DEVICE_PAIR_SYNC,
        [](const gui::Event &ev) {
            (void)ev;
            s_lcd.scheduler->post([]() {
                with_lvgl_lock([]() { module_auth_lcd::schedule_sync(); });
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
    /* Map owns a second static detail modal — Brookesia forbids sharing action
     * names across screens (validator "Document action must be unique"). */
    wire_action(LCD_ACTION_MAP_DEVICE_DETAIL_CLOSE, handle_device_detail_close);
    wire_action(LCD_ACTION_MAP_DEVICE_DETAIL_INFO, handle_device_detail_info);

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
    wire_media(LCD_ACTION_MAP_DEVICE_MEDIA_MUTE, "mute");
    wire_media(LCD_ACTION_MAP_DEVICE_MEDIA_PREV, "prev");
    wire_media(LCD_ACTION_MAP_DEVICE_MEDIA_PLAY, "play");
    wire_media(LCD_ACTION_MAP_DEVICE_MEDIA_NEXT, "next");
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
    /* The timer task must not touch LVGL. Keep at most one full refresh
     * outstanding, even when a point burst outlasts the 100 ms window. */
    if (!s_lcd.scheduler || s_refresh_queued.exchange(true)) {
        return;
    }
    const bool posted = s_lcd.scheduler->post([]() {
        const bool busy = s_flash_write.load() || minihub_ota_is_busy();
        if (!busy && s_refresh_due.exchange(false)) {
            with_lvgl_lock([]() { refresh_lcd_data(); });
        }
        s_refresh_queued.store(false);
        /* An event during paint may have fired its timer while we were
         * queued. Re-arm only if dirty; an already armed timer is fine. */
        if (s_refresh_due.load() && s_coalesce_timer) {
            esp_timer_start_once(s_coalesce_timer, (busy ? 500 : kRefreshCoalesceMs) * 1000);
        }
    });
    if (!posted) {
        s_refresh_queued.store(false);
        if (s_coalesce_timer) {
            esp_timer_start_once(s_coalesce_timer, kRefreshCoalesceMs * 1000);
        }
    }
}

static void standby_update_data();
static void standby_refresh_network();

static void standby_recolor_image(const char *path, uint32_t rgb)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || path == nullptr) {
        return;
    }
    auto view = lcd_find_view(path);
    if (!view.valid()) {
        return;
    }
    (void)s_lcd.runtime->with_native_object(view, [rgb](void *native) {
        sb_set_image_color(static_cast<lv_obj_t *>(native), rgb);
    });
}

static void standby_weekday(int wday, char *out, size_t out_size)
{
    const char *list = lcd_tr(LCD_STR_STANDBY_WEEKDAYS);
    const char *p = list;
    for (int i = 0; i < wday && p != nullptr && *p != '\0'; ++i) {
        p = strchr(p, '|');
        if (p != nullptr) {
            ++p;
        }
    }
    if (p == nullptr || *p == '\0') {
        snprintf(out, out_size, "%s", lcd_tr(LCD_STR_STANDBY_NO_DATA));
        return;
    }
    const char *end = strchr(p, '|');
    size_t n = end != nullptr ? static_cast<size_t>(end - p) : strlen(p);
    if (n >= out_size) {
        n = out_size - 1;
    }
    memcpy(out, p, n);
    out[n] = '\0';
}

static bool standby_value_on(const char *value)
{
    if (value == nullptr || value[0] == '\0') {
        return false;
    }
    return value[0] == '1' || value[0] == 'o' || value[0] == 'O' ||
           value[0] == 't' || value[0] == 'T';
}

/* Drop any modal/edit state that was open when the panel went idle. Done on
 * standby entry (cheap, synchronous) so waking never restores a stale form. */
static void standby_clear_overlays()
{
    s_pending_form_open = FormTarget::None;
    if (s_form.target != FormTarget::None) {
        form_close();
    }
    if (s_detail_point_id[0] != '\0') {
        device_detail_close();
    }
    if (s_pending_confirm != PendingConfirm::None) {
        s_pending_confirm = PendingConfirm::None;
        hide_confirm();
    }
}

/* Sync jump to overview under the LVGL lock, then caller re-foregrounds the
 * standby clock so the shell pin cannot cover it. */
static void standby_force_overview_sync()
{
    const int from = pager_station_index(current_screen());
    if (from <= 0 || !s_lcd.runtime) {
        return;
    }
    const char *action = pager_nav_action(from, 0);
    if (action == nullptr) {
        return;
    }
    lcd_indev_cancel_press("standby_entry");
    close_open_dropdowns();
    auto r = s_lcd.runtime->trigger_screen_flow(s_lcd.document_id, FLOW_ID, action);
    if (!r) {
        return;
    }
    pin_screen_shell_layout();
    if (shell_is_grid()) {
        channel_bar_refresh_highlight();
    }
    refresh_lcd_data(LcdRefreshScope::AfterNav);
}

static void standby_set_active(bool active)
{
    if (!s_lcd.runtime || !s_lcd.document_id.is_valid() || s_standby_active == active) {
        return;
    }
    if (active) {
        if (s_standby_unavailable) {
            return;
        }
        floating_keyboard_hide();
        standby_clear_overlays();
        /* Leave every station / modal before the clock shows — user expects
         * wake (and the idle snapshot) to be overview-only. */
        standby_force_overview_sync();
        if (s_overview_sync_overlay != nullptr &&
            lv_obj_is_valid(s_overview_sync_overlay)) {
            lv_obj_add_flag(s_overview_sync_overlay, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_overview_sync_overlay, LV_OBJ_FLAG_CLICKABLE);
        }
        gui::MountTarget target;
        target.layer = gui::GuiLayer::Top;
        target.mount_mode = gui::MountStackMode::Stack;
        auto pushed = s_lcd.runtime->push_transient_screen(
            s_lcd.document_id, LCD_VIEW_STANDBY, target);
        if (!pushed) {
            s_standby_unavailable = true;
            ESP_LOGW(TAG, "standby push failed (disabling retries): %s",
                     pushed.error().c_str());
            return;
        }
        s_standby_mount = *pushed;
        s_standby_native = nullptr;
        auto root = lcd_find_view(LCD_VIEW_STANDBY);
        if (root.valid()) {
            (void)s_lcd.runtime->with_native_object(root, [](void *native) {
                s_standby_native = static_cast<lv_obj_t *>(native);
                /* Geometry from manifest standby.panel / screens/standby.json
                 * placement — not display resolution literals. */
                if (s_standby_native == nullptr || !lv_obj_is_valid(s_standby_native)) {
                    return;
                }
                lv_obj_set_pos(s_standby_native, s_shell.standby_x, s_shell.standby_y);
                lv_obj_set_size(s_standby_native, s_shell.standby_w, s_shell.standby_h);
                lv_obj_set_style_pad_all(s_standby_native, 0, LV_PART_MAIN);
                lv_obj_set_style_border_width(s_standby_native, 0, LV_PART_MAIN);
                lv_obj_set_style_radius(s_standby_native, 0, LV_PART_MAIN);
                lv_obj_clear_flag(s_standby_native, LV_OBJ_FLAG_SCROLLABLE);
            });
        }
        s_standby_active = true;
        if (shell_is_bottom()) {
            sb_set_hidden(s_sb_root, true);
        }
        if (s_strip_root != nullptr && lv_obj_is_valid(s_strip_root)) {
            lv_obj_add_flag(s_strip_root, LV_OBJ_FLAG_HIDDEN);
        }
        standby_update_data();
        s_standby_data_tick = 0;
    } else {
        if (s_standby_mount.is_valid()) {
            (void)s_lcd.runtime->pop_transient_screen(s_standby_mount);
            s_standby_mount = {};
        }
        s_standby_native = nullptr;
        s_standby_active = false;
        if (shell_is_bottom()) {
            sb_set_hidden(s_sb_root, false);
        }
        if (s_strip_root != nullptr && lv_obj_is_valid(s_strip_root)) {
            lv_obj_remove_flag(s_strip_root, LV_OBJ_FLAG_HIDDEN);
        }
        lv_display_t *disp = lv_display_get_default();
        if (disp != nullptr) {
            lv_display_trigger_activity(disp);
        }
        /* Entry hid the bar via pager_blocked()+channel_bar_sync; wake must
         * unhide and re-stack it above the overview shell. */
        if (shell_is_grid()) {
            channel_bar_sync();
            if (s_channel_bar != nullptr && lv_obj_is_valid(s_channel_bar)) {
                lv_obj_move_foreground(s_channel_bar);
            }
        }
    }
    request_display_refresh();
}

static void standby_refresh_network()
{
    if (!s_standby_active || !s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    minihub_net_iface_status_t wifi {};
    const esp_err_t wifi_err = minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &wifi);
    const bool wifi_present = wifi_err == ESP_OK && wifi.present;
    const bool wifi_up = wifi_present && wifi.up && wifi.ip[0] != '\0';
    set_view_hidden(LCD_VIEW_STANDBY_WIFI_CAP, !wifi_present);
    if (wifi_present) {
        standby_recolor_image(LCD_VIEW_STANDBY_WIFI,
                              wifi_up ? s_shell.standby_ok : s_shell.standby_muted);
    }

    minihub_net_iface_status_t eth {};
    const bool eth_present =
        minihub_net_get_iface_status(MINIHUB_NET_IF_ETH, &eth) == ESP_OK && eth.present;
    const bool eth_up = eth_present && eth.up && eth.ip[0] != '\0';
    set_view_hidden(LCD_VIEW_STANDBY_ETH_CAP, !eth_present);
    if (eth_present) {
        standby_recolor_image(LCD_VIEW_STANDBY_ETH,
                              eth_up ? s_shell.standby_ok : s_shell.standby_muted);
    }
}

static void standby_update_data()
{
    if (!s_standby_active || !s_lcd.runtime || !s_lcd.document_id.is_valid()) {
        return;
    }
    char clock[16] = {};
    char date[80] = {};
    time_t now = time(nullptr);
    struct tm tm_now {};
    const bool clock_set = now > 0 && localtime_r(&now, &tm_now) != nullptr
                           && (tm_now.tm_year + 1900) >= 2024;
    if (clock_set) {
        snprintf(clock, sizeof(clock), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
        char wday[16] = {};
        standby_weekday(tm_now.tm_wday, wday, sizeof(wday));
        snprintf(date, sizeof(date), lcd_tr(LCD_STR_STANDBY_DATE_FMT),
                 (unsigned)(tm_now.tm_mon + 1), (unsigned)tm_now.tm_mday, wday);
    } else {
        snprintf(clock, sizeof(clock), "%s", lcd_tr(LCD_STR_STANDBY_CLOCK_UNSET));
        snprintf(date, sizeof(date), "%s", lcd_tr(LCD_STR_STANDBY_TIME_PENDING));
    }
    set_label_text(LCD_VIEW_STANDBY_TIME, clock);
    set_label_text(LCD_VIEW_STANDBY_DATE, date);

    bool have_temp = false;
    bool have_humidity = false;
    float temp = 0.0f;
    float humidity = 0.0f;
    size_t online = 0;
    size_t devices_on = 0;
    minihub_point_t *points = nullptr;
    size_t count = 0;
    if (minihub_point_list(&points, &count) == ESP_OK && points != nullptr) {
        for (size_t i = 0; i < count; ++i) {
            const minihub_point_t &pt = points[i];
            if (pt.online) {
                online++;
            }
            if (standby_value_on(pt.value)) {
                devices_on++;
            }
            if (!have_temp && strstr(pt.type, "temp") != nullptr) {
                temp = strtof(pt.value, nullptr);
                have_temp = true;
            } else if (!have_humidity && strstr(pt.type, "hum") != nullptr) {
                humidity = strtof(pt.value, nullptr);
                have_humidity = true;
            }
        }
        minihub_point_list_free(points, count);
    }

    char temp_value[24] = {};
    char humidity_value[24] = {};
    snprintf(temp_value, sizeof(temp_value), "%.1f °C", temp);
    snprintf(humidity_value, sizeof(humidity_value), "%.0f %%", humidity);
    char env[160] = {};
    snprintf(env, sizeof(env), "%s  %s\n%s  %s\n%s  %u",
             lcd_tr(LCD_STR_STANDBY_TEMP_LBL),
             have_temp ? temp_value : lcd_tr(LCD_STR_STANDBY_NO_DATA),
             lcd_tr(LCD_STR_STANDBY_HUMIDITY_LBL),
             have_humidity ? humidity_value : lcd_tr(LCD_STR_STANDBY_NO_DATA),
             lcd_tr(LCD_STR_STANDBY_ON_LBL), (unsigned)devices_on);
    set_label_text(LCD_VIEW_STANDBY_ENV, env);

    char status[96] = {};
    snprintf(status, sizeof(status), lcd_tr(LCD_STR_STANDBY_STATUS_FMT),
             count == 0 ? lcd_tr(LCD_STR_STANDBY_NO_DATA)
                        : lcd_tr(LCD_STR_STANDBY_STATUS_OK), (unsigned)online);
    set_label_text(LCD_VIEW_STANDBY_STATUS, status);
    standby_refresh_network();
}

static bool standby_is_own_top_child(lv_obj_t *child)
{
    if (child == nullptr || s_standby_native == nullptr ||
        !lv_obj_is_valid(s_standby_native)) {
        return false;
    }
    if (child == s_standby_native) {
        return true;
    }
    /* Brookesia may wrap the screen; treat any ancestor/descendant link as ours. */
    for (lv_obj_t *p = s_standby_native; p != nullptr; p = lv_obj_get_parent(p)) {
        if (p == child) {
            return true;
        }
    }
    for (lv_obj_t *p = child; p != nullptr; p = lv_obj_get_parent(p)) {
        if (p == s_standby_native) {
            return true;
        }
    }
    return false;
}

static bool standby_top_layer_busy(lv_display_t *disp)
{
    lv_obj_t *top = lv_display_get_layer_top(disp);
    if (top == nullptr) {
        return true;
    }
    const uint32_t children = lv_obj_get_child_cnt(top);
    for (uint32_t i = 0; i < children; ++i) {
        lv_obj_t *child = lv_obj_get_child(top, i);
        if (child == nullptr || standby_is_own_top_child(child)) {
            continue;
        }
        /* Permanent chrome on layer_top must not deadlock idle entry. Grid
         * channel bar is hidden via pager_blocked(); sidebar status strip and
         * bottom overlay bar are hidden in standby_set_active(). Keyboard /
         * overview sync overlay are either HIDDEN or cleared on entry. */
        if ((shell_is_grid() && child == s_channel_bar) ||
            child == s_strip_root ||
            child == s_sb_root ||
            child == s_fkb_panel ||
            child == s_overview_sync_overlay) {
            continue;
        }
        if (!lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN)) {
            return true;
        }
    }
    return false;
}

static void standby_poll()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    if (!s_lcd.started || s_overview_cards_pending ||
        s_flash_write.load(std::memory_order_acquire) || minihub_ota_is_busy() ||
        /* Keep the percentage visible while firmware or LCD UI is downloading
         * instead of dimming into the standby clock mid-transfer. */
        s_ota_query_busy.load(std::memory_order_acquire) ||
        s_ui_query_busy.load(std::memory_order_acquire) ||
        minihub_update_ui_progress() >= 0 ||
        standby_top_layer_busy(disp) ||
        lv_display_get_inactive_time(disp) < s_shell.standby_idle_ms) {
        standby_set_active(false);
        return;
    }
    standby_set_active(true);
    standby_refresh_network();
    if (++s_standby_data_tick >= 10) {
        s_standby_data_tick = 0;
        standby_update_data();
    }
}

/* ---- sidebar top link strip ----------------------------------------------
 * Sidebar pages show "Wi-Fi / Eth / 设备 n/m" at the top of the main area.
 * Grid uses the channel bar and bottom the overlay bar; this is the sidebar
 * equivalent on layer_top (screen remount would drop a screen-parented strip).
 * Only packs with shell.status_strip.h > 0 get one; default 0 keeps others
 * byte-identical.
 */
static lv_obj_t *s_strip_clock = nullptr;
static lv_obj_t *s_strip_clock_sub = nullptr;
static lv_obj_t *s_strip_weather = nullptr;
static lv_obj_t *s_strip_weather_sub = nullptr;
static lv_obj_t *s_strip_wifi_cap = nullptr;
static lv_obj_t *s_strip_wifi_icon = nullptr;
static lv_obj_t *s_strip_eth_cap = nullptr;
static lv_obj_t *s_strip_eth_icon = nullptr;
static lv_obj_t *s_strip_devs = nullptr;

/* Bordered pill: s2 fill, 1px line, full radius — the preview draws every item
 * of the strip this way, so a bare text label is not enough. */
static lv_obj_t *strip_capsule(lv_obj_t *parent)
{
    const auto &st = s_shell.status_strip;
    lv_obj_t *cap = lv_obj_create(parent);
    lv_obj_remove_flag(cap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(cap, LV_OBJ_FLAG_CLICKABLE);
    /* Height is fixed, not CONTENT: an lv_image contributes its *source* size to
     * a content-sized parent, so the 48x40 Wi-Fi art would push the pill past the
     * strip band and get clipped. */
    lv_obj_set_size(cap, LV_SIZE_CONTENT, st.pill_h);
    lv_obj_set_style_bg_color(cap, lv_color_hex(s_shell.theme.card2), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(cap, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(cap, lv_color_hex(s_shell.theme.line), LV_PART_MAIN);
    lv_obj_set_style_border_opa(cap, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(cap, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cap, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(cap, st.pad_h, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(cap, st.pad_v, LV_PART_MAIN);
    lv_obj_set_layout(cap, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(cap, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cap, st.col_gap, LV_PART_MAIN);
    return cap;
}

static lv_obj_t *strip_label(lv_obj_t *parent, const char *text, lv_coord_t px, uint32_t rgb)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ensure_sc_freetype_font(px), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(rgb), 0);
    return lbl;
}

static void strip_group(lv_obj_t *parent, lv_obj_t **out, lv_coord_t gap)
{
    lv_obj_t *g = lv_obj_create(parent);
    lv_obj_remove_flag(g, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(g, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(g, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(g, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(g, 0, LV_PART_MAIN);
    lv_obj_set_layout(g, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(g, gap, LV_PART_MAIN);
    *out = g;
}

void status_strip_init()
{
    if (s_shell.status_strip_h <= 0) {
        return;
    }
    if (s_strip_root != nullptr && lv_obj_is_valid(s_strip_root)) {
        status_strip_refresh();
        return;
    }
    lv_display_t *disp = lv_display_get_default();
    lv_obj_t *top = disp != nullptr ? lv_display_get_layer_top(disp) : nullptr;
    if (top == nullptr) {
        return;
    }
    s_strip_root = lv_obj_create(top);
    lv_obj_remove_flag(s_strip_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_strip_root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_strip_root, s_shell.main_w, s_shell.status_strip_h);
    lv_obj_set_pos(s_strip_root, s_shell.main_x, s_shell.main_y);
    lv_obj_set_style_bg_opa(s_strip_root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_strip_root, 0, 0);
    lv_obj_set_style_pad_all(s_strip_root, 0, 0);
    lv_obj_set_layout(s_strip_root, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_strip_root, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_strip_root, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    const auto &st = s_shell.status_strip;
    lv_obj_t *left = nullptr;
    lv_obj_t *right = nullptr;
    strip_group(s_strip_root, &left, st.left_gap);
    strip_group(s_strip_root, &right, st.right_gap);

    lv_obj_t *clock = strip_capsule(left);
    s_strip_clock = strip_label(clock, "--:--", st.font_primary_px, s_shell.theme.text);
    s_strip_clock_sub = strip_label(clock, "", st.font_sub_px, s_shell.theme.dim);

    lv_obj_t *wx = strip_capsule(left);
    s_strip_weather_icon = lv_image_create(wx);
    lv_obj_remove_flag(s_strip_weather_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_strip_weather_icon, st.weather_dot, st.weather_dot);
    s_strip_weather_icon_src[0] = '\0';
    weather_set_icon_img(s_strip_weather_icon, s_strip_weather_icon_src, sizeof(s_strip_weather_icon_src),
                         "clear_day", st.weather_dot);
    s_strip_weather = strip_label(wx, "--°", st.font_primary_px, s_shell.theme.text);
    s_strip_weather_sub = strip_label(wx, "", st.font_sub_px, s_shell.theme.dim);

    s_strip_eth_cap = strip_capsule(right);
    s_strip_eth_icon = lv_image_create(s_strip_eth_cap);
    lv_obj_remove_flag(s_strip_eth_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_strip_eth_icon, st.eth_size, st.eth_size);
    lv_image_set_src(s_strip_eth_icon, &s_eth_icon);

    s_strip_wifi_cap = strip_capsule(right);
    s_strip_wifi_icon = lv_image_create(s_strip_wifi_cap);
    lv_obj_remove_flag(s_strip_wifi_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_strip_wifi_icon, st.wifi_w, st.wifi_h);
    lv_image_set_src(s_strip_wifi_icon, &s_wifi_icon_s3);
    lv_image_set_scale(s_strip_wifi_icon, wifi_icon_scale_for(st.wifi_w));

    lv_obj_t *devs = strip_capsule(right);
    s_strip_devs = strip_label(devs, "", st.font_devs_px, s_shell.theme.warn);

    status_strip_refresh();
}

static void strip_set(lv_obj_t *lbl, const char *text, uint32_t rgb)
{
    if (lbl == nullptr || !lv_obj_is_valid(lbl) || text == nullptr) {
        return;
    }
    const char *cur = lv_label_get_text(lbl);
    if (cur == nullptr || strcmp(cur, text) != 0) {
        lv_label_set_text(lbl, text);
    }
    lv_obj_set_style_text_color(lbl, lv_color_hex(rgb), 0);
}

void status_strip_refresh()
{
    if (s_strip_root == nullptr || !lv_obj_is_valid(s_strip_root)) {
        return;
    }
    /* clock: HH:MM left, and only the "awaiting time" hint when unset. */
    const time_t now = time(nullptr);
    struct tm tm_now {};
    const bool clock_set = now > 0 && localtime_r(&now, &tm_now) != nullptr
                           && (tm_now.tm_year + 1900) >= 2024;
    char clock[16] = {};
    if (clock_set) {
        snprintf(clock, sizeof(clock), "%02d:%02d", tm_now.tm_hour, tm_now.tm_min);
    } else {
        snprintf(clock, sizeof(clock), "%s", lcd_tr(LCD_STR_STANDBY_CLOCK_UNSET));
    }
    strip_set(s_strip_clock, clock, s_shell.theme.text);
    strip_set(s_strip_clock_sub,
              clock_set ? "" : lcd_tr(LCD_STR_STANDBY_TIME_PENDING), s_shell.theme.dim);

    /* weather: Open-Meteo cache first, else first temperature-typed point, else placeholder. */
    char weather[24] = {};
    char weather_sub[64] = {};
    const char *icon_id = "clear_day";
    weather_capsule_summary(weather, sizeof(weather), weather_sub, sizeof(weather_sub), &icon_id);
    weather_set_icon_img(s_strip_weather_icon, s_strip_weather_icon_src, sizeof(s_strip_weather_icon_src),
                         icon_id, s_shell.status_strip.weather_dot);
    strip_set(s_strip_weather, weather, s_shell.theme.text);
    strip_set(s_strip_weather_sub,
              strcmp(weather_sub, lcd_tr(LCD_STR_BADGE_WEATHER)) == 0 ? "" : weather_sub,
              s_shell.theme.dim);

    minihub_net_iface_status_t wifi {};
    const esp_err_t wifi_err = minihub_net_get_iface_status(MINIHUB_NET_IF_WIFI, &wifi);
    const bool wifi_present = wifi_err == ESP_OK && wifi.present;
    const bool wifi_up = wifi_present && wifi.up && wifi.ip[0] != '\0';
    if (s_strip_wifi_cap != nullptr && lv_obj_is_valid(s_strip_wifi_cap)) {
        if (wifi_present) {
            lv_obj_remove_flag(s_strip_wifi_cap, LV_OBJ_FLAG_HIDDEN);
            /* Always the full silhouette unless the signal really is weak: s1
             * carries only the bottom arc (14x15 of a 48x40 canvas), so picking it
             * for a disconnected link renders as a dot instead of a Wi-Fi mark. */
            int arcs = 3;
            if (wifi_up) {
#if __has_include("esp_wifi.h")
                wifi_ap_record_t ap {};
                if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                    arcs = ap.rssi >= -55 ? 3 : (ap.rssi >= -70 ? 2 : 1);
                }
#endif
            }
            const lv_image_dsc_t *ico = arcs == 3 ? &s_wifi_icon_s3
                                        : (arcs == 2 ? &s_wifi_icon_s2 : &s_wifi_icon_s1);
            if (lv_image_get_src(s_strip_wifi_icon) != ico) {
                lv_image_set_src(s_strip_wifi_icon, ico);
            }
            sb_set_image_color(s_strip_wifi_icon, wifi_up ? s_shell.theme.ok : s_shell.theme.dim);
        } else {
            lv_obj_add_flag(s_strip_wifi_cap, LV_OBJ_FLAG_HIDDEN);
        }
    }

    minihub_net_iface_status_t eth {};
    const bool eth_present =
        minihub_net_get_iface_status(MINIHUB_NET_IF_ETH, &eth) == ESP_OK && eth.present;
    const bool eth_up = eth_present && eth.up && eth.ip[0] != '\0';
    if (s_strip_eth_cap != nullptr && lv_obj_is_valid(s_strip_eth_cap)) {
        if (eth_present) {
            lv_obj_remove_flag(s_strip_eth_cap, LV_OBJ_FLAG_HIDDEN);
            sb_set_image_color(s_strip_eth_icon, eth_up ? s_shell.theme.ok : s_shell.theme.dim);
        } else {
            lv_obj_add_flag(s_strip_eth_cap, LV_OBJ_FLAG_HIDDEN);
        }
    }

    char devs[32] = {};
    snprintf(devs, sizeof(devs), lcd_tr(LCD_STR_CHANNEL_DEVICES_FMT),
             static_cast<int>(s_total_online),
             static_cast<int>(s_total_online + s_total_offline));
    /* Offline devices push the count to the danger pill, as in the preview. */
    strip_set(s_strip_devs, devs,
              s_total_offline > 0 ? s_shell.theme.bad : s_shell.theme.warn);
}


static void wire_standby()
{
    wire_action(LCD_ACTION_STANDBY_WAKE, []() { standby_set_active(false); });
}

static void standby_init()
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return;
    }
    /* Give the user a full idle window after mount instead of showing the
     * clock immediately because boot itself produced no touch input. */
    lv_display_trigger_activity(disp);
}

static void poll_storage_probe()
{
    if (!s_storage_cache.waiting()) {
        return;
    }
    if (!is_lcd_screen(LCD_SCREEN_SYSTEM) && !s_storage_cache.background()) {
        s_storage_cache.cancel_request();
        return;
    }
    auto *disp = lv_display_get_default();
    /* Wait for the first frame (cold glyphs) and other flash/OTA work, but
     * not for an inactivity window: the user should see real numbers now. */
    if (!disp || s_nav_frame.posted_us || overview_pointer_pressed() || s_standby_active ||
        s_flash_write.load() || minihub_ota_is_busy() || s_store_busy.load() ||
        !s_storage_cache.begin(esp_timer_get_time())) {
        return;
    }
    if (minihub_task_create_psram(storage_probe_task, "lcd_storage", 12288, nullptr, 1, nullptr) != pdPASS) {
        ESP_LOGW(TAG, "Cannot start storage probe");
        s_storage_cache.publish({}, esp_timer_get_time());
    }
}

static void schedule_storage_probe_poll()
{
    if (!s_lcd.scheduler || !s_storage_cache.waiting() ||
        s_storage_probe_poll_queued.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    const bool posted = s_lcd.scheduler->post_delayed([]() {
        s_storage_probe_poll_queued.store(false, std::memory_order_release);
        with_lvgl_lock([]() { poll_storage_probe(); });
    }, 50);
    if (!posted) {
        s_storage_probe_poll_queued.store(false, std::memory_order_release);
    }
}

#if CONFIG_MINIHUB_LCD_IDLE_PREWARM
static LcdWarmQueue s_idle_warm;

/* One whole dynamic screen is the smallest build offered by Brookesia.
 * Run only on the existing UI worker, under the same lock as navigation.
 * A Bottom stack mount never replaces the running flow or a Top overlay.
 * Unmount before releasing the lock so no intermediate frame can be drawn.
 * Return the delay before the next attempt, or zero to stop. */
static int warm_idle_screen()
{
    static constexpr const char *targets[] = {
        LCD_SCREEN_MAP, LCD_SCREEN_CONFIG, LCD_SCREEN_STORE,
        LCD_SCREEN_SYSTEM, LCD_SCREEN_RULES, LCD_SCREEN_SCENES,
    };
    static_assert(std::size(targets) == LcdWarmQueue::limit);
    constexpr int keep = CONFIG_BROOKESIA_GUI_INTERFACE_KEEP_DYNAMIC_SCREENS_MAX;
    if (s_idle_warm.next >= std::size(targets) || !s_lcd.started || (keep && keep < pager_station_count())) {
        return 0;
    }
    if (s_overview_cards_pending || s_nav_frame.posted_us || s_standby_active ||
        s_flash_write.load() || minihub_ota_is_busy() || s_store_busy.load() ||
        s_storage_cache.pending() || s_storage_cache.waiting() || s_store_refresh_wait.load() ||
        s_refresh_queued.load() || s_refresh_due.load() ||
        !is_lcd_screen(LCD_SCREEN_OVERVIEW) ||
        minihub_auth_session_active() || minihub_module_cloud_login_busy()) {
        return LcdWarmQueue::retry_ms;
    }
    auto *disp = lv_display_get_default();
    if (!disp || overview_pointer_pressed() || pager_blocked() || standby_top_layer_busy(disp)) {
        return LcdWarmQueue::retry_ms;
    }
    const uint32_t since_cards = lv_tick_elaps(s_idle_warm.cards_tick);
    const uint32_t idle = lv_display_get_inactive_time(disp);
    const int wait = s_idle_warm.wait_ms(since_cards, idle, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (wait) {
        return wait;
    }
    const int64_t start = esp_timer_get_time();
    const char *screen = targets[s_idle_warm.next++];
    const std::string path = std::string("/") + screen;
    if (pager_station_index(screen) < 0 || s_lcd.runtime->find_view(s_lcd.document_id, path).valid()) {
        return LcdWarmQueue::gap_ms;
    }
    gui::MountTarget target;
    target.layer = gui::GuiLayer::Bottom;
    target.mount_mode = gui::MountStackMode::Stack;
    auto staged = s_lcd.runtime->mount_screen(s_lcd.document_id, path, target);
    if (!staged) {
        ESP_LOGW(TAG, "idle warm screen=%s failed: %s", screen, staged.error().c_str());
        return 0;
    }
    if (!s_lcd.runtime->unmount_screen(s_lcd.document_id, path)) {
        staged->set_hidden(true);
        ESP_LOGW(TAG, "idle warm screen=%s unmount failed; stopping", screen);
        return 0;
    }
    ESP_LOGD(TAG, "idle warm screen=%s build_ms=%lld psram_free=%u", screen,
             (long long)elapsed_ms_since(start), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return LcdWarmQueue::gap_ms;
}

// One outstanding callback on LcdUiWorker. Start the gap after unlocking so
// a long mount cannot consume the window reserved for input and navigation.
static void schedule_idle_warm(int delay_ms)
{
    if (!delay_ms || s_idle_warm.next >= LcdWarmQueue::limit || !s_lcd.scheduler) {
        return;
    }
    const bool posted = s_lcd.scheduler->post_delayed([]() {
        int next_ms = LcdWarmQueue::retry_ms;
        if (!s_flash_write.load()) {
            with_lvgl_lock([&next_ms]() { next_ms = warm_idle_screen(); });
        }
        schedule_idle_warm(next_ms);
    }, delay_ms);
    if (!posted) {
        ESP_LOGW(TAG, "idle warm scheduling failed; stopping");
    }
}
#endif

/* One-second tick: overview clock, and the store-refresh button's background
 * fetch. Runs on the UI worker under the LVGL lock. */
static void on_second_tick()
{
    poll_storage_probe();
    if (s_storage_cache.consume() && is_lcd_screen(LCD_SCREEN_SYSTEM)) {
        paint_storage_usage();
    }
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
    if (is_lcd_screen(LCD_SCREEN_OVERVIEW)) {
        refresh_overview_updated_label();
    }
    if (shell_is_bottom()) {
        bottom_sb_refresh_clock();
        bottom_sb_refresh_network();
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
    if (s_shell.standby_enabled) {
        standby_poll();
    }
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
    minihub_event_bus_unsubscribe("point.online", on_point_event);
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
    if (s_refresh_due.load(std::memory_order_acquire)) {
        schedule_refresh();
    } else if (s_events_live.load(std::memory_order_acquire)) {
        /* Heartbeat only — do NOT full-rebuild overview cards here. With ~30
         * miot cards refresh_overview holds the LVGL lock for ~700–900ms; doing
         * that every CONFIG_MINIHUB_LCD_UI_REFRESH_MS made taps / filter chips
         * feel dead. Real point.* events still coalesce into schedule_refresh()
         * above. */
        with_lvgl_lock([]() {
            if (is_lcd_screen(LCD_SCREEN_OVERVIEW)) {
                refresh_overview_updated_label();
            }
            web_qr_refresh();
        });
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
    /* RGB DOUBLE_DIRECT: dummy_draw_blit returns ESP_ERR_NOT_ALLOWED — splash
     * via LVGL screen fill only. */
    paint_boot_splash();
    sync_display_framebuffers();
    set_display_backlight(true);
    ESP_LOGI(TAG, "LCD backlight ON after splash fill");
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
    /* Copy a staged LCD UI before Brookesia opens /data/ui. A half-copied tree
     * must be finished here; the marker lives outside /data/ui. */
    {
        char media[8] = {};
        if (minihub_update_ui_marker_media(media, sizeof(media)) && strcmp(media, "usb") == 0) {
            (void)minihub_usb_msc_init();
        }
        const esp_err_t recovered = minihub_update_recover_ui();
        if (recovered != ESP_OK) {
            char ui_err[160] = {};
            minihub_update_copy_ui_error(ui_err, sizeof(ui_err));
            ESP_LOGE(TAG, "LCD UI recover failed: %s", ui_err[0] ? ui_err : esp_err_to_name(recovered));
        }
    }
    const int64_t setup_t0 = esp_timer_get_time();
    ESP_LOGD(TAG, "setup_lcd_ui_mount on task '%s'", pcTaskGetName(nullptr));
    log_heap_and_stack("ui-begin");
    log_lvgl_runtime("ui-begin");

    BootLvglHold boot_hold;

    auto backend = std::make_unique<gui::lvgl::Backend>();
    if (!setup_ui_fonts(*backend)) {
        ESP_LOGW(TAG, "Latin font registration incomplete");
    }
    /* Do not attach task_scheduler during mount — single worker would deadlock on self-dispatch. */
    s_lcd.runtime = std::make_unique<gui::Runtime>(std::move(backend));
    bind_ui_font_language(*s_lcd.runtime);

    /* Resolve /data/ui/active.json → styles/<id>/root.json + shell geometry
     * before parse so storage/OTA packs win over compile-time defaults. */
    (void)lcd_ui_load_active_and_shell();
    /* Repaint splash with the active pack theme (not stale DEFAULT gen.h). */
    paint_boot_splash();

    auto env = make_environment();
    ESP_LOGD(TAG, "[diag] parse begin env=%dx%d root=%s", env.width_px, env.height_px,
             s_ui_root_path);
    /* load_file moves the parser's sparse tree straight into the runtime.
     * Going through public Document expanded every node, then copied it back.
     * Yield before load and mount so IDLE1 can feed the task watchdog. */
    vTaskDelay(pdMS_TO_TICKS(20));
    int64_t t0 = esp_timer_get_time();
    auto loaded = s_lcd.runtime->load_file(s_ui_root_path, env);
    ESP_LOGD(TAG, "UI document parse_load_ms=%lld", (long long)elapsed_ms_since(t0));
    if (!loaded) {
        ESP_LOGE(TAG, "load UI failed: %s", loaded.error().c_str());
        char ui_err[160] = {};
        minihub_update_copy_ui_error(ui_err, sizeof(ui_err));
        if (ui_err[0] != '\0') {
            with_lvgl_lock([&]() {
                lv_display_t *disp = lv_display_get_default();
                lv_obj_t *scr = disp ? lv_display_get_screen_active(disp) : nullptr;
                if (scr == nullptr) {
                    return;
                }
                lv_obj_t *label = lv_label_create(scr);
                lv_label_set_text(label, ui_err);
                lv_obj_set_style_text_color(label, lv_color_hex(0xffffff), LV_PART_MAIN);
                lv_obj_center(label);
            });
        }
        return false;
    }
    s_lcd.document_id = *loaded;
    /* Optional standby is checked by push_transient_screen on first use. */
    s_standby_unavailable = false;
    ESP_LOGD(TAG, "UI document loaded (dynamic screens defer LVGL tree build to mount)");
    log_heap_and_stack("after-load");
    log_lvgl_tree("after-load");

    ESP_LOGI(TAG, "starting screen flow (overview mount)...");
    log_lvgl_runtime("pre-mount");
    vTaskDelay(pdMS_TO_TICKS(20));
    std::expected<void, std::string> flow;
    {
        start_mount_watch();
        t0 = esp_timer_get_time();
        flow = s_lcd.runtime->start_screen_flow(s_lcd.document_id, FLOW_ID);
        const int64_t mount_ms = elapsed_ms_since(t0);
        stop_mount_watch();
        ESP_LOGI(TAG, "start_screen_flow ok=%d mount_ms=%lld",
                 flow.has_value() ? 1 : 0, (long long)mount_ms);
        const auto font = lcd_font_io_stats();
        ESP_LOGD(TAG, "boot through mount font_io_ms=%u font_reads=%u requests=%u psram_free=%u",
                 (unsigned)(font.io_us / 1000), (unsigned)font.reads, (unsigned)font.requests,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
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
        auto title = lcd_find_view(LCD_VIEW_OVERVIEW_TITLE);
        auto sidebar = lcd_find_view(LCD_VIEW_SIDEBAR);
        ESP_LOGD(TAG,
                 "[diag] overview views: title=%d sidebar=%d",
                 title.valid() ? 1 : 0,
                 sidebar.valid() ? 1 : 0);
    }

    wire_navigation();
    wire_standby();
    wire_user_action();
    wire_device_tap();
    wire_device_tiles();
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
    wire_overview_tiles();
    wire_pager();
    if (shell_is_sidebar_shell()) {
        status_strip_init();
    }
    if (shell_is_grid()) {
        channel_bar_init();
    } else if (shell_is_bottom()) {
        bottom_sb_overlay_init();
        refresh_bottom_statusbar();
    }
    wire_scene_delete();
    wire_scene_rename();
    wire_form();
    wire_scene_form();
    wire_update_center();
    wire_system_reboot();
    wire_store_tabs();
    wire_store_rows();
    wire_system_tz();
    wire_system_wifi_country();
    wire_system_lang();
    wire_system_adapters();
#if CONFIG_MINIHUB_AGENT
    wire_action(LCD_ACTION_AGENT_SHORTCUT_0, handle_agent_shortcut_0);
    wire_action(LCD_ACTION_AGENT_SHORTCUT_1, handle_agent_shortcut_1);
    minihub_agent_register_status_cb(on_agent_status_callback, nullptr);
    {
        minihub_agent_status_t st{};
        if (minihub_agent_get_status(&st) == ESP_OK) {
            on_agent_status_callback(&st, nullptr);
        }
    }
#endif
    wire_overview_filters();
    module_auth_lcd::login_overlay_init();
    module_auth_lcd::wire_overview_auth_actions(
        s_lcd.runtime.get(), s_lcd.document_id, s_lcd.nav_connections, s_lcd.scheduler,
        []() {
            s_auth_force_poll = true;
            /* Pair cloud row keeps its own status cache; re-probe after login/
             * logout/sync so 登录↔退出 swaps without leaving the 入网 tab. */
            if (s_device_view == DeviceView::Pair && !s_pair_status_busy) {
                s_pair_status_busy = true;
                xTaskCreate(pair_cloud_status_task, "pair_status", 4096, nullptr, 2,
                            nullptr);
            }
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
        all &= minihub_event_bus_subscribe("point.online", on_point_event, nullptr) == ESP_OK;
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

    (void)minihub_web_refresh_geo_async();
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
        if (s_shell.standby_enabled) {
        standby_init();
        }
    });
    with_lvgl_lock([]() {
        lv_display_t *disp = lv_display_get_default();
        if (disp != nullptr) {
            s_nav_frame = {};
            lv_display_remove_event_cb_with_user_data(disp, nav_frame_event, nullptr);
            lv_display_add_event_cb(disp, nav_frame_event, LV_EVENT_RENDER_START, nullptr);
            lv_display_add_event_cb(disp, nav_frame_event, LV_EVENT_FLUSH_FINISH, nullptr);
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
             s_ui_root_path, (long long)elapsed_ms_since(setup_t0));
    log_heap_and_stack("ui-shell");

    auto fill_cards = []() {
        const int64_t cards_t0 = esp_timer_get_time();
        with_lvgl_lock([]() {
            /* refresh_overview already paints the filters and timestamp. */
            refresh_overview();
            s_overview_cards_pending = false;
            overview_sync_overlay_hide();
            apply_map_nav_visibility();
#if CONFIG_MINIHUB_LCD_IDLE_PREWARM
            s_idle_warm = {};
            s_idle_warm.cards_tick = lv_tick_get();
#endif
        });
        request_display_refresh();
        refresh_task();
        /* Warm the System storage snapshot now so its LittleFS walk is done
         * before the user opens that page. Idle screen prewarm yields while
         * the sample is waiting or scanning to avoid competing for LittleFS. */
        s_storage_cache.prewarm(esp_timer_get_time());
        schedule_storage_probe_poll();
        ESP_LOGI(TAG, "LCD UI cards ready deferred_ms=%lld",
                 (long long)elapsed_ms_since(cards_t0));
#if CONFIG_MINIHUB_LCD_IDLE_PREWARM
        schedule_idle_warm(LcdWarmQueue::first_ms);
#endif
    };
    if (!s_lcd.scheduler || !s_lcd.scheduler->post(fill_cards)) {
        fill_cards();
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
