#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""List what an LCD UI style pack is missing vs firmware capabilities.

Reads ``components/minihub_lcd/ui_styles/capabilities.json`` (layout → C chrome,
required/optional theme keys, pack files) and checks one style or all styles.

Exit codes:
  0 — no required gaps (optional misses print as warnings)
  1 — required gaps (manifest / theme / contract macros / pack files)
  2 — usage / catalog error

Examples::

    python3 tools/check_lcd_ui_capabilities.py
    python3 tools/check_lcd_ui_capabilities.py --style aurora
    python3 tools/check_lcd_ui_capabilities.py --all --json
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from lcd_ui_style import StyleError, available_styles, resolve  # noqa: E402

CAPABILITIES = ROOT / "components" / "minihub_lcd" / "ui_styles" / "capabilities.json"
LCD_APP_CPP = ROOT / "components" / "minihub_lcd" / "minihub_lcd_app.cpp"
GEN_CONTRACT = ROOT / "tools" / "gen_lcd_ui_contract.py"
COLOR_RE = re.compile(r"^#[0-9a-fA-F]{6}$")
FIRMWARE_MACRO_RE = re.compile(r"\bLCD_(?:VIEW|ACTION|ENUM|COUNT|TEMPLATE)[A-Z0-9_]*")
DEFINED_MACRO_RE = re.compile(r"#define\s+(LCD_[A-Z0-9_]+)")


def load_capabilities() -> dict[str, Any]:
    data = json.loads(CAPABILITIES.read_text(encoding="utf-8"))
    if data.get("schema") != "minihub.lcd.capabilities/1":
        raise SystemExit(f"unsupported capabilities schema in {CAPABILITIES}")
    return data


def _get_path(obj: dict, dotted: str) -> Any:
    cur: Any = obj
    for part in dotted.split("."):
        if not isinstance(cur, dict) or part not in cur:
            return None
        cur = cur[part]
    return cur


def _theme_colors(theme_doc: dict) -> dict[str, str]:
    data = theme_doc.get("data") or {}
    theme = data.get("theme") or {}
    return {k: v for k, v in theme.items() if isinstance(v, str)}


def firmware_macros_missing(contract_path: Path, style_id: str) -> list[str]:
    """Macros the C++ reads that this style's ui_contract does not emit."""
    if not GEN_CONTRACT.is_file() or not LCD_APP_CPP.is_file():
        return ["<cannot check: missing gen script or minihub_lcd_app.cpp>"]
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "ui_contract.gen.h"
        proc = subprocess.run(
            [sys.executable, str(GEN_CONTRACT), "--contract", str(contract_path),
             "--style", style_id, "--out", str(out)],
            cwd=str(ROOT), capture_output=True, text=True,
        )
        if proc.returncode != 0:
            err = (proc.stderr or proc.stdout or "gen_lcd_ui_contract failed").strip()
            return [f"<gen_lcd_ui_contract failed: {err.splitlines()[-1]}>"]
        defined = set(DEFINED_MACRO_RE.findall(out.read_text(encoding="utf-8")))
    used = set(FIRMWARE_MACRO_RE.findall(LCD_APP_CPP.read_text(encoding="utf-8")))
    return sorted(used - defined)


def active_chrome(layout_spec: dict, manifest: dict) -> list[dict[str, str]]:
    shell = manifest.get("shell") or {}
    strip = shell.get("status_strip") or {}
    strip_h = strip.get("h", 0)
    standby = manifest.get("standby") or {}
    enabled = bool(standby.get("enabled", False))
    active = []
    for item in layout_spec.get("c_chrome") or []:
        when = item.get("when")
        if when == "status_strip_h_gt_0" and not (
            isinstance(strip_h, int) and not isinstance(strip_h, bool) and strip_h > 0
        ):
            continue
        if when == "standby_enabled" and not enabled:
            continue
        active.append({"id": item["id"], "summary": item.get("summary", "")})
    return active


