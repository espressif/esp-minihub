#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""GET /api/ui must publish real versions and downloadable LCD_UI paths."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import gen_deploy_index
import lcd_ui_style
import minify_lcd_ui_assets


class UiDeployIndexTest(unittest.TestCase):
    def test_style_and_shared_dirs_keep_file_urls_and_numeric_versions(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            shared = root / "LCD_UI" / "_shared" / "v0.1.1" / "fonts"
            style = root / "LCD_UI" / "halo" / "v0.1.1"
            shared.mkdir(parents=True)
            style.mkdir(parents=True)
            (shared / "minihub_sc.otf").write_bytes(b"font")
            (style / "root.json").write_text("{}\n", encoding="utf-8")
            (style / "release_notes.txt").write_text("notes\n", encoding="utf-8")

            items = gen_deploy_index.build_ui_index(root)["items"]
            by_url = {item["url"]: item for item in items}

            self.assertEqual(set(by_url), {
                "_shared/v0.1.1/fonts/minihub_sc.otf",
                "halo/v0.1.1/root.json",
                "halo/v0.1.1/release_notes.txt",
            })
            for item in items:
                self.assertEqual(item["version"], "0.1.1")
                self.assertTrue((root / "LCD_UI" / item["url"]).is_file())
            self.assertEqual(by_url["halo/v0.1.1/release_notes.txt"]["release_note"], "notes\n")

    def test_legacy_version_dir_still_indexes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pack = root / "LCD_UI" / "v0.2.0"
            pack.mkdir(parents=True)
            (pack / "root.json").write_text("{}\n", encoding="utf-8")
            items = gen_deploy_index.build_ui_index(root)["items"]
            self.assertEqual(len(items), 1)
            self.assertEqual(items[0]["version"], "0.2.0")
            self.assertEqual(items[0]["url"], "v0.2.0/root.json")

    def test_panel_variants_are_filtered_with_baseline_fallback(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ui = root / "LCD_UI"
            (ui / "_shared" / "v0.1.1" / "fonts").mkdir(parents=True)
            (ui / "_shared" / "v0.1.1" / "fonts" / "f.otf").write_bytes(b"font")
            halo = ui / "halo" / "v0.1.1"
            (halo / "1024x600").mkdir(parents=True)
            (halo / "root.json").write_text("{}\n", encoding="utf-8")
            (halo / "1024x600" / "root.json").write_text('{"panel":1024}\n', encoding="utf-8")
            cobalt = ui / "cobalt" / "v0.1.1"
            cobalt.mkdir(parents=True)
            (cobalt / "root.json").write_text("{}\n", encoding="utf-8")

            # Legacy firmware (no panel=) never sees panel-specific paths.
            base_urls = {it["url"] for it in gen_deploy_index.build_ui_index(root)["items"]}
            self.assertEqual(base_urls, {
                "_shared/v0.1.1/fonts/f.otf",
                "halo/v0.1.1/root.json",
                "cobalt/v0.1.1/root.json",
            })

            # Requested panel gets its explicit tree; styles without one keep
            # the baseline; shared assets are always included.
            wide_urls = {
                it["url"]
                for it in gen_deploy_index.build_ui_index(root, panel="1024x600")["items"]
            }
            self.assertEqual(wide_urls, {
                "_shared/v0.1.1/fonts/f.otf",
                "halo/v0.1.1/1024x600/root.json",
                "cobalt/v0.1.1/root.json",
            })
            for it in gen_deploy_index.build_ui_index(root, panel="1024x600")["items"]:
                self.assertEqual(it["version"], "0.1.1")
                self.assertTrue((root / "LCD_UI" / it["url"]).is_file())

            # Explicit baseline request and invalid panel both resolve to baseline.
            for panel in ("800x480", "800X480", "bogus"):
                urls = {
                    it["url"]
                    for it in gen_deploy_index.build_ui_index(root, panel=panel)["items"]
                }
                self.assertEqual(urls, base_urls, panel)

            # style= narrows to the active style; shared stays included.
            halo_base = {
                it["url"]
                for it in gen_deploy_index.build_ui_index(root, style="halo")["items"]
            }
            self.assertEqual(halo_base, {
                "_shared/v0.1.1/fonts/f.otf",
                "halo/v0.1.1/root.json",
            })
            halo_wide = {
                it["url"]
                for it in gen_deploy_index.build_ui_index(
                    root, panel="1024x600", style="halo")["items"]
            }
            self.assertEqual(halo_wide, {
                "_shared/v0.1.1/fonts/f.otf",
                "halo/v0.1.1/1024x600/root.json",
            })
            cobalt_wide = {
                it["url"]
                for it in gen_deploy_index.build_ui_index(
                    root, panel="1024x600", style="cobalt")["items"]
            }
            self.assertEqual(cobalt_wide, {
                "_shared/v0.1.1/fonts/f.otf",
                "cobalt/v0.1.1/root.json",
            })
            # Unknown style yields shared only (no wrong-style downloads).
            missing = gen_deploy_index.build_ui_index(
                root, panel="1024x600", style="aurora")["items"]
            self.assertEqual({it["url"] for it in missing}, {
                "_shared/v0.1.1/fonts/f.otf",
            })
            # Invalid style token is ignored like no style filter.
            bad = {
                it["url"]
                for it in gen_deploy_index.build_ui_index(root, style="../halo")["items"]
            }
            self.assertEqual(bad, base_urls)

    def test_publish_expands_panel_variants_from_the_style_source(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            deploy = Path(tmp)
            base_dir, _, _ = lcd_ui_style.resolve("halo")
            rc = minify_lcd_ui_assets.main([
                "--src", str(base_dir),
                "--deploy-root", str(deploy),
                "--ui-version", "v1.0.0",
                "--style", "halo",
                "--panels", "800x480,1024x600",
                "-q",
            ])
            self.assertEqual(rc, 0)
            root = deploy / "LCD_UI" / "halo" / "v1.0.0"
            self.assertTrue((root / "root.json").is_file())
            self.assertTrue((root / "1024x600" / "root.json").is_file())
            self.assertFalse((root / "800x480").exists(),
                             "design panel stays at v<ver>/ as the baseline")
            wide_base, _, _ = lcd_ui_style.resolve("halo", panel_w=1024, panel_h=600)
            self.assertEqual(
                json.loads((root / "screens" / "overview.json").read_text(encoding="utf-8")),
                json.loads((base_dir / "screens" / "overview.json").read_text(encoding="utf-8")),
            )
            self.assertEqual(
                json.loads((root / "1024x600" / "screens" / "overview.json").read_text(encoding="utf-8")),
                json.loads((wide_base / "screens" / "overview.json").read_text(encoding="utf-8")),
            )
            self.assertNotEqual(
                (root / "screens" / "overview.json").read_bytes(),
                (root / "1024x600" / "screens" / "overview.json").read_bytes(),
            )


if __name__ == "__main__":
    unittest.main()
