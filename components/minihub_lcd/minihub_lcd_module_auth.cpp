/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * On-device auth wizard for Store modules with credentials_2fa (login →
 * captcha → SMS), matching the Web console state machine.
 */

#include "minihub_lcd_module_auth.h"
#include "minihub_lcd_keyboard.h"
#include "ui_contract.gen.h"
#include "minihub_lcd_i18n.h"
#include "lcd_font_stream.h"
#include "lcd_strings.gen.h"

#include <sys/stat.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

#include "brookesia/gui_lvgl.hpp"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "widgets/textarea/lv_textarea_private.h"
#if LV_USE_FREETYPE
#include "libs/freetype/lv_freetype.h"
#endif

extern "C" {
#include "minihub_geo.h"
#include "minihub_hub.h"
#include "minihub_module.h"
#include "cJSON.h"
}
/* Avoid minihub_auth.h (pulls esp_http_server into this component). */
extern "C" bool minihub_auth_session_active(void);

/* Log tag, not a UI action name; split the literal so the contract lint does
 * not misclassify it as a bare action macro name. */
static const char *TAG = "auth" "_lcd";
static const char *SC_FONT_PATH = LCD_SC_FONT_PATH;
static const char *CAPTCHA_DIR = "/data/tmp";
static const char *CAPTCHA_PATH_JPG = "/data/tmp/auth_captcha.jpg";
static const char *CAPTCHA_PATH_PNG = "/data/tmp/auth_captcha.png";

namespace module_auth_lcd {
namespace {

enum class Step {
    Credentials,
    Captcha,
    Sms,
    Homes,
    NetworkError,
    WebBusy,
};

struct AuthLoginUi {
    lv_obj_t *root = nullptr;
    lv_obj_t *panel = nullptr;
    lv_obj_t *title = nullptr;
    lv_obj_t *hint = nullptr;
    lv_obj_t *cred_box = nullptr;
    lv_obj_t *user_lbl = nullptr;
    lv_obj_t *user_ta = nullptr;
    lv_obj_t *pass_lbl = nullptr;
    lv_obj_t *pass_row = nullptr;
    lv_obj_t *pass_ta = nullptr;
    lv_obj_t *pass_show_btn = nullptr;
    lv_obj_t *pass_show_lbl = nullptr;
    lv_obj_t *captcha_row = nullptr;
    lv_obj_t *captcha_img = nullptr;
    lv_obj_t *icode_ta = nullptr;
    lv_obj_t *ticket_ta = nullptr;
    lv_obj_t *home_list = nullptr;
    lv_obj_t *btn_row = nullptr;
    lv_obj_t *primary_btn = nullptr;
    lv_obj_t *primary_lbl = nullptr;
    lv_obj_t *refresh_btn = nullptr;
    lv_obj_t *refresh_lbl = nullptr;
    lv_obj_t *cancel_btn = nullptr;
    lv_obj_t *cancel_lbl = nullptr;
    lv_font_t *font = nullptr;
    Step step = Step::Credentials;
    bool busy = false;
    bool inited = false;
    /* Cleared SCROLLABLE for the duration of an action-button press so the
     * login root cannot absorb the tap as a vertical fling. */
    bool scroll_press_frozen = false;
    char captcha_lv_path[72] = {};
    char captcha_fs_path[64] = {};
    uint32_t captcha_seq = 0;
};

AuthLoginUi s_ui;
std::shared_ptr<esp_brookesia::lib_utils::TaskScheduler> s_scheduler;
AuthDoneFn s_on_auth_done;

/* Full-screen view-only shield while the web console holds cloud login.
 * Semi-transparent so overview stays visible; clicks are absorbed. */
lv_obj_t *s_web_guard = nullptr;
lv_obj_t *s_web_guard_card = nullptr;
lv_obj_t *s_web_guard_lbl = nullptr;

bool current_auth_adapter(char *out, size_t out_len)
{
    return minihub_module_pick_auth_adapter(out, out_len);
}

void with_lvgl_lock(const std::function<void()> &fn)
{
    esp_brookesia::gui::lvgl::lock_thread();
    fn();
    esp_brookesia::gui::lvgl::unlock_thread();
}

const lv_font_t *overlay_font()
{
#if LV_USE_FREETYPE
    if (s_ui.font != nullptr) {
        return s_ui.font;
    }
    struct stat st {};
    if (stat(SC_FONT_PATH, &st) != 0 || st.st_size <= 0) {
        ESP_LOGW(TAG, "overlay font missing: %s", SC_FONT_PATH);
        return LV_FONT_DEFAULT;
    }
    s_ui.font = lv_freetype_font_create(SC_FONT_PATH, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 16,
                                        LV_FREETYPE_FONT_STYLE_NORMAL);
    if (s_ui.font == nullptr) {
        ESP_LOGW(TAG, "overlay freetype font failed");
        return LV_FONT_DEFAULT;
    }
    return s_ui.font;
#else
    return LV_FONT_DEFAULT;
#endif
}

void style_text(lv_obj_t *obj, uint32_t color = 0xeef2ff)
{
    lv_obj_set_style_text_font(obj, overlay_font(), LV_PART_MAIN);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), LV_PART_MAIN);
}

void strip_lv_defaults(lv_obj_t *obj)
{
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(obj, 0, LV_PART_MAIN);
}

void style_button(lv_obj_t *btn, uint32_t bg, uint32_t border)
{
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_border_color(btn, lv_color_hex(border), LV_PART_MAIN);
    lv_obj_set_style_border_width(btn, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(btn, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
    /* Tap on 确定/取消 must not fling the SCROLLABLE login root. */
    lv_obj_remove_flag(btn, LV_OBJ_FLAG_SCROLL_CHAIN);
}

void style_textarea(lv_obj_t *ta)
{
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0x0b0f1a), LV_PART_MAIN);
    lv_obj_set_style_border_color(ta, lv_color_hex(0x243049), LV_PART_MAIN);
    lv_obj_set_style_border_width(ta, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(ta, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(ta, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(ta, 8, LV_PART_MAIN);
    lv_obj_set_style_text_color(ta, lv_color_hex(0xeef2ff), LV_PART_MAIN);
    lv_obj_set_style_text_font(ta, overlay_font(), LV_PART_MAIN);
    /* Dark field: default caret is near-invisible; draw a light bar. Do NOT set
     * CURSOR anim_duration here — that starts LVGL's blink on every field so
     * account + password blink together before either is tapped. Duration is
     * enabled only when floating_keyboard_apply_cursor(..., true). */
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0xeef2ff), LV_PART_CURSOR);
    lv_obj_set_style_border_width(ta, 0, LV_PART_CURSOR);
    lv_obj_set_style_pad_left(ta, 1, LV_PART_CURSOR);
    lv_obj_set_style_pad_right(ta, 1, LV_PART_CURSOR);
    lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_bullet(ta, "*");
    lv_obj_remove_flag(ta, LV_OBJ_FLAG_SCROLLABLE);
    /* Parent overlay scrolls manually; do not let focus auto-lift the card. */
    lv_obj_remove_flag(ta, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    /* Labels already name the field; keep the box empty until the user types.
     * Also start with no caret — only the tapped field blinks. */
    auto *ta_ext = reinterpret_cast<lv_textarea_t *>(ta);
    lv_anim_delete(ta, nullptr);
    lv_obj_remove_state(ta, LV_STATE_FOCUSED);
    ta_ext->cursor.show = 0;
}

lv_obj_t *make_field_label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text);
    lv_obj_set_width(lbl, lv_pct(100));
    style_text(lbl, 0x8b9bb4);
    return lbl;
}

void module_label(const char *key, const char *fallback, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    snprintf(out, out_len, "%s", fallback ? fallback : "");
    char adapter[32] = {};
    if (current_auth_adapter(adapter, sizeof(adapter))) {
        (void)minihub_module_ui_label(adapter, key, out, out_len);
    }
}

void clear_captcha_image()
{
    if (s_ui.captcha_img && lv_obj_is_valid(s_ui.captcha_img)) {
        lv_image_set_src(s_ui.captcha_img, nullptr);
    }
    if (s_ui.captcha_lv_path[0]) {
        s_ui.captcha_lv_path[0] = '\0';
    }
    if (s_ui.captcha_fs_path[0]) {
        unlink(s_ui.captcha_fs_path);
        s_ui.captcha_fs_path[0] = '\0';
    }
    unlink(CAPTCHA_PATH_JPG);
    unlink(CAPTCHA_PATH_PNG);
}