def check_style(style_id: str, caps: dict[str, Any]) -> dict[str, Any]:
    style_dir, _shared, manifest = resolve(style_id)
    report: dict[str, Any] = {
        "style": style_id,
        "path": str(style_dir),
        "layout": None,
        "c_chrome": [],
        "required_missing": [],
        "optional_missing": [],
        "warnings": [],
        "ok": True,
    }

    layouts = caps.get("layouts") or {}
    shell = manifest.get("shell") or {}
    layout = shell.get("layout")
    report["layout"] = layout
    if layout not in layouts:
        report["required_missing"].append(
            f"shell.layout={layout!r} unknown; expected {sorted(layouts)}"
        )
        report["ok"] = False
        return report

    layout_spec = layouts[layout]
    report["c_chrome"] = active_chrome(layout_spec, manifest)

    for dotted in layout_spec.get("manifest_required") or []:
        if _get_path(manifest, dotted) is None:
            report["required_missing"].append(f"manifest missing {dotted}")

    for dotted in layout_spec.get("manifest_recommended") or []:
        if _get_path(manifest, dotted) is None:
            report["warnings"].append(f"manifest recommended missing: {dotted}")

    for rel in caps.get("pack_required_files") or []:
        path = style_dir / rel
        if not path.is_file():
            report["required_missing"].append(f"pack file missing: {rel}")

    theme_path = style_dir / "constants" / "theme.json"
    colors: dict[str, str] = {}
    if theme_path.is_file():
        try:
            colors = _theme_colors(json.loads(theme_path.read_text(encoding="utf-8")))
        except json.JSONDecodeError as exc:
            report["required_missing"].append(f"theme.json invalid JSON: {exc}")

    for key in caps.get("theme_required") or []:
        val = colors.get(key)
        if val is None:
            report["required_missing"].append(f"theme required missing: {key}")
        elif not COLOR_RE.match(val):
            report["required_missing"].append(
                f"theme.{key} expected #RRGGBB, got {val!r}"
            )

    for key, meta in (caps.get("theme_optional") or {}).items():
        if key in colors:
            if not COLOR_RE.match(colors[key]):
                report["required_missing"].append(
                    f"theme.{key} expected #RRGGBB, got {colors[key]!r}"
                )
            continue
        fallback = meta.get("fallback", "?")
        summary = meta.get("summary", "")
        report["optional_missing"].append(
            f"theme.{key} (fallback → {fallback}){': ' + summary if summary else ''}"
        )

    contract_path = style_dir / "ui_contract.json"
    if contract_path.is_file():
        missing_macros = firmware_macros_missing(contract_path, style_id)
        if missing_macros:
            if missing_macros[0].startswith("<"):
                report["required_missing"].append(missing_macros[0])
            else:
                report["required_missing"].append(
                    f"ui_contract missing {len(missing_macros)} firmware macro(s): "
                    + ", ".join(missing_macros[:12])
                    + ("…" if len(missing_macros) > 12 else "")
                )
                report["missing_macros"] = missing_macros

    if report["required_missing"]:
        report["ok"] = False
    return report


def format_text(report: dict[str, Any], caps: dict[str, Any]) -> str:
    lines = [
        f"style={report['style']} layout={report['layout']} "
        f"{'OK' if report['ok'] else 'GAPS'}",
        f"  path: {report['path']}",
    ]
    chrome = report.get("c_chrome") or []
    if chrome:
        lines.append("  C chrome active for this pack:")
        for item in chrome:
            lines.append(f"    - {item['id']}: {item['summary']}")
    else:
        lines.append("  C chrome active: (none matched)")

    req = report.get("required_missing") or []
    lines.append("  REQUIRED missing:" if req else "  REQUIRED missing: (none)")
    for item in req:
        lines.append(f"    - {item}")
        macros = report.get("missing_macros") or []
        if item.startswith("ui_contract missing") and macros:
            show = macros[:20]
            for macro in show:
                lines.append(f"        {macro}")
            if len(macros) > len(show):
                lines.append(f"        … and {len(macros) - len(show)} more")

    opt = report.get("optional_missing") or []
    if opt:
        lines.append("  OPTIONAL theme missing (uses fallback):")
        for item in opt:
            lines.append(f"    - {item}")
    else:
        lines.append("  OPTIONAL theme missing: (none)")

    warns = report.get("warnings") or []
    if warns:
        lines.append("  WARNINGS:")
        for item in warns:
            lines.append(f"    - {item}")

    for note in caps.get("notes") or []:
        lines.append(f"  note: {note}")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--style", help="style id (default: MINIHUB_LCD_UI_STYLE or cobalt)")
    ap.add_argument(
        "--styles",
        help="comma-separated style ids (PACK completeness gate)",
    )
    ap.add_argument("--all", action="store_true", help="check every style in index.json")
    ap.add_argument("--json", action="store_true", help="machine-readable reports")
    ap.add_argument(
        "--strict-optional",
        action="store_true",
        help="treat missing optional theme keys as required gaps (exit 1)",
    )
    args = ap.parse_args(argv)

    try:
        caps = load_capabilities()
    except (OSError, json.JSONDecodeError) as exc:
        print(f"error: cannot read {CAPABILITIES}: {exc}", file=sys.stderr)
        return 2

    try:
        if args.all:
            style_ids = available_styles()
        elif args.styles:
            style_ids = [s.strip() for s in args.styles.split(",") if s.strip()]
            if not style_ids:
                print("error: --styles is empty", file=sys.stderr)
                return 2
            for sid in style_ids:
                resolve(sid)
        else:
            style_ids = [resolve(args.style)[0].name]
    except StyleError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    reports = [check_style(sid, caps) for sid in style_ids]
    if args.strict_optional:
        for report in reports:
            if report.get("optional_missing"):
                report["required_missing"].extend(
                    f"strict-optional: {x}" for x in report["optional_missing"]
                )
                report["ok"] = False

    if args.json:
        print(json.dumps({"capabilities": str(CAPABILITIES), "reports": reports},
                         ensure_ascii=False, indent=2))
    else:
        blocks = [format_text(r, caps) for r in reports]
        print("\n\n".join(blocks))

    return 0 if all(r["ok"] for r in reports) else 1


if __name__ == "__main__":
    raise SystemExit(main())
