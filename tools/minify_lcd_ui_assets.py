#!/usr/bin/env python3
"""Stage LCD UI assets into littlefs / deploy trees.

Source layout
  ui_styles/_shared/     fonts, icons, i18n constants (not owned by a style)
  ui_styles/<style>/     screens, theme, flows, contract, root.json

On-device layout (/data/ui)
  shared/                copy of _shared (minus build-only files)
  styles/<style>/        style-only tree; root.json shared asset refs rewritten
                         to absolute /data/ui/shared/... paths
  active.json            { "style", "version", "shared_version" }

Deploy layout (store)
  LCD_UI/_shared/v<ver>/                 panel-independent shared assets
  LCD_UI/<style>/v<ver>/                 baseline (design panel) style files
  LCD_UI/<style>/v<ver>/<W>x<H>/         style expanded for another panel

Devices request GET /api/ui?style=<id>&panel=<W>x<H>; the server answers with
the matching style and panel tree and falls back to the baseline when that
panel is not published. The baseline stays at v<ver>/ so older firmware (no
panel= query) keeps working.
"""
from __future__ import annotations

import argparse
import json
import pathlib
import re
import shutil
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

# Relative paths that live only under _shared and are listed from style root.json.
_SHARED_ROOT_ASSETS = {
    "assets/device_icons.json",
    "assets/status_icons.json",
    "constants/i18n_zh.json",
    "constants/i18n_en.json",
}

_SKIP_NAMES = {
    "i18n/strings.json",  # build-time dictionary only
    # ui_contract.json is shipped in the pack: the firmware resolves baked
    # view/action paths through the active pack's own contract at runtime.
    "index.json",
    "release_notes.txt",
    "device_icon_ids.inc",
}


def _canonical_version(raw: str) -> str:
    v = (raw or "").strip()
    if len(v) >= 2 and (v[0] == "v" or v[0] == "V") and v[1].isdigit():
        return v[1:]
    return v


def _should_skip(rel: pathlib.Path) -> bool:
    posix = rel.as_posix()
    if any(part == ".stamp" or part.endswith(".stamp") or part == ".DS_Store"
           for part in rel.parts):
        return True
    if posix in _SKIP_NAMES:
        return True
    if rel.name == "device_icon_ids.inc":
        return True
    return False


