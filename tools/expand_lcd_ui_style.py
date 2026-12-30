#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Expand a design-relative LCD UI style pack into absolute dp/sp JSON.

Source style JSON uses design units relative to the manifest's ``design`` box
(``{"w": 800, "h": 480}``):

  ``<n>w``   width-relative length  -> round(n * panel_w / design_w) dp
  ``<n>h``   height-relative length -> round(n * panel_h / design_h) dp
  ``<n>u``   uniform length         -> round(n * min(sx, sy)) dp
  ``<n>sp``  design font size       -> max(8, round(n * min(sx, sy))) sp
  ``<n>dp``  fixed length (hairline / minimum touch target), untouched

At the design resolution expansion is the identity, so source and expanded
values match. The build resolves the expanded tree into the device pack; the
Brookesia runtime only ever sees absolute dp/sp.

A panel variant is a directory with ``variant.json`` (``base`` + ``panel``)
instead of a full style copy. The resolver expands the base relative source
for that panel and patches the identity fields from the variant.
"""
from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
from pathlib import Path

UNIT_RE = re.compile(r"^(-?\d+(?:\.\d+)?)(w|h|u|sp|dp)$")

# Shared / non-layout style files copied verbatim.
SKIP_FILES = {"constants/theme.json", "ui_contract.json", "flows/main.json", "root.json"}

IDENTITY_KEYS = ("id", "name", "name_zh", "description", "description_zh", "version")


def _skip(rel: str) -> bool:
    return (
        rel in SKIP_FILES
        or rel.startswith("constants/i18n_")
        or rel.startswith("assets/")
    )


def _round(value: float) -> int:
    return int(round(value))


def _scale(raw: float, factor: float, min_one: bool = True) -> int:
    if raw == 0:
        return 0
    out = _round(raw * factor)
    if out == 0 and raw > 0 and min_one:
        return 1
    return out


def _expand_token(tok: str, sx: float, sy: float, su: float, as_number: bool):
    match = UNIT_RE.match(tok.strip())
    if not match:
        return tok
    raw = float(match.group(1))
    unit = match.group(2)
    if unit == "dp":
        if as_number:
            return int(raw) if raw == int(raw) else raw
        return tok
    if unit == "sp":
        return f"{max(8, _scale(raw, su))}sp"
    factor = {"w": sx, "h": sy, "u": su}[unit]
    out = _scale(raw, factor)
    if as_number:
        return out
    return f"{out}dp"


def expand_value(node, sx: float, sy: float, su: float, *, as_number: bool = False):
    """Recursively expand unit strings under *node*.

    ``as_number`` is for manifest metadata (its geometry fields are integers):
    ``"166h"`` becomes ``166`` instead of ``"208dp"``.
    """
    if isinstance(node, dict):
        return {
            key: expand_value(val, sx, sy, su, as_number=as_number)
            for key, val in node.items()
        }
    if isinstance(node, list):
        return [expand_value(item, sx, sy, su, as_number=as_number) for item in node]
    if isinstance(node, bool) or node is None:
        return node
    if isinstance(node, str):
        tokens = node.split()
        if len(tokens) > 1 and all(UNIT_RE.match(tok) for tok in tokens):
            return " ".join(
                str(_expand_token(tok, sx, sy, su, False)) for tok in tokens
            )
        if UNIT_RE.match(node.strip()):
            return _expand_token(node, sx, sy, su, as_number)
        return node
    return node


def _find_id(node, want: str):
    if isinstance(node, dict):
        if node.get("id") == want:
            return node
        for child in node.get("children") or []:
            hit = _find_id(child, want)
            if hit is not None:
                return hit
    elif isinstance(node, list):
        for child in node:
            hit = _find_id(child, want)
            if hit is not None:
                return hit
    return None


def _parse_dp(text) -> int:
    raw = str(text or "0dp").strip()
    if raw.endswith("dp"):
        raw = raw[:-2]
    return int(float(raw))


def apply_expand_rules(out_dir: Path, cfg: dict, panel_w: int, design_w: int) -> None:
    """Resolution-dependent layout policy declared in the style manifest.

    ``content_inset_percent`` keeps cards off the glass after a horizontal
    stretch; ``content_grids`` recomputes fixed-width template cards so they
    fill the available columns. Both are inert at the design width.
    """
    if not isinstance(cfg, dict) or panel_w <= design_w:
        return
    percent = cfg.get("content_inset_percent")
    mains = list(cfg.get("content_mains") or [])
    grids = list(cfg.get("content_grids") or [])
    if percent is None and not grids:
        return

    inset = 0
    if percent is not None:
        inset = max(1, _round(panel_w * float(percent) / 100.0))
        pad = f"{inset}dp"
        for screen_path in sorted((out_dir / "screens").glob("*.json")):
            data = json.loads(screen_path.read_text(encoding="utf-8"))
            changed = False
            for node_id in mains:
                node = _find_id(data, node_id)
                if node is None:
                    continue
                style = node.setdefault("style", {})
                style["paddingLeft"] = pad
                style["paddingRight"] = pad
                changed = True
            if changed:
                screen_path.write_text(
                    json.dumps(data, ensure_ascii=False, indent=2) + "\n",
                    encoding="utf-8",
                )

    content_w = panel_w - 2 * inset
    for grid in grids:
        screen = grid.get("screen")
        list_id = grid.get("list_id")
        cols = int(grid.get("cols") or 1)
        templates = list(grid.get("templates") or [])
        if not screen or not list_id or cols < 1:
            continue
        screen_path = out_dir / screen
        if not screen_path.is_file():
            continue
        data = json.loads(screen_path.read_text(encoding="utf-8"))
        list_node = _find_id(data, list_id) or {}
        gap = _parse_dp((list_node.get("layout") or {}).get("gap"))
        width = (content_w - (cols - 1) * gap) // cols
        for name in templates:
            template_path = out_dir / "templates" / name
            if not template_path.is_file():
                continue
            tdata = json.loads(template_path.read_text(encoding="utf-8"))
            tdata.setdefault("node", {}).setdefault("placement", {})[
                "width"
            ] = f"{width}dp"
            template_path.write_text(
                json.dumps(tdata, ensure_ascii=False, indent=2) + "\n",
                encoding="utf-8",
            )


def expand_style(
    source_dir: Path,
    out_dir: Path,
    *,
    style_id: str,
    design_w: int,
    design_h: int,
    panel_w: int,
    panel_h: int,
    variant: dict | None = None,
) -> dict:
    """Write an absolute dp/sp copy of *source_dir* into *out_dir*.

    Returns the expanded manifest (also written to ``out_dir/manifest.json``).
    """
    if out_dir.exists():
        shutil.rmtree(out_dir)
    shutil.copytree(source_dir, out_dir)

    manifest_path = source_dir / "manifest.json"
    source_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    expand_cfg = source_manifest.get("expand") or {}

    sx = panel_w / design_w
    sy = panel_h / design_h
    su = min(sx, sy)

    expanded_manifest: dict = {}
    for path in sorted(out_dir.rglob("*.json")):
        rel = path.relative_to(out_dir).as_posix()
        if _skip(rel):
            continue
        data = json.loads(path.read_text(encoding="utf-8"))
        is_manifest = rel == "manifest.json"
        expanded = expand_value(data, sx, sy, su, as_number=is_manifest)
        if is_manifest:
            for key in IDENTITY_KEYS:
                if variant and isinstance(variant.get(key), str) and variant[key]:
                    expanded[key] = variant[key]
            expanded["id"] = style_id
            expanded.pop("design", None)
            expanded.pop("expand", None)
            expanded_manifest = expanded
        path.write_text(
            json.dumps(expanded, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )

    apply_expand_rules(out_dir, expand_cfg, panel_w, design_w)
    return expanded_manifest


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--style", help="style id from ui_styles/index.json")
    ap.add_argument("--panel-w", type=int, help="target panel width override")
    ap.add_argument("--panel-h", type=int, help="target panel height override")
    ap.add_argument("--out", type=Path, help="write expanded style tree here")
    args = ap.parse_args(argv)
    if not args.style:
        ap.error("--style is required")
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import lcd_ui_style

    if args.out:
        manifest = lcd_ui_style.expand_to(
            args.style, args.out, panel_w=args.panel_w, panel_h=args.panel_h
        )
        print(f"wrote {args.out} ({manifest.get('id')})")
        return 0
    style_dir, _shared, manifest = lcd_ui_style.resolve(
        args.style, panel_w=args.panel_w, panel_h=args.panel_h
    )
    print(style_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
