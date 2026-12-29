#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""GET /api/ui must publish real versions and downloadable LCD_UI paths."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import gen_deploy_index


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


if __name__ == "__main__":
    unittest.main()