bool ensure_captcha_dir()
{
    struct stat st {};
    if (stat(CAPTCHA_DIR, &st) == 0) {
        return S_ISDIR(st.st_mode);
    }
    return mkdir(CAPTCHA_DIR, 0755) == 0;
}

/* Small base64 decoder for captcha blobs — avoids a mbedtls include edge
 * that IDF's cycle resolver can drop from minihub_lcd. */
int b64_decode_value(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

bool decode_base64(const char *b64, unsigned char **out, size_t *out_len)
{
    if (!b64 || !out || !out_len) {
        return false;
    }
    *out = nullptr;
    *out_len = 0;
    const size_t in_len = strlen(b64);
    if (in_len == 0 || (in_len % 4) != 0 || in_len > 170 * 1024) {
        return false;
    }
    size_t pad = 0;
    if (b64[in_len - 1] == '=') {
        pad++;
    }
    if (b64[in_len - 2] == '=') {
        pad++;
    }
    const size_t cap = (in_len / 4) * 3 - pad;
    auto *dst = static_cast<unsigned char *>(malloc(cap ? cap : 1));
    if (!dst) {
        return false;
    }
    size_t o = 0;
    for (size_t i = 0; i < in_len; i += 4) {
        const int a = b64_decode_value(b64[i]);
        const int b = b64_decode_value(b64[i + 1]);
        const int c = b64[i + 2] == '=' ? 0 : b64_decode_value(b64[i + 2]);
        const int d = b64[i + 3] == '=' ? 0 : b64_decode_value(b64[i + 3]);
        if (a < 0 || b < 0 || (b64[i + 2] != '=' && c < 0) || (b64[i + 3] != '=' && d < 0)) {
            free(dst);
            return false;
        }
        const uint32_t triple = (static_cast<uint32_t>(a) << 18) | (static_cast<uint32_t>(b) << 12) |
                                (static_cast<uint32_t>(c) << 6) | static_cast<uint32_t>(d);
        if (o < cap) {
            dst[o++] = static_cast<unsigned char>((triple >> 16) & 0xff);
        }
        if (b64[i + 2] != '=' && o < cap) {
            dst[o++] = static_cast<unsigned char>((triple >> 8) & 0xff);
        }
        if (b64[i + 3] != '=' && o < cap) {
            dst[o++] = static_cast<unsigned char>(triple & 0xff);
        }
    }
    *out = dst;
    *out_len = o;
    return true;
}

bool write_captcha_file(const char *b64, const char *mime, char *lv_path, size_t lv_path_len)
{
    if (!b64 || !b64[0] || !lv_path || lv_path_len == 0) {
        return false;
    }
    if (!ensure_captcha_dir()) {
        ESP_LOGW(TAG, "captcha dir create failed");
        return false;
    }

    unsigned char *bin = nullptr;
    size_t olen = 0;
    if (!decode_base64(b64, &bin, &olen) || !bin || olen == 0) {
        free(bin);
        ESP_LOGW(TAG, "captcha b64 decode failed");
        return false;
    }

    const bool png = mime && strstr(mime, "png");
    const char *ext = png ? "png" : "jpg";
    const uint32_t seq = ++s_ui.captcha_seq;
    char path[64] = {};
    snprintf(path, sizeof(path), "%s/auth_captcha_%lu.%s", CAPTCHA_DIR, (unsigned long)seq, ext);

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(bin);
        ESP_LOGW(TAG, "captcha fopen failed: %s", path);
        return false;
    }
    const size_t n = fwrite(bin, 1, olen, f);
    fclose(f);
    free(bin);
    if (n != olen) {
        unlink(path);
        return false;
    }
    snprintf(s_ui.captcha_fs_path, sizeof(s_ui.captcha_fs_path), "%s", path);
    snprintf(lv_path, lv_path_len, "A:%s", path);
    return true;
}

void set_busy(bool busy)
{
    s_ui.busy = busy;
    if (s_ui.primary_btn && lv_obj_is_valid(s_ui.primary_btn)) {
        if (busy) {
            lv_obj_add_state(s_ui.primary_btn, LV_STATE_DISABLED);
        } else {
            lv_obj_remove_state(s_ui.primary_btn, LV_STATE_DISABLED);
        }
    }
    if (s_ui.refresh_btn && lv_obj_is_valid(s_ui.refresh_btn)) {
        if (busy) {
            lv_obj_add_state(s_ui.refresh_btn, LV_STATE_DISABLED);
        } else {
            lv_obj_remove_state(s_ui.refresh_btn, LV_STATE_DISABLED);
        }
    }
}

void set_hint(const char *text)
{
    if (s_ui.hint && lv_obj_is_valid(s_ui.hint)) {
        lv_label_set_text(s_ui.hint, text ? text : "");
    }
}

/* Bottom toast on lv_layer_top — visible even when the login overlay is hidden
 * (toolbar Sync). hold_ms < 0 keeps it until the next show_toast(). */
lv_obj_t *s_toast_box = nullptr;
lv_obj_t *s_toast_lbl = nullptr;
lv_timer_t *s_toast_timer = nullptr;

void toast_clear_timer()
{
    if (s_toast_timer) {
        lv_timer_delete(s_toast_timer);
        s_toast_timer = nullptr;
    }
}

void toast_hide()
{
    toast_clear_timer();
    if (s_toast_box && lv_obj_is_valid(s_toast_box)) {
        lv_obj_add_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN);
    }
}

void show_toast(const char *text, int hold_ms)
{
    if (!text || !text[0]) {
        return;
    }
    lv_obj_t *parent = lv_layer_top();
    if (!parent) {
        return;
    }
    if (!s_toast_box || !lv_obj_is_valid(s_toast_box)) {
        s_toast_box = lv_obj_create(parent);
        if (!s_toast_box) {
            return;
        }
        strip_lv_defaults(s_toast_box);
        s_toast_lbl = lv_label_create(s_toast_box);
        if (s_toast_lbl) {
            lv_obj_set_style_text_align(s_toast_lbl, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_text_color(s_toast_lbl, lv_color_hex(0xeef2ff), 0);
            const lv_font_t *font = overlay_font();
            if (font) {
                lv_obj_set_style_text_font(s_toast_lbl, font, 0);
            }
        }
    }
    /* Compact pill sized from text metrics — avoid SIZE_CONTENT + PCT(max)
     * (that circular dep collapsed the box to ~1cm). */
    const int32_t pad_h = 12;
    const int32_t pad_v = 6;
    lv_coord_t parent_w = lv_obj_get_width(parent);
    if (parent_w <= 0) {
        parent_w = LV_HOR_RES;
    }
    const lv_coord_t max_inner = (parent_w * 45) / 100; /* ~半宽封顶，短句更窄 */
    const lv_font_t *font = overlay_font();
    if (!font) {
        font = LV_FONT_DEFAULT;
    }
    lv_point_t sz = {0, 0};
    lv_text_get_size(&sz, text, font, 0, 0, max_inner, LV_TEXT_FLAG_NONE);
    if (sz.x < 48) {
        sz.x = 48;
    }
    if (sz.y < (lv_coord_t)lv_font_get_line_height(font)) {
        sz.y = (lv_coord_t)lv_font_get_line_height(font);
    }
    lv_obj_set_style_bg_color(s_toast_box, lv_color_hex(0x1a2238), 0);
    lv_obj_set_style_bg_opa(s_toast_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_toast_box, 1, 0);
    lv_obj_set_style_border_color(s_toast_box, lv_color_hex(0x6366f1), 0);
    lv_obj_set_style_radius(s_toast_box, 8, 0);
    lv_obj_set_style_pad_hor(s_toast_box, pad_h, 0);
    lv_obj_set_style_pad_ver(s_toast_box, pad_v, 0);
    lv_obj_clear_flag(s_toast_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_toast_box, sz.x + pad_h * 2, sz.y + pad_v * 2);
    if (s_toast_lbl && lv_obj_is_valid(s_toast_lbl)) {
        lv_obj_set_style_text_font(s_toast_lbl, font, 0);
        lv_obj_set_width(s_toast_lbl, sz.x);
        lv_label_set_long_mode(s_toast_lbl, LV_LABEL_LONG_WRAP);
        lv_label_set_text(s_toast_lbl, text);
        lv_obj_center(s_toast_lbl);
    }
    lv_obj_align(s_toast_box, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_remove_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast_box);
    toast_clear_timer();
    if (hold_ms < 0) {
        return;
    }
    s_toast_timer = lv_timer_create(
        [](lv_timer_t *t) {
            (void)t;
            s_toast_timer = nullptr;
            if (s_toast_box && lv_obj_is_valid(s_toast_box)) {
                lv_obj_add_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN);
            }
        },
        (uint32_t)hold_ms, nullptr);
    if (s_toast_timer) {
        lv_timer_set_repeat_count(s_toast_timer, 1);
    }
}

