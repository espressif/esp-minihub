#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Host checks for LCD refresh scheduling and the storage snapshot handoff."""

from pathlib import Path
import subprocess
import tempfile
import unittest


LCD = Path(__file__).resolve().parents[1] / "components" / "minihub_lcd"
APP = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")


def body(signature):
    start = APP.index(signature + "\n{")
    return APP[start:APP.index("\n}", start)]


class LcdPerformanceTest(unittest.TestCase):
    def test_idle_warm_only_stages_one_unbuilt_screen(self):
        self.assertNotIn("warm_idle_screen", body("static void on_second_tick()"))
        cards = APP[APP.index("auto fill_cards ="):APP.index("post(fill_cards)")]
        self.assertIn("s_idle_warm.cards_tick = lv_tick_get();", cards)
        self.assertIn("schedule_idle_warm(LcdWarmQueue::first_ms);", cards)
        # Execute the worker with a recording runtime. No navigation or refresh
        # API is provided: an accidental foreground action fails compilation.
        code = r"""
#include <atomic>
#include <cassert>
#include <functional>
#include <string>
#include "lcd_refresh_policy.hpp"
#define CONFIG_BROOKESIA_GUI_INTERFACE_KEEP_DYNAMIC_SCREENS_MAX 16
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
constexpr auto LCD_SCREEN_OVERVIEW="overview", LCD_SCREEN_MAP="map",
               LCD_SCREEN_CONFIG="config", LCD_SCREEN_STORE="store",
               LCD_SCREEN_SYSTEM="system", LCD_SCREEN_RULES="rules", LCD_SCREEN_SCENES="scenes";
namespace gui {
enum class GuiLayer { Main, Bottom };
enum class MountStackMode { Replace, Stack };
struct MountTarget { GuiLayer layer; MountStackMode mount_mode; };
}
LcdWarmQueue s_idle_warm;
int64_t now = 10000000;
bool locked, web_login, cloud_login;
uint32_t lv_tick_get() { return now / 1000; }
uint32_t lv_tick_elaps(uint32_t then) { return lv_tick_get() - then; }
uint32_t last_input = lv_tick_get();
bool minihub_auth_session_active() { return web_login; }
bool minihub_module_cloud_login_busy() { return cloud_login; }
void with_lvgl_lock(std::function<void()> fn) {
    assert(!locked); locked = true; fn(); locked = false;
}
struct Scheduler {
    std::function<void()> pending;
    int delay;
    bool accept = true;
    bool post_delayed(std::function<void()> fn, int ms) {
        assert(!locked && !pending && ms > 0);
        if (!accept) return false;
        pending = fn; delay = ms; return true;
    }
    void run(int expected_ms) {
        assert(pending && delay == expected_ms);
        now += delay * 1000;
        auto fn = pending; pending = {}; fn();
        assert(!locked);
    }
} worker;
bool pressed, overlay, ota, off_home, s_overview_cards_pending, s_standby_active;
struct {
    bool busy{}, wait{};
    bool pending() const { return busy; }
    bool waiting() const { return wait; }
} s_storage_cache;
std::atomic<bool> s_store_busy{}, s_flash_write{}, s_store_refresh_wait{}, s_refresh_queued{}, s_refresh_due{};
struct { int64_t posted_us; } s_nav_frame;
int pager_station_count() { return 7; }
int pager_station_index(const char *) { return 1; }
bool is_lcd_screen(const std::string &s) { return !off_home && s == "overview"; }
bool minihub_ota_is_busy() { return ota; }
bool pager_blocked() { return false; }
bool overview_pointer_pressed() { return pressed; }
auto *lv_display_get_default() { return &overlay; }
bool standby_top_layer_busy(bool *d) { return *d; }
int64_t esp_timer_get_time() { return now; }
uint32_t lv_display_get_inactive_time(bool *) { return lv_tick_elaps(last_input); }
constexpr int MALLOC_CAP_SPIRAM = 1;
int heap_caps_get_free_size(int) { return 4000000; }
struct Runtime {
    int mounts{}, unmounts{};
    bool fail_mount{}, fail_unmount{}, hidden{};
    std::string path;
    struct View { bool built; bool valid() { return built; } };
    View find_view(int, const std::string &p) { return {p == "/config"}; }
    Runtime *mount_screen(int, const std::string &p, gui::MountTarget target) {
        assert(locked);
        assert(target.layer == gui::GuiLayer::Bottom && target.mount_mode == gui::MountStackMode::Stack);
        path = p; ++mounts; now += 1000000;
        return fail_mount ? nullptr : this;
    }
    bool unmount_screen(int, const std::string &p) {
        assert(locked && path == p); ++unmounts; return !fail_unmount;
    }
    void set_hidden(bool value) { hidden = value; }
} rt;
struct { bool started; Runtime *runtime; int document_id; Scheduler *scheduler; } s_lcd{true, &rt, 1, &worker};
""" + body("static int warm_idle_screen()") + "\n}\n" + body("static void schedule_idle_warm(int delay_ms)") + r"""
}
int main() {
    s_idle_warm.cards_tick = lv_tick_get();
    schedule_idle_warm(LcdWarmQueue::first_ms);
    worker.run(1000);
    assert(rt.path == "/map" && rt.mounts == 1 && rt.unmounts == 1);
    last_input = lv_tick_get(); // activity during the gap
    worker.run(100);
    assert(s_idle_warm.next == 1);
    last_input += 500; // another tap before resuming
    worker.run(1900);
    assert(s_idle_warm.next == 1);
    worker.run(500);
    assert(s_idle_warm.next == 2 && rt.mounts == 1); // config already retained
    int delay = 100;
    for (bool *gate : {&pressed, &overlay, &ota, &off_home, &s_overview_cards_pending, &s_standby_active,
                       &s_storage_cache.busy, &s_storage_cache.wait, &web_login, &cloud_login}) {
        *gate = true; worker.run(delay); *gate = false;
        delay = 1000;
        assert(rt.mounts == 1 && s_idle_warm.next == 2);
    }
    for (auto *gate : {&s_store_busy, &s_flash_write, &s_store_refresh_wait, &s_refresh_due, &s_refresh_queued}) {
        *gate = true; worker.run(1000); *gate = false;
        assert(rt.mounts == 1 && s_idle_warm.next == 2);
    }
    s_nav_frame.posted_us = now; worker.run(1000); s_nav_frame.posted_us = 0;
    assert(rt.mounts == 1);
    worker.run(1000);
    assert(rt.path == "/store" && rt.mounts == 2 && rt.unmounts == 2);
    for (auto path : {"/system", "/rules", "/scenes"}) {
        worker.run(100);
        assert(rt.path == path && rt.mounts == rt.unmounts);
    }
    assert(!worker.pending && rt.mounts == 5 && s_idle_warm.next == 6);
    for (bool fail_mount : {true, false}) {
        s_idle_warm = {}; rt = {};
        rt.fail_mount = fail_mount; rt.fail_unmount = !fail_mount;
        schedule_idle_warm(1000); worker.run(1000);
        assert(rt.mounts == 1 && rt.unmounts == !fail_mount && rt.hidden == !fail_mount);
        assert(!worker.pending);
    }
    s_idle_warm = {}; rt = {}; worker.accept = false;
    schedule_idle_warm(1000);
    assert(!worker.pending && !rt.mounts);
}
"""
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / "warm"
            subprocess.run(["c++", "-std=c++17", "-I", str(LCD), "-x", "c++", "-", "-o", str(exe)],
                           input=code, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_warmup_budget_and_revisit_ranges(self):
        self.assertIn("wait_ms(", (LCD / "lcd_refresh_policy.hpp").read_text())
        code = r"""
#include <cassert>
#include "lcd_refresh_policy.hpp"
int main() {
    LcdWarmQueue q;
    assert(q.wait_ms(1000, 1000, 4000000) == 0); // boot activity predates cards
    assert(q.wait_ms(1000, 750, 4000000) == 1250);
    assert(q.wait_ms(3000, 0, 4000000) == 2000);
    assert(q.wait_ms(3500, 1999, 4000000) == 1);
    assert(q.wait_ms(3500, 2000, 3 * 1024 * 1024 - 1) == 1000);
    assert(q.wait_ms(3500, 2000, 3 * 1024 * 1024) == 0);
    assert(store_previous_rows(false, 0, 12) == 12);
    assert(store_previous_rows(true, 0, 12) == 0);
    assert(store_previous_rows(true, 4, 12) == 4);
    assert(store_previous_rows(true, 12, 4) == 4);
}
"""
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / "refresh"
            subprocess.run(["c++", "-std=c++17", "-I", str(LCD), "-x", "c++", "-", "-o", str(exe)],
                           input=code, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_reuse_tracks_widget_lifetime_and_keeps_live_values(self):
        marker = body("static bool retained_widget(const char *path, lv_obj_t *&owner)")
        self.assertIn("lv_obj_null_on_delete", marker)
        tiles = body("static void refresh_overview_tiles(const OverviewWeather &weather)")
        self.assertLess(tiles.index("minihub_config_get_rules()"), tiles.index("if (reuse_empty)"))
        self.assertIn("s_overview_filtered.empty()", tiles)
        store = body("void refresh_store()")
        self.assertIn("retained_widget(", store)
        self.assertIn("read_local_store_catalog()", store)
        self.assertIn("store_merge_disk_installed(", store)
        self.assertIn("painted_tab == tab", body("void store_set_tab(StoreTab tab)"))

    def test_overview_uses_one_snapshot_and_transfers_only_selected_props(self):
        overview = body("void refresh_overview()")
        self.assertEqual(overview.count("minihub_point_list("), 1)
        self.assertNotIn("refresh_overview_tiles();", overview)
        self.assertNotIn("free(points);", overview)
        # Run the firmware's selection loop twice. The weather sensor is outside
        # the filter, and every copied props object must have exactly one owner.
        selection = overview[overview.index("s_overview_filtered.reserve(count);"):
                             overview.index("/* Preview stats:")]
        weather = APP[APP.index("struct OverviewWeather {"):APP.index("static void refresh_overview_tiles(")]
        code = r"""
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <vector>
struct minihub_point_t { const char *adapter, *type, *value; bool online; int *props; };
std::vector<minihub_point_t> s_overview_filtered;
const char *s_overview_filter_ad = "lamp";
int s_total_online, s_total_offline;
bool minihub_module_pick_auth_adapter(char *, size_t) { return false; }
void cJSON_Delete(int *props) { assert(++*props == 1); }
void minihub_point_list_free(minihub_point_t *points, size_t count) {
    for (size_t i = 0; i < count; ++i) if (points[i].props) cJSON_Delete(points[i].props);
}
""" + weather + body("static bool overview_filter_is_all()") + "\n}\n" + body("static void overview_filtered_clear()") + r"""
}
int main() {
    for (bool all : {false, true}) {
        int freed[3]{};
        minihub_point_t points[] = {
            {"sensor", "temperature", "22.5", true, &freed[0]},
            {"lamp", "light", "on", true, &freed[1]},
            {"sensor", "humidity", "70", false, &freed[2]},
        };
        const size_t count = 3;
        s_overview_filter_ad = all ? "" : "lamp";
        OverviewWeather weather;
""" + selection + r"""
        assert(weather.have_temp && weather.temp == 22.5f && weather.have_humidity && weather.humidity == 70);
        assert(online == (all ? 2 : 1) && s_total_online == 2 && s_total_offline == 1);
        assert(s_overview_filtered.size() == (all ? 3 : 1));
        assert(freed[0] == !all && !freed[1] && freed[2] == !all);
        overview_filtered_clear();
        for (int n : freed) assert(n == 1);
    }
}
"""
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / "overview"
            subprocess.run(["c++", "-std=c++17", "-x", "c++", "-", "-o", str(exe)],
                           input=code, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_empty_home_and_retained_swipes_avoid_redundant_work(self):
        tiles = body("static void refresh_overview_tiles(const OverviewWeather &weather)")
        self.assertLess(tiles.index("if (!s_overview_filtered.empty())"), tiles.index("minihub_lcd_favorites_list("))
        devices = tiles[tiles.index("const int device_slot ="):]
        self.assertEqual(devices.count("set_view_hidden(tile_path, false)"), 1)
        self.assertEqual(devices.count("set_view_hidden(tile_path, true)"), 1)
        swipe = body("static void wire_overview_tile_swipe(int slot)")
        self.assertIn("lv_event_dsc_get_cb", swipe)
        self.assertIn("lv_event_dsc_get_user_data", swipe)

    def test_empty_device_station_reuses_only_its_own_grid(self):
        tiles = body("static void refresh_device_tiles()")
        self.assertIn("retained_widget(LCD_VIEW_DEVICE_GRID", tiles)
        self.assertLess(tiles.index("minihub_point_list("), tiles.index("reuse_empty"))
        self.assertIn("painted_empty && empty", tiles)
        self.assertIn("if (!reuse_empty)", tiles)
        for call in ("minihub_point_list_free(",
                     "refresh_adapter_view();", "refresh_pair_view();"):
            self.assertGreater(tiles.index(call), tiles.index("if (!reuse_empty)"))
        empty = tiles[tiles.index("if (!have_points || count == 0)"):
                      tiles.index("} else {")]
        self.assertIn("dynamic_device_card_w(", empty)
        self.assertIn("dynamic_device_card_h()", empty)
        self.assertNotIn("lv_pct(100)", empty)

    def test_navigation_and_form_close_dismiss_open_dropdowns(self):
        """LVGL parks every dropdown list on the display screen, not the
        Brookesia viewScreen. Leaving a page without lv_dropdown_close()
        leaves that list visible on the next screen.
        """
        self.assertIn("static void close_open_dropdowns()", APP)
        nav = body("static void run_navigation(const char *action, bool pager, int64_t posted_us)")
        self.assertLess(nav.index("close_open_dropdowns()"),
                        nav.index("trigger_screen_flow("))
        form = body("static void form_close()")
        self.assertIn("close_open_dropdowns()", form)
        scene = body("static void scene_form_close()")
        self.assertIn("close_open_dropdowns()", scene)

    def test_navigation_batches_damage_and_keeps_the_final_repaint(self):
        nav = body("static void run_navigation(const char *action, bool pager, int64_t posted_us)")
        self.assertLess(nav.index("lv_display_enable_invalidation(disp, false)"),
                        nav.index("trigger_screen_flow("))
        self.assertLess(nav.index("pin_screen_shell_layout();"),
                        nav.index("lv_display_enable_invalidation(disp, true)"))
        self.assertLess(nav.index("lv_display_enable_invalidation(disp, true)"),
                        nav.index("request_display_refresh();"))
        batch = nav[nav.index("lv_display_enable_invalidation(disp, false)"):
                    nav.index("lv_display_enable_invalidation(disp, true)")]
        self.assertNotIn("return;", batch)
        self.assertNotIn("channel_bar_refresh_highlight();", nav)
        self.assertIn("channel_bar_sync();", body("void pin_screen_shell_layout()"))

    def test_network_fields_batch_only_changed_text(self):
        wifi = body("static void refresh_system_wifi(bool light, const WifiCredentials &credentials)")
        self.assertIn("read_text_input(path) != value", wifi)
        self.assertIn("lcd_ui_remap_view(path)", wifi)
        self.assertIn("if (!updates.empty())", wifi)
        self.assertEqual(wifi.count("set_binding_values("), 1)
        self.assertNotIn("lcd_set_binding(LCD_VIEW_SYSTEM_NET_", wifi)

    def test_navigation_measures_first_render_through_last_flush(self):
        frame = body("static void nav_frame_event(lv_event_t *event)")
        self.assertIn("LV_EVENT_RENDER_START", frame)
        self.assertIn("lv_display_flush_is_last(", frame)
        self.assertIn("first_flush_ms=", frame)
        self.assertIn("LV_EVENT_FLUSH_FINISH", APP)
        nav = body("static void run_navigation(const char *action, bool pager, int64_t posted_us)")
        self.assertLess(nav.index("s_nav_frame"), nav.index("request_display_refresh();"))

    def test_storage_snapshot_handoff(self):
        self.assertTrue((LCD / "lcd_storage_cache.hpp").is_file(), "missing LCD snapshot cache")
        code = r"""
#include "lcd_storage_cache.hpp"
#include <cassert>
#include <thread>

int main() {
    LcdStorageCache cache;
    assert(!cache.consume());
    assert(cache.begin(0));
    assert(!cache.begin(20000000));  // even a slow scan stays single-flight
    std::thread worker([&] {
        cache.publish({{100, 40, true}, {80, 70, true}}, 21000000);
    });
    worker.join();
    assert(!cache.begin(22000000));
    assert(!cache.values.storage.valid);  // no background writes to the UI snapshot
    assert(cache.consume());
    assert(!cache.consume());
    assert(cache.values.storage.total == 100 && cache.values.modstore.used == 70);
    assert(!cache.begin(30999999));
    assert(cache.begin(31000000));
    cache.publish({{}, {80, 30, true}}, 32000000);
    assert(cache.consume());
    assert(cache.values.storage.valid && cache.values.storage.used == 40);
    assert(cache.values.modstore.used == 30);
    LcdStorageCache failed;
    assert(failed.begin(0));
    failed.publish({}, 100);
    assert(failed.consume() && !failed.values.storage.valid);
    assert(!failed.begin(101));
    assert(failed.begin(10000100));
    LcdStorageCache deferred;
    deferred.request(100);
    deferred.request(2000000); // another refresh must not postpone the probe
    assert(deferred.waiting() && !deferred.pending());
    assert(deferred.begin(100));
    assert(deferred.pending() && !deferred.waiting());
    deferred.cancel_request(); // leaving must not discard an in-flight result
    assert(deferred.pending() && !deferred.waiting());
    deferred.publish({{100, 40, true}, {}}, 9000000);
    assert(deferred.consume() && deferred.values.storage.used == 40);
    deferred.request(10000000);
    assert(!deferred.waiting());
    deferred.request(19000000);
    assert(deferred.waiting());
    LcdStorageCache prewarmed;
    prewarmed.prewarm(100);
    assert(prewarmed.waiting() && prewarmed.background() && !prewarmed.pending());
    prewarmed.cancel_request();
    assert(!prewarmed.waiting() && !prewarmed.background());
    prewarmed.prewarm(200);
    assert(prewarmed.begin(200));
    assert(prewarmed.pending() && !prewarmed.waiting() && !prewarmed.background());
    prewarmed.publish({{100, 40, true}, {}}, 300);
    assert(prewarmed.consume() && prewarmed.values.storage.used == 40);
    assert(!prewarmed.waiting() && !prewarmed.background());
    deferred.cancel_request();
    deferred.request(19000000);
    assert(deferred.waiting() && !deferred.background());
    deferred.cancel_request();
    assert(!deferred.waiting());
}
"""
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / "test_storage"
            subprocess.run(["c++", "-std=c++17", "-pthread", "-I", str(LCD),
                            "-x", "c++", "-", "-o", str(exe)], input=code, text=True, check=True)
            subprocess.run([str(exe)], check=True)

    def test_scan_is_off_ui_path(self):
        system = body("void refresh_system(bool light)")
        self.assertNotIn("partition_usage_cached(", system)
        self.assertNotIn("minihub_task_create_psram(", system)
        self.assertIn("s_storage_cache.request(", system)
        self.assertIn("schedule_storage_probe_poll();", system)
        worker = body("static void storage_probe_task(void *)")
        self.assertIn("minihub_store_partition_usage(", worker)
        self.assertNotIn("with_lvgl_lock", worker)
        self.assertIn("repaint_storage_sample();", worker)
        repaint = body("static void repaint_storage_sample()")
        self.assertIn("s_storage_cache.consume()", repaint)
        self.assertIn("paint_storage_usage();", repaint)
        tick = body("static void on_second_tick()")
        self.assertIn("s_storage_cache.consume() && is_lcd_screen(LCD_SCREEN_SYSTEM)", tick)
        self.assertIn("poll_storage_probe(", tick)
        poll = body("static void poll_storage_probe()")
        self.assertIn("is_lcd_screen(LCD_SCREEN_SYSTEM)", poll)
        self.assertIn("s_storage_cache.background()", poll)
        self.assertIn("s_storage_cache.cancel_request()", poll)
        self.assertNotIn("lv_display_get_inactive_time", poll)
        self.assertLess(poll.index("s_storage_cache.begin("), poll.index("minihub_task_create_psram("))
        cards = APP[APP.index("auto fill_cards ="):APP.index("post(fill_cards)")]
        self.assertIn("s_storage_cache.prewarm(", cards)
        self.assertIn("schedule_storage_probe_poll();", cards)
        self.assertLess(cards.index("s_storage_cache.prewarm("),
                        cards.index("schedule_idle_warm("))
        warm = body("static int warm_idle_screen()")
        self.assertIn("s_storage_cache.waiting()", warm)

    def test_revisit_does_not_wait_on_the_scanned_filesystem(self):
        status = body("static void refresh_ui_update_status()")
        self.assertIn("if (!s_storage_cache.pending())", status)
        self.assertLess(status.index("!s_storage_cache.pending()"), status.index("read_local_ui_version("))

    def test_boot_uses_direct_loader_and_single_splash_repaint(self):
        mount = body("bool setup_lcd_ui_mount()")
        self.assertIn("->load_file(s_ui_root_path, env)", mount)
        self.assertEqual(mount.count("paint_boot_splash();"), 1)
        self.assertNotIn("refresh_filter_chips();", mount)

    def test_event_bursts_do_not_enqueue_unbounded_lvgl_callbacks(self):
        schedule = body("void schedule_refresh()")
        self.assertNotIn("lv_async_call(", schedule)
        self.assertIn("s_refresh_queued.exchange(true", schedule)
        self.assertIn("s_refresh_due.exchange(false", schedule)

    def test_minimum_wait_has_a_tick(self):
        self.assertTrue("lv_cfg.task_min_delay_ms =" in APP)
        self.assertTrue("configTICK_RATE_HZ" in APP)

    def test_both_navigation_paths_use_one_timed_transition(self):
        for signature in ("void wire_navigation()", "static void pager_run_action(const char *action)"):
            self.assertIn("run_navigation(", body(signature))
        nav = body("static void run_navigation(const char *action, bool pager, int64_t posted_us)")
        self.assertIn("flow_ms=", nav)
        self.assertIn("LcdRefreshScope::AfterNav", nav)
        self.assertNotIn("target = current_screen()]", nav)  # capture under the flow lock
        self.assertLessEqual(nav.count("request_display_refresh();"), 1)

    def test_navigation_pins_before_unlock_and_splits_second_wait(self):
        nav = body("static void run_navigation(const char *action, bool pager, int64_t posted_us)")
        self.assertNotIn("LvglAdapterPauseGuard", nav)
        self.assertLess(nav.index("pin_screen_shell_layout();"), nav.index("\n    });"))
        self.assertIn("post_ms=", nav)
        self.assertIn("relock_ms=", nav)
        self.assertIn("current_screen() != target", nav)

    def test_config_prearm_does_not_rescan_the_entire_widget_tree(self):
        arm = body("static void floating_keyboard_arm_config_inputs()")
        self.assertIn("floating_keyboard_arm_path(LCD_VIEW_SYSTEM_WIFI_PASS)", arm)
        self.assertNotIn("floating_keyboard_set_cursors(", arm)
        scroll = body("static void scroll_tree_top(lv_obj_t *obj)")
        self.assertIn("lv_obj_get_scroll_y(obj)", scroll)
        self.assertIn("lv_obj_is_scrolling(obj)", scroll)

    def test_config_skips_only_inactive_unchanged_controls(self):
        eth = body("static void refresh_system_eth(bool light)")
        self.assertIn("retained_widget(LCD_VIEW_SYSTEM_ETH_ROW", eth)
        self.assertIn("light && retained && !eth_available && painted_absent", eth)
        self.assertIn("painted_absent = !eth_available", eth)
        arm = body("static void floating_keyboard_arm_path(const char *path)")
        self.assertLess(arm.index("floating_keyboard_ensure_one"), arm.index("lv_obj_has_state"))
        self.assertIn("obj != s_fkb_active_ta", arm)
        self.assertIn("lv_obj_get_style_anim_duration(obj, LV_PART_CURSOR) == 0", arm)
        self.assertIn("!ta->cursor.show", arm)
        self.assertIn("floating_keyboard_apply_cursor", arm)

    def test_wifi_credentials_have_one_reader(self):
        self.assertEqual(APP.count("minihub_net_get_wifi_credentials("), 2)  # declaration + call

    def test_metric_badges_keep_their_parts(self):
        badge = body("static void style_overview_badge(const char *ic_path, OverviewBadgeIcon kind, uint32_t bg)")
        self.assertNotIn("lv_obj_delete(", badge)
        self.assertIn("lv_obj_get_child_count(obj)", badge)


if __name__ == "__main__":
    unittest.main()
