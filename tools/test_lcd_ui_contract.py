#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""LCD JSON UI <-> ui_contract.json, both directions.

The C++ side used to hard-code ~40 absolute view paths and ~20 action names, and
the only check was one ESP_LOGW at runtime. This suite is the compile-time half:
a name the firmware reads must exist in the JSON the OEM edits, and a JSON file
that drops it must fail the build.
"""

from __future__ import annotations

import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from test_lcd_recipe import composed, STORE_C  # noqa: E402  (one source of symbols)
from lcd_ui_style import available_styles, resolve  # noqa: E402

LCD = ROOT / "components" / "minihub_lcd"
LCD_H = LCD / "include" / "minihub_lcd.h"
LCD_C = LCD / "minihub_lcd.c"
LCD_APP_CPP = LCD / "minihub_lcd_app.cpp"
LCD_OTA_C = ROOT / "components" / "minihub_ota" / "minihub_ota.c"
STYLE_DIR, SHARED_DIR, STYLE_MANIFEST = resolve()
STYLE_ID = STYLE_MANIFEST["id"]
CONTRACT = STYLE_DIR / "ui_contract.json"
UI = STYLE_DIR
SHARED = SHARED_DIR
GEN = ROOT / "tools" / "gen_lcd_ui_contract.py"


def load_contract() -> dict:
    return json.loads(CONTRACT.read_text(encoding="utf-8"))


def contract_root_assets() -> list[str]:
    return json.loads((UI / "root.json").read_text(encoding="utf-8"))["assets"]


def asset_path(entry: str) -> Path:
    """Resolve a root.json asset from the style layer, falling back to shared."""
    path = UI / entry
    return path if path.is_file() else SHARED / entry


def ui_assets() -> list[dict]:
    out = []
    for entry in contract_root_assets():
        path = asset_path(entry)
        assert path.is_file(), f"root.json lists {entry} but it is missing in {UI} or {SHARED}"
        out.append(json.loads(path.read_text(encoding="utf-8")))
    return out


def collect_actions(node, actions: set[str]) -> None:
    """Collect event action names without adding any absolute node path.

    Template node ids are relative (icon/name/type/...) and must never leak
    into the concrete screen path set; only their action names are real.
    """
    if isinstance(node, dict):
        ev = node.get("events")
        if isinstance(ev, list):
            for e in ev:
                if isinstance(e, dict) and isinstance(e.get("action"), str):
                    actions.add(e["action"])
        for child in (node.get("children") or []):
            collect_actions(child, actions)
    elif isinstance(node, list):
        for item in node:
            collect_actions(item, actions)


def template_children(template_id: str) -> set[str]:
    """Ids declared inside one viewTemplate asset (relative ids, not paths)."""
    ids: set[str] = set()

    def walk(node):
        if isinstance(node, dict):
            ident = node.get("id")
            if isinstance(ident, str):
                ids.add(ident)
            for child in (node.get("children") or []):
                walk(child)
        elif isinstance(node, list):
            for item in node:
                walk(item)

    for asset in ui_assets():
        if isinstance(asset, dict) and asset.get("type") == "viewTemplate" \
                and asset.get("id") == template_id:
            walk(asset.get("node") or {})
    return ids


def view_paths() -> tuple[set[str], set[str], set[str]]:
    """(concrete screen paths, template ids, action names) as the JSON offers them."""
    paths: set[str] = set()
    templates: set[str] = set()
    actions: set[str] = set()

    def walk(node, prefix):
        if isinstance(node, dict):
            ident = node.get("id")
            here = f"{prefix}/{ident}" if ident and prefix else prefix
            if ident and prefix:
                paths.add(here)
            ev = node.get("events")
            if isinstance(ev, list):
                for e in ev:
                    if isinstance(e, dict) and isinstance(e.get("action"), str):
                        actions.add(e["action"])
            for child in (node.get("children") or []):
                walk(child, here if (ident and prefix) else prefix)
        elif isinstance(node, list):
            for item in node:
                walk(item, prefix)

    for asset in ui_assets():
        if isinstance(asset, dict) and asset.get("type") == "screenFlow":
            for tr in (asset.get("transitions") or []):
                if isinstance(tr, dict) and isinstance(tr.get("action"), str):
                    actions.add(tr["action"])
        if isinstance(asset, dict) and asset.get("type") == "viewTemplate":
            templates.add(asset["id"])
            # Only the shared action is real; template node ids stay relative.
            collect_actions(asset.get("node") or {}, actions)
        if isinstance(asset, dict) and asset.get("type") == "viewScreen":
            screen_id = asset.get("id")
            if isinstance(screen_id, str) and screen_id:
                # Screen root itself (e.g. transient /standby) is a valid view path.
                paths.add(f"/{screen_id}")
                collect_actions(asset, actions)
            walk({"children": asset.get("children") or []}, f"/{asset['id']}")
    return paths, templates, actions


def product(lists):
    if not lists:
        yield ()
        return
    head, *rest = lists
    for value in head:
        for tail in product(rest):
            yield (value, *tail)


def re_sub(fmt: str, args: list[str], table: dict) -> str:
    """Substitute each %d/%s by the ORIGINAL args position.

    A key repeated in args reuses the SAME value (no cartesian expansion); the
    cartesian product is only over distinct keys, per the contract rule.
    """
    result = ""
    i = 0
    idx = 0
    while i < len(fmt):
        if fmt[i] == "%" and i + 1 < len(fmt):
            result += str(table[args[idx]])
            idx += 1
            i += 2
        else:
            result += fmt[i]
            i += 1
    return result


def expand(fmt: str, args: list[str], contract: dict) -> list[str]:
    counts = contract["counts"]
    enums = contract["enums"]

    def candidates(key: str) -> list:
        if key in counts:
            return list(range(counts[key]))
        return list(enums[key])

    keys = list(dict.fromkeys(args))  # dedup: repeated keys reuse one value
    out = []
    for combo in product([candidates(k) for k in keys]):
        table = dict(zip(keys, combo))
        out.append(re_sub(fmt, args, table))
    return out


class ContractStructureTest(unittest.TestCase):
    def test_schema_and_root_version(self):
        c = load_contract()
        self.assertEqual(c["schema"], "minihub.lcd.ui_contract/1")
        root = json.loads((UI / "root.json").read_text(encoding="utf-8"))
        self.assertEqual(root["version"], c["root_version"])

    def test_flow_and_screens_agree(self):
        c = load_contract()
        flows = [a for a in ui_assets() if a.get("type") == "screenFlow"]
        self.assertEqual(len(flows), 1)
        self.assertEqual(flows[0]["id"], c["flow_id"])
        self.assertEqual(sorted(flows[0]["screens"]), sorted(c["enums"]["screens"]))

    def test_generator_output_is_current(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "ui_contract.gen.h"
            subprocess.run(
                [sys.executable, str(GEN), "--contract", str(CONTRACT),
                 "--style", STYLE_ID, "--out", str(out)],
                check=True, cwd=str(ROOT), capture_output=True, text=True,
            )
            text = out.read_text(encoding="utf-8")
        c = load_contract()
        self.assertIn(
            f'#define LCD_COUNT_OVERVIEW_TILES {c["counts"]["overview_tiles"]}', text)
        self.assertNotIn("LCD_COUNT_DEVICE_SLOTS", text)
        for key, val in c["views"].items():
            self.assertIn(f'#define LCD_VIEW_{key} "{val}"', text)

    def test_firmware_macros_all_resolve(self):
        """The opposite direction of every other check in this suite.

        Firmware is built against the **union** of PACK ∪ CONTRACT styles, so
        this check merges every shipped style's contract (not only the one
        under test) before comparing to LCD_* macros in minihub_lcd_app.cpp.
        """
        # Put STYLE_ID first so baked paths match the style under test; other
        # styles only contribute missing keys (first-wins merge).
        others = [s for s in available_styles() if s != STYLE_ID]
        styles_csv = ",".join([STYLE_ID] + others)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "ui_contract.gen.h"
            subprocess.run(
                [sys.executable, str(GEN), "--styles", styles_csv, "--out", str(out)],
                check=True, cwd=str(ROOT), capture_output=True, text=True,
            )
            defined = set(re.findall(r"#define\s+(LCD_[A-Z0-9_]+)",
                                     out.read_text(encoding="utf-8")))
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        used = set(re.findall(r"\bLCD_(?:VIEW|ACTION|ENUM|COUNT|TEMPLATE)[A-Z0-9_]*", src))
        self.assertEqual([], sorted(used - defined),
                         "union ui_contract does not declare everything the firmware reads")

    def test_binding_keys_match_what_the_json_declares(self):
        """A binding the C++ writes but no node declares is applied nowhere: the
        runtime only logs "no binding declaration matched key". Keep the
        contract's list and the JSON's declarations the same set."""
        declared = set()
        for entry in contract_root_assets():
            asset = json.loads(asset_path(entry).read_text(encoding="utf-8"))

            def walk(node):
                if isinstance(node, dict):
                    for value in (node.get("bindings") or {}).values():
                        if isinstance(value, str):
                            declared.add(value)
                    for child in (node.get("children") or []):
                        walk(child)
                    if isinstance(node.get("node"), dict):
                        walk(node["node"])
                elif isinstance(node, list):
                    for item in node:
                        walk(item)

            walk(asset)
        listed = set(load_contract()["binding_keys"])
        self.assertEqual(declared, listed,
                         f"undeclared in contract: {sorted(declared - listed)}; "
                         f"stale in contract: {sorted(listed - declared)}")


class ContractCoverageTest(unittest.TestCase):
    def test_every_declared_view_exists(self):
        paths, _, _ = view_paths()
        c = load_contract()
        for key, path in c["views"].items():
            self.assertIn(path, paths, f"view {key} is not in the JSON UI")

    def test_no_duplicate_view_paths(self):
        c = load_contract()
        by_path = {}
        for key, path in c["views"].items():
            by_path.setdefault(path, []).append(key)
        dups = {p: ks for p, ks in by_path.items() if len(ks) > 1}
        self.assertEqual({}, dups, f"multiple views alias the same widget: {dups}")

    def test_every_expanded_pattern_exists(self):
        paths, _, _ = view_paths()
        c = load_contract()
        for key, spec in c["view_patterns"].items():
            for made in expand(spec["format"], spec["args"], c):
                self.assertIn(made, paths, f"pattern {key} expands to a missing view: {made}")

    def test_every_expanded_action_exists(self):
        _, _, actions = view_paths()
        c = load_contract()
        for key, name in c["actions"].items():
            self.assertIn(name, actions, f"action {key} is never offered by the UI")
        for key, spec in c["action_patterns"].items():
            for made in expand(spec["format"], spec["args"], c):
                self.assertIn(made, actions, f"action pattern {key}: {made} missing")

    def test_counts_match_the_json_not_the_other_way_round(self):
        """Device cards are dynamic: one template plus runtime create_view()
        per filtered device, with no slot-count ceiling in the contract."""
        c = load_contract()
        spec = c["templates"]["DEVICE_CARD"]
        self.assertNotIn("count_key", spec)
        self.assertNotIn("device_slots", c["counts"])
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "ui_contract.gen.h"
            subprocess.run(
                [sys.executable, str(GEN), "--contract", str(CONTRACT),
                 "--style", STYLE_ID, "--out", str(out)],
                check=True, cwd=str(ROOT), capture_output=True, text=True,
            )
            text = out.read_text(encoding="utf-8")
        self.assertNotIn("LCD_COUNT_DEVICE_SLOTS", text)
        self.assertNotIn("LCD_TEMPLATE_DEVICE_CARD_COUNT", text)
        ids = template_children(spec["template_id"])
        self.assertTrue(set(spec["children"]).issubset(ids),
                        f"template is missing children: {set(spec['children']) - ids}")


CPP_FILES = [LCD / "minihub_lcd_app.cpp", LCD / "minihub_lcd_module_auth.cpp"]


class NoBareLiteralsTest(unittest.TestCase):
    def test_app_includes_the_generated_header(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        self.assertIn('#include "ui_contract.gen.h"', src)

    def test_no_bare_view_paths_left_in_cpp(self):
        for f in CPP_FILES:
            src = f.read_text(encoding="utf-8")
            offenders = [
                line.strip() for line in src.splitlines()
                if ('"/overview' in line or '"/store' in line or '"/map/' in line)
                and "LCD_VIEW" not in line
            ]
            self.assertEqual([], offenders, f"{f.name} still hard-codes view paths")

    def test_no_bare_action_names_left_in_cpp(self):
        for f in CPP_FILES:
            src = f.read_text(encoding="utf-8")
            offenders = [
                line.strip() for line in src.splitlines()
                if ('"nav_' in line or '"filter_' in line or '"auth_' in line
                    or '"user_tap' in line or '"device_tap' in line)
                and "LCD_ACTION" not in line
                and "LCD_STR" not in line
                # Manifest chrome keys (nav_button_w / nav_font_px), not actions.
                and "read_chrome_" not in line
            ]
            self.assertEqual([], offenders, f"{f.name} still hard-codes action names")

    def test_slot_count_comes_from_the_contract(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        # Device lists are dynamic (vector cache grown to the filtered count);
        # no compile-time slot ceiling may come back.
        self.assertIn("std::vector<OverviewCardCache> s_card_cache;", src)
        self.assertNotIn("LCD_COUNT_DEVICE_SLOTS", src)
        self.assertNotIn("kFormMaxDevices", src)
        self.assertNotIn("UI_COUNT(device_slots)", src)


class FilterChipTemplateTest(unittest.TestCase):
    def test_contract_declares_the_filter_chip_template(self):
        c = load_contract()
        spec = c["templates"]["FILTER_ADAPTER_CHIP"]
        self.assertEqual(spec["template_id"], "filter_chip")
        self.assertEqual(
            spec["parent"],
            "/overview/overview_main/overview_toolbar/filter_row")
        self.assertEqual(spec["children"], ["lbl"])
        self.assertEqual(spec["action"], "filter_adapter")
        self.assertEqual(c["actions"]["FILTER_ADAPTER"], "filter_adapter")
        self.assertEqual(c["enums"]["filters"], ["filter_all"])

    def test_overview_json_has_no_static_auth_matter_chips(self):
        paths, templates, actions = view_paths()
        self.assertIn("filter_chip", templates)
        self.assertIn("filter_adapter", actions)
        self.assertNotIn("filter_auth", actions)
        self.assertNotIn("filter_matter", actions)
        stale = [p for p in paths if p.endswith("/filter_auth") or p.endswith("/filter_matter")]
        self.assertEqual([], stale)

    def test_cpp_instantiates_adapter_chips(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        self.assertIn("LCD_TEMPLATE_FILTER_ADAPTER_CHIP_ID", src)
        self.assertIn("LCD_ACTION_FILTER_ADAPTER", src)
        self.assertIn("ensure_adapter_filter_chip", src)
        self.assertNotIn("UI_COUNT(adapter_filter_slots)", src)


class DeviceTemplateTest(unittest.TestCase):
    def test_contract_declares_the_device_card_template(self):
        c = load_contract()
        spec = c["templates"]["DEVICE_CARD"]
        self.assertEqual(spec["template_id"], "device_card")
        self.assertEqual(spec["parent"], "/overview/overview_main/device_list")
        self.assertEqual(
            spec["children"],
            ["icon", "name", "type", "meta", "val", "power_sw", "delete_btn"])
        self.assertNotIn("DEVICE_CARD", c["view_patterns"])

    def test_device_card_icon_opens_detail(self):
        for style in ("cobalt", "aurora", "halo", "obsidian"):
            p = resolve(style)[0] / "templates" / "device_card.json"
            data = json.loads(p.read_text(encoding="utf-8"))
            found = {}
            containers = {}

            def walk(node):
                if isinstance(node, dict):
                    nid = node.get("id")
                    if nid == "icon":
                        found[nid] = node
                    if nid in ("top", "power_row", "actions"):
                        containers[nid] = node
                    for child in node.get("children") or []:
                        walk(child)
                    if isinstance(node.get("node"), dict):
                        walk(node["node"])
                elif isinstance(node, list):
                    for child in node:
                        walk(child)

            walk(data)
            self.assertEqual(1, len(found), f"{style}: device_card needs one icon")
            icon = found["icon"]
            self.assertTrue(any(
                e.get("action") == "device_detail" for e in icon.get("events") or []),
                f"{style}: icon must trigger device_detail")
            self.assertTrue(
                (icon.get("commonProps") or {}).get("clickable") is True,
                f"{style}: icon must be clickable")
            for cid in ("top", "power_row", "actions"):
                self.assertIn(cid, containers, f"{style}: missing {cid}")
                self.assertIs(
                    (containers[cid].get("commonProps") or {}).get("clickable"), False,
                    f"{style}/{cid}: must pass clicks to the card")

    def test_device_tile_children_pass_clicks_to_parent(self):
        # The home device grid puts the detail action on the tile button.
        # Containers and images are clickable by default in Brookesia, so they
        # swallow taps and leave only the bare tile background able to open the
        # sheet. The map screen now builds scrollable device cards dynamically.
        for style in ("aurora", "halo", "obsidian"):
            p = resolve(style)[0] / "screens" / "overview.json"
            if not p.exists():
                continue
            data = json.loads(p.read_text(encoding="utf-8"))
            found = []

            def walk(node, in_device_grid=False):
                if isinstance(node, dict):
                    nid = node.get("id") or ""
                    inside = in_device_grid or nid == "device_grid"
                    if inside and re.fullmatch(r"tile_\d+_(?:lead|txt|ic)", nid):
                        found.append((nid, node))
                    for child in node.get("children") or []:
                        walk(child, inside)

            walk(data)
            self.assertTrue(found, f"{style}/overview.json: no device tiles")
            for nid, node in found:
                self.assertIs(
                    (node.get("commonProps") or {}).get("clickable"), False,
                    f"{style}/overview.json/{nid}: must pass clicks to the tile button")

        for style in ("aurora", "halo", "obsidian"):
            p = resolve(style)[0] / "screens" / "map.json"
            data = json.loads(p.read_text(encoding="utf-8"))
            nodes = {}

            def index_nodes(node):
                if isinstance(node, dict):
                    nid = node.get("id")
                    if nid:
                        nodes[nid] = node
                    for child in node.get("children") or []:
                        index_nodes(child)

            index_nodes(data)
            for container_id in ("device_grid", "plugin_section"):
                self.assertIn(container_id, nodes, f"{style}/map.json: missing {container_id}")
                self.assertIs(
                    (nodes[container_id].get("commonProps") or {}).get("scrollable"), True,
                    f"{style}/map.json/{container_id}: must be scrollable")
            self.assertEqual(
                nodes["device_grid"].get("children") or [], [],
                f"{style}/map.json/device_grid: dynamic grid must not keep static slots")

    def test_detail_title_click_starts_rename(self):
        c = load_contract()
        title = c["view_patterns"]["DEVICE_DETAIL_TITLE"]["format"]
        self.assertIn("device_detail_title", title)
        for style in ("cobalt", "aurora", "halo", "obsidian"):
            for screen in ("overview", "map"):
                p = resolve(style)[0] / "screens" / f"{screen}.json"
                if not p.exists():
                    continue
                data = json.loads(p.read_text(encoding="utf-8"))
                found = []

                def walk(node):
                    if isinstance(node, dict):
                        if node.get("id") == "device_detail_title":
                            found.append(node)
                        for child in node.get("children") or []:
                            walk(child)
                    elif isinstance(node, list):
                        for child in node:
                            walk(child)

                walk(data)
                if not found:
                    continue
                expected = "device_rename" if screen == "overview" else "map_device_rename"
                self.assertTrue(any(
                    any(e.get("action") == expected for e in n.get("events") or [])
                    for n in found), f"{style}/{screen}: detail title lacks {expected}")
                self.assertTrue(any(
                    (n.get("commonProps") or {}).get("clickable") is True
                    for n in found), f"{style}/{screen}: detail title must be clickable")

    def test_template_exists_and_has_no_indexed_slots(self):
        _, templates, actions = view_paths()
        self.assertIn("device_card", templates)
        paths, _, _ = view_paths()
        stale = [p for p in paths if "/device_list/dev_" in p]
        self.assertEqual([], stale, "overview.json still ships pre-instantiated dev_N cards")

    def test_one_action_covers_every_instance(self):
        _, _, actions = view_paths()
        c = load_contract()
        self.assertIn("device_tap", actions, "the template must offer one shared action")
        self.assertNotIn("device_tap_0", actions)
        self.assertEqual("device_tap", c["actions"]["DEVICE_TAP"])
        # A template may share one action across its instances: every instance
        # gets its own scope at runtime, so the loader sees one owner. Only
        # hand-written nodes need unique names, and those are declared as
        # action_patterns -- a template action must stay a plain action.
        patterns = c.get("action_patterns") or {}
        for key in ("DEVICE_TAP", "RULE_TOGGLE", "SCENE_INVOKE"):
            self.assertNotIn(key, patterns,
                             f"{key} is a template action; a pattern would give "
                             "every instance its own name for nothing")

    def test_cpp_instantiates_from_the_template(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        self.assertIn("LCD_TEMPLATE_DEVICE_CARD_ID", src)
        self.assertIn("->create_view(", src)
        self.assertIn("->destroy_view(", src)
        self.assertIn("ev.path", src)
        self.assertIn("LCD_ACTION_DEVICE_TAP", src)
        # No bare literal format string for device taps; C++ must use the
        # generated LCD_ACTION_PATTERN_* macros. Comments may mention the
        # legacy name (e.g. "prefer overview_device_tap_%d"), so only reject
        # an actual string literal passed to snprintf.
        self.assertNotIn('"device_tap_%d"', src)

    def test_instance_prefix_and_format_agree(self):
        spec = load_contract()["templates"]["DEVICE_CARD"]
        self.assertEqual("dev_", spec["instance_format"].split("%d")[0])
        self.assertEqual(spec["instance_prefix"], spec["instance_format"].split("%d")[0])

    def test_device_card_is_wide_enough_for_two_per_row(self):
        text = (UI / "templates" / "device_card.json").read_text(encoding="utf-8")
        want = ("410dp" if STYLE_MANIFEST["standby"]["panel"]["w"] == 1024
                else "320dp")
        self.assertIn(f'"width": "{want}"', text)

    def test_device_param_row_template_and_detail_modal(self):
        c = load_contract()
        spec = c["templates"]["DEVICE_PARAM_ROW"]
        self.assertEqual(spec["template_id"], "device_param_row")
        self.assertNotIn("count_key", spec)
        self.assertNotIn("param_slots", c["counts"])
        # Detail modal is hosted on overview or map; parent keeps %s for detail_host_screen().
        self.assertEqual(
            spec["parent"],
            "/%s/device_detail_modal/device_detail_card/device_detail_params")
        paths, templates, actions = view_paths()
        self.assertIn("device_param_row", templates)
        self.assertIn("/overview/device_detail_modal", paths)
        for name in ("device_detail_close", "device_detail_info", "device_param_toggle",
                     "device_param_slider", "device_param_dropdown", "device_param_button"):
            self.assertIn(name, actions)
        self.assertIn("/overview/device_detail_modal/device_detail_card/device_detail_info", paths)
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("LCD_TEMPLATE_DEVICE_PARAM_ROW_ID", src)
        self.assertIn("LCD_ACTION_DEVICE_DETAIL_CLOSE", src)
        self.assertIn("refresh_device_detail", src)
        self.assertIn("std::vector<DetailParamSlot> s_detail_params;", src)

    def test_template_image_refs_exist_in_image_sets(self):
        """Brookesia fails UI load if a template default `${image.id}` is missing."""
        ids: set[str] = set()
        for asset in ui_assets():
            if asset.get("type") != "imageSet":
                continue
            for img in asset.get("images") or []:
                if isinstance(img, dict) and isinstance(img.get("id"), str):
                    ids.add(img["id"])
        refs = set()
        for path in (UI / "templates").glob("*.json"):
            text = path.read_text(encoding="utf-8")
            refs.update(re.findall(r"\$\{image\.([A-Za-z0-9_-]+)\}", text))
        missing = sorted(refs - ids)
        self.assertEqual(
            [], missing,
            f"template image refs missing from imageSet assets: {missing}")


class RefreshWiringTest(unittest.TestCase):
    def test_lcd_subscribes_to_the_point_events(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        for event in ("point.updated", "point.registered", "point.unregistered"):
            self.assertIn(f'minihub_event_bus_subscribe("{event}"', src, event)

    def test_lcd_unsubscribes_on_teardown(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        for event in ("point.updated", "point.registered", "point.unregistered"):
            self.assertIn(f'minihub_event_bus_unsubscribe("{event}"', src, event)

    def test_events_are_coalesced_not_replayed_per_point(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        self.assertIn("constexpr int kRefreshCoalesceMs = 100;", src)

    def test_no_unconditional_full_poll_loop(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        self.assertNotIn("post_delayed([]() { refresh_task(); }, CONFIG_MINIHUB_LCD_UI_REFRESH_MS)", src)
        self.assertIn("s_events_live", src)

    def test_only_the_visible_screen_is_rebuilt(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        self.assertIn("void schedule_refresh()", src)
        self.assertLess(
            src.index("void schedule_refresh()"),
            src.index("void refresh_task()"),
            "schedule_refresh must exist before its first caller",
        )


class FontContractTest(unittest.TestCase):
    def test_builtin_han_sans_is_off_in_the_recipe(self):
        """FreeType-only CJK: built-in Han Sans subsets are not compiled in."""
        table = composed("lcd")
        self.assertNotEqual(table.get("CONFIG_LV_FONT_SOURCE_HAN_SANS_SC_14_CJK"), "y")
        self.assertNotEqual(table.get("CONFIG_LV_FONT_SOURCE_HAN_SANS_SC_16_CJK"), "y")

    def test_freetype_sc_font_is_required(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        # Shared layer (fonts/icons/i18n) stages to /data/ui/shared, not a flat
        # /data/ui tree; every consumer of the subset must use the shared path.
        font_header = (LCD / "lcd_font_stream.h").read_text(encoding="utf-8")
        self.assertIn('#define LCD_SC_FONT_PATH "/data/ui/shared/fonts/minihub_sc.otf"', font_header)
        self.assertIn("kScFontPath = LCD_SC_FONT_PATH;", src)
        self.assertIn("sc.primary_src = kScFontPath;", src)
        overlay = (LCD / "minihub_lcd_module_auth.cpp").read_text(encoding="utf-8")
        self.assertIn("SC_FONT_PATH = LCD_SC_FONT_PATH;", overlay,
                      "module-auth overlay stats a stale font path and falls back to "
                      "LV_FONT_DEFAULT, so its CJK labels render as tofu")
        self.assertIn('sc.id = "sc_14"', src)
        self.assertIn('set_default_font_for_language("zh", "sc_14")', src)
        self.assertNotIn('"cjk_16"', src)
        self.assertNotIn("lv_font_source_han_sans_sc_16_cjk", src)

    def test_zh_default_font_never_uses_latin_only(self):
        src = (LCD / "minihub_lcd_app.cpp").read_text(encoding="utf-8")
        block = src[src.index("void bind_ui_font_language("):]
        block = block[:block.index("\n}")]
        self.assertNotIn('set_default_font_for_language("zh", "latin_14")', block)
        self.assertIn('set_default_font_for_language("zh", "sc_14")', block)


class FreezeWindowTest(unittest.TestCase):
    def test_hook_pair_is_declared(self):
        h = LCD_H.read_text(encoding="utf-8")
        self.assertIn("void minihub_lcd_flash_write_begin(void);", h)
        self.assertIn("void minihub_lcd_flash_write_end(void);", h)

    def test_stub_exists_for_the_disabled_build(self):
        c = LCD_C.read_text(encoding="utf-8")
        self.assertIn("#if !CONFIG_MINIHUB_LCD_UI", c)
        self.assertIn("void minihub_lcd_flash_write_begin(void)", c)
        self.assertIn("void minihub_lcd_flash_write_end(void)", c)

    def test_store_freeze_hooks_are_balanced(self):
        src = STORE_C.read_text(encoding="utf-8")
        self.assertEqual(src.count("minihub_lcd_flash_write_begin("),
                         src.count("minihub_lcd_flash_write_end("),
                         "every opened freeze window must be closed")

    def test_install_funnel_freezes_the_panel(self):
        src = STORE_C.read_text(encoding="utf-8")
        self.assertTrue("minihub_lcd_flash_write_begin();\n    err = store_install_item(" in src,
                        "the install funnel must open the freeze window")

    def test_uninstall_freezes_across_all_its_early_returns(self):
        """uninstall also writes littlefs, and its body has 7+ early returns.
        A bare begin/end pair around that body would leak the window open, so
        the public entry must be a single-exit wrapper over a static helper."""
        src = STORE_C.read_text(encoding="utf-8")
        self.assertTrue("static esp_err_t store_uninstall_item(" in src,
                        "uninstall body must move behind a static helper")
        # rindex: the file also carries a !DYNAMIC_MODULES stub of this name.
        wrap = src[src.rindex("esp_err_t minihub_store_uninstall("):]
        wrap = wrap[:wrap.index("\n}")]
        self.assertTrue("minihub_lcd_flash_write_begin();" in wrap, "uninstall wrapper is missing " + "minihub_lcd_flash_write_begin();")
        self.assertTrue("store_uninstall_item(kind, id)" in wrap, "uninstall wrapper is missing " + "store_uninstall_item(kind, id)")
        self.assertTrue("minihub_lcd_flash_write_end();" in wrap, "uninstall wrapper is missing " + "minihub_lcd_flash_write_end();")
        self.assertEqual(1, wrap.count("return "),
                         "the wrapper needs one exit so the window always closes")

    def test_lcd_defers_refresh_while_a_write_is_in_flight(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("std::atomic<bool> s_flash_write{false};", src)
        self.assertIn("if (s_flash_write.load(std::memory_order_acquire))", src)

    def test_ota_window_is_observed_not_reimplemented(self):
        # Real symbol (plan :2385 wrote "miniota_is_busy()" by mistake).
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("minihub_ota_is_busy()", src)
        ota = LCD_OTA_C.read_text(encoding="utf-8")
        self.assertNotIn("minihub_lcd_flash_write_begin", ota,
                         "OTA already exposes is_busy(); do not add a second signal")


def screen_asset(screen_id: str) -> dict:
    for asset in ui_assets():
        if isinstance(asset, dict) and asset.get("type") == "viewScreen" \
                and asset.get("id") == screen_id:
            return asset
    raise AssertionError(f"no viewScreen asset named {screen_id}")


def find_node(node, ident: str):
    """First node with this id anywhere under node (dict or list)."""
    if isinstance(node, dict):
        if node.get("id") == ident:
            return node
        for child in (node.get("children") or []):
            hit = find_node(child, ident)
            if hit is not None:
                return hit
    elif isinstance(node, list):
        for item in node:
            hit = find_node(item, ident)
            if hit is not None:
                return hit
    return None


def node_actions(node) -> list[str]:
    return [e["action"] for e in (node.get("events") or [])
            if isinstance(e, dict) and isinstance(e.get("action"), str)]


class StoreActionsTest(unittest.TestCase):
    """Row tap -> choice sheet -> install/upgrade/reinstall, uninstall confirmed.

    Mirrors the Web console: a row tap opens the choice sheet and the row
    identity is read back from Event.path (the device_tap / rule_toggle
    precedent), and builtin items (managed == false) get no operations at all.

    The tap action itself is *not* shared: the loader gives one owner per
    action name and rejects the whole document when two hand-written nodes
    share one, so each of the twelve rows owns its own name and the firmware
    subscribes to all twelve.
    """

    ACTIONS = {
        "STORE_INSTALL": "store_install",
        "STORE_UPGRADE": "store_upgrade",
        "STORE_REINSTALL": "store_reinstall",
        "STORE_ENABLE": "store_enable",
        "STORE_UNINSTALL": "store_uninstall",
        "STORE_MODAL_CANCEL": "store_modal_cancel",
    }
    VIEWS = {
        "STORE_MODAL": "/store/store_modal",
        "STORE_MODAL_TITLE": "/store/store_modal/store_modal_card/store_modal_title",
        "STORE_MODAL_MSG": "/store/store_modal/store_modal_card/store_modal_msg",
        "STORE_MODAL_INSTALL": "/store/store_modal/store_modal_card/store_modal_btns/store_do_install",
        "STORE_MODAL_UPGRADE": "/store/store_modal/store_modal_card/store_modal_btns/store_do_upgrade",
        "STORE_MODAL_REINSTALL": "/store/store_modal/store_modal_card/store_modal_btns/store_do_reinstall",
        "STORE_MODAL_ENABLE": "/store/store_modal/store_modal_card/store_modal_btns/store_do_enable",
        "STORE_MODAL_UNINSTALL": "/store/store_modal/store_modal_card/store_modal_btns/store_do_uninstall",
    }

    def test_contract_declares_the_store_actions(self):
        actions = load_contract()["actions"]
        for key, name in self.ACTIONS.items():
            self.assertIn(key, actions, f"contract is missing action {key}")
            self.assertEqual(name, actions[key])

    def test_contract_declares_the_store_row_tap_pattern(self):
        c = load_contract()
        self.assertNotIn("STORE_ROW_TAP", c["actions"],
                         "the shared row action must not exist")
        self.assertNotIn("STORE_ROW_TAP", c["action_patterns"],
                         "store rows are created dynamically without static slot actions")

    def test_contract_declares_the_choice_sheet_views(self):
        views = load_contract()["views"]
        for key, path in self.VIEWS.items():
            self.assertIn(key, views, f"contract is missing view {key}")
            self.assertEqual(path, views[key])

    def test_every_store_row_owns_a_unique_tap_action(self):
        store = screen_asset("store")
        for sec_id in ("avail_section", "pack_section", "mod_section"):
            sec = find_node(store, sec_id)
            self.assertIsNotNone(sec, f"store.json has no {sec_id}")
            for ch in sec.get("children") or []:
                self.assertFalse(
                    re.fullmatch(r"(avail|pack|mod|upd)_row_\d+", ch.get("id") or ""),
                    f"{sec_id} must not keep static row {ch.get('id')}")
        avail = find_node(store, "avail_section")
        self.assertIs((avail.get("commonProps") or {}).get("scrollable"), True,
                      "avail_section must be scrollable")

    def test_choice_sheet_is_a_hidden_sibling_of_store_main(self):
        store = screen_asset("store")
        top_ids = [n.get("id") for n in (store.get("children") or [])
                   if isinstance(n, dict)]
        self.assertIn("store_modal", top_ids,
                      "the sheet must overlay store_main, not sit inside it")
        modal = find_node(store, "store_modal")
        self.assertTrue((modal.get("commonProps") or {}).get("hidden"),
                        "the sheet must start hidden")
        for ident, action in (("store_do_install", "store_install"),
                              ("store_do_upgrade", "store_upgrade"),
                              ("store_do_enable", "store_enable"),
                              ("store_do_reinstall", "store_reinstall"),
                              ("store_do_uninstall", "store_uninstall"),
                              ("store_modal_cancel", "store_modal_cancel")):
            node = find_node(modal, ident)
            self.assertIsNotNone(node, f"sheet has no button {ident}")
            self.assertEqual([action], node_actions(node))

    def test_cpp_reads_the_row_index_from_the_event_path(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("create_dynamic_store_row(", src,
                      "C++ must build scrollable store rows dynamically")
        self.assertNotIn("LCD_ACTION_STORE_ROW_TAP", src,
                         "the shared row action must not return")
        for macro in ("LCD_VIEW_STORE_MODAL", "LCD_VIEW_STORE_MODAL_TITLE",
                      "LCD_VIEW_STORE_MODAL_MSG", "LCD_VIEW_STORE_MODAL_INSTALL",
                      "LCD_VIEW_STORE_MODAL_UNINSTALL"):
            self.assertTrue(macro in src, f"C++ does not use {macro}")

    def test_cpp_calls_all_four_store_operations(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        for fn in ("minihub_store_install(", "minihub_store_upgrade(",
                   "minihub_store_reinstall(", "minihub_store_uninstall("):
            self.assertTrue(fn in src, f"C++ never calls {fn}")

    def test_store_work_runs_off_the_ui_worker(self):
        """minihub_store_* downloads and extracts; on the UI worker it freezes
        every other LCD caller, the same starvation the JS worker rules forbid."""
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertTrue("std::atomic<bool> s_store_busy{false};" in src, "C++ is missing std::atomic<bool> s_store_busy{false};")
        self.assertTrue("void store_op_task(void *arg)" in src, "C++ is missing void store_op_task(void *arg)")
        body = src[src.index("void store_op_task"):]
        body = body[:body.index("\n}")]
        self.assertIn("minihub_lcd_request_refresh();", body,
                      "the worker must ask for a refresh when the operation finishes")
        self.assertTrue("xTaskCreate(" in src, "the operation must be spawned, not run inline")

    def test_only_uninstall_is_confirmed(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertTrue("StoreUninstall" in src, "C++ is missing StoreUninstall")
        ok = src[src.index("void handle_confirm_ok()"):]
        ok = ok[:ok.index("\n}")]
        self.assertIn("StoreUninstall", ok, "confirm OK must dispatch the uninstall")
        for name in ("StoreInstall", "StoreUpgrade", "StoreReinstall"):
            self.assertNotIn(name, ok, f"{name} must run without a second confirmation")

    def test_store_skips_host_adapters_before_counting_plugin_rows(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        predicate = src[src.index("bool store_is_plugin("):src.index("void refresh_store_rows(")]
        self.assertIn('!cJSON_IsFalse(cJSON_GetObjectItem(item, "managed"))', predicate)
        rows = src[src.index("void refresh_store_rows("):src.index("cJSON *read_local_store_catalog()")]
        self.assertIn("!store_is_plugin(item)", rows[:rows.index("s_store_rows[section].push_back")])
        self.assertNotIn("adapter: ", rows)
        for field in ('"config_only"', '"upgrade_available"', '"binary_stale"'):
            self.assertIn(field, rows)
        for fn in ("store_merge_disk_installed", "refresh_store_available"):
            body = src[src.index(f"void {fn}("):]
            self.assertIn("!store_is_plugin(item)", body[:body.index("\n}")])

    def test_config_displays_runtime_adapters_outside_the_switches(self):
        c = load_contract()
        self.assertIn("/sys_card_adapters/", c["views"].get("SYSTEM_ADAPTERS_RUNTIME", ""))
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("LCD_VIEW_SYSTEM_ADAPTERS_RUNTIME", src)

    def test_uninstall_reloads_the_hub(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertTrue("minihub_hub_reload_async()" in src,
                        "the loader keeps a deleted slot until the hub rebuilds it")

    def test_confirm_modal_exists_on_every_screen_that_can_raise_one(self):
        """The modal is a child of its screen. Unhiding a descendant does not
        unhide the ancestor, so a confirm raised from the store screen needs a
        modal on the store screen — /system/confirm_modal is invisible there."""
        c = load_contract()
        self.assertIn("confirm_screens", c["enums"])
        self.assertEqual(["config", "overview", "rules", "scenes", "store", "system"],
                         sorted(c["enums"]["confirm_screens"]))
        for key in ("CONFIRM_MODAL", "CONFIRM_TITLE", "CONFIRM_MSG"):
            self.assertIn(key, c["view_patterns"], f"contract is missing pattern {key}")
            self.assertEqual(["confirm_screens"], c["view_patterns"][key]["args"])

    def test_show_confirm_targets_the_active_screen(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertTrue("LCD_VIEW_PATTERN_CONFIRM_MODAL" in src,
                        "show_confirm must resolve the modal on the active screen")
        self.assertNotIn('"/system/confirm_modal', src,
                         "a hard-coded system-screen modal is invisible from the store")

    def test_refresh_keeps_the_tab_the_user_selected(self):
        """refresh_store runs on every point event now. Forcing the 可安装 tab
        there makes 已安装 — where uninstall/upgrade live — impossible to stay on."""
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        body = src[src.index("void refresh_store()"):]
        body = body[:body.index("\n}")]
        self.assertFalse("store_set_tab(true);" in body,
                         "a refresh must re-apply the current tab, not reset it")
        self.assertTrue("store_set_tab(s_store_tab);" in body,
                        "refresh must re-apply the remembered tab")
        tab = src[src.index("void store_set_tab(StoreTab tab)"):]
        tab = tab[:tab.index("\n}")]
        self.assertTrue("s_store_tab = tab;" in tab,
                        "store_set_tab must remember the choice")
        self.assertIn("LCD_ACTION_STORE_TAB_UPDATES", src,
                      "the third 更新 tab must be wired")
        self.assertIn("create_dynamic_store_row(sec_obj, 3,", src,
                      "updates rows must open the same choice sheet")

    def test_sheet_acts_on_the_identity_captured_when_it_opened(self):
        """The row cache is rebuilt by every refresh, so an index held while the
        sheet is open can end up pointing at a different module. Capture the row
        when the sheet opens and act on that snapshot."""
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertTrue("StoreRowInfo s_store_selected{};" in src,
                        "the sheet needs a snapshot of the row it was opened on")
        show = src[src.index("void store_sheet_show(int section, int index)\n{"):]
        show = show[:show.index("\n}")]
        self.assertTrue("s_store_selected = info;" in show,
                        "store_sheet_show must capture the row")
        run = src[src.index("void store_sheet_run(StoreOp op)\n{"):]
        run = run[:run.index("\n}")]
        self.assertFalse("s_store_index" in run,
                         "the button must not re-resolve a live row index")
        self.assertTrue("s_store_selected" in run, "the button must act on the snapshot")


class TimezonePickerTest(unittest.TestCase):
    """Enum picker, no keyboard: options come from the Core API, not a table here."""

    def test_contract_declares_the_dropdown_and_action(self):
        c = load_contract()
        self.assertIn("SYSTEM_TZ", c["views"])
        path = c["views"]["SYSTEM_TZ"]
        self.assertTrue(path.endswith("/sys_tz_val"),
                        f"SYSTEM_TZ must end with /sys_tz_val, got {path!r}")
        # Packed styles use sys_row_pref; cobalt classic uses sys_grid.
        self.assertIsNotNone(find_node(screen_asset("system"), "sys_tz_val"))
        self.assertIn("SYSTEM_TZ_PICK", c["actions"])
        self.assertEqual("system_tz_pick", c["actions"]["SYSTEM_TZ_PICK"])

    def test_tz_and_lang_rows_sit_after_modstore_before_wifi(self):
        """Lang/tz live on System; Wi-Fi stays on Config (layout varies by style)."""
        system = screen_asset("system")
        main = next(n for n in system["children"] if n["id"] == "system_main")
        ids = [n["id"] for n in main["children"]]
        self.assertNotIn("sys_card_wifi", ids,
                         "Wi-Fi card must not sit on the System screen")
        if "sys_row_pref" in ids:
            # Packed styles (aurora/halo/obsidian): metrics → pref (lang/tz).
            self.assertIn("sys_metrics_3", ids)
            self.assertLess(ids.index("sys_metrics_3"), ids.index("sys_row_pref"))
            pref = next(n for n in main["children"] if n["id"] == "sys_row_pref")
            pref_ids = [n["id"] for n in pref["children"]]
            self.assertIn("sys_tz_row", pref_ids)
            self.assertIn("sys_lang_row", pref_ids)
            config = screen_asset("config")
            cfg_main = next(n for n in config["children"] if n["id"] == "config_main")
            cfg_grid = next(n for n in cfg_main["children"] if n["id"] == "sys_grid")
            cfg_ids = [n["id"] for n in cfg_grid["children"]]
            self.assertIn("sys_wifi_row", cfg_ids)
            self.assertIn("sys_eth_row", cfg_ids)
            self.assertIn("sys_card_adapters", cfg_ids)
            wifi_row = next(n for n in cfg_grid["children"] if n["id"] == "sys_wifi_row")
            net_ids = [n["id"] for n in wifi_row["children"]]
            self.assertIn("sys_card_wifi", net_ids)
            self.assertLess(cfg_ids.index("sys_wifi_row"), cfg_ids.index("sys_card_adapters"))
        else:
            # Cobalt classic: tz/lang under sys_grid; Wi-Fi/adapters on Config.
            self.assertIn("sys_grid", ids)
            grid = next(n for n in main["children"] if n["id"] == "sys_grid")
            grid_ids = [n["id"] for n in grid["children"]]
            self.assertIn("sys_tz_row", grid_ids)
            self.assertIn("sys_lang_row", grid_ids)
            config = screen_asset("config")
            cfg_main = next(n for n in config["children"] if n["id"] == "config_main")
            cfg_grid = next(n for n in cfg_main["children"] if n["id"] == "sys_grid")
            cfg_ids = [n["id"] for n in cfg_grid["children"]]
            self.assertIn("sys_card_wifi", cfg_ids)
            self.assertIn("sys_card_adapters", cfg_ids)
            self.assertLess(cfg_ids.index("sys_card_wifi"), cfg_ids.index("sys_card_adapters"))

    def test_system_json_uses_a_dropdown_node(self):
        system = screen_asset("system")
        node = find_node(system, "sys_tz_val")
        self.assertIsNotNone(node, "system.json has no sys_tz_val")
        self.assertEqual("dropdown", node.get("type"))
        events = node.get("events") or []
        self.assertEqual([{"type": "valueChanged", "action": "system_tz_pick"}], events)

    def test_options_come_from_the_core_api(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertTrue("minihub_tz_status_json()" in src, "C++ is missing minihub_tz_status_json()")
        self.assertTrue('"tz.options"' in src, "options must be bound at runtime")
        self.assertTrue("minihub_tz_set(" in src, "C++ is missing minihub_tz_set(")
        self.assertTrue("LCD_ACTION_SYSTEM_TZ_PICK" in src, "C++ is missing LCD_ACTION_SYSTEM_TZ_PICK")

    def test_no_hardcoded_zone_table_in_the_lcd(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertNotIn('"UTC+8"', src,
                         "the zone list belongs to minihub_tz.c, not to the UI")

    def test_dropdown_declares_the_bindings_it_is_driven_through(self):
        """set_binding_value only applies through a declared `bindings` entry.
        With no declaration the runtime logs "no binding declaration matched
        key" and applies nothing, so the dropdown would keep its placeholder."""
        c = load_contract()
        node = find_node(screen_asset("system"), "sys_tz_val")
        bindings = node.get("bindings") or {}
        self.assertIn("dropdownProps.options", bindings)
        self.assertIn("dropdownProps.selectedIndex", bindings)
        for key in bindings.values():
            self.assertIn(key, c["binding_keys"],
                          f"binding key {key} is not declared in the contract")
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        for key in bindings.values():
            self.assertTrue(f'"{key}"' in src, f"C++ never writes binding key {key}")