void notify_sync_feedback(const char *text, int hold_ms)
{
    set_hint(text);
    show_toast(text, hold_ms);
}

void clear_home_list()
{
    if (s_ui.home_list && lv_obj_is_valid(s_ui.home_list)) {
        lv_obj_clean(s_ui.home_list);
    }
}

void overlay_scroll_freeze()
{
    if (s_ui.scroll_press_frozen) {
        return;
    }
    if (!s_ui.root || !lv_obj_is_valid(s_ui.root) ||
        !lv_obj_has_flag(s_ui.root, LV_OBJ_FLAG_SCROLLABLE)) {
        return;
    }
    /* Do not call scroll_to_*; keep current offset, just reject new drags. */
    lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_SCROLLABLE);
    s_ui.scroll_press_frozen = true;
}

void overlay_scroll_unfreeze()
{
    if (!s_ui.scroll_press_frozen) {
        return;
    }
    s_ui.scroll_press_frozen = false;
    if (s_ui.root && lv_obj_is_valid(s_ui.root)) {
        lv_obj_add_flag(s_ui.root, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(s_ui.root, LV_DIR_VER);
    }
}

void hide_overlay()
{
    minihub_lcd_floating_keyboard_hide();
    clear_captcha_image();
    clear_home_list();
    set_busy(false);
    overlay_scroll_unfreeze();
    if (s_ui.root && lv_obj_is_valid(s_ui.root)) {
        lv_obj_add_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Snap overlay scroll home. Credentials may leave a large scroll_y (password
   field + pad_bottom under the keyboard); Captcha must not inherit that or the
   card opens already above the screen. Safe while IME is up: top-layer keyboard
   does not auto-lift / restore, so this is not the old confirm up-then-back. */
void reset_overlay_scroll()
{
    if (s_ui.root && lv_obj_is_valid(s_ui.root) &&
        lv_obj_get_scroll_y(s_ui.root) != 0) {
        lv_obj_scroll_to_y(s_ui.root, 0, LV_ANIM_OFF);
    }
}

/* set_hint / set_text during 登录/确定 must not nudge scroll_y. If PRESSED
   already froze the root, leave ownership to the press/release pair. */
void with_overlay_scroll_frozen(const std::function<void()> &fn)
{
    const bool owned = !s_ui.scroll_press_frozen;
    if (owned) {
        overlay_scroll_freeze();
    }
    fn();
    if (owned) {
        overlay_scroll_unfreeze();
    }
}

/* Freeze on PRESSED (before indev scroll can start); unfreeze on release. */
void arm_action_btn_no_fling(lv_obj_t *btn)
{
    if (!btn) {
        return;
    }
    lv_obj_add_event_cb(
        btn,
        [](lv_event_t *e) {
            const lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_PRESSED) {
                overlay_scroll_freeze();
            } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
                overlay_scroll_unfreeze();
            }
        },
        LV_EVENT_ALL, nullptr);
}

/* Keep a fixed TOP_MID slot for every step. Root stays SCROLLABLE so the user
   can drag while the keyboard is up. */
void reposition_panel()
{
    if (!s_ui.panel || !lv_obj_is_valid(s_ui.panel)) {
        return;
    }
    if (s_ui.root && lv_obj_is_valid(s_ui.root)) {
        lv_obj_add_flag(s_ui.root, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(s_ui.root, LV_DIR_VER);
    }
    /* Same Y for every step so Captcha → Sms does not nudge the card. */
    lv_obj_align(s_ui.panel, LV_ALIGN_TOP_MID, 0, 24);
}

void apply_step_visibility()
{
    const bool cred = s_ui.step == Step::Credentials;
    const bool captcha = s_ui.step == Step::Captcha;
    const bool sms = s_ui.step == Step::Sms;
    const bool neterr = s_ui.step == Step::NetworkError;
    const bool web_busy = s_ui.step == Step::WebBusy;

    auto set_hidden = [](lv_obj_t *obj, bool hidden) {
        if (!obj || !lv_obj_is_valid(obj)) {
            return;
        }
        if (hidden) {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
    };

    set_hidden(s_ui.cred_box, !cred);
    set_hidden(s_ui.user_ta, !cred);
    set_hidden(s_ui.pass_ta, !cred);
    set_hidden(s_ui.pass_row, !cred);
    set_hidden(s_ui.pass_show_btn, !cred);
    set_hidden(s_ui.captcha_row, !captcha);
    set_hidden(s_ui.captcha_img, !captcha);
    set_hidden(s_ui.icode_ta, !captcha);
    set_hidden(s_ui.refresh_btn, !captcha);
    set_hidden(s_ui.ticket_ta, !sms);
    set_hidden(s_ui.home_list, s_ui.step != Step::Homes);
    set_hidden(s_ui.btn_row, web_busy);
    set_hidden(s_ui.primary_btn, neterr || s_ui.step == Step::Homes || web_busy);
    set_hidden(s_ui.cancel_btn, web_busy);
    reposition_panel();

    char title[64] = {};
    module_label("login_title", lcd_tr(LCD_STR_AUTH_LOGIN), title, sizeof(title));
    if (s_ui.title) {
        lv_label_set_text(s_ui.title, title);
    }

    if (s_ui.step == Step::Homes && s_ui.title) {
        char title[64] = {};
        module_label("home_picker_title", lcd_tr(LCD_STR_AUTH_CHOOSE_HOME), title, sizeof(title));
        lv_label_set_text(s_ui.title, title);
    }
    if (web_busy && s_ui.title) {
        lv_label_set_text(s_ui.title, lcd_tr(LCD_STR_AUTH_LOGIN));
    }

    char primary[40] = {};
    if (cred) {
        module_label("login", lcd_tr(LCD_STR_AUTH_LOGIN), primary, sizeof(primary));
    } else if (captcha) {
        module_label("send_code", lcd_tr(LCD_STR_AUTH_SEND_CODE), primary, sizeof(primary));
    } else if (sms) {
        snprintf(primary, sizeof(primary), "%s", lcd_tr(LCD_STR_COMMON_CONFIRM));
    }
    if (s_ui.primary_lbl) {
        lv_label_set_text(s_ui.primary_lbl, primary);
    }

    char cancel[32] = {};
    module_label("cancel", lcd_tr(LCD_STR_AUTH_CANCEL), cancel, sizeof(cancel));
    if (s_ui.cancel_lbl) {
        lv_label_set_text(s_ui.cancel_lbl, cancel);
    }
    if (s_ui.refresh_lbl) {
        lv_label_set_text(s_ui.refresh_lbl, lcd_tr(LCD_STR_AUTH_REFRESH_CAPTCHA));
    }
}

void show_captcha_from_result(const cJSON *result, const char *fallback_hint)
{
    const cJSON *b64 = cJSON_GetObjectItem(result, "captcha_b64");
    const cJSON *mime = cJSON_GetObjectItem(result, "captcha_mime");
    const cJSON *hint = cJSON_GetObjectItem(result, "hint");
    const cJSON *message = cJSON_GetObjectItem(result, "message");

    clear_captcha_image();
    bool ok = false;
    if (cJSON_IsString(b64) && b64->valuestring[0]) {
        ok = write_captcha_file(b64->valuestring,
                                cJSON_IsString(mime) ? mime->valuestring : "image/jpeg",
                                s_ui.captcha_lv_path, sizeof(s_ui.captcha_lv_path));
    }
    if (ok && s_ui.captcha_img) {
        lv_image_set_src(s_ui.captcha_img, s_ui.captcha_lv_path);
        lv_obj_remove_flag(s_ui.captcha_img, LV_OBJ_FLAG_HIDDEN);
    }

    s_ui.step = Step::Captcha;
    apply_step_visibility();
    reset_overlay_scroll();
    if (!ok) {
        set_hint(lcd_tr(LCD_STR_AUTH_CAPTCHA_LOAD_FAILED));
    } else if (cJSON_IsString(hint) && hint->valuestring[0]) {
        set_hint(hint->valuestring);
    } else if (cJSON_IsString(message) && message->valuestring[0]) {
        set_hint(message->valuestring);
    } else {
        set_hint(fallback_hint ? fallback_hint : lcd_tr(LCD_STR_AUTH_CAPTCHA_THEN_SEND));
    }
    if (s_ui.icode_ta) {
        lv_textarea_set_text(s_ui.icode_ta, "");
    }
}

void show_sms_step(const char *hint_text)
{
    clear_captcha_image();
    s_ui.step = Step::Sms;
    apply_step_visibility();
    reset_overlay_scroll();
    set_hint(hint_text ? hint_text : lcd_tr(LCD_STR_AUTH_SMS_SENT_FILL));
    if (s_ui.ticket_ta) {
        lv_textarea_set_text(s_ui.ticket_ta, "");
    }
}

void finish_login_ok()
{
    hide_overlay();
    if (s_on_auth_done) {
        s_on_auth_done();
    }
}

const char *json_result_str(const cJSON *result)
{
    const cJSON *r = cJSON_GetObjectItem(result, "result");
    return cJSON_IsString(r) ? r->valuestring : nullptr;
}

void handle_login_response(esp_err_t err, cJSON *result)
{
    with_lvgl_lock([&]() {
        set_busy(false);
        if (err != ESP_OK || !result) {
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
            return;
        }
        const char *res = json_result_str(result);
        if (res && strcmp(res, "ok") == 0) {
            finish_login_ok();
            return;
        }
        if (res && strcmp(res, "captcha") == 0) {
            show_captcha_from_result(result, lcd_tr(LCD_STR_AUTH_CAPTCHA_THEN_SEND));
            return;
        }
        if (res && (strcmp(res, "verify") == 0)) {
            const cJSON *code_sent = cJSON_GetObjectItem(result, "code_sent");
            if (cJSON_IsTrue(code_sent)) {
                const cJSON *hint = cJSON_GetObjectItem(result, "hint");
                show_sms_step(cJSON_IsString(hint) ? hint->valuestring
                                                   : lcd_tr(LCD_STR_AUTH_SMS_SENT_FILL));
            } else {
                /* Web auto-triggers verify_send; do the same from the UI thread
                 * by posting the worker after unlocking. */
                show_sms_step(lcd_tr(LCD_STR_AUTH_SENDING_CODE));
            }
            return;
        }
        const cJSON *message = cJSON_GetObjectItem(result, "message");
        const cJSON *error = cJSON_GetObjectItem(result, "error");
        if (cJSON_IsString(message) && message->valuestring[0]) {
            set_hint(message->valuestring);
        } else if (cJSON_IsString(error) && error->valuestring[0]) {
            set_hint(error->valuestring);
        } else {
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
        }
    });

    /* Auto-send SMS when login returned verify without code_sent. */
    if (err == ESP_OK && result) {
        const char *res = json_result_str(result);
        const cJSON *code_sent = cJSON_GetObjectItem(result, "code_sent");
        if (res && strcmp(res, "verify") == 0 && !cJSON_IsTrue(code_sent)) {
            /* Fall through: caller may schedule verify_send; handled in submit path. */
        }
    }
}

void handle_verify_send_response(esp_err_t err, cJSON *result)
{
    with_lvgl_lock([&]() {
        set_busy(false);
        if (err != ESP_OK || !result) {
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
            return;
        }
        const char *res = json_result_str(result);
        if (res && strcmp(res, "captcha") == 0) {
            show_captcha_from_result(result, lcd_tr(LCD_STR_AUTH_CAPTCHA_THEN_SEND));
            return;
        }
        if (cJSON_GetObjectItem(result, "captcha_b64") &&
            cJSON_IsString(cJSON_GetObjectItem(result, "captcha_b64")) &&
            cJSON_GetObjectItem(result, "captcha_b64")->valuestring[0] &&
            !(res && strcmp(res, "ok") == 0)) {
            show_captcha_from_result(result, lcd_tr(LCD_STR_AUTH_CAPTCHA_THEN_SEND));
            return;
        }
        if (res && strcmp(res, "ok") == 0) {
            const cJSON *hint = cJSON_GetObjectItem(result, "hint");
            show_sms_step(cJSON_IsString(hint) ? hint->valuestring
                                               : lcd_tr(LCD_STR_AUTH_SMS_SENT_FILL));
            return;
        }
        const cJSON *message = cJSON_GetObjectItem(result, "message");
        if (cJSON_IsString(message) && message->valuestring[0]) {
            set_hint(message->valuestring);
        } else {
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
        }
    });
}

void handle_verify_response(esp_err_t err, cJSON *result)
{
    with_lvgl_lock([&]() {
        set_busy(false);
        if (err != ESP_OK || !result) {
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
            return;
        }
        const char *res = json_result_str(result);
        if (res && strcmp(res, "ok") == 0) {
            finish_login_ok();
            return;
        }
        const cJSON *message = cJSON_GetObjectItem(result, "message");
        const cJSON *error = cJSON_GetObjectItem(result, "error");
        if (cJSON_IsString(message) && message->valuestring[0]) {
            set_hint(message->valuestring);
        } else if (cJSON_IsString(error) && error->valuestring[0]) {
            set_hint(error->valuestring);
        } else {
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
        }
    });
}

void run_login_worker(std::string user, std::string pass)
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        with_lvgl_lock([]() {
            set_busy(false);
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
        });
        return;
    }
    cJSON *params = cJSON_CreateObject();
    if (params) {
        cJSON_AddStringToObject(params, "username", user.c_str());
        cJSON_AddStringToObject(params, "password", pass.c_str());
        cJSON_AddStringToObject(params, "email", user.c_str());
        cJSON_AddStringToObject(params, "account", user.c_str());
        cJSON_AddBoolToObject(params, "auto_send", false);
    }
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(adapter, "login", params, &result);
    cJSON_Delete(params);

    bool need_auto_send = false;
    if (err == ESP_OK && result) {
        const char *res = json_result_str(result);
        const cJSON *code_sent = cJSON_GetObjectItem(result, "code_sent");
        if (res && strcmp(res, "verify") == 0 && !cJSON_IsTrue(code_sent)) {
            need_auto_send = true;
        }
    }
    handle_login_response(err, result);
    cJSON_Delete(result);

    if (need_auto_send) {
        with_lvgl_lock([]() {
            set_busy(true);
            set_hint(lcd_tr(LCD_STR_AUTH_SENDING_CODE));
        });
        cJSON *vs_result = nullptr;
        const esp_err_t vs_err =
            minihub_module_invoke_rpc(adapter, "verify_send", nullptr, &vs_result);
        handle_verify_send_response(vs_err, vs_result);
        cJSON_Delete(vs_result);
    }
}

void run_verify_send_worker(std::string icode)
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        with_lvgl_lock([]() {
            set_busy(false);
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
        });
        return;
    }
    cJSON *params = nullptr;
    if (!icode.empty()) {
        params = cJSON_CreateObject();
        if (params) {
            cJSON_AddStringToObject(params, "icode", icode.c_str());
        }
    }
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(adapter, "verify_send", params, &result);
    cJSON_Delete(params);
    handle_verify_send_response(err, result);
    cJSON_Delete(result);
}

