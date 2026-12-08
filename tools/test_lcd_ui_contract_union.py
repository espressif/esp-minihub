#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Smoke tests for gen_lcd_ui_contract.py multi-style union (first-wins)."""
from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

_spec = importlib.util.spec_from_file_location(
    "gen_lcd_ui_contract", ROOT / "tools" / "gen_lcd_ui_contract.py"
)
assert _spec and _spec.loader
gen = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen)


def main() -> int:
    a = {
        "schema": "minihub.lcd.ui_contract/1",
        "root_version": "1.0.0",
        "flow_id": "main",
        "counts": {"slots": 2},
        "enums": {"tabs": ["a"]},
        "views": {"FOO": "/a/foo", "ONLY_A": "/a/only"},
        "view_patterns": {},
        "actions": {},
        "action_patterns": {},
        "templates": {},
        "binding_keys": ["k1"],
    }
    b = {
        "schema": "minihub.lcd.ui_contract/1",
        "root_version": "1.0.0",
        "flow_id": "main",
        "counts": {"slots": 5},
        "enums": {"tabs": ["a", "b"]},
        "views": {"FOO": "/b/foo", "ONLY_B": "/b/only"},
        "view_patterns": {},
        "actions": {},
        "action_patterns": {},
        "templates": {},
        "binding_keys": ["k2"],
    }
    merged = gen.merge_contracts([("a", a), ("b", b)])
    assert merged["views"]["FOO"] == "/a/foo", merged["views"]["FOO"]
    assert merged["views"]["ONLY_A"] == "/a/only"
    assert merged["views"]["ONLY_B"] == "/b/only"
    assert merged["counts"]["slots"] == 5
    assert merged["enums"]["tabs"] == ["a", "b"]
    assert merged["binding_keys"] == ["k1", "k2"]
    print("test_lcd_ui_contract_union: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