class WifiCountryPickerTest(unittest.TestCase):
    """Country code picker on the Wi-Fi card; options come from minihub_net."""

    def test_contract_declares_the_dropdown_and_action(self):
        c = load_contract()
        self.assertIn("SYSTEM_WIFI_COUNTRY", c["views"])
        self.assertTrue(c["views"]["SYSTEM_WIFI_COUNTRY"].endswith("/wifi_country_val"))
        self.assertEqual("wifi_country_pick", c["actions"].get("WIFI_COUNTRY_PICK"))
        node = find_node(screen_asset("config"), "wifi_country_val")
        self.assertIsNotNone(node, "config.json has no wifi_country_val")
        self.assertEqual("dropdown", node.get("type"))
        self.assertEqual([{"type": "valueChanged", "action": "wifi_country_pick"}],
                         node.get("events") or [])
        bindings = node.get("bindings") or {}
        self.assertIn("dropdownProps.options", bindings)
        self.assertIn("dropdownProps.selectedIndex", bindings)
        for key in bindings.values():
            self.assertIn(key, c["binding_keys"],
                          f"binding key {key} is not declared in the contract")

    def test_options_come_from_the_core_api(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("minihub_net_wifi_country_codes(", src)
        self.assertIn("minihub_net_get_wifi_country(", src)
        self.assertIn("minihub_net_set_wifi_country(", src)
        self.assertIn("LCD_ACTION_WIFI_COUNTRY_PICK", src)
        self.assertNotIn("k_wifi_country_codes", src,
                         "the country list belongs to minihub_net.c, not the UI")

    def test_label_is_translated(self):
        strings = json.loads(
            (SHARED / "i18n" / "strings.json").read_text(encoding="utf-8"))["strings"]
        entry = strings.get("wifi_country_label") or {}
        self.assertTrue(entry.get("zh") and entry.get("en"))


class ShellLayoutTest(unittest.TestCase):
    """Shell geometry and the QR slot lookup must follow the selected style."""

    def test_pin_shell_geometry_uses_generated_layout(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("#include \"lcd_shell_layout.gen.h\"", src)
        self.assertIn("LCD_SHELL_SIDEBAR_W", src)
        self.assertIn("LCD_SHELL_MAIN_W", src)
        self.assertNotIn("lv_obj_set_size(sidebar, kShellSidebarW", src,
                         "shell geometry fell back to the hard-coded left rail")
        pin = src[src.index("void pin_shell_geometry("):]
        pin = pin[:pin.index("\nvoid pin_screen_shell_layout(")]
        self.assertIn("s_shell.channel_bar.h", pin)
        self.assertIn("status_strip_h", pin)
        self.assertNotIn("kChannelBarH", pin)
        self.assertNotIn("kChannelBarReserve", pin)
        self.assertIn("shell_main_content_h()", src)
        self.assertIn("panel_width()", src)
        self.assertNotIn("lv_obj_set_size(s_channel_bar, 800,", src)
        self.assertNotIn("lv_obj_set_size(s_sb_root, 800,", src)
        self.assertIn("overview_device_page_slots()", src)
        self.assertNotIn("LCD_COUNT_OVERVIEW_TILES < 8", src,
                         "do not hard-require eight overview tiles in C")

    def test_panel_geometry_comes_from_config_not_code_literals(self):
        """Resolution comes from Kconfig/runtime, not 800x480 or 1024x600 C++ bounds."""
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("LCD_PANEL_W", src)
        self.assertIn("LCD_PANEL_H", src)
        self.assertIn("static lv_coord_t panel_height()", src)
        self.assertNotIn("return from_shell > 0 ? from_shell : 800;", src)
        self.assertNotIn("return from_shell > 0 ? from_shell : 480;", src)
        # Manifest bounds scale with the live panel, not fixed panel sizes.
        self.assertIn('read_dim("tile_h", 60, panel_height(), &tile_h)', src)
        self.assertIn('read_chrome_int(mc, "w", 64, panel_width(),', src)
        self.assertIn('read_chrome_int(mc, "h", 64, panel_height(),', src)
        self.assertIn('read_chrome_dim(fkj, "height", 120, panel_height(),', src)
        for literal in ('read_chrome_int(mc, "w", 64, 1024',
                        'read_chrome_int(mc, "h", 64, 600',
                        'read_dim("tile_h", 60, 600'):
            self.assertNotIn(literal, src)

        script = ROOT / "tools" / "gen_lcd_shell_layout.py"
        cmake = (LCD / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("--panel-w ${CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_H_RES}", cmake)
        self.assertIn("--panel-h ${CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_V_RES}", cmake)
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "layout.h"
            subprocess.run([sys.executable, str(script), "--style", STYLE_ID,
                            "--out", str(out)], check=True, capture_output=True)
            h = out.read_text(encoding="utf-8")
            panel = (STYLE_MANIFEST.get("standby") or {}).get("panel") or {}
            self.assertIn(f"#define LCD_PANEL_W              {panel['w']}", h)
            self.assertIn(f"#define LCD_PANEL_H              {panel['h']}", h)
            gen1024 = subprocess.run(
                [sys.executable, str(script), "--style", "obsidian",
                 "--panel-w", "1024", "--panel-h", "600", "--out", str(out)],
                capture_output=True, text=True)
            self.assertEqual(0, gen1024.returncode, gen1024.stderr)
            hz = out.read_text(encoding="utf-8")
            self.assertIn("#define LCD_PANEL_W              1024", hz)
            self.assertIn("#define LCD_PANEL_H              600", hz)
            # Every style is design-relative: the same source builds for both
            # the 800x480 and the 1024x600 panel.
            for sid in available_styles():
                for pw, ph in ((800, 480), (1024, 600)):
                    gen = subprocess.run(
                        [sys.executable, str(script), "--style", sid,
                         "--panel-w", str(pw), "--panel-h", str(ph),
                         "--out", str(out)],
                        capture_output=True, text=True)
                    self.assertEqual(0, gen.returncode,
                                     f"{sid}@{pw}x{ph}: {gen.stderr}")
            # A pack already expanded for one panel must not be reused for
            # another: --manifest pins standby.panel to its build panel.
            pack_dir, _, _ = resolve("cobalt", panel_w=800, panel_h=480)
            bad = subprocess.run(
                [sys.executable, str(script), "--manifest",
                 str(pack_dir / "manifest.json"), "--theme",
                 str(pack_dir / "constants" / "theme.json"),
                 "--style", "cobalt",
                 "--panel-w", "1024", "--panel-h", "600",
                 "--out", str(out)],
                capture_output=True, text=True)
            self.assertNotEqual(0, bad.returncode,
                                "a style pack built for another panel size must be rejected")

    def test_qr_slot_lookup_is_path_based(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("LCD_VIEW_PATTERN_WEB_QR_SLOT", src)
        body = src[src.index("static lv_obj_t *find_visible_web_qr_slot()"):]
        body = body[:body.index("\n}")]
        self.assertIn("find_view", body,
                      "QR slot must be resolved from the declared view path")

    def test_device_grid_comes_from_the_manifest(self):
        """The tile grid is declared, not branched.

        The firmware used to pick cols / tile height with shell_is_bottom(), which
        forced every non-bottom style into 2x2 tiles. manifest.json ->
        shell.device_grid now carries it, so a style that draws 4 across says so.
        """
        manifest = json.loads((STYLE_DIR / "manifest.json").read_text(encoding="utf-8"))
        declared = (manifest.get("shell") or {}).get("device_grid") or {}
        script = ROOT / "tools" / "gen_lcd_shell_layout.py"
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "layout.h"
            subprocess.run([sys.executable, str(script), "--style", STYLE_ID,
                            "--out", str(out)], check=True, capture_output=True)
            h = out.read_text(encoding="utf-8")
        for key, macro in (("cols", "LCD_SHELL_DEVICE_COLS"),
                           ("rows", "LCD_SHELL_DEVICE_ROWS"),
                           ("tile_h", "LCD_SHELL_DEVICE_TILE_H"),
                           ("gap", "LCD_SHELL_DEVICE_GAP"),
                           ("row_gap", "LCD_SHELL_DEVICE_ROW_GAP")):
            if key in declared:
                self.assertIn(f"#define {macro:<24s} {declared[key]}", h,
                              f"manifest device_grid.{key} did not reach {macro}")
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        # C++ now defines shell_device_tile_h() without `inline`; match the
        # definition, not the old signature.
        def_start = src.index("static lv_coord_t shell_device_tile_h()")
        body = src[def_start:]
        body = body[:body.index("/* Device card width")]
        self.assertNotIn("shell_is_bottom()", body,
                         "the tile grid fell back to a per-shell branch")
        self.assertIn("s_shell.device_cols", src)

    def test_generated_shell_header_matches_manifest(self):
        manifest = json.loads((STYLE_DIR / "manifest.json").read_text(encoding="utf-8"))
        shell = manifest.get("shell") or {}
        script = ROOT / "tools" / "gen_lcd_shell_layout.py"
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "layout.h"
            subprocess.run([sys.executable, str(script), "--style", STYLE_ID,
                            "--out", str(out)], check=True, capture_output=True)
            h = out.read_text(encoding="utf-8")
        expected_mode = {"sidebar": 0, "bottom": 1, "grid": 2}[shell.get("layout", "sidebar")]
        self.assertIn(f'#define LCD_UI_STYLE_ID          "{STYLE_ID}"', h)
        self.assertIn(f"#define LCD_SHELL_LAYOUT_MODE    {expected_mode}", h)
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("LCD_UI_STYLE_ID", src)
        self.assertNotIn("CONFIG_MINIHUB_LCD_UI_DEFAULT_AURORA", src,
                         "C must not re-list DEFAULT style ids; use LCD_UI_STYLE_ID")
        bsb = shell.get("bottom_status_bar") or {}
        if "h" in bsb:
            self.assertIn(f"#define LCD_SHELL_BOTTOM_SB_H            {bsb['h']}", h)
            self.assertIn("s_shell.bottom_status_bar", src)
            self.assertNotIn("kBottomStatusBarH", src)
            self.assertNotIn("kSbClockW", src)
            clk = (bsb.get("clock") or {}).get("time") or {}
            if "font_px" in clk:
                self.assertIn(
                    f"#define LCD_SHELL_BOTTOM_SB_CLOCK_TIME_FONT_PX {clk['font_px']}", h)
                self.assertIn("sb.clock_time", src)
                self.assertNotIn("sb_label(clock, 10, 3, 96, 18", src)
        # Button chrome must not overwrite JSON size/radius.
        self.assertNotIn("lv_obj_set_size(obj, width, height)", src,
                         "apply_button_chrome_at must not force button geometry")
        chrome = src[src.index("static void apply_button_chrome_at("):]
        chrome = chrome[:chrome.index("\nstatic void apply_detail_button_chrome(")]
        self.assertNotIn("lv_obj_set_style_radius(obj, radius", chrome)
        ch = shell.get("channel_bar") or {}
        if "h" in ch:
            self.assertIn(f"#define LCD_SHELL_CHANNEL_H              {ch['h']}", h)
            self.assertIn("s_shell.channel_bar", src)
            self.assertNotIn("kChannelBarH", src)
            self.assertNotIn("kChannelSlotToPager", src)
            self.assertIsInstance(ch.get("nav"), list)
            self.assertGreaterEqual(len(ch["nav"]), 1)
        # Remaining chrome: strip / metrics / qr / map / keyboard / badges / pager.
        self.assertNotIn("kStatusPillH", src)
        self.assertNotIn("kWebQrSize", src)
        self.assertNotIn("kMapCanvasW", src)
        self.assertNotIn("kOverviewMetricsMinH", src)
        self.assertNotIn("kPagerStationCount", src)
        self.assertIn("s_shell.status_strip", src)
        self.assertIn("s_shell.overview_metrics", src)
        self.assertIn("s_shell.web_qr", src)
        self.assertIn("s_shell.map_canvas", src)
        self.assertIn("s_shell.floating_keyboard", src)
        self.assertIn("s_shell.overview_badges", src)
        self.assertIn("s_shell.pager", src)
        self.assertIn("LCD_SHELL_PAGER_NAV_FMT", src)
        self.assertIn("LCD_SCREEN_OVERVIEW", src)
        pager = shell.get("pager") or {}
        if "stations" in pager:
            self.assertIn(f"#define LCD_SHELL_PAGER_N                {len(pager['stations'])}", h)
            self.assertIn("LCD_SHELL_PAGER_SCREENS", h)
        st = shell.get("status_strip") or {}
        if "pill_h" in st:
            self.assertIn(f"#define LCD_SHELL_STRIP_PILL_H           {st['pill_h']}", h)
        om = shell.get("overview_metrics") or {}
        if "min_row_h" in om:
            self.assertIn(f"#define LCD_SHELL_OM_MIN_ROW_H           {om['min_row_h']}", h)
        self.assertNotIn("lv_obj_set_size(face, 18, 18)", src)
        self.assertNotIn("lv_obj_set_size(s_channel_eth_icon, 24, 24)", src)
        self.assertIn("s_shell.overview_badges.icon_time", src)
        self.assertIn("s_shell.eth_draw", src)
        self.assertIn("LCD_SHELL_STORE_SECTIONS_MAX", src)
        self.assertIn("s_shell.wifi_icon_src_w", src)
        ob = shell.get("overview_badges") or {}
        if (ob.get("icons") or {}).get("time"):
            face = (ob["icons"]["time"].get("face") or {})
            if "size" in face:
                self.assertIn(
                    f"#define LCD_SHELL_BADGE_FACE_SIZE        {face['size']}", h)

    def test_standby_clock_enabled_for_shipped_styles(self):
        styles = LCD / "ui_styles"
        # Cobalt is the classic always-on panel; the three preview skins idle into
        # the standby clock. Keyed per style so a new style cannot skip this gate.
        expected = {"aurora": True, "cobalt": False, "halo": True, "obsidian": True}
        self.assertEqual(sorted(expected), sorted(available_styles()),
                         "ui_styles/index.json drifted from the standby expectation table")
        script = ROOT / "tools" / "gen_lcd_shell_layout.py"
        for style_id, enabled in expected.items():
            sdir = resolve(style_id)[0]
            manifest = json.loads(
                (sdir / "manifest.json").read_text(encoding="utf-8"))
            standby = manifest.get("standby") or {}
            self.assertEqual(enabled, bool(standby.get("enabled")),
                             f"{style_id}: standby.enabled")
            self.assertEqual(30, standby.get("idle_seconds"),
                             f"{style_id}: standby.idle_seconds")
            with tempfile.TemporaryDirectory() as td:
                out = Path(td) / "layout.h"
                subprocess.run([sys.executable, str(script), "--style", style_id,
                                "--out", str(out)], check=True, capture_output=True)
                h = out.read_text(encoding="utf-8")
            self.assertIn(f"#define LCD_STANDBY_ENABLED      {1 if enabled else 0}", h)
            if enabled:
                self.assertIn("#define LCD_STANDBY_IDLE_MS      30000", h)
            panel = standby.get("panel") or {}
            self.assertEqual(
                {"x", "y", "w", "h"}, set(panel.keys()),
                f"{style_id}: standby.panel must declare x/y/w/h")
            for key in ("x", "y", "w", "h"):
                self.assertIsInstance(panel[key], int, f"{style_id}: panel.{key}")
            self.assertGreaterEqual(panel["w"], 1)
            self.assertGreaterEqual(panel["h"], 1)
            self.assertIn(f"#define LCD_STANDBY_X            {panel['x']}", h)
            self.assertIn(f"#define LCD_STANDBY_Y            {panel['y']}", h)
            self.assertIn(f"#define LCD_STANDBY_W            {panel['w']}", h)
            self.assertIn(f"#define LCD_STANDBY_H            {panel['h']}", h)
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn("lv_display_get_inactive_time", src)
        self.assertIn("standby_poll()", src)
        self.assertIn("push_transient_screen", src)
        self.assertIn("pop_transient_screen", src)
        self.assertIn("LCD_ACTION_STANDBY_WAKE", src)
        self.assertIn("LCD_VIEW_STANDBY_TIME", src)
        # Pin uses s_shell.standby_* from JSON — not display-resolution literals.
        self.assertIn("s_shell.standby_x", src)
        self.assertIn("s_shell.standby_w", src)
        self.assertIn('cJSON_GetObjectItem(standby, "panel")', src)
        for style_id in expected:
            sdir = resolve(style_id)[0]
            standby = json.loads(
                (sdir / "screens" / "standby.json").read_text(
                    encoding="utf-8"))
            self.assertEqual(standby.get("id"), "standby")
            place = standby.get("placement") or {}
            panel = (json.loads(
                (sdir / "manifest.json").read_text(encoding="utf-8")
            ).get("standby") or {}).get("panel") or {}
            self.assertEqual(place.get("x"), f"{panel['x']}dp",
                             f"{style_id}: standby.json placement.x vs manifest panel")
            self.assertEqual(place.get("y"), f"{panel['y']}dp",
                             f"{style_id}: standby.json placement.y vs manifest panel")
            self.assertEqual(place.get("width"), f"{panel['w']}dp",
                             f"{style_id}: standby.json placement.width vs manifest panel")
            self.assertEqual(place.get("height"), f"{panel['h']}dp",
                             f"{style_id}: standby.json placement.height vs manifest panel")
            # Brookesia Absolute mode ignores align and uses raw x/y — negative
            # bottom/right offsets then hang past the top-left of the screen.
            def _aligned_must_be_relative(node, where):
                if isinstance(node, dict):
                    pl = node.get("placement") or {}
                    if (pl.get("mode") == "absolute" and "align" in pl
                            and node.get("id") != "standby"):
                        self.fail(
                            f"{style_id} {where}: absolute+align is ignored; use relative")
                    for i, c in enumerate(node.get("children") or []):
                        _aligned_must_be_relative(
                            c, f"{where}/{node.get('id', i)}")
            _aligned_must_be_relative(standby, "standby")
            self.assertNotIn(
                "standby",
                json.loads((sdir / "flows" / "main.json").read_text(
                    encoding="utf-8")).get("screens") or [],
                f"{style_id}: standby must stay out of main flow screens")
            root_assets = json.loads(
                (sdir / "root.json").read_text(encoding="utf-8")
            ).get("assets") or []
            self.assertIn("screens/standby.json", root_assets)
            contract = json.loads(
                (sdir / "ui_contract.json").read_text(encoding="utf-8"))
            for key in ("STANDBY", "STANDBY_TIME", "STANDBY_DATE", "STANDBY_ENV",
                        "STANDBY_STATUS", "STANDBY_HINT", "STANDBY_WIFI",
                        "STANDBY_ETH", "STANDBY_WIFI_CAP", "STANDBY_ETH_CAP"):
                self.assertIn(key, contract["views"], f"{style_id} missing view {key}")
            self.assertEqual(contract["actions"].get("STANDBY_WAKE"), "standby_wake")


class RelativeUiStyleSourceTest(unittest.TestCase):
    """obsidian is a design-relative source expanded to the target panel."""

    def test_source_declares_design_units(self):
        source = LCD / "ui_styles" / "obsidian"
        manifest = json.loads((source / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual({"w": 800, "h": 480}, manifest.get("design"))
        rule = json.loads(
            (source / "templates" / "rule_row.json").read_text(encoding="utf-8")
        )
        self.assertRegex(rule["node"]["placement"]["width"], r"^\d+w$")

    def test_expanded_styles_are_absolute_dp_sp_for_their_panel(self):
        unit_re = re.compile(r"^-?\d+(?:\.\d+)?[whu]$")

        def walk(node, where, style_id):
            if isinstance(node, dict):
                for key, val in node.items():
                    walk(val, f"{where}/{key}", style_id)
            elif isinstance(node, list):
                for i, val in enumerate(node):
                    walk(val, f"{where}[{i}]", style_id)
            elif isinstance(node, str):
                self.assertNotRegex(
                    node, unit_re,
                    f"{style_id}: unexpanded relative unit at {where}: {node}",
                )

        expectations = [
            ((800, 480), "320dp", "379dp", "0dp"),
            ((1024, 600), "410dp", "484dp", "20dp"),
        ]
        for dims, card_w, rule_w, inset in expectations:
            style_id = f"obsidian-{dims[0]}x{dims[1]}"
            sdir, _, manifest = resolve("obsidian", panel_w=dims[0], panel_h=dims[1])
            self.assertEqual("obsidian", manifest["id"])
            self.assertNotIn("design", manifest)
            self.assertNotIn("expand", manifest)
            self.assertEqual(
                {"x": 0, "y": 0, "w": dims[0], "h": dims[1]},
                manifest["standby"]["panel"],
            )
            for path in sorted(sdir.rglob("*.json")):
                rel = path.relative_to(sdir).as_posix()
                if rel in ("ui_contract.json", "manifest.json"):
                    continue
                data = json.loads(path.read_text(encoding="utf-8"))
                walk(data, rel, style_id)
            card = json.loads(
                (sdir / "templates" / "device_card.json").read_text(encoding="utf-8")
            )
            self.assertEqual(card["node"]["placement"]["width"], card_w)
            rule = json.loads(
                (sdir / "templates" / "rule_row.json").read_text(encoding="utf-8")
            )
            self.assertEqual(rule["node"]["placement"]["width"], rule_w)
            overview = json.loads(
                (sdir / "screens" / "overview.json").read_text(encoding="utf-8")
            )

            def find(node, want):
                if isinstance(node, dict):
                    if node.get("id") == want:
                        return node
                    for child in node.get("children") or []:
                        hit = find(child, want)
                        if hit is not None:
                            return hit
                elif isinstance(node, list):
                    for child in node:
                        hit = find(child, want)
                        if hit is not None:
                            return hit
                return None

            main = find(overview, "overview_main")
            self.assertEqual(main["style"]["paddingLeft"], inset)


class CommonPropsSchemaTest(unittest.TestCase):
    """A commonProps key written at node top level is silently dropped.

    brookesia reads these ONLY from commonProps (parser_node.cpp:868-919) and
    CommonProps.hidden defaults to false (document.hpp:87). There is no
    unknown-field rejection, so `"hidden": true` on a node parses clean, mounts
    the node visible, and logs nothing. system.json's confirm_modal shipped
    exactly that: a full-screen opaque overlay covering the system screen from
    the moment it mounted.
    """

    COMMON_ONLY = ("hidden", "disabled", "clickable", "scrollable",
                   "pressLock", "press_lock", "angle", "zoom",
                   "pivotX", "pivot_x", "pivotY", "pivot_y")

    def test_no_common_props_key_sits_at_node_top_level(self):
        offenders = []

        def walk(node, where):
            if isinstance(node, dict):
                here = f"{where}/{node['id']}" if node.get("id") else where
                for key in self.COMMON_ONLY:
                    if key in node:
                        offenders.append(f"{here}: top-level '{key}' (ignored by the parser)")
                # Only descend into node subtrees. bindings/style/*Props are
                # property maps, and a binding key may legitimately be
                # "commonProps.hidden".
                for child in (node.get("children") or []):
                    walk(child, here)
                if isinstance(node.get("node"), dict):
                    walk(node["node"], here)
            elif isinstance(node, list):
                for item in node:
                    walk(item, where)

        for entry in contract_root_assets():
            path = asset_path(entry)
            walk(json.loads(path.read_text(encoding="utf-8")), entry)
        self.assertEqual([], offenders,
                         "move these into commonProps; the parser drops them silently")


class NodePropsSchemaTest(unittest.TestCase):
    """Type-specific *Props must sit on a node that accepts them.

    Brookesia's parser rejects `labelProps` on anything but label/checkbox
    (parser_node.cpp). This is a runtime parse error: the whole document fails
    to mount and the panel stays blank. The contract suite must catch it
    statically; `device_segments` once shipped three `button` nodes carrying
    `labelProps` directly and bricked the UI on the board.
    """

    TYPE_PROPS = {"labelProps": ("label", "checkbox")}

    def test_type_specific_props_match_node_type(self):
        offenders = []

        def walk(node, where):
            if isinstance(node, dict):
                here = f"{where}/{node['id']}" if node.get("id") else where
                t = node.get("type")
                for key, allowed in self.TYPE_PROPS.items():
                    if key in node and t not in allowed:
                        offenders.append(
                            f"{here}: '{key}' on type '{t}' (allowed: {allowed})")
                for child in (node.get("children") or []):
                    walk(child, here)
                if isinstance(node.get("node"), dict):
                    walk(node["node"], here)
            elif isinstance(node, list):
                for item in node:
                    walk(item, where)

        files = [asset_path(e) for e in contract_root_assets()]
        files += sorted((UI / "templates").glob("*.json"))
        for path in files:
            walk(json.loads(path.read_text(encoding="utf-8")), str(path.relative_to(ROOT)))
        self.assertEqual([], offenders,
                         "Brookesia rejects these at parse time; wrap in a child node")


class ActionUniquenessTest(unittest.TestCase):
    """One action name, one owner.

    Brookesia refuses to load a document in which the same action name is
    owned by two different nodes: `validator.cpp:564` records the owner of an
    action and fails with "Document action must be unique" as soon as a second
    owner shows up. The owner is the node's view path (`make_action_owner()`,
    validator.cpp:315), which is why a hand-written node may not share an
    action with another hand-written node -- but a *template* may, because every
    instance of it gets its own scope at runtime.

    This was found on the device, not in the test suite: the store screen
    declared one `store_row_tap` on twelve static rows and the whole UI failed
    to load ("parse UI failed: Document action must be unique"), while every
    static gate stayed green because the actions were collected into a set.
    """

    def owners(self) -> dict[str, set[str]]:
        found: dict[str, set[str]] = {}

        def walk(node, rel: str, prefix: str) -> None:
            if isinstance(node, dict):
                ident = node.get("id")
                here = f"{rel}/{ident}" if ident else rel
                for e in (node.get("events") or []):
                    if isinstance(e, dict) and isinstance(e.get("action"), str):
                        act = e["action"]
                        owner = f"{prefix}{here}" if prefix else here
                        found.setdefault(act, set()).add(owner)
                for child in (node.get("children") or []):
                    walk(child, here, prefix)
            elif isinstance(node, list):
                for item in node:
                    walk(item, rel, prefix)

        for entry in contract_root_assets():
            path = asset_path(entry)
            if not path.is_file():
                continue
            asset = json.loads(path.read_text(encoding="utf-8"))
            if asset.get("type") == "viewTemplate":
                # A template is declared once; each instance gets its own scope.
                walk(asset.get("node") or {}, "", "")
            elif asset.get("type") == "viewScreen":
                walk(asset, "", f"{asset.get('id')}/")
        return found

    def test_no_action_is_owned_by_two_different_nodes(self):
        offenders = []
        for action, owners in sorted(self.owners().items()):
            if len(owners) > 1:
                offenders.append(f"{action} -> {sorted(owners)}")
        self.assertEqual(
            [], offenders,
            "one action name may own only one node; the loader rejects the whole "
            "document otherwise (brookesia validator.cpp:564)")

    def test_every_style_has_unique_action_owners(self):
        """The on-device loader parses the selected style, not just the
        default one. A duplicate action in any pack fails the whole UI mount."""
        from pathlib import Path as _Path

        offenders = []
        for style in ("cobalt", "aurora", "halo", "obsidian"):
            base = resolve(style)[0]
            owners: dict[str, set[str]] = {}

            def walk(node, prefix: str, sink: dict[str, set[str]]) -> None:
                if not isinstance(node, dict):
                    return
                ident = node.get("id")
                here = f"{prefix}/{ident}" if ident else prefix
                for e in node.get("events") or []:
                    if isinstance(e, dict) and isinstance(e.get("action"), str):
                        sink.setdefault(e["action"], set()).add(here)
                for child in node.get("children") or []:
                    walk(child, here, sink)

            screen_owners: dict[str, set[str]] = {}
            for path in sorted((base / "screens").glob("*.json")):
                asset = json.loads(path.read_text(encoding="utf-8"))
                if asset.get("type") == "viewScreen":
                    walk(asset, f"{asset.get('id')}/", screen_owners)
            owners = screen_owners
            for action, owned in owners.items():
                if len(owned) > 1:
                    offenders.append(f"{style}: {action} -> {sorted(owned)}")
        self.assertEqual([], offenders,
                         "each style pack must have globally unique action owners")

    def test_the_shared_row_action_does_not_come_back(self):
        """Regression guard: static shared store_row_tap actions must stay absent."""
        owners = self.owners()
        self.assertNotIn("store_row_tap", owners)
        rows = [a for a in owners if a.startswith("store_row_tap_")]
        self.assertEqual(0, len(rows), "dynamic store rows must not declare static actions")


class LcdI18nTest(unittest.TestCase):
    """ui/i18n/strings.json is the single source for JSON constants and lcd_tr()."""

    def test_generated_language_assets_are_current(self):
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "gen_lcd_i18n.py"),
             "--source", str(SHARED / "i18n" / "strings.json"),
             "--constants", str(SHARED / "constants"), "--check"],
            cwd=str(ROOT), capture_output=True, text=True)
        self.assertEqual(
            0, result.returncode,
            "run tools/gen_lcd_i18n.py to refresh the language assets: "
            + result.stdout + result.stderr)

    def test_standby_clock_strings_are_translated(self):
        strings = json.loads(
            (SHARED / "i18n" / "strings.json").read_text(encoding="utf-8"))["strings"]
        keys = ("standby_wake_hint", "standby_date_fmt", "standby_weekdays",
                "standby_temp_lbl", "standby_humidity_lbl", "standby_on_lbl",
                "standby_no_data", "standby_status_fmt", "standby_status_ok",
                "standby_clock_unset", "standby_time_pending")
        for key in keys:
            self.assertIn(key, strings, f"missing standby i18n key {key}")
            self.assertTrue(strings[key].get("zh") and strings[key].get("en"),
                            f"standby i18n key {key} needs zh and en")

    def test_every_string_reference_has_a_dictionary_key(self):
        strings = json.loads(
            (SHARED / "i18n" / "strings.json").read_text(encoding="utf-8"))["strings"]
        refs = set()
        for base in (UI, SHARED):
            for path in base.rglob("*.json"):
                rel = path.relative_to(base).as_posix()
                if (rel in ("i18n/strings.json", "manifest.json", "index.json",
                            "ui_contract.json") or rel.startswith("constants/i18n_")):
                    continue
                refs.update(re.findall(
                    r"\$\{constant\.strings\.([a-z0-9_]+)\}",
                    path.read_text(encoding="utf-8")))
        missing = sorted(refs - set(strings))
        self.assertEqual([], missing,
                         "UI JSON references undefined i18n keys: " + repr(missing))
        self.assertTrue(refs, "no ${constant.strings.*} references found")


class RuntimePackContractTest(unittest.TestCase):
    """The flashed UI pack is the runtime source of view paths and slot counts.

    Firmware keeps baked paths only as fallbacks for packs that omit a key;
    the pack's own ui_contract.json is loaded lazily for the active style.
    """

    def test_pack_contract_is_shipped(self):
        src = (ROOT / "tools" / "minify_lcd_ui_assets.py").read_text(encoding="utf-8")
        self.assertNotIn('"ui_contract.json",  # Host compile-time', src,
                         "ui_contract.json must be published inside the UI pack")

    def test_generated_header_exposes_runtime_key_tables(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "ui_contract.gen.h"
            subprocess.run(
                [sys.executable, str(GEN), "--contract", str(CONTRACT),
                 "--style", STYLE_ID, "--out", str(out)],
                check=True, cwd=str(ROOT), capture_output=True, text=True,
            )
            text = out.read_text(encoding="utf-8")
        c = load_contract()
        self.assertIn("struct LcdUiContractEntry", text)
        self.assertIn("inline constexpr LcdUiContractEntry kLcdViewContract[]", text)
        self.assertIn("inline constexpr LcdUiContractEntry kLcdActionContract[]", text)
        for key in c["views"]:
            self.assertIn(f"#define LCD_VIEW_KEY_{key} \"{key}\"", text)
        for key in c["actions"]:
            self.assertIn(f"#define LCD_ACTION_KEY_{key} \"{key}\"", text)

    def test_firmware_routes_paths_and_counts_through_the_pack(self):
        src = LCD_APP_CPP.read_text(encoding="utf-8")
        self.assertIn('#include "minihub_lcd_ui_contract.h"', src)
        self.assertIn("lcd_ui_contract_load(s_ui_style_id)", src)
        self.assertIn("return s_lcd.runtime->find_view(s_lcd.document_id, lcd_ui_remap_view(path));",
                      src)
        self.assertIn("s_lcd.document_id, lcd_ui_remap_action(action)", src)
        self.assertIn("#define UI_COUNT(field) (lcd_ui_runtime_counts()->field)", src)
        self.assertNotIn("for (int i = 0; i < LCD_COUNT_OVERVIEW_TILES; i++)", src)
        self.assertNotIn("for (int i = 0; i < LCD_COUNT_STORE_AVAIL_ROWS; i++)", src)

    def test_loader_falls_back_to_compile_time_caps(self):
        src = (LCD / "minihub_lcd_ui_contract.cpp").read_text(encoding="utf-8")
        self.assertIn("void fill_default_counts()", src)
        self.assertIn("s_counts.overview_tiles = LCD_COUNT_OVERVIEW_TILES;", src)
        self.assertNotIn("s_counts.device_slots", src)
        self.assertNotIn("s_counts.rule_slots", src)


if __name__ == "__main__":
    unittest.main()