void run_verify_worker(std::string ticket)
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        with_lvgl_lock([]() {
            set_busy(false);
            set_hint(lcd_tr(LCD_STR_AUTH_LOGIN_FAILED));
        });
        return;
    }
    cJSON *params = cJSON_CreateObject();
    if (params) {
        cJSON_AddStringToObject(params, "ticket", ticket.c_str());
    }
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(adapter, "verify", params, &result);
    cJSON_Delete(params);
    handle_verify_response(err, result);
    cJSON_Delete(result);
}

void post_worker(void (*worker)())
{
    if (!s_scheduler) {
        worker();
        return;
    }
    s_scheduler->post(worker);
}

template <typename Fn>
void post_fn(Fn &&fn)
{
    if (!s_scheduler) {
        fn();
        return;
    }
    s_scheduler->post(std::forward<Fn>(fn));
}

void submit_primary()
{
    if (s_ui.busy) {
        return;
    }
    if (s_ui.step == Step::Credentials) {
        const char *user = s_ui.user_ta ? lv_textarea_get_text(s_ui.user_ta) : "";
        const char *pass = s_ui.pass_ta ? lv_textarea_get_text(s_ui.pass_ta) : "";
        if (!user || !user[0] || !pass || !pass[0]) {
            set_hint(lcd_tr(LCD_STR_AUTH_CREDENTIALS_REQUIRED));
            return;
        }
        std::string u(user);
        std::string p(pass);
        minihub_lcd_floating_keyboard_hide();
        with_overlay_scroll_frozen([&]() {
            set_busy(true);
            set_hint(lcd_tr(LCD_STR_AUTH_SIGNING_IN));
        });
        post_fn([u = std::move(u), p = std::move(p)]() mutable { run_login_worker(std::move(u), std::move(p)); });
        return;
    }
    if (s_ui.step == Step::Captcha) {
        const char *icode_raw = s_ui.icode_ta ? lv_textarea_get_text(s_ui.icode_ta) : "";
        std::string icode;
        if (icode_raw) {
            for (const char *p = icode_raw; *p; ++p) {
                if ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
                    (*p >= 'a' && *p <= 'z')) {
                    icode.push_back(*p);
                }
            }
        }
        if (icode.size() < 3) {
            set_hint(lcd_tr(LCD_STR_AUTH_ICODE_REQUIRED));
            return;
        }
        minihub_lcd_floating_keyboard_hide();
        with_overlay_scroll_frozen([&]() {
            if (s_ui.icode_ta) {
                lv_textarea_set_text(s_ui.icode_ta, icode.c_str());
            }
            set_busy(true);
            set_hint(lcd_tr(LCD_STR_AUTH_SENDING_CODE));
        });
        post_fn([icode = std::move(icode)]() mutable { run_verify_send_worker(std::move(icode)); });
        return;
    }
    if (s_ui.step == Step::Sms) {
        const char *ticket = s_ui.ticket_ta ? lv_textarea_get_text(s_ui.ticket_ta) : "";
        if (!ticket || !ticket[0]) {
            set_hint(lcd_tr(LCD_STR_AUTH_TICKET_REQUIRED));
            return;
        }
        std::string t(ticket);
        minihub_lcd_floating_keyboard_hide();
        with_overlay_scroll_frozen([&]() {
            set_busy(true);
            set_hint(lcd_tr(LCD_STR_AUTH_VERIFYING));
        });
        post_fn([t = std::move(t)]() mutable { run_verify_worker(std::move(t)); });
    }
}