def _copy_tree(src: pathlib.Path, dst: pathlib.Path, quiet: bool,
               *, keep_manifest: bool = False) -> int:
    """Copy/minify src → dst. Returns number of JSON files minified."""
    if dst.exists():
        shutil.rmtree(dst)
    dst.mkdir(parents=True)
    minified = 0
    if not src.is_dir():
        return 0
    for path in sorted(src.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(src)
        posix = rel.as_posix()
        if _should_skip(rel):
            continue
        if posix == "manifest.json" and not keep_manifest:
            continue
        out = dst / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        if path.suffix == ".json":
            data = json.loads(path.read_text(encoding="utf-8"))
            out.write_text(
                json.dumps(data, ensure_ascii=False, separators=(",", ":")),
                encoding="utf-8",
            )
            minified += 1
        else:
            shutil.copy2(path, out)
    if not quiet:
        print(f"minified {minified} JSON assets -> {dst}")
    return minified


def _rewrite_root_shared_refs(root_path: pathlib.Path) -> None:
    """Point shared assets at /data/ui/shared/... so Brookesia can load them."""
    if not root_path.is_file():
        return
    data = json.loads(root_path.read_text(encoding="utf-8"))

    def rewrite_list(items: list) -> list:
        out = []
        for item in items:
            if isinstance(item, str) and item in _SHARED_ROOT_ASSETS:
                out.append("/data/ui/shared/" + item)
            else:
                out.append(item)
        return out

    if isinstance(data.get("assets"), list):
        data["assets"] = rewrite_list(data["assets"])
    for variant in data.get("variants") or []:
        if isinstance(variant, dict) and isinstance(variant.get("assets"), list):
            variant["assets"] = rewrite_list(variant["assets"])
    root_path.write_text(
        json.dumps(data, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )


def stage_device_tree(style_src: pathlib.Path, shared_src: pathlib.Path | None,
                      dst_ui: pathlib.Path, style_id: str, style_ver: str,
                      shared_ver: str, quiet: bool) -> None:
    """Write /data/ui with one style (compat wrapper)."""
    stage_device_tree_multi(
        [(style_src, style_id, style_ver)],
        shared_src,
        dst_ui,
        default_id=style_id,
        shared_ver=shared_ver,
        quiet=quiet,
    )


def stage_device_tree_multi(
    styles: list[tuple[pathlib.Path, str, str]],
    shared_src: pathlib.Path | None,
    dst_ui: pathlib.Path,
    *,
    default_id: str,
    shared_ver: str,
    quiet: bool,
) -> None:
    """Write /data/ui with shared/ + styles/<id>/ + active.json for *default_id*."""
    if not styles:
        raise SystemExit("stage_device_tree_multi: no styles to pack")
    ids = [sid for _, sid, _ in styles]
    if default_id not in ids:
        raise SystemExit(
            f"default style {default_id!r} is not in PACK list {ids}"
        )
    if dst_ui.exists():
        shutil.rmtree(dst_ui)
    dst_ui.mkdir(parents=True)

    shared_dst = dst_ui / "shared"
    if shared_src and shared_src.is_dir():
        _copy_tree(shared_src, shared_dst, quiet, keep_manifest=False)
        if shared_ver:
            (shared_dst / "version.txt").write_text(shared_ver + "\n", encoding="utf-8")

    default_ver = ""
    for style_src, style_id, style_ver in styles:
        style_dst = dst_ui / "styles" / style_id
        _copy_tree(style_src, style_dst, quiet, keep_manifest=True)
        _rewrite_root_shared_refs(style_dst / "root.json")
        if style_ver:
            (style_dst / "version.txt").write_text(style_ver + "\n", encoding="utf-8")
        if style_id == default_id:
            default_ver = style_ver or ""

    active = {
        "style": default_id,
        "version": default_ver,
        "shared_version": shared_ver or "",
    }
    (dst_ui / "active.json").write_text(
        json.dumps(active, ensure_ascii=False, separators=(",", ":")) + "\n",
        encoding="utf-8",
    )
    if default_ver:
        (dst_ui / "version.txt").write_text(default_ver + "\n", encoding="utf-8")
    if not quiet:
        print(
            f"active -> style={default_id} version={default_ver} shared={shared_ver} "
            f"packed={','.join(ids)}"
        )


def _repo_styles_root() -> pathlib.Path:
    return pathlib.Path(__file__).resolve().parent.parent / "components" / "minihub_lcd" / "ui_styles"


def _parse_panels(text: str) -> list[tuple[int, int]]:
    out: list[tuple[int, int]] = []
    for raw in (text or "").split(","):
        tok = raw.strip().lower()
        if not tok:
            continue
        m = re.fullmatch(r"(\d+)x(\d+)", tok)
        if not m:
            raise SystemExit(f"invalid --panels entry {raw!r}; expected WxH")
        pair = (int(m.group(1)), int(m.group(2)))
        if pair not in out:
            out.append(pair)
    return out


def _panel_token(pair: tuple[int, int]) -> str:
    return f"{pair[0]}x{pair[1]}"


def stage_deploy_style(style_src: pathlib.Path, deploy: pathlib.Path,
                       style_id: str, style_ver: str, quiet: bool,
                       notes: pathlib.Path | None,
                       panel: str | None = None) -> pathlib.Path:
    base = deploy / "LCD_UI" / style_id / f"v{style_ver}"
    out = base / panel if panel else base
    _copy_tree(style_src, out, quiet, keep_manifest=True)
    # Deploy style packs keep relative asset names; devices rewrite on apply,
    # or OTA apply reuses the same rewrite. Do rewrite here so a direct copy
    # onto the board still works.
    _rewrite_root_shared_refs(out / "root.json")
    (out / "version.txt").write_text(style_ver + "\n", encoding="utf-8")
    if notes and notes.is_file():
        shutil.copy2(notes, out / "release_notes.txt")
    if not quiet:
        print(f"published LCD UI [{style_id}] -> {out}")
    return out


def stage_deploy_shared(shared_src: pathlib.Path, deploy: pathlib.Path,
                        shared_ver: str, quiet: bool) -> pathlib.Path:
    out = deploy / "LCD_UI" / "_shared" / f"v{shared_ver}"
    _copy_tree(shared_src, out, quiet, keep_manifest=False)
    (out / "version.txt").write_text(shared_ver + "\n", encoding="utf-8")
    if not quiet:
        print(f"published LCD UI [_shared] -> {out}")
    return out


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", help="selected ui_styles/<style> directory (single-style mode)")
    ap.add_argument("--shared", help="ui_styles/_shared asset tree")
    ap.add_argument("--dst", help="littlefs image ui/ directory (/data/ui)")
    ap.add_argument("--deploy-root", help="write LCD_UI/<style|/_shared>/v<ver>/ under deploy root")
    ap.add_argument("--ui-version", default="", help="style bundle version (single-style / override)")
    ap.add_argument("--shared-version", default="", help="shared bundle version (default: ui-version)")
    ap.add_argument("--style", help="style id (single-style mode)")
    ap.add_argument(
        "--styles",
        help="comma-separated PACK style ids for --dst multi-pack (needs --styles-root)",
    )
    ap.add_argument(
        "--styles-root",
        help="ui_styles/ directory containing <id>/ for each --styles entry",
    )
    ap.add_argument(
        "--default-style",
        help="active.json style id for multi-pack (must be in --styles)",
    )
    ap.add_argument("--panel-w", type=int, help="target panel width for relative styles")
    ap.add_argument("--panel-h", type=int, help="target panel height for relative styles")
    ap.add_argument(
        "--panels",
        help="comma-separated WxH panels to publish under --deploy-root "
        "(e.g. 800x480,1024x600); the style's design panel becomes v<ver>/ "
        "and other panels v<ver>/<W>x<H>/",
    )
    ap.add_argument("--notes", help="optional release_notes.txt for the style bundle")
    ap.add_argument("--shared-only", action="store_true",
                    help="only publish LCD_UI/_shared/v<ver>/ (needs --deploy-root --shared)")
    ap.add_argument("-q", "--quiet", action="store_true")
    args = ap.parse_args(argv)

    shared = pathlib.Path(args.shared) if args.shared else None
    style_ver = _canonical_version(args.ui_version) if args.ui_version else ""
    shared_ver = _canonical_version(args.shared_version) if args.shared_version else style_ver

    if args.shared_only:
        if not args.deploy_root or shared is None:
            ap.error("--shared-only needs --deploy-root and --shared")
        if not shared_ver:
            ap.error("--shared-only needs --shared-version or --ui-version")
        stage_deploy_shared(shared, pathlib.Path(args.deploy_root), shared_ver, args.quiet)
        return 0

    if not args.dst and not args.deploy_root:
        ap.error("need --dst and/or --deploy-root")

    if args.styles:
        if not args.dst:
            ap.error("--styles multi-pack currently requires --dst")
        if not args.styles_root:
            ap.error("--styles needs --styles-root")
        if not args.default_style:
            ap.error("--styles needs --default-style")
        root = pathlib.Path(args.styles_root)
        repo_root = pathlib.Path(__file__).resolve().parent.parent / "components" / "minihub_lcd" / "ui_styles"
        use_resolver = root.resolve() == repo_root.resolve()
        if use_resolver:
            import lcd_ui_style

        packed: list[tuple[pathlib.Path, str, str]] = []
        for sid in [s.strip() for s in args.styles.split(",") if s.strip()]:
            if use_resolver:
                sdir, _shared, manifest = lcd_ui_style.resolve(
                    sid, panel_w=args.panel_w, panel_h=args.panel_h)
                if not (sdir / "root.json").is_file():
                    raise SystemExit(f"PACK style missing root.json: {sdir}")
            else:
                sdir = root / sid
                if not (sdir / "root.json").is_file():
                    raise SystemExit(f"PACK style missing root.json: {sdir}")
                man = sdir / "manifest.json"
                manifest = {}
                if man.is_file():
                    manifest = json.loads(man.read_text(encoding="utf-8"))
            ver = style_ver
            if not ver:
                ver = _canonical_version(str(manifest.get("version", "")))
            packed.append((sdir, sid, ver))
        if not shared_ver and packed:
            shared_ver = packed[0][2]
        stage_device_tree_multi(
            packed, shared, pathlib.Path(args.dst),
            default_id=args.default_style, shared_ver=shared_ver, quiet=args.quiet,
        )
        return 0

    if not args.src:
        ap.error("--src is required unless --shared-only / --styles")
    if not args.style:
        ap.error("--style is required")

    src = pathlib.Path(args.src)

    if args.dst:
        stage_device_tree(src, shared, pathlib.Path(args.dst), args.style,
                          style_ver, shared_ver, args.quiet)

    if args.deploy_root:
        if not style_ver:
            ap.error("--deploy-root requires --ui-version")
        deploy = pathlib.Path(args.deploy_root)
        notes = pathlib.Path(args.notes) if args.notes else None
        panels = _parse_panels(args.panels) if args.panels else []
        if panels:
            import lcd_ui_style

            repo_styles = _repo_styles_root()
            in_repo = (
                args.style in lcd_ui_style.available_styles()
                and ((repo_styles / args.style / "manifest.json").is_file()
                     or (repo_styles / args.style / "variant.json").is_file())
            )
            if not in_repo:
                ap.error("--panels needs a bundled style from components/minihub_lcd/ui_styles")
            _sid, _shared_repo, src_manifest = lcd_ui_style.resolve_source(args.style)
            design = src_manifest.get("design") or {}
            design_pair = (int(design["w"]), int(design["h"]))
            # Stage the design panel first: it owns v<ver>/ and _copy_tree()
            # clears that directory before writing.
            if design_pair in panels:
                panels.remove(design_pair)
            panels.insert(0, design_pair)
            for pw, ph in panels:
                sdir, _, _manifest = lcd_ui_style.resolve(args.style, panel_w=pw, panel_h=ph)
                if (pw, ph) == design_pair:
                    stage_deploy_style(sdir, deploy, args.style, style_ver, args.quiet, notes)
                else:
                    stage_deploy_style(sdir, deploy, args.style, style_ver, args.quiet, notes,
                                       panel=_panel_token((pw, ph)))
        else:
            stage_deploy_style(src, deploy, args.style, style_ver, args.quiet, notes)
        if shared and shared.is_dir() and shared_ver:
            stage_deploy_shared(shared, deploy, shared_ver, args.quiet)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
