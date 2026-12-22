# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Stamp the product chip into Espressif docs URLs.

MiniHub HTML is built as ``generic``, so Sphinx ``idf_target`` is not the
firmware chip. RST writes ``|idf_target|``; substitutions are not parsed
inside hyperlink URIs, so the token is replaced on ``source-read``.
"""

from __future__ import annotations

import os
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def product_idf_target() -> str:
    override = os.environ.get("MINIHUB_DOCS_IDF_TARGET", "").strip()
    if override:
        if not re.fullmatch(r"[a-z0-9]+", override):
            raise SystemExit(f"docs: invalid MINIHUB_DOCS_IDF_TARGET {override!r}")
        return override
    script = ROOT / "tools" / "build_firmware.py"
    if not script.is_file():
        raise SystemExit(f"docs: {script} not found, cannot stamp the IDF target")
    text = script.read_text(encoding="utf-8")
    m = re.search(r"export IDF_TARGET=([a-z0-9]+)", text)
    if not m:
        raise SystemExit("docs: no `export IDF_TARGET=` in tools/build_firmware.py")
    return m.group(1)


def _replace_idf_target(app, docname, source):
    source[0] = source[0].replace("|idf_target|", app.config.minihub_idf_target)


def setup(app):
    app.add_config_value("minihub_idf_target", product_idf_target(), "env", types=[str])
    app.connect("source-read", _replace_idf_target)
    return {"parallel_read_safe": True, "parallel_write_safe": True}