void refresh_captcha()
{
    if (s_ui.busy || s_ui.step != Step::Captcha) {
        return;
    }
    minihub_lcd_floating_keyboard_hide();
    with_overlay_scroll_frozen([&]() {
        set_busy(true);
        set_hint(lcd_tr(LCD_STR_AUTH_REFRESH_CAPTCHA));
    });
    post_fn([]() { run_verify_send_worker(std::string()); });
}

bool json_is_token(const cJSON *node, const char *token)
{
    return cJSON_IsString(node) && token && strcmp(node->valuestring, token) == 0;
}

bool rpc_need_home(const cJSON *result)
{
    return result && (json_is_token(cJSON_GetObjectItem(result, "sync"), "need_home") ||
                      json_is_token(cJSON_GetObjectItem(result, "result"), "need_home"));
}

bool rpc_sync_pending(const cJSON *result)
{
    return result && (json_is_token(cJSON_GetObjectItem(result, "sync"), "pending") ||
                      json_is_token(cJSON_GetObjectItem(result, "result"), "pending") ||
                      cJSON_IsTrue(cJSON_GetObjectItem(result, "syncing")));
}

struct SyncPollResult {
    bool finished = false;
    bool ok = false;
    int synced = -1;
    std::string error;
};

SyncPollResult wait_until_sync_idle(const char *adapter)
{
    SyncPollResult out;
    for (int i = 0; i < 40; ++i) {
        vTaskDelay(pdMS_TO_TICKS(1500));
        cJSON *st = nullptr;
        if (minihub_module_invoke_rpc(adapter, "status", nullptr, &st) != ESP_OK || !st) {
            continue;
        }
        const bool syncing = cJSON_IsTrue(cJSON_GetObjectItem(st, "syncing"));
        const cJSON *synced = cJSON_GetObjectItem(st, "synced");
        const cJSON *sync = cJSON_GetObjectItem(st, "sync");
        const cJSON *err = cJSON_GetObjectItem(st, "sync_error");
        const int n = cJSON_IsNumber(synced) ? (int)synced->valuedouble : -1;
        ESP_LOGI(TAG, "%s status syncing=%d synced=%d", adapter, syncing ? 1 : 0, n);
        if (!syncing) {
            out.finished = true;
            out.synced = n;
            out.ok = json_is_token(sync, "ok") || (n >= 0 && !cJSON_IsString(err));
            if (cJSON_IsString(err) && err->valuestring[0]) {
                out.error = err->valuestring;
                out.ok = false;
            }
            cJSON_Delete(st);
            return out;
        }
        cJSON_Delete(st);
    }
    ESP_LOGW(TAG, "%s sync still running after poll window", adapter);
    return out;
}

void run_sync_with_home(std::string home_id);
void run_homes_worker();

void show_home_buttons(cJSON *homes)
{
    clear_home_list();
    s_ui.step = Step::Homes;
    apply_step_visibility();
    minihub_lcd_floating_keyboard_hide();
    reset_overlay_scroll();
    if (s_ui.root) {
        lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_ui.root);
    }
    const int n = homes ? cJSON_GetArraySize(homes) : 0;
    if (n <= 0) {
        set_hint(lcd_tr(LCD_STR_AUTH_NO_HOMES));
        return;
    }
    set_hint("");
    for (int i = 0; i < n; ++i) {
        const cJSON *home = cJSON_GetArrayItem(homes, i);
        const cJSON *id = cJSON_GetObjectItem(home, "id");
        const cJSON *name = cJSON_GetObjectItem(home, "name");
        if (!cJSON_IsString(id) || !id->valuestring[0]) {
            continue;
        }
        auto *pick = new std::string(id->valuestring);
        char label[96];
        snprintf(label, sizeof(label), "%s",
                 (cJSON_IsString(name) && name->valuestring[0]) ? name->valuestring : id->valuestring);
        lv_obj_t *btn = lv_button_create(s_ui.home_list);
        lv_obj_set_width(btn, lv_pct(100));
        lv_obj_set_height(btn, 44);
        style_button(btn, 0x1a2238, 0x243049);
        lv_obj_t *lbl = lv_label_create(btn);
        lv_label_set_text(lbl, label);
        lv_obj_center(lbl);
        style_text(lbl);
        lv_obj_add_event_cb(
            btn,
            [](lv_event_t *e) {
                auto *id = static_cast<std::string *>(lv_event_get_user_data(e));
                if (lv_event_get_code(e) == LV_EVENT_DELETE) {
                    delete id;
                    return;
                }
                if (lv_event_get_code(e) != LV_EVENT_CLICKED || !id || s_ui.busy) {
                    return;
                }
                std::string home = *id;
                set_busy(true);
                notify_sync_feedback(lcd_tr(LCD_STR_AUTH_SYNCING), -1);
                post_fn([home]() { run_sync_with_home(home); });
            },
            LV_EVENT_ALL, pick);
    }
}

void run_homes_worker()
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        return;
    }
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(adapter, "homes", nullptr, &result);
    with_lvgl_lock([&]() {
        if (!s_ui.inited) {
            return;
        }
        if (err != ESP_OK || !result || !json_is_token(cJSON_GetObjectItem(result, "result"), "ok")) {
            s_ui.step = Step::Homes;
            apply_step_visibility();
            if (s_ui.root) {
                lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN);
            }
            const cJSON *message = result ? cJSON_GetObjectItem(result, "message") : nullptr;
            set_hint(cJSON_IsString(message) ? message->valuestring : lcd_tr(LCD_STR_AUTH_NO_HOMES));
            return;
        }
        show_home_buttons(cJSON_GetObjectItem(result, "homes"));
    });
    cJSON_Delete(result);
}

