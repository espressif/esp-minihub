# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Stage downloadable HTML extras: type catalog and L3 module SDK zip.

Sphinx ``html_static_path`` ships ``_static/catalog/`` and
``_static/module_sdk.zip``. Do not edit staged copies.
"""

from __future__ import annotations

import io
import zipfile
from pathlib import Path

from minihub_figure_kit import write_asset

_DOCS_DIR = Path(__file__).resolve().parents[1]
_REPO = _DOCS_DIR.parent
_WIDGET = _REPO / "components" / "minihub_device_widget"


def _zip_entry(zf: zipfile.ZipFile, src: Path, rel: str, data: bytes) -> None:
    # Keep executable modes, but don't include filesystem timestamps in the zip.
    entry = zipfile.ZipInfo(rel)
    entry.external_attr = src.stat().st_mode << 16
    zf.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)


def stage_catalog_assets(static_root: Path = _DOCS_DIR / "_static") -> Path:
    """Refresh the staged catalog from the widget component."""
    staged = static_root / "catalog"
    model_dir = _WIDGET / "model"
    if not model_dir.is_dir():
        raise FileNotFoundError(f"type catalog missing: {model_dir}")

    sources = {f"model/{csv.name}": csv for csv in sorted(model_dir.glob("*.csv"))}
    images = _WIDGET / "images" / "devices"
    sources.update((f"images/devices/{svg.name}", svg) for svg in sorted(images.glob("*.svg")))

    zip_path = static_root / "catalog.zip"
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zf:
        for rel, src in sorted(sources.items()):
            data = src.read_bytes()
            write_asset(staged / rel, data)
            _zip_entry(zf, src, rel, data)
    for path in staged.rglob("*"):
        if (not path.name.startswith(".minihub-stage-") and path.is_file()
                and path.relative_to(staged).as_posix() not in sources):
            path.unlink(missing_ok=True)
    write_asset(zip_path, archive.getvalue())
    return staged


_SDK_SRC = _DOCS_DIR / "module_sdk"


def stage_module_sdk_zip(static_root: Path = _DOCS_DIR / "_static") -> Path:
    """Pack Plugin SDK headers, cmake, and pack scripts (same layout as docs/module_sdk/)."""
    include = _SDK_SRC / "include"
    if not include.is_dir():
        raise FileNotFoundError(f"module SDK missing: {include}")

    archive = io.BytesIO()
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zf:
        extra = (
            _SDK_SRC / "README.md",
            _SDK_SRC / "host_export_allowlist.json",
            _SDK_SRC / "minihub_plugin_standalone.cmake",
            _SDK_SRC / "pack_store_module.py",
            _SDK_SRC / "store_paths.py",
            _SDK_SRC / "sync_store_catalog.py",
            _SDK_SRC / "build_plugin_standalone.py",
        )
        for src in extra:
            real = src.resolve()
            if not real.is_file():
                raise FileNotFoundError(f"module SDK zip missing {src}")
            # Git tree may symlink pack_*.py → tools/; zip always stores the file body.
            _zip_entry(zf, real, f"module_sdk/{src.name}", real.read_bytes())
        for path in sorted(_SDK_SRC.rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(_SDK_SRC).as_posix()
            if rel.startswith("include/") or rel.startswith("templates/"):
                _zip_entry(zf, path, f"module_sdk/{rel}", path.read_bytes())
    return write_asset(static_root / "module_sdk.zip", archive.getvalue())
