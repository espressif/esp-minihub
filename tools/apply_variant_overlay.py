#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Update only `board:` and `features:` in application/<app>/manifest.yml.

Called by tools/apply_sdkconfig_variant.sh: a variant yml is a board/features
overlay, not a full manifest replacement, so component dependencies, comments
and formatting in manifest.yml stay intact.

Usage: apply_variant_overlay.py <variant.yml> <manifest.yml>
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import yaml


def apply_overlay(variant_path: Path, manifest_path: Path) -> None:
    recipe = yaml.safe_load(variant_path.read_text(encoding="utf-8")) or {}
    board = str(recipe.get("board") or "").strip()
    features = list(recipe.get("features") or [])
    if not board or not features:
        raise SystemExit(f"{variant_path}: variant must define board and features")

    lines = manifest_path.read_text(encoding="utf-8").splitlines(keepends=True)
    out: list[str] = []
    i = 0
    done_board = done_features = False
    while i < len(lines):
        line = lines[i]
        if not done_board and re.match(r"^board\s*:", line):
            out.append(f"board: {board}\n")
            done_board = True
            i += 1
            continue
        if not done_features and re.match(r"^features\s*:", line):
            out.append("features:\n")
            out.extend(f"- {f}\n" for f in features)
            done_features = True
            i += 1
            while i < len(lines):
                s = lines[i]
                if re.match(r"^\s*-\s", s) or (s.strip().startswith("#") and s[:1] in (" ", "\t")):
                    i += 1
                else:
                    break
            continue
        out.append(line)
        i += 1

    if not (done_board and done_features):
        insert: list[str] = []
        if not done_board:
            insert.append(f"board: {board}\n")
        if not done_features:
            insert.append("features:\n")
            insert.extend(f"- {f}\n" for f in features)
        idx = next((j + 1 for j, line in enumerate(out)
                    if line.startswith("partition_table:")), None)
        if idx is None:
            if out and out[-1].strip():
                out.append("\n")
            out.extend(insert)
        else:
            if out[idx - 1].strip():
                insert.insert(0, "\n")
            out[idx:idx] = insert

    manifest_path.write_text("".join(out), encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: apply_variant_overlay.py <variant.yml> <manifest.yml>")
    apply_overlay(Path(sys.argv[1]), Path(sys.argv[2]))