void run_sync_with_home(std::string home_id)
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        ESP_LOGW(TAG, "auth sync skipped: no auth module");
        with_lvgl_lock([]() {
            notify_sync_feedback(lcd_tr(LCD_STR_AUTH_SYNC_FAILED), 2500);
        if (s_on_auth_done) {
                s_on_auth_done();
        }
        });
        return;
    }

    with_lvgl_lock([]() { notify_sync_feedback(lcd_tr(LCD_STR_AUTH_SYNCING), -1); });

    cJSON *params = cJSON_CreateObject();
    if (params) {
        cJSON_AddBoolToObject(params, "merge", true);
        cJSON_AddBoolToObject(params, "reload", true);
        if (!home_id.empty()) {
            cJSON_AddStringToObject(params, "home_id", home_id.c_str());
        }
    }
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(adapter, "sync", params, &result);
    cJSON_Delete(params);

    const bool need_home = err == ESP_OK && rpc_need_home(result);
    const bool pending = err == ESP_OK && rpc_sync_pending(result);
    const char *res = result ? json_result_str(result) : nullptr;
    const char *sync = nullptr;
    int immediate_synced = -1;
    const char *rpc_err = nullptr;
    if (result) {
        const cJSON *sync_item = cJSON_GetObjectItem(result, "sync");
        if (cJSON_IsString(sync_item)) {
            sync = sync_item->valuestring;
        }
        const cJSON *synced_item = cJSON_GetObjectItem(result, "synced");
        if (cJSON_IsNumber(synced_item)) {
            immediate_synced = (int)synced_item->valuedouble;
        }
        const cJSON *err_item = cJSON_GetObjectItem(result, "sync_error");
        if (!cJSON_IsString(err_item) || !err_item->valuestring[0]) {
            err_item = cJSON_GetObjectItem(result, "message");
        }
        if (!cJSON_IsString(err_item) || !err_item->valuestring[0]) {
            err_item = cJSON_GetObjectItem(result, "error");
        }
        if (cJSON_IsString(err_item) && err_item->valuestring[0]) {
            rpc_err = err_item->valuestring;
        }
    }
    ESP_LOGI(TAG, "%s sync rpc: %s result=%s sync=%s", adapter, esp_err_to_name(err),
             res ? res : "-", sync ? sync : "-");

    if (need_home && home_id.empty()) {
        cJSON_Delete(result);
        with_lvgl_lock([]() {
            toast_hide();
            notify_sync_feedback(lcd_tr(LCD_STR_AUTH_CHOOSE_HOME), 2000);
        });
        run_homes_worker();
        return;
    }

    SyncPollResult poll;
    if (pending) {
        cJSON_Delete(result);
        result = nullptr;
        poll = wait_until_sync_idle(adapter);
    } else {
        poll.finished = true;
        poll.ok = (err == ESP_OK) && (sync == nullptr || strcmp(sync, "ok") == 0);
        poll.synced = immediate_synced;
        if (rpc_err) {
            poll.error = rpc_err;
            poll.ok = false;
    }
    cJSON_Delete(result);
    }

    with_lvgl_lock([poll]() {
        char msg[96];
        if (poll.ok) {
            snprintf(msg, sizeof(msg), lcd_tr(LCD_STR_AUTH_SYNCED_FMT),
                     poll.synced >= 0 ? poll.synced : 0);
            notify_sync_feedback(msg, 2500);
        } else if (!poll.error.empty()) {
            notify_sync_feedback(poll.error.c_str(), 3000);
        } else if (!poll.finished) {
            notify_sync_feedback(lcd_tr(LCD_STR_AUTH_SYNCING), 3000);
        } else {
            notify_sync_feedback(lcd_tr(LCD_STR_AUTH_SYNC_FAILED), 2500);
        }
        hide_overlay();
        set_busy(false);
    if (s_on_auth_done) {
            s_on_auth_done();
        }
    });
}

void run_sync_worker()
{
    run_sync_with_home("");
}

void run_logout_worker()
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        return;
    }
    cJSON *result = nullptr;
    const esp_err_t err = minihub_module_invoke_rpc(adapter, "logout", nullptr, &result);
    cJSON_Delete(result);
    ESP_LOGI(TAG, "%s logout rpc: %s", adapter, esp_err_to_name(err));
    if (s_on_auth_done) {
        with_lvgl_lock(s_on_auth_done);
    }
}

}  // namespace

void show_user_toast(const char *text, int hold_ms)
{
    show_toast(text, hold_ms);
}

