#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Resolve a bundled LCD UI style into its runtime/deploy asset directories.

Pictures, fonts and the i18n dictionary are shared by every style; each style
owns its own screens, flows, templates, theme, root document and contract.

Design-relative styles (a manifest with ``design``) and panel variants (a
``variant.json`` with ``base`` + ``panel``) are expanded to absolute dp/sp into
``build/lcd_ui_styles/<style>-<W>x<H>/`` on demand. Legacy absolute styles
return their source directory unchanged. Consumers always read the resolved
directory; only the editor edits ``source_dir``.

CLI examples::

    python3 tools/lcd_ui_style.py list
    python3 tools/lcd_ui_style.py --style aurora root
    python3 tools/lcd_ui_style.py --style obsidian --panel-w 1024 --panel-h 600 dir
    python3 tools/lcd_ui_style.py --style obsidian version
"""
from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LCD = ROOT / "components" / "minihub_lcd"
STYLES_DIR = LCD / "ui_styles"
SHARED_DIR = STYLES_DIR / "_shared"
INDEX = STYLES_DIR / "index.json"
DEFAULT_STYLE = "halo"
ENV_STYLE = "MINIHUB_LCD_UI_STYLE"
GENERATED_ROOT = ROOT / "build" / "lcd_ui_styles"
IDENTITY_KEYS = ("id", "name", "name_zh", "description", "description_zh", "version")


class StyleError(RuntimeError):
    pass


def _read_json(path: Path) -> dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise StyleError(f"cannot read {path}: {exc}") from exc


def available_styles() -> list[str]:
    return list(_read_json(INDEX).get("styles", []))


def _style_id(style: str | None) -> str:
    sid = (style or os.environ.get(ENV_STYLE) or DEFAULT_STYLE).strip()
    if not sid:
        sid = DEFAULT_STYLE
    if sid not in available_styles():
        raise StyleError(
            f"unknown LCD UI style '{sid}'; available: {', '.join(available_styles())}"
        )
    return sid


def _spec(style: str | None) -> tuple[str, dict]:
    sid = _style_id(style)
    style_dir = STYLES_DIR / sid
    variant_path = style_dir / "variant.json"
    if variant_path.is_file():
        variant = _read_json(variant_path)
        if variant.get("id") != sid:
            raise StyleError(
                f"{variant_path} has id '{variant.get('id')}', expected '{sid}'"
            )
        base = str(variant.get("base") or "")
        base_dir = STYLES_DIR / base
        if not base or base not in available_styles() or not (base_dir / "manifest.json").is_file():
            raise StyleError(f"{variant_path}: unknown or incomplete base style '{base}'")
        base_manifest = _read_json(base_dir / "manifest.json")
        if base_manifest.get("id") != base:
            raise StyleError(
                f"{base_dir / 'manifest.json'} has id '{base_manifest.get('id')}', expected '{base}'"
            )
        design = base_manifest.get("design") or {}
        dw, dh = _dim(design.get("w")), _dim(design.get("h"))
        if dw is None or dh is None:
            raise StyleError(f"{base_dir / 'manifest.json'} needs design.w/h for a variant")
        panel = variant.get("panel") or {}
        pw = _dim(panel.get("w")) or dw
        ph = _dim(panel.get("h")) or dh
        merged = dict(base_manifest)
        for key in IDENTITY_KEYS:
            if isinstance(variant.get(key), str) and variant[key]:
                merged[key] = variant[key]
        merged["id"] = sid
        return sid, {
            "relative": True,
            "source_dir": base_dir,
            "variant": variant,
            "source_manifest": merged,
            "design": (dw, dh),
            "panel": (pw, ph),
        }

    manifest_path = style_dir / "manifest.json"
    if not manifest_path.is_file():
        raise StyleError(f"{style_dir} has no manifest.json or variant.json")
    manifest = _read_json(manifest_path)
    if manifest.get("id") != sid:
        raise StyleError(
            f"{manifest_path} has id '{manifest.get('id')}', expected '{sid}'"
        )
    design = manifest.get("design")
    if isinstance(design, dict):
        dw, dh = _dim(design.get("w")), _dim(design.get("h"))
        if dw is None or dh is None:
            raise StyleError(f"{manifest_path}: design.w/h must be positive ints")
        return sid, {
            "relative": True,
            "source_dir": style_dir,
            "variant": None,
            "source_manifest": manifest,
            "design": (dw, dh),
            "panel": (dw, dh),
        }
    return sid, {
        "relative": False,
        "source_dir": style_dir,
        "variant": None,
        "source_manifest": manifest,
        "design": None,
        "panel": None,
    }


def _dim(value) -> int | None:
    if isinstance(value, bool) or not isinstance(value, int) or value < 1:
        return None
    return value


def _panel(spec: dict, panel_w: int | None, panel_h: int | None) -> tuple[int, int]:
    pw, ph = spec["panel"]
    if panel_w is not None:
        pw = int(panel_w)
    if panel_h is not None:
        ph = int(panel_h)
    if pw < 1 or ph < 1:
        raise StyleError(f"invalid panel size {pw}x{ph}")
    return pw, ph


def expand_to(
    style: str | None,
    out_dir: Path,
    *,
    panel_w: int | None = None,
    panel_h: int | None = None,
) -> dict:
    """Expand *style* into *out_dir* (absolute dp/sp) and return its manifest."""
    sid, spec = _spec(style)
    if not spec["relative"]:
        raise StyleError(f"style '{sid}' is absolute/legacy and needs no expansion")
    dw, dh = spec["design"]
    pw, ph = _panel(spec, panel_w, panel_h)
    from expand_lcd_ui_style import expand_style

    return expand_style(
        spec["source_dir"],
        out_dir,
        style_id=sid,
        design_w=dw,
        design_h=dh,
        panel_w=pw,
        panel_h=ph,
        variant=spec["variant"],
    )


def _signature(sid: str, spec: dict, pw: int, ph: int) -> str:
    h = hashlib.sha256()
    dw, dh = spec["design"]
    h.update(f"v1|{sid}|{dw}x{dh}|{pw}x{ph}|".encode("utf-8"))
    expander = Path(__file__).with_name("expand_lcd_ui_style.py")
    h.update(expander.read_bytes())
    files = sorted(p for p in spec["source_dir"].rglob("*") if p.is_file())
    for path in files:
        rel = path.relative_to(spec["source_dir"]).as_posix()
        h.update(rel.encode("utf-8") + b"\0")
        h.update(path.read_bytes())
    if spec["variant"] is not None:
        h.update(b"variant\0")
        h.update(json.dumps(spec["variant"], sort_keys=True).encode("utf-8"))
    return h.hexdigest()


def _expand_cached(sid: str, spec: dict, pw: int, ph: int) -> tuple[Path, dict]:
    cache_root = GENERATED_ROOT
    cache_root.mkdir(parents=True, exist_ok=True)
    stem = f"{sid}-{pw}x{ph}"
    cache_dir = cache_root / stem
    sig_path = cache_root / f".{stem}.sig"
    lock_path = cache_root / f".{stem}.lock"
    sig = _signature(sid, spec, pw, ph)
    with open(lock_path, "w", encoding="utf-8") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        try:
            manifest_path = cache_dir / "manifest.json"
            if (sig_path.is_file() and manifest_path.is_file()
                    and sig_path.read_text(encoding="utf-8") == sig):
                return cache_dir, _read_json(manifest_path)
            tmp = cache_root / f".{stem}.{os.getpid()}.tmp"
            dw, dh = spec["design"]
            from expand_lcd_ui_style import expand_style

            expand_style(
                spec["source_dir"],
                tmp,
                style_id=sid,
                design_w=dw,
                design_h=dh,
                panel_w=pw,
                panel_h=ph,
                variant=spec["variant"],
            )
            if cache_dir.exists():
                shutil.rmtree(cache_dir)
            os.replace(tmp, cache_dir)
            sig_path.write_text(sig, encoding="utf-8")
            return cache_dir, _read_json(cache_dir / "manifest.json")
        finally:
            fcntl.flock(lock, fcntl.LOCK_UN)


def resolve(
    style: str | None = None,
    *,
    panel_w: int | None = None,
    panel_h: int | None = None,
    expand: bool = True,
) -> tuple[Path, Path, dict]:
    """Return (style_dir, shared_dir, manifest) for *style*.

    Relative/variant styles resolve to their expanded absolute directory;
    absolute legacy styles return their source directory.
    """
    sid, spec = _spec(style)
    if not spec["relative"]:
        return spec["source_dir"], SHARED_DIR, spec["source_manifest"]
    if not expand:
        return spec["source_dir"], SHARED_DIR, spec["source_manifest"]
    pw, ph = _panel(spec, panel_w, panel_h)
    style_dir, manifest = _expand_cached(sid, spec, pw, ph)
    if manifest.get("id") != sid:
        raise StyleError(f"expanded manifest id '{manifest.get('id')}', expected '{sid}'")
    return style_dir, SHARED_DIR, manifest


def resolve_source(style: str | None = None) -> tuple[Path, Path, dict]:
    """Return the hand-edited source tree (base source for a variant)."""
    sid, spec = _spec(style)
    manifest = dict(spec["source_manifest"])
    manifest.setdefault("id", sid)
    return spec["source_dir"], SHARED_DIR, manifest


def bundle_version(style: str | None = None, override: str | None = None) -> str:
    """Version stamped into version.txt and the release bundle name."""
    raw = (override or "").strip()
    if raw:
        return raw.lstrip("vV")
    return str(resolve(style)[2].get("version", "0.0.0"))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--style", help=f"style id (default: ${ENV_STYLE} or {DEFAULT_STYLE})")
    ap.add_argument("--panel-w", type=int, help="target panel width override")
    ap.add_argument("--panel-h", type=int, help="target panel height override")
    ap.add_argument(
        "field",
        nargs="?",
        choices=("list", "root", "shared", "version", "name", "manifest", "dir", "source"),
    )
    args = ap.parse_args(argv)

    field = args.field or ("list" if not args.style else "root")
    if field == "list":
        for sid in available_styles():
            print(sid)
        return 0
    if field == "source":
        style_dir, _shared, manifest = resolve_source(args.style)
        print(style_dir)
        return 0
    style_dir, shared_dir, manifest = resolve(
        args.style, panel_w=args.panel_w, panel_h=args.panel_h
    )
    if field == "root":
        print(style_dir / "root.json")
    elif field == "dir":
        print(style_dir)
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
