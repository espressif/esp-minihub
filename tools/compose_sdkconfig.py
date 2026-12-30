# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Compose SDKCONFIG_DEFAULTS from shared + per-app sdkconfig fragments.

Product = application/<app>/ folder (MINIHUB_APP), e.g. minihub.
Each product has one recipe: application/<app>/manifest.yml (`board:` + `features:`).
Optional HW recipes: configs/sdkconfig/variants/*.yml (board/features overlays
applied to manifest.yml by tools/apply_sdkconfig_variant.sh).
"""

from __future__ import annotations

import os
import sys
from pathlib import Path
from typing import Any

try:
    import yaml
except ImportError:  # pragma: no cover
    yaml = None  # type: ignore

SHARED_DIR = "configs/sdkconfig"
APP_SDK_REL = "configs/sdkconfig"  # under application/<app>/
STACKS_GEN_REL = "cmake/generated/sdkconfig_stacks.gen"
BOARD_IDS_REL = "configs/sdkconfig/board_ids.yml"
BOARD_DEFAULTS_GEN_REL = "cmake/generated/minihub_board.defaults"


def app_sdk_dir(project_root: Path, app_name: str) -> Path:
    return project_root / "application" / app_name / APP_SDK_REL


def shared_sdk_dir(project_root: Path) -> Path:
    return project_root / SHARED_DIR


def load_app_recipe(project_root: Path, app_name: str) -> dict[str, Any]:
    """Load board + features from application/<app>/manifest.yml."""
    path = project_root / "application" / app_name / "manifest.yml"
    if not path.is_file():
        raise FileNotFoundError(
            f"Missing product manifest for {app_name!r}: {path}"
        )
    if yaml is None:
        raise RuntimeError("PyYAML required: pip install pyyaml")
    data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    if not isinstance(data, dict):
        raise ValueError(f"Invalid recipe file: {path}")
    return data


def _feature_candidates(app_name: str, name: str) -> tuple[str, str, str]:
    """Return (label, shared path, product path) for one feature name."""
    if name in ("generated/stacks.gen", "stacks.gen", STACKS_GEN_REL):
        return name, STACKS_GEN_REL, ""
    if name in ("common", "memory"):
        return name, f"{SHARED_DIR}/{name}.defaults", (
            f"application/{app_name}/{APP_SDK_REL}/{name}.defaults"
        )
    key = name
    for prefix in ("feature/", "stack/", "shared/"):
        if key.startswith(prefix):
            key = key[len(prefix) :]
            break
    return (
        key,
        f"{SHARED_DIR}/feature/{key}.defaults",
        f"application/{app_name}/{APP_SDK_REL}/feature/{key}.defaults",
    )


def feature_layers(project_root: Path, app_name: str, name: str) -> list[str]:
    """Files for one feature, lowest priority first.

    The file name only groups symbols for people. When both the shared
    fragment and the product fragment exist, both are loaded. The product
    file comes later, so a CONFIG_* line in it replaces the same symbol from
    the shared file. A symbol that only the shared file sets is kept.
    """
    key, shared_rel, app_rel = _feature_candidates(app_name, name)
    if name in ("generated/stacks.gen", "stacks.gen", STACKS_GEN_REL):
        return [STACKS_GEN_REL]
    layers: list[str] = []
    if (project_root / shared_rel).is_file():
        layers.append(shared_rel)
    if app_rel and (project_root / app_rel).is_file():
        layers.append(app_rel)
    if not layers:
        raise FileNotFoundError(
            f"sdkconfig feature {key!r} not found for app={app_name!r} "
            f"(tried {app_rel} and {shared_rel})"
        )
    return layers


def feature_to_path(project_root: Path, app_name: str, name: str) -> str:
    """Highest-priority fragment for one feature (product file when it exists)."""
    return feature_layers(project_root, app_name, name)[-1]


def feature_exists(project_root: Path, app_name: str, name: str) -> bool:
    """True when a feature fragment exists in shared or product sdkconfig."""
    key, shared_rel, app_rel = _feature_candidates(app_name, name)
    if name in ("generated/stacks.gen", "stacks.gen", STACKS_GEN_REL):
        return True
    if (project_root / shared_rel).is_file():
        return True
    return bool(app_rel and (project_root / app_rel).is_file())


def effective_features(
    project_root: Path, app_name: str, features: list[str], board: str
) -> list[str]:
    """Append `<feature>_<board>` after any feature that has a board fragment.

    `board:` alone then selects the board-specific defaults (for example
    `lcd` + `lcd_zx7d00ce30s_102460.defaults`); manifest `features:` stays
    identical across boards. An explicitly listed board feature is kept once.
    """
    board = str(board or "").strip()
    names = [str(f) for f in features]
    out: list[str] = []
    for feature in names:
        if feature not in out:
            out.append(feature)
        if not board:
            continue
        key, _shared_rel, _app_rel = _feature_candidates(app_name, feature)
        if feature != key:
            # Keep generated pseudo-features and already-suffixed names intact.
            continue
        board_feature = f"{key}_{board}"
        if board_feature == feature or board_feature in names or board_feature in out:
            continue
        if feature_exists(project_root, app_name, board_feature):
            out.append(board_feature)
    return out


def expand_features(project_root: Path, app_name: str, features: list[str]) -> list[str]:
    out: list[str] = []
    for feature in features:
        out.extend(feature_layers(project_root, app_name, feature))
    return out


def append_local_overrides(
    project_root: Path, app_name: str, paths: list[str]
) -> list[str]:
    """Append app then shared local.overrides when those lab files exist.

    This is the uncommitted lab fragment (Wi-Fi and similar). It is not how
    application/<app>/configs and configs/ resolve the same CONFIG_* symbol.
    """
    out = list(paths)
    for rel in (
        f"application/{app_name}/{APP_SDK_REL}/local.overrides",
        f"{SHARED_DIR}/local.overrides",
    ):
        if (project_root / rel).is_file() and rel not in out:
            out.append(rel)
    return out


def board_override() -> str:
    """Board override from MINIHUB_BOARD (empty when unset)."""
    return (os.environ.get("MINIHUB_BOARD") or "").strip()


def app_feature_list(
    project_root: Path, app_name: str
) -> tuple[list[str], str]:
    """Return (features, board_manager_name) for the product's manifest.yml.

    MINIHUB_BOARD overrides the manifest `board:` for one invocation without
    rewriting manifest.yml (CI builds another board of the same product).
    """
    data = load_app_recipe(project_root, app_name)
    features = [str(f) for f in (data.get("features") or [])]
    board = board_override() or str(data.get("board") or "").strip()
    if not board:
        raise ValueError(f"manifest.yml for {app_name!r} missing 'board' field")
    return effective_features(project_root, app_name, features, board), board


def app_has_feature(project_root: Path, app_name: str, feature: str) -> bool:
    try:
        features, _ = app_feature_list(project_root, app_name)
    except FileNotFoundError:
        return False
    return feature in features


def minihub_board_id(project_root: Path, board: str) -> str:
    """Store / OTA product id (CONFIG_MINIHUB_BOARD) for an esp_board_manager board."""
    path = project_root / BOARD_IDS_REL
    if not path.is_file():
        raise FileNotFoundError(f"Missing board id map: {path}")
    if yaml is None:
        raise RuntimeError("PyYAML required: pip install pyyaml")
    data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    return str(data.get(board) or "").strip()


def write_minihub_board_defaults(project_root: Path, board: str) -> str:
    """Generate CONFIG_MINIHUB_BOARD from board_ids.yml; return repo-relative path."""
    bid = minihub_board_id(project_root, board)
    if not bid:
        print(
            f"WARN: no board id for {board!r} in {BOARD_IDS_REL}; "
            "Store/OTA ?board= will be omitted",
            file=sys.stderr,
        )
    text = (
        f"# Generated by tools/compose_sdkconfig.py from {BOARD_IDS_REL} — do not edit\n"
        f'CONFIG_MINIHUB_BOARD="{bid}"\n'
    )
    out = project_root / BOARD_DEFAULTS_GEN_REL
    out.parent.mkdir(parents=True, exist_ok=True)
    if not out.is_file() or out.read_text(encoding="utf-8") != text:
        out.write_text(text, encoding="utf-8")
    return BOARD_DEFAULTS_GEN_REL
