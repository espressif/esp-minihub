#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""LCD product build recipe: the symbols the UI cannot exist without.

application/minihub_lcd is the LCD Host for both the Korvo-1 panel
(esp32_s31_korvo1) and the 1024x600 panel (zx7d00ce30s_102460), selected through
configs/sdkconfig/variants/*.yml. application/minihub is Ethernet Function
CoreBoard only and must not carry an lcd fragment or korvo1 board.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import yaml

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import build_firmware as firmware  # noqa: E402
from compose_sdkconfig import (  # noqa: E402
    app_feature_list, effective_features, expand_features, feature_layers,
    minihub_board_id, write_minihub_board_defaults,
)
from lcd_ui_style import resolve as resolve_ui_style  # noqa: E402

APP_ETH = "minihub"
APP_LCD = "minihub_lcd"
ETH_VARIANT_DIR = ROOT / "application" / APP_ETH / "configs" / "sdkconfig" / "variants"
LCD_VARIANT_DIR = ROOT / "application" / APP_LCD / "configs" / "sdkconfig" / "variants"


def variant_recipe(directory: Path, variant: str) -> dict:
    path = directory / f"{variant}.yml"
    data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    if not isinstance(data, dict):
        raise AssertionError(f"{path} must be a mapping")
    return data


def eth_variant_recipe(variant: str) -> dict:
    return variant_recipe(ETH_VARIANT_DIR, variant)


def lcd_variant_recipe(variant: str) -> dict:
    return variant_recipe(LCD_VARIANT_DIR, variant)


def composed(which: str) -> dict[str, str]:
    """Symbol table after stacking a recipe's feature fragments, last line wins."""
    if which == "lcd":
        app = APP_LCD
        data = lcd_product()
        features = list(data.get("features") or [])
        board = str(data.get("board") or "")
    elif which in ("lcd_zx7d00ce30s_102460", "esp32_s31_korvo1"):
        app = APP_LCD
        data = lcd_product()
        variant = "zx7d00ce30s_102460" if which != "esp32_s31_korvo1" else which
        board = str(lcd_variant_recipe(variant).get("board") or "")
        features = list(data.get("features") or [])
    else:
        app = APP_ETH
        data = eth_variant_recipe(which)
        features = list(data.get("features") or [])
        board = str(data.get("board") or "")
    features = effective_features(ROOT, app, features, board)
    out: dict[str, str] = {}
    for rel in expand_features(ROOT, app, features):
        for raw in (ROOT / rel).read_text(encoding="utf-8").splitlines():
            line = raw.strip()
            if line.startswith("# CONFIG_") and line.endswith(" is not set"):
                out[line.split()[1]] = "n"
            elif line.startswith("CONFIG_") and "=" in line:
                key, val = line.split("=", 1)
                out[key] = val
    out["CONFIG_MINIHUB_BOARD"] = f'"{minihub_board_id(ROOT, board)}"'
    return out


class LcdRecipeTest(unittest.TestCase):
    def test_lcd_ui_is_enabled_by_its_own_recipe(self):
        self.assertEqual(composed("lcd").get("CONFIG_MINIHUB_LCD_UI"), "y")

    def test_rgb_scanout_defaults_to_software_blending(self):
        table = composed("lcd")
        self.assertNotEqual(table.get("CONFIG_LV_USE_PPA"), "y")
        self.assertNotEqual(table.get("CONFIG_LV_USE_DRAW_DMA2D"), "y")

    def test_lcd_uses_bounded_caches(self):
        table = composed("lcd")
        self.assertEqual(table.get("CONFIG_LV_OBJ_STYLE_CACHE"), "y")
        self.assertEqual(table.get("CONFIG_LV_CACHE_DEF_SIZE"), "524288")
        self.assertEqual(table.get("CONFIG_LV_IMAGE_HEADER_CACHE_DEF_CNT"), "64")
        self.assertEqual(table.get("CONFIG_LV_FREETYPE_CACHE_FT_GLYPH_CNT"), "512")

    def test_lcd_stages_idle_screens_without_full_profiling(self):
        table = composed("lcd")
        self.assertEqual(table.get("CONFIG_BROOKESIA_GUI_INTERFACE_KEEP_DYNAMIC_SCREENS"), "y")
        self.assertEqual(table.get("CONFIG_BROOKESIA_GUI_INTERFACE_PREWARM_DYNAMIC_SCREENS"), "n")
        self.assertEqual(table.get("CONFIG_MINIHUB_LCD_IDLE_PREWARM"), "y")

    def test_lcd_font_pages_use_the_native_freetype_stream(self):
        table = composed("lcd")
        self.assertEqual(table.get("CONFIG_MINIHUB_LCD_FONT_PAGE_CACHE"), "y")
        self.assertEqual(table.get("CONFIG_LV_FREETYPE_USE_LVGL_PORT"), "n")

    def test_memfs_is_given_a_drive_letter(self):
        table = composed("lcd")
        self.assertEqual(table.get("CONFIG_LV_USE_FS_MEMFS"), "y")
        self.assertEqual(
            table.get("CONFIG_LV_FS_MEMFS_LETTER"),
            "77",
            "LV_FS_MEMFS_LETTER defaults to 0 and lv_fs_memfs.c hard-errors on it",
        )

    def test_eth_product_has_no_lcd_variant(self):
        eth = yaml.safe_load(
            (ROOT / "application" / APP_ETH / "manifest.yml").read_text(encoding="utf-8")
        ) or {}
        self.assertNotIn("lcd", (eth.get("variants") or {}))
        self.assertFalse(
            (ROOT / "application" / APP_ETH / "boards" / "esp32_s31_korvo1").exists()
        )
        self.assertFalse(
            (ETH_VARIANT_DIR / "lcd.yml").exists()
        )


class RainMakerRecipeTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.config = Path(tmp.name) / "sdkconfig"
        # Use the LCD recipe and shared defaults, never the developer's sdkconfig.
        for p in (patch.multiple(firmware, APP_NAME=APP_LCD, APP_DIR=self.config.parent),
                  patch.dict(os.environ)):
            p.start()
            self.addCleanup(p.stop)
        os.environ.pop("MINIHUB_BUILD_RAINMAKER", None)

    def test_saved_off_survives_repeated_builds(self):
        for off in ("CONFIG_MINIHUB_RAINMAKER=n", "# CONFIG_MINIHUB_RAINMAKER is not set"):
            with self.subTest(off=off):
                self.config.write_text(off + "\n", encoding="utf-8")
                for _ in range(2):
                    firmware.sync_rainmaker_defaults_in_sdkconfig()
                    self.assertEqual(self.config.read_text(encoding="utf-8"), off + "\n")
                    self.assertFalse(firmware.rainmaker_build_enabled())
                    # No generated stacks.gen is needed to inspect fragment selection.
                    with patch.object(firmware, "_sdkconfig_path_for_app", side_effect=str):
                        self.assertNotIn("rainmaker.defaults", firmware.sdkconfig_defaults([]))

    def test_default_off_and_enabled_bridge_keep_self_claim_defaults(self):
        self.assertFalse(firmware.rainmaker_build_enabled())
        self.config.write_text("CONFIG_MINIHUB_RAINMAKER=y\n", encoding="utf-8")
        self.assertTrue(firmware.rainmaker_build_enabled())
        firmware.sync_rainmaker_defaults_in_sdkconfig()
        self.assertTrue(firmware.sdkconfig_has("CONFIG_ESP_RMAKER_SELF_CLAIM"))

    def test_feature_only_supplies_claim_defaults(self):
        fragment = (
            ROOT / "configs" / "sdkconfig" / "feature" / "rainmaker.defaults"
        ).read_text(encoding="utf-8")
        self.assertNotIn("CONFIG_MINIHUB_RAINMAKER=y", fragment)
        self.assertIn("CONFIG_ESP_RMAKER_SELF_CLAIM=y", fragment)
        with patch.object(firmware, "app_has_feature", return_value=True):
            self.assertFalse(firmware.rainmaker_build_enabled())

    def test_explicit_environment_override_still_wins(self):
        self.config.write_text("CONFIG_MINIHUB_RAINMAKER=n\n", encoding="utf-8")
        os.environ["MINIHUB_BUILD_RAINMAKER"] = "1"
        firmware.sync_rainmaker_defaults_in_sdkconfig()
        self.assertTrue(firmware.sdkconfig_has("CONFIG_MINIHUB_RAINMAKER"))
        os.environ["MINIHUB_BUILD_RAINMAKER"] = "0"
        self.assertFalse(firmware.rainmaker_build_enabled())

    def test_environment_override_enables_fresh_tree(self):
        self.config.unlink(missing_ok=True)
        os.environ["MINIHUB_BUILD_RAINMAKER"] = "1"
        firmware.sync_rainmaker_defaults_in_sdkconfig()
        self.assertTrue(firmware.sdkconfig_has("CONFIG_MINIHUB_RAINMAKER"))
        self.assertTrue(firmware.sdkconfig_has("CONFIG_ESP_RMAKER_SELF_CLAIM"))


class RainMakerBootTest(unittest.TestCase):
    def test_cloud_start_follows_both_display_paths_and_local_ready(self):
        for app in (APP_LCD, APP_ETH):
            with self.subTest(app=app):
                src = (ROOT / "application" / app / "main/main.c").read_text(encoding="utf-8")
                start = src.index("minihub_rainmaker_start()")
                for step in ("minihub_lcd_start_ui()", "minihub_lcd_start()",
                             'minihub_event_bus_publish("hub.ready"', "minihub_mcp_set_hub_ready(true)"):
                    self.assertLess(src.index(step), start, step)

    def test_cloud_entry_only_schedules_work(self):
        src = (ROOT / "components/minihub_rainmaker/rainmaker_node.c").read_text(encoding="utf-8")
        entry = src.split("esp_err_t minihub_rainmaker_start(void)", 1)[1].split("\n}", 1)[0]
        self.assertNotIn("esp_rmaker_node_init(", entry)
        self.assertNotIn("esp_rmaker_start(", entry)
        self.assertIn("rainmaker_start_task", entry)
        self.assertIn("ESP_ERR_NO_MEM", entry)

    def test_initial_mapping_does_not_wait_for_unstarted_sdk_queue(self):
        src = (ROOT / "components/minihub_rainmaker/rainmaker_bridge.c").read_text(encoding="utf-8")
        init = src.split("esp_err_t rainmaker_bridge_init(", 1)[1].split("\n}", 1)[0]
        self.assertNotIn("rainmaker_bridge_sync_all()", init)
        self.assertLess(init.index("reconcile_points(false)"), init.index("minihub_event_bus_subscribe("))
        self.assertIn("bridge_run_sync_on_wq(sync_all_on_wq", src)

    def test_offline_events_do_not_fill_the_queue_while_sdk_waits_for_ip(self):
        src = (ROOT / "components/minihub_rainmaker/rainmaker_bridge.c").read_text(encoding="utf-8")
        for event in ("updated", "registered", "unregistered"):
            body = src.split(f"static void on_point_{event}(", 1)[1].split("\n}", 1)[0]
            self.assertIn("!minihub_rainmaker_ready()", body)


LCD_MANIFEST = ROOT / "application" / APP_LCD / "manifest.yml"


def lcd_product() -> dict:
    data = yaml.safe_load(LCD_MANIFEST.read_text(encoding="utf-8")) or {}
    if not isinstance(data, dict):
        raise AssertionError(f"{LCD_MANIFEST} must be a mapping")
    return data


class LcdManifestTest(unittest.TestCase):
    def test_hal_boards_is_not_a_dependency(self):
        """Owning the board definition replaces the hal_boards JSON catalog."""
        deps = lcd_product().get("idf_dependencies") or {}
        self.assertNotIn("espressif/brookesia_hal_boards", deps)
        manifests = (lcd_product().get("component_manifests") or {}).get("minihub_lcd") or {}
        self.assertNotIn("espressif/brookesia_hal_boards", manifests.get("dependencies") or {})

    def test_gui_lvgl_pinned_exact(self):
        """0.8.11 needs a brookesia_gui_interface newer than the published
        0.8.8 (click_area/CommonClickArea), so pin the measured 0.8.10."""
        deps = lcd_product().get("idf_dependencies") or {}
        self.assertEqual(deps.get("espressif/brookesia_gui_lvgl"), "0.8.10")
        self.assertEqual(deps.get("espressif/esp_lvgl_adapter"), "0.6.*")

    def test_sibling_brookesia_packages_stay_on_the_measured_08_series(self):
        """Only gui_lvgl is 0.8.6; pinning its siblings to >=0.8.6 breaks solving.

        Brookesia pins live only in the product idf_dependencies (synced into
        application/minihub_lcd/main/idf_component.yml). Shared Core
        components/minihub_lcd/idf_component.yml stays empty so ordinary
        application/minihub does not pull LVGL.
        """
        deps = lcd_product().get("idf_dependencies") or {}
        cm = (lcd_product().get("component_manifests") or {}).get("minihub_lcd") or {}
        sibling_deps = cm.get("dependencies") or {}
        siblings = (
            "espressif/brookesia_lib_utils",
            "espressif/brookesia_hal_adaptor",
            "espressif/brookesia_service_manager",
            "espressif/brookesia_service_helper",
            "espressif/brookesia_service_display",
            "espressif/brookesia_gui_interface",
        )
        for name in siblings:
            self.assertEqual(deps.get(name), "0.8.*", f"{name} in idf_dependencies")
            self.assertNotIn(name, sibling_deps, f"{name} must not be in Core component_manifests")
        self.assertEqual(sibling_deps, {}, "minihub_lcd Core component_manifests must stay empty")

    def test_require_is_a_delta_not_a_copy(self):
        """deep_merge() already unions `require`, so the product lists only its own add."""
        import copy
        from sync_host_manifest import deep_merge, resolve_profile

        shared = yaml.safe_load(
            (ROOT / "configs" / "minihub_manifest.yml").read_text(encoding="utf-8")
        )
        base = resolve_profile(shared, "_host_base")
        merged = resolve_profile(copy.deepcopy(shared), "_host_base")
        merged = deep_merge(merged, lcd_product())
        got = merged["components"]["require"]
        want = base["components"]["require"] + ["minihub_lcd"]
        self.assertEqual(got, want)
        self.assertEqual(
            lcd_product()["components"]["require"],
            ["minihub_lcd"],
            "minihub_lcd.require must not re-list the base components",
        )

    def test_dead_lcd_ui_txt_is_not_written(self):
        import sync_host_manifest

        src = Path(sync_host_manifest.__file__).read_text(encoding="utf-8")
        self.assertNotIn('gen_dir / "lcd_ui.txt"', src)

    def test_hal_boards_is_not_a_cmake_require(self):
        src = (ROOT / "components" / "minihub_lcd" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertNotIn("brookesia_hal_boards", src)

    def test_board_and_features_live_in_manifest_yml(self):
        """manifest.yml is the single board/features recipe; no app.yml duplicate."""
        for app in (APP_ETH, APP_LCD):
            app_dir = ROOT / "application" / app
            self.assertFalse((app_dir / "configs/sdkconfig/app.yml").exists(),
                             f"application/{app}/configs/sdkconfig/app.yml must be removed")
            data = yaml.safe_load(
                (app_dir / "manifest.yml").read_text(encoding="utf-8")
            ) or {}
            self.assertTrue(data.get("board"), f"application/{app}/manifest.yml")
            self.assertTrue(data.get("features"), f"application/{app}/manifest.yml")
            self.assertNotIn("sdkconfig_features", data, f"application/{app}/manifest.yml")
        from sync_host_manifest import _APP_META_KEYS
        self.assertIn("board", _APP_META_KEYS)
        self.assertIn("features", _APP_META_KEYS)


LCD_BOARD = lcd_variant_recipe("esp32_s31_korvo1")["board"]
BOARD_DIR = ROOT / "application" / APP_LCD / "boards" / LCD_BOARD


def board_yaml(name: str):
    return yaml.safe_load((BOARD_DIR / name).read_text(encoding="utf-8")) or {}


def flatten(node):
    """Every dict reachable from a parsed YAML node."""
    if isinstance(node, dict):
        yield node
        for v in node.values():
            yield from flatten(v)
    elif isinstance(node, list):
        for v in node:
            yield from flatten(v)


class LcdBoardTest(unittest.TestCase):
    def test_product_owns_the_lcd_board(self):
        self.assertTrue(
            (BOARD_DIR / "board_info.yaml").is_file(),
            f"expected a product-local board override at {BOARD_DIR}",
        )
        self.assertEqual(LCD_BOARD, "esp32_s31_korvo1")

    def test_adc_peripheral_is_gone(self):
        """SOC_ADC_CHANNEL_NUM is missing from the pinned esp32s31 soc_caps.h."""
        periphs = board_yaml("board_peripherals.yaml").get("peripherals") or []
        self.assertNotIn("adc", [p.get("type") for p in periphs if isinstance(p, dict)])
        devs = board_yaml("board_devices.yaml").get("devices") or []
        self.assertNotIn("adc_button_group", [d.get("name") for d in devs])

    def test_camera_is_not_declared(self):
        devs = board_yaml("board_devices.yaml").get("devices") or []
        self.assertNotIn("camera", [d.get("name") for d in devs])
        defaults = (BOARD_DIR / "sdkconfig.defaults.board").read_text(encoding="utf-8")
        self.assertNotIn("CONFIG_CAMERA_OV3660", defaults)
        self.assertNotIn("CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE", defaults)

    def test_rgb_panel_uses_two_framebuffers(self):
        devs = {d["name"]: d for d in board_yaml("board_devices.yaml").get("devices") or []}
        panel = devs["display_lcd"]["config"]["rgb_panel_config"]
        self.assertEqual(panel["num_fbs"], 2)
        self.assertEqual(panel["timings"]["pclk_hz"], 26000000)
        self.assertTrue(panel["flags"]["fb_in_psram"])

    def test_gen_bmgr_staleness_uses_the_source_fingerprint(self):
        """The old CONFIG_SPIRAM probe is permanently true: board defaults carry no SPIRAM."""
        src = (ROOT / "tools" / "build_firmware.py").read_text(encoding="utf-8")
        self.assertNotIn('"CONFIG_SPIRAM=y" not in defaults_text', src)
        assign = re.search(r"local_boards_stale\s*=\s*(.+)", src)
        self.assertIsNotNone(assign, "local_boards_stale assignment vanished")
        self.assertIn("customer", assign.group(1),
                      "staleness must key off the customer board, not a CONFIG_SPIRAM probe")


ZX7_BOARD = "zx7d00ce30s_102460"
ZX7_BOARD_DIR = ROOT / "application" / APP_LCD / "boards" / ZX7_BOARD
ZX7_DATA_GPIOS = [8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
                  33, 34, 35, 36, 37, 38, 39, 2, 3, 4, 5, 7]


def zx7_board_yaml(name: str):
    return yaml.safe_load((ZX7_BOARD_DIR / name).read_text(encoding="utf-8")) or {}


class Zx7RecipeTest(unittest.TestCase):
    def test_board_switch_hands_board_manager_the_idf_path(self):
        """Generator picks IDF 6 RGB fields from IDF_PATH; unset emits legacy fields."""
        src = (ROOT / "tools" / "build_firmware.py").read_text(encoding="utf-8")
        fn = src[src.index("def ensure_board_manager()"):src.index("def shell_bmgr_codegen()")]
        self.assertIn('env["IDF_PATH"]', fn)
        self.assertIn("env=env", fn)

    def test_vibe_subproject_drops_other_products_partition_sdkconfig(self):
        import build_vibe_mode

        with tempfile.TemporaryDirectory() as td:
            src_dir = Path(td)
            sdkconfig = src_dir / "sdkconfig"
            old = src_dir / "sdkconfig.old"
            sdkconfig.write_text(
                'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="/old/product/partitions.csv"\n',
                encoding="utf-8",
            )
            old.write_text("old", encoding="utf-8")
            build_vibe_mode.scrub_stale_partitions_sdkconfig(
                src_dir, src_dir / "partitions.csv")
            self.assertFalse(sdkconfig.exists())
            self.assertFalse(old.exists())

            csv = src_dir / "partitions.csv"
            csv.write_text("", encoding="utf-8")
            sdkconfig.write_text(
                f'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="{csv}"\n',
                encoding="utf-8",
            )
            build_vibe_mode.scrub_stale_partitions_sdkconfig(src_dir, csv)
            self.assertTrue(sdkconfig.exists())

    def test_product_and_board_identity(self):
        recipe = lcd_variant_recipe("zx7d00ce30s_102460")
        self.assertEqual(recipe.get("board"), ZX7_BOARD)
        default = lcd_variant_recipe("esp32_s31_korvo1")
        self.assertEqual(default.get("board"), "esp32_s31_korvo1")
        app_recipe = lcd_product()
        # Board-specific defaults come from the board name, not a feature entry.
        shared = list(app_recipe.get("features") or [])
        self.assertIn("lcd", shared)
        self.assertNotIn("lcd_zx7d00ce30s_102460", shared)
        self.assertNotIn("lcd_korvo1", shared)
        active = [
            path.stem for path in sorted(LCD_VARIANT_DIR.glob("*.yml"))
            if lcd_variant_recipe(path.stem).get("board") == app_recipe.get("board")
            and lcd_variant_recipe(path.stem).get("features") == app_recipe.get("features")
        ]
        self.assertTrue(active, "manifest.yml board/features must match a variants/*.yml")
        self.assertIn("lcd_zx7d00ce30s_102460",
                      effective_features(ROOT, APP_LCD, shared, ZX7_BOARD))
        self.assertIn("lcd_esp32_s31_korvo1",
                      effective_features(ROOT, APP_LCD, shared, "esp32_s31_korvo1"))
        self.assertEqual(
            composed("lcd_zx7d00ce30s_102460").get("CONFIG_MINIHUB_BOARD"),
            '"zx7d00ce30s_102460"',
        )

    def test_geometry_color_and_style(self):
        table = composed("lcd_zx7d00ce30s_102460")
        self.assertEqual(table.get("CONFIG_MINIHUB_LCD_UI"), "y")
        self.assertEqual(table.get("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_H_RES"), "1024")
        self.assertEqual(table.get("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_V_RES"), "600")
        self.assertEqual(table.get("CONFIG_LV_COLOR_DEPTH_24"), "y")
        self.assertNotEqual(table.get("CONFIG_LV_COLOR_DEPTH_16"), "y")
        self.assertEqual(
            table.get("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_ENABLE_LEDC_BACKLIGHT_IMPL"),
            "y",
        )
        self.assertEqual(table.get("CONFIG_MINIHUB_LCD_UI_PACK_OBSIDIAN"), "y")
        self.assertEqual(table.get("CONFIG_MINIHUB_LCD_UI_DEFAULT_OBSIDIAN"), "y")
        self.assertEqual(table.get("CONFIG_MINIHUB_LCD_UI_PACK_HALO"), "n")
        self.assertNotEqual(table.get("CONFIG_MINIHUB_LCD_UI_DEFAULT_HALO"), "y")
        kconfig = (ROOT / "components" / "minihub_lcd" / "Kconfig.minihub").read_text(
            encoding="utf-8"
        )
        self.assertNotIn("OBSIDIAN_ZX7", kconfig)

    def test_korvo_recipe_stays_800x480_rgb565_halo(self):
        table = composed("esp32_s31_korvo1")
        self.assertEqual(table.get("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_H_RES"), "800")
        self.assertEqual(table.get("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_V_RES"), "480")
        self.assertEqual(table.get("CONFIG_LV_COLOR_DEPTH_16"), "y")
        self.assertNotEqual(table.get("CONFIG_LV_COLOR_DEPTH_24"), "y")
        self.assertNotEqual(
            table.get("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_ENABLE_LEDC_BACKLIGHT_IMPL"),
            "y",
        )
        korvo_recipe = lcd_variant_recipe("esp32_s31_korvo1")
        self.assertEqual(korvo_recipe.get("board"), "esp32_s31_korvo1")
        self.assertIn(
            "lcd_esp32_s31_korvo1",
            effective_features(ROOT, APP_LCD, list(korvo_recipe.get("features") or []),
                               "esp32_s31_korvo1"),
        )
        self.assertEqual(
            composed("esp32_s31_korvo1").get("CONFIG_MINIHUB_BOARD"),
            '"esp32_s31_korvo1"',
        )

    def test_touch_drivers_come_from_each_board_definition(self):
        deps = lcd_product().get("idf_dependencies") or {}
        # The merged product must not pin one board's touch driver globally.
        self.assertNotIn("espressif/esp_lcd_touch_gt911", deps)
        self.assertNotIn("espressif/esp_lcd_touch_gt1151", deps)

        def touch_deps(board_dir: Path) -> dict:
            devs = yaml.safe_load(
                (board_dir / "board_devices.yaml").read_text(encoding="utf-8")
            ).get("devices") or []
            touch = next(d for d in devs if d.get("name") == "lcd_touch")
            return touch.get("dependencies") or {}

        korvo_dir = ROOT / "application" / APP_LCD / "boards" / "esp32_s31_korvo1"
        self.assertIn("espressif/esp_lcd_touch_gt1151", touch_deps(korvo_dir))
        self.assertNotIn("espressif/esp_lcd_touch_gt911", touch_deps(korvo_dir))
        self.assertIn("espressif/esp_lcd_touch_gt911", touch_deps(ZX7_BOARD_DIR))
        self.assertNotIn("espressif/esp_lcd_touch_gt1151", touch_deps(ZX7_BOARD_DIR))
        self.assertFalse(
            (ROOT / "application" / "minihub_lcd_zx7").exists(),
            "1024x600 board is merged into application/minihub_lcd",
        )


class Zx7BoardTest(unittest.TestCase):
    def test_product_owns_the_zx7_board(self):
        self.assertTrue(
            (ZX7_BOARD_DIR / "board_info.yaml").is_file(),
            f"expected a product-local board at {ZX7_BOARD_DIR}",
        )
        info = zx7_board_yaml("board_info.yaml")
        self.assertEqual(info.get("board"), ZX7_BOARD)
        self.assertEqual(info.get("chip"), "esp32s31")
        korvo_dir = ROOT / "application" / APP_LCD / "boards" / "esp32_s31_korvo1"
        self.assertTrue((korvo_dir / "board_info.yaml").is_file(),
                        "both boards live under the same product")

    def test_i2c_ledc_and_power_device(self):
        periphs = zx7_board_yaml("board_peripherals.yaml").get("peripherals") or []
        by_name = {p["name"]: p for p in periphs if isinstance(p, dict)}
        self.assertEqual(by_name["i2c_master"]["config"]["pins"]["sda"], 47)
        self.assertEqual(by_name["i2c_master"]["config"]["pins"]["scl"], 46)
        self.assertEqual(by_name["ledc_backlight"]["type"], "ledc")
        self.assertEqual(by_name["ledc_backlight"]["config"]["gpio_num"], 6)
        # Brookesia LEDC backlight impl includes periph_gpio types even when
        # gpio_backlight_control is absent. GPIO1 is the vendor LCD analog power pin.
        gpio_pins = [
            p for p in periphs
            if isinstance(p, dict) and p.get("type") == "gpio"
        ]
        self.assertTrue(gpio_pins, "zx7d00ce30s_102460 must declare a GPIO peripheral so Brookesia LEDC backlight compiles")
        self.assertEqual(by_name["gpio_lcd_power"]["config"]["pin"], 1)
        devs = {d["name"]: d for d in zx7_board_yaml("board_devices.yaml").get("devices") or []}
        power = devs["lcd_panel_power"]
        self.assertEqual(power["type"], "custom")
        self.assertEqual(devs["display_lcd"].get("depends_on"), "lcd_panel_power")
        self.assertEqual(devs["lcd_touch"].get("depends_on"), "lcd_panel_power")
        self.assertEqual(devs["lcd_brightness"]["type"], "ledc_ctrl")

    def test_rgb888_panel_and_vendor_timing(self):
        devs = {d["name"]: d for d in zx7_board_yaml("board_devices.yaml").get("devices") or []}
        panel = devs["display_lcd"]["config"]
        rgb = panel["rgb_panel_config"]
        self.assertEqual(panel["bits_per_pixel"], 24)
        self.assertEqual(rgb["data_width"], 24)
        self.assertEqual(rgb["in_color_format"], "LCD_COLOR_FMT_RGB888")
        self.assertEqual(rgb["out_color_format"], "LCD_COLOR_FMT_RGB888")
        self.assertEqual(rgb["data_gpio_nums"], ZX7_DATA_GPIOS)
        self.assertEqual(rgb["pclk_gpio_num"], 40)
        self.assertEqual(rgb["hsync_gpio_num"], 44)
        self.assertEqual(rgb["vsync_gpio_num"], 45)
        self.assertEqual(rgb["de_gpio_num"], 43)
        self.assertEqual(rgb["num_fbs"], 2)
        self.assertTrue(rgb["flags"]["fb_in_psram"])
        timings = rgb["timings"]
        self.assertEqual(timings["h_res"], 1024)
        self.assertEqual(timings["v_res"], 600)
        self.assertEqual(timings["pclk_hz"], 40000000)
        self.assertEqual(timings["hsync_pulse_width"], 20)
        self.assertEqual(timings["hsync_back_porch"], 108)
        self.assertEqual(timings["hsync_front_porch"], 108)
        self.assertEqual(timings["vsync_pulse_width"], 3)
        self.assertEqual(timings["vsync_back_porch"], 20)
        self.assertEqual(timings["vsync_front_porch"], 12)
        self.assertTrue(timings["flags"]["pclk_active_neg"])

    def test_gt911_touch_and_setup_device(self):
        devs = {d["name"]: d for d in zx7_board_yaml("board_devices.yaml").get("devices") or []}
        touch = devs["lcd_touch"]
        self.assertEqual(touch["chip"], "gt911")
        cfg = touch["config"]["touch_config"]
        self.assertEqual(cfg["x_max"], 1024)
        self.assertEqual(cfg["y_max"], 600)
        self.assertEqual(cfg["int_gpio_num"], 48)
        self.assertEqual(cfg["rst_gpio_num"], 49)
        addrs = touch["peripherals"][0]["i2c_addr"]
        self.assertIn(0xBA, addrs)
        setup = (ZX7_BOARD_DIR / "setup_device.c").read_text(encoding="utf-8")
        self.assertIn("esp_lcd_touch_new_i2c_gt911", setup)
        self.assertIn("CUSTOM_DEVICE_IMPLEMENT", setup)
        self.assertIn("lcd_panel_power", setup)
        self.assertIn("0x5D", setup)

    def test_zx7_keeps_rgb_isr_iram_safe_and_internal_panel_ctx(self):
        """RGB ISR_IRAM_SAFE rejects a PSRAM user_ctx. Brookesia make_shared
        lands in PSRAM because MiniHub sets SPIRAM_MALLOC_ALWAYSINTERNAL=0.
        The panel (and touch) impl objects must be allocated in internal RAM.
        """
        board = (
            ZX7_BOARD_DIR / "sdkconfig.defaults.board"
        ).read_text(encoding="utf-8")
        self.assertIn("CONFIG_LCD_RGB_ISR_IRAM_SAFE=y", board)
        patch = ROOT / "patches" / "brookesia_hal_adaptor-lcd-isr-internal-ctx.patch"
        self.assertTrue(patch.is_file(), f"missing {patch}")
        text = patch.read_text(encoding="utf-8")
        self.assertIn("minihub_lcd_isr_internal_ctx", text)
        device = (
            ROOT / "application" / APP_LCD / "managed_components"
            / "espressif__brookesia_hal_adaptor" / "src" / "display" / "device.cpp"
        )
        if device.is_file():
            self.assertIn(
                "minihub_lcd_isr_internal_ctx",
                device.read_text(encoding="utf-8"),
                "apply patches so Brookesia LCD ISR context stays in internal RAM",
            )

    def test_host_turns_on_ledc_backlight_without_gpio_on_off(self):
        """The zx7d00ce30s_102460 backlight is LEDC GPIO6 with no
        gpio_backlight_control pin. Brookesia then reports
        on_off_supported=false. The Host must still
        treat a present backlight as controllable; SetBacklightOnOff raises
        LEDC brightness when the HAL has no separate enable GPIO.
        """
        src = (
            ROOT / "components" / "minihub_lcd" / "minihub_lcd_app.cpp"
        ).read_text(encoding="utf-8")
        assign = re.search(
            r"s_backlight_supported\s*=\s*(main_output\.backlight[^;]+);",
            src,
        )
        self.assertIsNotNone(assign, "s_backlight_supported board assignment vanished")
        expr = assign.group(1)
        self.assertIn("backlight.has_value()", expr)
        self.assertNotIn(
            "on_off_supported",
            expr,
            "LEDC-only boards report on_off_supported=false; gating on it leaves duty at 0",
        )

    def test_1024x600_content_cards_keep_side_inset(self):
        """1024-wide cards used to start at x=0. Every style's main area keeps
        its content off the panel edge (Obsidian via the 2% content inset,
        halo/aurora/cobalt via their own shell.main margins + main padding),
        and the multi-column rule/scene cards are sized against the real main
        content width so a row cannot wrap its rightmost card to the left of
        the next line.
        """
        from lcd_ui_style import available_styles as ui_styles

        def find_id(node, want):
            if isinstance(node, dict):
                if node.get("id") == want:
                    return node
                for child in node.get("children") or []:
                    hit = find_id(child, want)
                    if hit is not None:
                        return hit
            elif isinstance(node, list):
                for child in node:
                    hit = find_id(child, want)
                    if hit is not None:
                        return hit
            return None

        def dp(text):
            if text is None:
                return 0
            self.assertTrue(str(text).endswith("dp"), text)
            return int(str(text)[:-2])

        def pad_h(style):
            left = right = 0
            pad = style.get("padding")
            if isinstance(pad, str) and pad.strip():
                vals = [dp(tok) for tok in pad.split()]
                if len(vals) == 1:
                    left = right = vals[0]
                elif len(vals) == 2:
                    left = right = vals[1]
                elif len(vals) >= 4:
                    right, left = vals[1], vals[3]
            if isinstance(style.get("paddingLeft"), str):
                left = dp(style["paddingLeft"])
            if isinstance(style.get("paddingRight"), str):
                right = dp(style["paddingRight"])
            return left, right

        for sid in ui_styles():
            base = ROOT / "components" / "minihub_lcd" / "ui_styles" / sid
            style, _, manifest = resolve_ui_style(sid, panel_w=1024, panel_h=600)
            expand = json.loads((base / "manifest.json").read_text(
                encoding="utf-8")).get("expand") or {}
            main_box = manifest["shell"]["main"]
            main_x = int(main_box["x"])
            main_w = int(main_box["w"])
            mains = {
                "overview.json": "overview_main",
                "map.json": "map_main",
                "rules.json": "rules_main",
                "scenes.json": "scenes_main",
                "store.json": "store_main",
                "config.json": "config_main",
                "system.json": "system_main",
            }
            for name, node_id in mains.items():
                doc = json.loads((style / "screens" / name).read_text(encoding="utf-8"))
                main = find_id(doc, node_id)
                self.assertIsNotNone(main, f"{sid}/{name} missing {node_id}")
                left, right = pad_h(main.get("style") or {})
                self.assertGreaterEqual(main_x + left, 1, f"{sid}/{name}")
                self.assertGreaterEqual(1024 - main_x - main_w + right, 1, f"{sid}/{name}")

            grids = {g.get("list_id"): g for g in expand.get("content_grids") or []}
            for list_id, stem in (("rules_list", "rule"), ("scenes_list", "scene")):
                cols = int((grids.get(list_id) or {}).get("cols") or 2)
                screen_doc = json.loads(
                    (style / "screens" / f"{stem}s.json").read_text(encoding="utf-8"))
                main = find_id(screen_doc, f"{stem}s_main")
                left, right = pad_h(main.get("style") or {})
                content_w = main_w - left - right
                lst = find_id(screen_doc, list_id)
                gap = dp((lst.get("layout") or {}).get("gap"))
                row_w = dp(json.loads(
                    (style / "templates" / f"{stem}_row.json").read_text(
                        encoding="utf-8"))["node"]["placement"]["width"])
                add_w = dp(json.loads(
                    (style / "templates" / f"{stem}_add_tile.json").read_text(
                        encoding="utf-8"))["node"]["placement"]["width"])
                self.assertEqual(add_w, row_w, sid)
                self.assertLessEqual(row_w * cols + gap * (cols - 1), content_w,
                                     f"{sid}/{list_id}")

    def test_1024x600_fit_rows_fill_declared_rows(self):
        """expand.fit_rows rescales fixed-width children of declared flex rows
        so the stretched row cannot overflow by rounding px (e.g. cobalt
        sys_btn_row landed at 419+419+13 = 851 in an 850dp row). Fitting only
        engages beyond the design resolution; at 800x480 the authored widths
        are kept.
        """
        def dp(text):
            self.assertIsInstance(text, str, text)
            self.assertTrue(text.strip().endswith("dp"), text)
            return int(float(text.strip()[:-2]))

        def src_dp(text):
            """Design-resolution dp of a source unit ("327w" -> 327)."""
            self.assertIsInstance(text, str, text)
            self.assertTrue(re.fullmatch(r"-?\d+(w|h|u|dp)", text.strip()), text)
            return int(float(text.strip()[:-1]))

        def find_node(node, want):
            if isinstance(node, dict):
                if node.get("id") == want:
                    return node
                for child in node.get("children") or []:
                    hit = find_node(child, want)
                    if hit is not None:
                        return hit
            elif isinstance(node, list):
                for child in node:
                    hit = find_node(child, want)
                    if hit is not None:
                        return hit
            return None

        from lcd_ui_style import available_styles as ui_style_ids

        for sid in ui_style_ids():
            base = ROOT / "components" / "minihub_lcd" / "ui_styles" / sid
            manifest = json.loads((base / "manifest.json").read_text(encoding="utf-8"))
            entries = (manifest.get("expand") or {}).get("fit_rows") or []
            if not entries:
                continue
            design_dir, _, _ = resolve_ui_style(sid, panel_w=800, panel_h=480)
            wide_dir, _, _ = resolve_ui_style(sid, panel_w=1024, panel_h=600)
            for entry in entries:
                screen, row_id = entry["screen"], entry["row_id"]
                source_row = find_node(
                    json.loads((base / screen).read_text(encoding="utf-8")), row_id)
                design_row = find_node(
                    json.loads((design_dir / screen).read_text(encoding="utf-8")), row_id)
                wide_row = find_node(
                    json.loads((wide_dir / screen).read_text(encoding="utf-8")), row_id)
                self.assertIsNotNone(source_row, f"{sid}/{screen} missing {row_id}")
                gap = dp((wide_row.get("layout") or {}).get("gap") or "0dp")

                def row_need(row):
                    kids = row.get("children") or []
                    widths = [dp(k["placement"]["width"]) for k in kids]
                    return sum(widths) + gap * (len(widths) - 1)

                # Inert at the design resolution: every child keeps its
                # authored width.
                for src, gen in zip(source_row.get("children") or [],
                                    design_row.get("children") or []):
                    self.assertEqual(
                        src_dp(src["placement"]["width"]), dp(gen["placement"]["width"]),
                        f"{sid}/{screen}/{row_id}: design widths must be untouched")
                # At the wide panel the row is filled exactly, never overflowed.
                st = wide_row.get("style") or {}
                pl = pr = 0
                if st.get("padding"):
                    vals = [dp(tok) for tok in str(st["padding"]).split()]
                    if len(vals) == 1:
                        pl = pr = vals[0]
                    elif len(vals) == 2:
                        pl = pr = vals[1]
                    elif len(vals) >= 4:
                        pr, pl = vals[1], vals[3]
                if st.get("paddingLeft"):
                    pl = dp(st["paddingLeft"])
                if st.get("paddingRight"):
                    pr = dp(st["paddingRight"])
                avail = dp(wide_row["placement"]["width"]) - pl - pr
                self.assertLessEqual(row_need(wide_row), avail,
                                     f"{sid}/{screen}/{row_id} overflows at 1024x600")
                self.assertEqual(row_need(wide_row), avail,
                                 f"{sid}/{screen}/{row_id} must fill its row exactly")

    def test_every_style_is_design_relative(self):
        """All bundled styles declare an 800x480 design box; their sources carry
        no nonzero absolute dp outside hairline borders, so each style builds
        for any panel (incl. 1024x600) via expand_lcd_ui_style.
        """
        from lcd_ui_style import available_styles as ui_styles

        for sid in ui_styles():
            base = ROOT / "components" / "minihub_lcd" / "ui_styles" / sid
            manifest = json.loads((base / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest.get("design"), {"w": 800, "h": 480}, sid)
            standby = manifest.get("standby") or {}
            panel = standby.get("panel") or {}
            for key in ("x", "y", "w", "h"):
                value = panel.get(key)
                # 0 offsets stay int; everything else carries a design unit.
                self.assertTrue(value == 0 or isinstance(value, str),
                                f"{sid}: standby.panel.{key}")
            for path in sorted(base.rglob("*.json")):
                rel = path.relative_to(base).as_posix()
                if rel in ("ui_contract.json", "release_notes.txt", "root.json",
                           "flows/main.json", "constants/theme.json"):
                    continue
                data = json.loads(path.read_text(encoding="utf-8"))
                bad: list[str] = []

                def walk(node, key):
                    if isinstance(node, dict):
                        for k, v in node.items():
                            walk(v, k)
                    elif isinstance(node, list):
                        for v in node:
                            walk(v, key)
                    elif isinstance(node, str):
                        s = node.strip()
                        if not s.endswith("dp") or not s[:-2].lstrip("-").isdigit():
                            return
                        if s == "0dp":
                            return
                        if key == "borderWidth":
                            return
                        bad.append(f"{rel}:{key}={s}")

                walk(data, "")
                self.assertEqual(bad, [], f"{sid}: absolute dp left in sources")


CI_FILE = ROOT / ".gitlab-ci.yml"


class LcdCiWiringTest(unittest.TestCase):
    def test_ci_builds_the_lcd_variant(self):
        ci = yaml.safe_load(CI_FILE.read_text(encoding="utf-8"))
        job = ci.get("build:app_lcd")
        self.assertIsInstance(job, dict, "no build:app_lcd job")
        script = "\n".join(job["script"])
        self.assertIn("MINIHUB_APP: minihub_lcd", yaml.safe_dump(job.get("variables") or {}))
        self.assertNotIn("apply_sdkconfig_variant.sh", script)
        self.assertIn("build_firmware.py", script)
        self.assertIn("build", script)
        self.assertEqual(job["stage"], "build")
        self.assertIn(".lcd_board_matrix", job.get("extends") or [])

    def test_ci_builds_both_lcd_boards_via_matrix(self):
        ci = yaml.safe_load(CI_FILE.read_text(encoding="utf-8"))
        matrix = (ci.get(".lcd_board_matrix") or {}).get("parallel", {}).get("matrix") or []
        boards = [b for row in matrix for b in (row.get("MINIHUB_BOARD") or [])]
        self.assertEqual(boards, ["esp32_s31_korvo1", "zx7d00ce30s_102460"])
        self.assertNotIn("build:app_lcd_zx7", ci)
        self.assertNotIn("release:app_lcd_zx7_release", ci)
        for name in ("build:app_lcd", "release:app_lcd_release"):
            job = ci.get(name)
            self.assertIsInstance(job, dict, f"no {name} job")
            self.assertIn(".lcd_board_matrix", job.get("extends") or [])
            self.assertNotIn("MINIHUB_BOARD", job.get("variables") or {})
            script = "\n".join(job["script"])
            self.assertIn("build_firmware.py", script)
            self.assertNotIn("apply_sdkconfig_variant.sh", script)
        release = ci["release:app_lcd_release"]
        self.assertEqual(release["stage"], "release")
        self.assertIn("--release", "\n".join(release["script"]))

    def test_ci_runs_the_lcd_contract_checks(self):
        ci = yaml.safe_load(CI_FILE.read_text(encoding="utf-8"))
        job = ci.get("check:lcd_contract")
        self.assertIsInstance(job, dict, "no check:lcd_contract job")
        script = "\n".join(job["script"])
        self.assertIn("tools/test_lcd_recipe.py", script)
        self.assertIn("tools/test_lcd_ui_contract.py", script)
        self.assertIn("tools/test_lcd_performance.py", script)
        self.assertIn("tools/check_lcd_ui_capabilities.py --all", script)
        self.assertEqual(job["stage"], "pre_check")


LCD_PARTITIONS = ROOT / "application" / APP_LCD / "partitions.csv"


class LcdPartitionTest(unittest.TestCase):
    """application/minihub_lcd/partitions.csv: vibe_mode factory + large ota_0."""

    @staticmethod
    def rows():
        out = []
        for raw in LCD_PARTITIONS.read_text(encoding="utf-8").splitlines():
            line = raw.strip()
            if line and not line.startswith("#"):
                out.append([c.strip() for c in line.split(",")])
        return out

    def test_lcd_recipe_keeps_the_product_table(self):
        self.assertEqual(
            composed("lcd").get("CONFIG_PARTITION_TABLE_CUSTOM_FILENAME"),
            '"partitions.csv"')
        self.assertEqual(
            composed("esp32_s31_function_coreboard_1").get("CONFIG_PARTITION_TABLE_CUSTOM_FILENAME"),
            '"partitions.csv"')

    def test_ota_slots_fit_the_image_and_the_layout_has_no_overlap(self):
        cursor = 0
        slots = []
        for name, _type, _sub, offset, size, *_ in self.rows():
            start = int(offset, 16) if offset else cursor
            length = int(size, 16)
            self.assertGreaterEqual(start, cursor, f"{name} overlaps the previous partition")
            cursor = start + length
            if _type == "app":
                slots.append(length)
        # vibe_mode (factory, 1 MiB) + ota_0 (~9.375 MiB); flash ends at 16 MiB.
        self.assertEqual(slots, [0x100000, 0x960000])
        self.assertEqual(cursor, 0x1000000)


IMPORT_CMAKE = ROOT / "cmake" / "minihub_bundle" / "minihub_import.cmake"


class MosquittoSysconfCompatTest(unittest.TestCase):
    """The LCD stack pulls libstdc++ <filesystem>, exposing a duplicate sysconf()."""

    def test_shim_renames_only_mosquitto_private_symbol(self):
        src = IMPORT_CMAKE.read_text(encoding="utf-8")
        self.assertIn("if(CONFIG_MINIHUB_MQTT_BROKER)", src)
        self.assertIn(
            'target_compile_definitions(${_mosq_lib} PRIVATE "sysconf=mosq_sysconf")', src)
        self.assertIn("idf_build_get_property(_minihub_build_components BUILD_COMPONENTS)", src)

    def test_shim_runs_after_project(self):
        """BUILD_COMPONENTS / CONFIG_* do not exist before project()."""
        src = IMPORT_CMAKE.read_text(encoding="utf-8")
        self.assertIn("cmake_language(DEFER DIRECTORY", src)
        self.assertIn("minihub_after_project", src)


LCD = ROOT / "components" / "minihub_lcd"


class FallbackCadenceTest(unittest.TestCase):
    def test_fallback_period_is_one_symbol_one_value(self):
        sys.path.insert(0, str(ROOT / "tools"))
        self.assertEqual(composed("lcd").get("CONFIG_MINIHUB_LCD_UI_REFRESH_MS"), "30000")

    def test_kconfig_help_says_what_the_number_is_now(self):
        src = (LCD / "Kconfig.minihub").read_text(encoding="utf-8")
        self.assertIn("default 30000", src)
        self.assertIn("fallback", src.lower())
        self.assertNotIn('int "LCD UI data refresh interval (ms)"', src)


STORE = ROOT / "components" / "minihub_store"
STORE_C = STORE / "minihub_store.c"
STORE_KCONFIG = STORE / "Kconfig.minihub"


class StorageQuotaTest(unittest.TestCase):
    def test_quota_symbol_exists_once(self):
        # Lives under Store, not LCD — Host and LCD share the same install gate.
        kconfig = STORE_KCONFIG.read_text(encoding="utf-8")
        self.assertIn("config MINIHUB_STORAGE_MIN_FREE_BYTES", kconfig)
        self.assertEqual(1, kconfig.count("config MINIHUB_STORAGE_MIN_FREE_BYTES"))
        self.assertNotIn(
            "config MINIHUB_STORAGE_MIN_FREE_BYTES",
            (LCD / "Kconfig.minihub").read_text(encoding="utf-8"))

    def test_quota_value_is_in_the_recipe(self):
        self.assertEqual(
            composed("lcd").get("CONFIG_MINIHUB_STORAGE_MIN_FREE_BYTES"), "262144")

    def test_gate_sits_on_the_single_install_funnel(self):
        # Literal line fixed by the Wave B cross-lane contract (S writes it once).
        src = STORE_C.read_text(encoding="utf-8")
        self.assertIn("esp_err_t err = store_check_free_space(kind, id);", src)
        self.assertEqual(1, src.count("store_check_free_space(") - 1,
                         "the quota check belongs in store_install_from_catalog only")

    def test_gate_uses_the_partition_label_api(self):
        src = STORE_C.read_text(encoding="utf-8")
        self.assertIn('minihub_store_partition_usage("storage"', src)
        self.assertIn("esp_littlefs_info(label,", src)
        self.assertNotIn("esp_vfs_littlefs_info", src)


class FeatureSymbolMergeTest(unittest.TestCase):
    def test_product_symbol_overrides_shared_and_keeps_shared_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            shared = root / "configs/sdkconfig/feature"
            app = root / "application/demo/configs/sdkconfig/feature"
            shared.mkdir(parents=True)
            app.mkdir(parents=True)
            (shared / "wifi_sta.defaults").write_text(
                "CONFIG_A=1\nCONFIG_B=shared\n", encoding="utf-8"
            )
            (app / "wifi_sta.defaults").write_text("CONFIG_B=app\n", encoding="utf-8")
            self.assertEqual(
                feature_layers(root, "demo", "wifi_sta"),
                [
                    "configs/sdkconfig/feature/wifi_sta.defaults",
                    "application/demo/configs/sdkconfig/feature/wifi_sta.defaults",
                ],
            )
            table: dict[str, str] = {}
            for rel in expand_features(root, "demo", ["wifi_sta"]):
                for raw in (root / rel).read_text(encoding="utf-8").splitlines():
                    key, val = raw.split("=", 1)
                    table[key] = val
            self.assertEqual(table["CONFIG_A"], "1")
            self.assertEqual(table["CONFIG_B"], "app")


class BoardOverrideTest(unittest.TestCase):
    """MINIHUB_BOARD selects a board for one build without editing manifest.yml."""

    def test_env_board_override_selects_board_without_touching_manifest(self):
        path = ROOT / "application" / APP_LCD / "manifest.yml"
        before = path.read_text(encoding="utf-8")
        with patch.dict(os.environ, {"MINIHUB_BOARD": "esp32_s31_korvo1"}):
            feats, board = app_feature_list(ROOT, APP_LCD)
        self.assertEqual(board, "esp32_s31_korvo1")
        self.assertIn("lcd_esp32_s31_korvo1", feats)
        self.assertNotIn("lcd_zx7d00ce30s_102460", feats)
        with patch.dict(os.environ, {"MINIHUB_BOARD": ZX7_BOARD}):
            feats, board = app_feature_list(ROOT, APP_LCD)
        self.assertEqual(board, ZX7_BOARD)
        self.assertIn("lcd_zx7d00ce30s_102460", feats)
        self.assertNotIn("lcd_esp32_s31_korvo1", feats)
        self.assertEqual(path.read_text(encoding="utf-8"), before)

    def test_override_drives_sdkconfig_defaults_end_to_end(self):
        with patch.dict(os.environ, {"MINIHUB_BOARD": "esp32_s31_korvo1"}), \
                patch.multiple(
                    firmware,
                    APP_NAME=APP_LCD,
                    write_minihub_board_defaults=lambda *a: "cmake/generated/minihub_board.defaults",
                ), \
                patch.object(firmware, "_sdkconfig_path_for_app", side_effect=str):
            defaults = firmware.sdkconfig_defaults([])
        self.assertIn("lcd_esp32_s31_korvo1.defaults", defaults)
        self.assertNotIn("lcd_zx7d00ce30s_102460.defaults", defaults)

    def test_stale_board_sdkconfig_is_dropped_on_switch(self):
        with tempfile.TemporaryDirectory() as td:
            app_dir = Path(td)
            sdkconfig = app_dir / "sdkconfig"
            sdkconfig.write_text(
                'CONFIG_MINIHUB_BOARD="zx7d00ce30s_102460"\n', encoding="utf-8")
            with patch.dict(os.environ, {"MINIHUB_BOARD": "esp32_s31_korvo1"}), \
                    patch.multiple(firmware, APP_NAME=APP_LCD, APP_DIR=app_dir):
                firmware.drop_stale_board_sdkconfig()
            self.assertFalse(sdkconfig.exists())

            sdkconfig.write_text(
                'CONFIG_MINIHUB_BOARD="esp32_s31_korvo1"\n', encoding="utf-8")
            with patch.dict(os.environ, {"MINIHUB_BOARD": "esp32_s31_korvo1"}), \
                    patch.multiple(firmware, APP_NAME=APP_LCD, APP_DIR=app_dir):
                firmware.drop_stale_board_sdkconfig()
            self.assertTrue(sdkconfig.exists())


class BoardIdTest(unittest.TestCase):
    """CONFIG_MINIHUB_BOARD is the manifest.yml `board:` name itself (no mapping table)."""

    def test_board_id_is_the_board_name(self):
        self.assertEqual(
            minihub_board_id(ROOT, "esp32_s31_korvo1"), "esp32_s31_korvo1")
        self.assertEqual(
            minihub_board_id(ROOT, "zx7d00ce30s_102460"), "zx7d00ce30s_102460")
        self.assertEqual(
            minihub_board_id(ROOT, "esp32_s31_function_coreboard_1"),
            "esp32_s31_function_coreboard_1")
        self.assertFalse((ROOT / "configs/sdkconfig/board_ids.yml").exists())
        for frag in (ROOT / "application").glob("*/configs/sdkconfig/**/*.defaults"):
            self.assertNotIn(
                "CONFIG_MINIHUB_BOARD=", frag.read_text(encoding="utf-8"),
                f"{frag} must not hardcode CONFIG_MINIHUB_BOARD")

    def test_generated_board_defaults_written_from_board(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            rel = write_minihub_board_defaults(root, "zx7d00ce30s_102460")
            self.assertEqual(rel, "cmake/generated/minihub_board.defaults")
            self.assertIn(
                'CONFIG_MINIHUB_BOARD="zx7d00ce30s_102460"',
                (root / rel).read_text(encoding="utf-8"))
        src = (ROOT / "tools" / "build_firmware.py").read_text(encoding="utf-8")
        self.assertIn("paths.append(write_minihub_board_defaults(ROOT, board))", src)


class VariantSwitchScriptTest(unittest.TestCase):
    """apply_sdkconfig_variant.sh --list derives board facts from recipes,
    and switching drops the saved sdkconfig so Kconfig cannot keep stale choices.
    """

    SCRIPT = ROOT / "tools" / "apply_sdkconfig_variant.sh"

    def _list(self, *, all_products: bool = False) -> str:
        env = dict(os.environ)
        if all_products:
            env.pop("MINIHUB_APP", None)
        else:
            env["MINIHUB_APP"] = APP_LCD
        out = subprocess.run(
            [str(self.SCRIPT), "--list"], env=env,
            check=True, capture_output=True, text=True,
        )
        return out.stdout

    def test_list_walks_every_product_by_default(self):
        out = self._list(all_products=True)
        self.assertIn("Product: minihub (MINIHUB_APP)", out)
        self.assertIn("Product: minihub_lcd (MINIHUB_APP)", out)
        self.assertIn("* esp32_s31_function_coreboard_1", out)
        self.assertIn("* zx7d00ce30s_102460", out)

    def test_list_shows_board_facts_from_recipes(self):
        out = self._list()
        self.assertIn("esp32_s31_korvo1", out)
        self.assertIn("800x480", out)
        self.assertIn("gt1151", out)
        self.assertIn("halo", out)
        self.assertIn("zx7d00ce30s_102460", out)
        self.assertIn("1024x600", out)
        self.assertIn("gt911", out)
        self.assertIn("LEDC GPIO6", out)
        self.assertIn("obsidian (1024x600)", out)

    def test_list_ignores_minihub_app_for_all_products(self):
        out = self._list()
        self.assertIn("Product: minihub (MINIHUB_APP)", out)
        self.assertIn("Product: minihub_lcd (MINIHUB_APP)", out)

    def test_list_colors_product_orange_and_board_purple(self):
        env = dict(os.environ, FORCE_COLOR="1")
        env.pop("MINIHUB_APP", None)
        out = subprocess.run(
            [str(self.SCRIPT), "--list"], env=env,
            check=True, capture_output=True, text=True,
        ).stdout
        self.assertIn("\033[38;5;208mminihub\033[0m", out)
        self.assertIn("\033[38;5;135mesp32_s31_korvo1\033[0m", out)
        self.assertIn("\033[38;5;33m*\033[0m", out)
        self.assertNotIn("active variant:", out)
        plain = self._list(all_products=True)
        self.assertNotIn("\033[", plain)
        env["NO_COLOR"] = "1"
        out = subprocess.run(
            [str(self.SCRIPT), "--list"], env=env,
            check=True, capture_output=True, text=True,
        ).stdout
        self.assertNotIn("\033[", out)

    def test_switch_clears_stale_sdkconfig(self):
        script = self.SCRIPT.read_text(encoding="utf-8")
        self.assertIn('rm -f "$SDKCONFIG"', script)
        self.assertIn("--restore)\n    TARGET=\"$DEFAULT_VARIANT\"", script)
        self.assertIn('DST="$APP_DIR/manifest.yml"', script)
        self.assertIn("apply_variant_overlay.py", script)
        self.assertNotIn("app.yml", script)

    def test_overlay_preserves_manifest_keys_and_comments(self):
        from apply_variant_overlay import apply_overlay

        with tempfile.TemporaryDirectory() as td:
            variant = Path(td) / "1024x600.yml"
            manifest = Path(td) / "manifest.yml"
            variant.write_text(
                "board: zx7d00ce30s_102460\nfeatures:\n- common\n- lcd\n- lcd_zx7d00ce30s_102460\n",
                encoding="utf-8",
            )
            original = (
                "# product header comment\n"
                "extends: _host_base\n"
                "store_preinstall: []\n"
                "partition_table: partitions.csv\n"
                "board: esp32_s31_korvo1\n"
                "features:\n"
                "- common\n"
                "- lcd\n"
                "- lcd_korvo1\n"
                "components:\n"
                "  require:\n"
                "  - minihub_lcd\n"
            )
            manifest.write_text(original, encoding="utf-8")
            apply_overlay(variant, manifest)
            got = manifest.read_text(encoding="utf-8")
            self.assertEqual(got, original.replace("board: esp32_s31_korvo1",
                                                   "board: zx7d00ce30s_102460")
                                          .replace("- lcd_korvo1", "- lcd_zx7d00ce30s_102460"))
            self.assertEqual(
                yaml.safe_load(got)["components"],
                {"require": ["minihub_lcd"]},
            )

    def test_active_variant_matches_effective_recipe(self):
        script = self.SCRIPT.read_text(encoding="utf-8")
        self.assertIn("active_recipe = yaml.safe_load", script)
        self.assertIn('recipe.get("board") == board and recipe.get("features") == features', script)

    def test_unknown_variant_lists_available(self):
        env = dict(os.environ, MINIHUB_APP=APP_LCD)
        out = subprocess.run(
            [str(self.SCRIPT), "no_such_board"], env=env,
            capture_output=True, text=True,
        )
        self.assertEqual(2, out.returncode)
        self.assertIn("unknown variant 'no_such_board'", out.stderr)
        self.assertIn("zx7d00ce30s_102460", out.stderr)
        self.assertIn("Product: minihub_lcd (MINIHUB_APP)", out.stderr)
        self.assertNotIn("Product: minihub (MINIHUB_APP)", out.stderr)


if __name__ == "__main__":
    unittest.main()
