#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Resolve a bundled LCD UI style into its source/shared asset directories.

Pictures, fonts and the i18n dictionary are shared by every style; each style
owns its own screens, flows, templates, theme, root document and contract.

CLI examples::

    python3 tools/lcd_ui_style.py list
    python3 tools/lcd_ui_style.py --style aurora root
    python3 tools/lcd_ui_style.py --style aurora version
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LCD = ROOT / "components" / "minihub_lcd"
STYLES_DIR = LCD / "ui_styles"
SHARED_DIR = STYLES_DIR / "_shared"
INDEX = STYLES_DIR / "index.json"
DEFAULT_STYLE = "cobalt"
ENV_STYLE = "MINIHUB_LCD_UI_STYLE"


class StyleError(RuntimeError):
    pass


def _read_json(path: Path) -> dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise StyleError(f"cannot read {path}: {exc}") from exc


def available_styles() -> list[str]:
    return list(_read_json(INDEX).get("styles", []))


def resolve(style: str | None = None) -> tuple[Path, Path, dict]:
    """Return (style_dir, shared_dir, manifest) for *style*."""
    sid = (style or os.environ.get(ENV_STYLE) or DEFAULT_STYLE).strip()
    if not sid:
        sid = DEFAULT_STYLE
    if sid not in available_styles():
        raise StyleError(
            f"unknown LCD UI style '{sid}'; available: {', '.join(available_styles())}"
        )
    style_dir = STYLES_DIR / sid
    manifest = _read_json(style_dir / "manifest.json")
    if manifest.get("id") != sid:
        raise StyleError(f"{style_dir / 'manifest.json'} has id '{manifest.get('id')}', expected '{sid}'")
    return style_dir, SHARED_DIR, manifest


def bundle_version(style: str | None = None, override: str | None = None) -> str:
    """Version stamped into version.txt and the release bundle name."""
    raw = (override or "").strip()
    if raw:
        return raw.lstrip("vV")
    return str(resolve(style)[2].get("version", "0.0.0"))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--style", help=f"style id (default: ${ENV_STYLE} or {DEFAULT_STYLE})")
    ap.add_argument("field", nargs="?", choices=("list", "root", "shared", "version", "name", "manifest"))
    args = ap.parse_args(argv)

    field = args.field or ("list" if not args.style else "root")
    if field == "list":
        for sid in available_styles():
            print(sid)
        return 0
    style_dir, shared_dir, manifest = resolve(args.style)
    if field == "root":
        print(style_dir / "root.json")
    elif field == "shared":
        print(shared_dir)
    elif field == "version":
        print(manifest.get("version", "0.0.0"))
    elif field == "name":
        print(manifest.get("name", style_dir.name))
    else:
        print(json.dumps(manifest, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