void login_overlay_init()
{
    if (s_ui.inited) {
        return;
    }
    with_lvgl_lock([]() {
        s_ui.root = lv_obj_create(lv_layer_top());
        strip_lv_defaults(s_ui.root);
        lv_obj_set_size(s_ui.root, lv_pct(100), lv_pct(100));
        lv_obj_set_style_bg_color(s_ui.root, lv_color_hex(0x0b0f1a), LV_PART_MAIN);
        /* Manual drag may scroll the card off-screen; pad_bottom leaves room
         * above the floating keyboard. Auto keyboard scroll is clamped separately. */
        lv_obj_add_flag(s_ui.root, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(s_ui.root, LV_DIR_VER);
        /* Tap on 确定 must not fling the card; keep only intentional drags. */
        lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_SCROLL_MOMENTUM);
        lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_SCROLL_ELASTIC);
        lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
        lv_obj_set_style_pad_bottom(s_ui.root, 320, LV_PART_MAIN);
        lv_obj_add_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN);

        s_ui.panel = lv_obj_create(s_ui.root);
        strip_lv_defaults(s_ui.panel);
        lv_obj_set_size(s_ui.panel, 480, LV_SIZE_CONTENT);
        lv_obj_remove_flag(s_ui.panel, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_align(s_ui.panel, LV_ALIGN_TOP_MID, 0, 20);
        lv_obj_set_flex_flow(s_ui.panel, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_ui.panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_all(s_ui.panel, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_row(s_ui.panel, 10, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_ui.panel, lv_color_hex(0x151c2f), LV_PART_MAIN);
        lv_obj_set_style_border_width(s_ui.panel, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(s_ui.panel, lv_color_hex(0x243049), LV_PART_MAIN);
        lv_obj_set_style_radius(s_ui.panel, 12, LV_PART_MAIN);
        lv_obj_add_event_cb(
            s_ui.panel, [](lv_event_t *e) { lv_event_stop_bubbling(e); }, LV_EVENT_CLICKED,
            nullptr);

        s_ui.title = lv_label_create(s_ui.panel);
        lv_label_set_text(s_ui.title, lcd_tr(LCD_STR_AUTH_LOGIN));
        style_text(s_ui.title);

        s_ui.cred_box = lv_obj_create(s_ui.panel);
        strip_lv_defaults(s_ui.cred_box);
        lv_obj_set_width(s_ui.cred_box, lv_pct(100));
        lv_obj_set_height(s_ui.cred_box, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_ui.cred_box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(s_ui.cred_box, 6, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ui.cred_box, LV_OPA_0, LV_PART_MAIN);

        s_ui.user_lbl = make_field_label(s_ui.cred_box, lcd_tr(LCD_STR_AUTH_USERNAME));
        s_ui.user_ta = lv_textarea_create(s_ui.cred_box);
        lv_obj_set_size(s_ui.user_ta, lv_pct(100), 40);
        style_textarea(s_ui.user_ta);
        lv_textarea_set_placeholder_text(s_ui.user_ta, "");
        lv_textarea_set_max_length(s_ui.user_ta, 64);

        s_ui.pass_lbl = make_field_label(s_ui.cred_box, lcd_tr(LCD_STR_AUTH_PASSWORD));
        s_ui.pass_row = lv_obj_create(s_ui.cred_box);
        strip_lv_defaults(s_ui.pass_row);
        lv_obj_set_width(s_ui.pass_row, lv_pct(100));
        lv_obj_set_height(s_ui.pass_row, 40);
        lv_obj_set_flex_flow(s_ui.pass_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_ui.pass_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(s_ui.pass_row, 8, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ui.pass_row, LV_OPA_0, LV_PART_MAIN);

        s_ui.pass_ta = lv_textarea_create(s_ui.pass_row);
        lv_obj_set_height(s_ui.pass_ta, 40);
        lv_obj_set_flex_grow(s_ui.pass_ta, 1);
        style_textarea(s_ui.pass_ta);
        lv_textarea_set_password_mode(s_ui.pass_ta, true);
        lv_textarea_set_placeholder_text(s_ui.pass_ta, "");
        lv_textarea_set_max_length(s_ui.pass_ta, 64);

        s_ui.pass_show_btn = lv_button_create(s_ui.pass_row);
        lv_obj_set_size(s_ui.pass_show_btn, 72, 40);
        style_button(s_ui.pass_show_btn, 0x1a2238, 0x243049);
        lv_obj_add_event_cb(
            s_ui.pass_show_btn,
            [](lv_event_t *e) {
                (void)e;
                if (!s_ui.pass_ta) {
                    return;
                }
                const bool hidden = lv_textarea_get_password_mode(s_ui.pass_ta);
                lv_textarea_set_password_mode(s_ui.pass_ta, !hidden);
                if (s_ui.pass_show_lbl) {
                    lv_label_set_text(s_ui.pass_show_lbl,
                                      hidden ? lcd_tr(LCD_STR_AUTH_HIDE_PASSWORD)
                                             : lcd_tr(LCD_STR_AUTH_SHOW_PASSWORD));
                }
            },
            LV_EVENT_CLICKED, nullptr);
        s_ui.pass_show_lbl = lv_label_create(s_ui.pass_show_btn);
        lv_label_set_text(s_ui.pass_show_lbl, lcd_tr(LCD_STR_AUTH_SHOW_PASSWORD));
        lv_obj_center(s_ui.pass_show_lbl);
        style_text(s_ui.pass_show_lbl);

        s_ui.captcha_row = lv_obj_create(s_ui.panel);
        strip_lv_defaults(s_ui.captcha_row);
        lv_obj_set_width(s_ui.captcha_row, lv_pct(100));
        lv_obj_set_height(s_ui.captcha_row, 52);
        lv_obj_set_flex_flow(s_ui.captcha_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_ui.captcha_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(s_ui.captcha_row, 8, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ui.captcha_row, LV_OPA_0, LV_PART_MAIN);
        lv_obj_add_flag(s_ui.captcha_row, LV_OBJ_FLAG_HIDDEN);

        s_ui.captcha_img = lv_image_create(s_ui.captcha_row);
        lv_obj_set_size(s_ui.captcha_img, 150, 48);
        lv_obj_set_style_bg_color(s_ui.captcha_img, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ui.captcha_img, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(s_ui.captcha_img, 6, LV_PART_MAIN);

        s_ui.icode_ta = lv_textarea_create(s_ui.captcha_row);
        lv_obj_set_size(s_ui.icode_ta, 160, 40);
        lv_obj_set_flex_grow(s_ui.icode_ta, 1);
        style_textarea(s_ui.icode_ta);
        lv_textarea_set_placeholder_text(s_ui.icode_ta, "");
        lv_textarea_set_max_length(s_ui.icode_ta, 8);

        s_ui.refresh_btn = lv_button_create(s_ui.captcha_row);
        lv_obj_set_size(s_ui.refresh_btn, 72, 40);
        style_button(s_ui.refresh_btn, 0x1a2238, 0x243049);
        arm_action_btn_no_fling(s_ui.refresh_btn);
        lv_obj_add_event_cb(
            s_ui.refresh_btn,
            [](lv_event_t *e) {
                (void)e;
                refresh_captcha();
            },
            LV_EVENT_CLICKED, nullptr);
        s_ui.refresh_lbl = lv_label_create(s_ui.refresh_btn);
        lv_label_set_text(s_ui.refresh_lbl, lcd_tr(LCD_STR_AUTH_REFRESH_CAPTCHA));
        lv_obj_center(s_ui.refresh_lbl);
        style_text(s_ui.refresh_lbl);
        lv_obj_remove_flag(s_ui.refresh_lbl, LV_OBJ_FLAG_SCROLL_CHAIN);

        s_ui.ticket_ta = lv_textarea_create(s_ui.panel);
        lv_obj_set_size(s_ui.ticket_ta, lv_pct(100), 40);
        style_textarea(s_ui.ticket_ta);
        lv_textarea_set_placeholder_text(s_ui.ticket_ta, "");
        lv_textarea_set_max_length(s_ui.ticket_ta, 16);
        lv_obj_add_flag(s_ui.ticket_ta, LV_OBJ_FLAG_HIDDEN);

        s_ui.home_list = lv_obj_create(s_ui.panel);
        strip_lv_defaults(s_ui.home_list);
        lv_obj_set_width(s_ui.home_list, lv_pct(100));
        lv_obj_set_height(s_ui.home_list, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_ui.home_list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(s_ui.home_list, 8, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ui.home_list, LV_OPA_0, LV_PART_MAIN);
        lv_obj_add_flag(s_ui.home_list, LV_OBJ_FLAG_HIDDEN);

        s_ui.hint = lv_label_create(s_ui.panel);
        lv_obj_set_width(s_ui.hint, lv_pct(100));
        lv_label_set_long_mode(s_ui.hint, LV_LABEL_LONG_WRAP);
        style_text(s_ui.hint, 0x8b9bb4);
        lv_label_set_text(s_ui.hint, "");

        s_ui.btn_row = lv_obj_create(s_ui.panel);
        strip_lv_defaults(s_ui.btn_row);
        lv_obj_remove_flag(s_ui.btn_row, LV_OBJ_FLAG_SCROLL_CHAIN);
        lv_obj_set_width(s_ui.btn_row, lv_pct(100));
        lv_obj_set_height(s_ui.btn_row, 40);
        lv_obj_set_flex_flow(s_ui.btn_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_ui.btn_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(s_ui.btn_row, 10, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ui.btn_row, LV_OPA_0, LV_PART_MAIN);

        s_ui.cancel_btn = lv_button_create(s_ui.btn_row);
        lv_obj_set_size(s_ui.cancel_btn, 96, 40);
        style_button(s_ui.cancel_btn, 0x1a2238, 0x243049);
        arm_action_btn_no_fling(s_ui.cancel_btn);
        lv_obj_add_event_cb(
            s_ui.cancel_btn,
            [](lv_event_t *e) {
                (void)e;
                if (!s_ui.busy) {
                    hide_overlay();
                }
            },
            LV_EVENT_CLICKED, nullptr);
        s_ui.cancel_lbl = lv_label_create(s_ui.cancel_btn);
        lv_label_set_text(s_ui.cancel_lbl, lcd_tr(LCD_STR_AUTH_CANCEL));
        lv_obj_center(s_ui.cancel_lbl);
        style_text(s_ui.cancel_lbl);
        lv_obj_remove_flag(s_ui.cancel_lbl, LV_OBJ_FLAG_SCROLL_CHAIN);

        s_ui.primary_btn = lv_button_create(s_ui.btn_row);
        lv_obj_set_size(s_ui.primary_btn, 132, 40);
        style_button(s_ui.primary_btn, 0x6366f1, 0x6366f1);
        arm_action_btn_no_fling(s_ui.primary_btn);
        lv_obj_add_event_cb(
            s_ui.primary_btn,
            [](lv_event_t *e) {
                (void)e;
                submit_primary();
            },
            LV_EVENT_CLICKED, nullptr);
        s_ui.primary_lbl = lv_label_create(s_ui.primary_btn);
        lv_label_set_text(s_ui.primary_lbl, lcd_tr(LCD_STR_AUTH_LOGIN));
        lv_obj_center(s_ui.primary_lbl);
        style_text(s_ui.primary_lbl);
        lv_obj_remove_flag(s_ui.primary_lbl, LV_OBJ_FLAG_SCROLL_CHAIN);

        minihub_lcd_floating_keyboard_watch(s_ui.panel);
        /* Create starts every textarea with a blinking caret — clear until tap. */
        minihub_lcd_floating_keyboard_set_cursors(nullptr);
        s_ui.inited = true;
    });
}

void ensure_web_guard()
{
    if (s_web_guard && lv_obj_is_valid(s_web_guard)) {
        return;
    }
    lv_obj_t *parent = lv_layer_top();
    if (!parent) {
        return;
    }
    s_web_guard = lv_obj_create(parent);
    if (!s_web_guard) {
        return;
    }
    strip_lv_defaults(s_web_guard);
    lv_obj_set_size(s_web_guard, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_web_guard, lv_color_hex(0x0b0f1a), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_web_guard, LV_OPA_70, LV_PART_MAIN);
    lv_obj_clear_flag(s_web_guard, LV_OBJ_FLAG_SCROLLABLE);
    /* Absorb every touch so nav / cards / login stay view-only. */
    lv_obj_add_flag(s_web_guard, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        s_web_guard,
        [](lv_event_t *e) {
            (void)e;
            /* Keep the shield up; toast reminds the operator why. */
            show_toast(lcd_tr(LCD_STR_AUTH_WEB_LOGIN_BUSY), 1800);
        },
        LV_EVENT_CLICKED, nullptr);
    lv_obj_add_flag(s_web_guard, LV_OBJ_FLAG_HIDDEN);

    s_web_guard_card = lv_obj_create(s_web_guard);
    if (!s_web_guard_card) {
        return;
    }
    strip_lv_defaults(s_web_guard_card);
    lv_obj_set_size(s_web_guard_card, 420, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_web_guard_card, lv_color_hex(0x151b2e), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_web_guard_card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_web_guard_card, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_web_guard_card, lv_color_hex(0x6366f1), LV_PART_MAIN);
    lv_obj_set_style_radius(s_web_guard_card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_web_guard_card, 20, LV_PART_MAIN);
    lv_obj_clear_flag(s_web_guard_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(s_web_guard_card, LV_ALIGN_CENTER, 0, 0);

    s_web_guard_lbl = lv_label_create(s_web_guard_card);
    if (!s_web_guard_lbl) {
        return;
    }
    lv_obj_set_width(s_web_guard_lbl, 380);
    lv_label_set_long_mode(s_web_guard_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_web_guard_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_web_guard_lbl, lv_color_hex(0xeef2ff), 0);
    const lv_font_t *font = overlay_font();
    if (font) {
        lv_obj_set_style_text_font(s_web_guard_lbl, font, 0);
    }
    lv_label_set_text(s_web_guard_lbl, lcd_tr(LCD_STR_AUTH_WEB_LOGIN_BUSY));
    lv_obj_center(s_web_guard_lbl);
}

void set_web_login_notice(bool show)
{
    with_lvgl_lock([show]() {
        if (!show) {
            if (s_web_guard && lv_obj_is_valid(s_web_guard)) {
                lv_obj_add_flag(s_web_guard, LV_OBJ_FLAG_HIDDEN);
            }
            /* Legacy path: login overlay may still be stuck on WebBusy. */
            if (s_ui.root && lv_obj_is_valid(s_ui.root) && s_ui.step == Step::WebBusy) {
                hide_overlay();
            }
            return;
        }
        const bool already_up =
            s_web_guard && lv_obj_is_valid(s_web_guard) &&
            !lv_obj_has_flag(s_web_guard, LV_OBJ_FLAG_HIDDEN);
        if (!already_up) {
            /* First show (or recreate after remount): drop LCD login / keyboard. */
            minihub_lcd_floating_keyboard_hide();
            minihub_lcd_floating_keyboard_set_cursors(nullptr);
            if (s_ui.root && lv_obj_is_valid(s_ui.root) &&
                !lv_obj_has_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN)) {
                hide_overlay();
            }
        }
        ensure_web_guard();
        if (!s_web_guard || !lv_obj_is_valid(s_web_guard)) {
            return;
        }
        if (s_web_guard_lbl && lv_obj_is_valid(s_web_guard_lbl)) {
            lv_label_set_text(s_web_guard_lbl, lcd_tr(LCD_STR_AUTH_WEB_LOGIN_BUSY));
        }
        lv_obj_remove_flag(s_web_guard, LV_OBJ_FLAG_HIDDEN);
        /* Always foreground: coalesced refresh / toast / remount can bury the
         * shield while Hub web session stays active (edge-only used to miss). */
        lv_obj_move_foreground(s_web_guard);
        if (s_toast_box && lv_obj_is_valid(s_toast_box) &&
            !lv_obj_has_flag(s_toast_box, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_move_foreground(s_toast_box);
        }
    });
}

void login_overlay_show()
{
    if (minihub_auth_session_active() || minihub_module_cloud_login_busy()) {
        set_web_login_notice(true);
        return;
    }
    if (!s_ui.inited) {
        login_overlay_init();
    }
    with_lvgl_lock([]() {
        if (!s_ui.root) {
            return;
        }
        clear_captcha_image();
        set_busy(false);
        auto clear_ta = [](lv_obj_t *ta) {
            if (!ta || !lv_obj_is_valid(ta)) {
                return;
            }
            lv_textarea_set_text(ta, "");
            lv_anim_delete(ta, nullptr);
            lv_obj_set_style_anim_duration(ta, 0, LV_PART_CURSOR);
            lv_obj_remove_state(ta, LV_STATE_FOCUSED);
            reinterpret_cast<lv_textarea_t *>(ta)->cursor.show = 0;
        };
        clear_ta(s_ui.user_ta);
        clear_ta(s_ui.pass_ta);
        clear_ta(s_ui.icode_ta);
        clear_ta(s_ui.ticket_ta);
        minihub_lcd_floating_keyboard_set_cursors(nullptr);

        char user_ph[40] = {};
        char pass_ph[40] = {};
        module_label("username", lcd_tr(LCD_STR_AUTH_USERNAME), user_ph, sizeof(user_ph));
        module_label("password", lcd_tr(LCD_STR_AUTH_PASSWORD), pass_ph, sizeof(pass_ph));
        if (s_ui.user_lbl) {
            lv_label_set_text(s_ui.user_lbl, user_ph);
        }
        if (s_ui.pass_lbl) {
            lv_label_set_text(s_ui.pass_lbl, pass_ph);
        }
        /* Field labels sit above the boxes — keep placeholders empty so a
         * focused caret is not drawn on top of "小米账号" / "密码". */
        if (s_ui.user_ta) {
            lv_textarea_set_placeholder_text(s_ui.user_ta, "");
        }
        if (s_ui.pass_ta) {
            lv_textarea_set_placeholder_text(s_ui.pass_ta, "");
        }
        if (s_ui.icode_ta) {
            lv_textarea_set_placeholder_text(s_ui.icode_ta, "");
        }
        if (s_ui.ticket_ta) {
            lv_textarea_set_placeholder_text(s_ui.ticket_ta, "");
        }

        if (!minihub_web_sta_has_ip()) {
            s_ui.step = Step::NetworkError;
            apply_step_visibility();
            set_hint(lcd_tr(LCD_STR_AUTH_NETWORK_ERROR));
        } else {
            s_ui.step = Step::Credentials;
            apply_step_visibility();
            set_hint("");
        }
        minihub_lcd_floating_keyboard_hide();
        minihub_lcd_floating_keyboard_set_cursors(nullptr);
        lv_obj_remove_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_ui.root);
    });
}

void wire_overview_auth_actions(
    esp_brookesia::gui::Runtime *runtime,
    esp_brookesia::gui::DocumentId document_id,
    std::vector<esp_brookesia::gui::ScopedConnection> &connections,
    const std::shared_ptr<esp_brookesia::lib_utils::TaskScheduler> &scheduler,
    const AuthDoneFn &on_auth_done)
{
    s_scheduler = scheduler;
    s_on_auth_done = on_auth_done;

    auto wire = [&](const char *action, auto fn) {
        connections.push_back(runtime->subscribe_event_action(document_id, action,
                                                              [fn](const esp_brookesia::gui::Event &ev) {
                                                                  (void)ev;
                                                                  if (s_scheduler) {
                                                                      s_scheduler->post(fn);
                                                                  } else {
                                                                      fn();
                                                                  }
                                                              }));
    };

    wire(LCD_ACTION_AUTH_LOGIN, []() { with_lvgl_lock([]() { login_overlay_show(); }); });
    wire(LCD_ACTION_AUTH_SYNC, []() {
        with_lvgl_lock([]() { notify_sync_feedback(lcd_tr(LCD_STR_AUTH_SYNCING), -1); });
        post_worker(run_sync_worker);
    });
    wire(LCD_ACTION_AUTH_SYNC_CTA, []() {
        char adapter[32] = {};
        bool logged = false;
        if (current_auth_adapter(adapter, sizeof(adapter))) {
            cJSON *result = nullptr;
            if (minihub_module_invoke_rpc(adapter, "status", nullptr, &result) == ESP_OK &&
                result) {
                logged = cJSON_IsTrue(cJSON_GetObjectItem(result, "logged_in"));
            }
            cJSON_Delete(result);
        }
        if (!logged) {
            with_lvgl_lock([]() { login_overlay_show(); });
            return;
        }
        /* Opens the home picker; sync toast fires after a home is chosen. */
        run_homes_worker();
    });
    wire(LCD_ACTION_AUTH_LOGOUT, []() { post_worker(run_logout_worker); });
}

void open_home_picker()
{
    /* Never re-open the home picker while a sync is running or the picker is
     * already on screen (e.g. a late overview refresh after sync ends). */
    bool skip = false;
    with_lvgl_lock([&]() {
        const bool overlay_visible = s_ui.root && lv_obj_is_valid(s_ui.root) &&
                                     !lv_obj_has_flag(s_ui.root, LV_OBJ_FLAG_HIDDEN);
        skip = s_ui.busy || (overlay_visible && s_ui.step == Step::Homes);
    });
    if (skip) {
        return;
    }
    if (!s_ui.inited) {
        login_overlay_init();
    }
    if (!s_scheduler) {
        run_homes_worker();
        return;
    }
    s_scheduler->post([]() { run_homes_worker(); });
}

void schedule_sync()
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        return;
    }
    if (!s_scheduler) {
        post_worker(run_sync_worker);
        return;
    }
    s_scheduler->post_delayed([]() { post_worker(run_sync_worker); }, 3000);
}

void schedule_logout()
{
    char adapter[32] = {};
    if (!current_auth_adapter(adapter, sizeof(adapter))) {
        return;
    }
    post_worker(run_logout_worker);
}

}  // namespace module_auth_lcd
