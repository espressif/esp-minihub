#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
#
# Apply a board/features overlay from application/<app>/configs/sdkconfig/variants/
# onto application/<app>/manifest.yml (only `board:` and `features:` are updated;
# all other manifest keys and comments are preserved). Switching also drops the
# saved sdkconfig so Kconfig does not keep the previous board's choices
# (PACK/DEFAULT style, panel resolution, ESP_BOARD_* symbols).
#
# Variants are named after their board, so Variant == Board == boards/<name>.
# Usage:
#   ./tools/apply_sdkconfig_variant.sh --list      # show variants for every product
#   ./tools/apply_sdkconfig_variant.sh zx7d00ce30s_102460
#   ./tools/apply_sdkconfig_variant.sh --restore   # factory default board
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APP_NAME="${MINIHUB_APP:-minihub}"
APP_DIR="$ROOT/application/$APP_NAME"
APP_SDK="$APP_DIR/configs/sdkconfig"
VARIANTS="$APP_SDK/variants"
DST="$APP_DIR/manifest.yml"

# Factory default board per product, used by --restore.
case "$APP_NAME" in
  minihub_lcd) DEFAULT_VARIANT="esp32_s31_korvo1" ;;
  minihub)     DEFAULT_VARIANT="esp32_s31_function_coreboard_1" ;;
  *)           DEFAULT_VARIANT="" ;;
esac

list_variants() {
  # $1: "all" to walk every product under application/, "product" for $APP_NAME only.
  local scope="${1:-product}"
  python3 - "$ROOT" "$APP_NAME" "$scope" <<'PY'
import os
import sys
from pathlib import Path
import yaml

root = Path(sys.argv[1])
current_app = sys.argv[2]
scope = sys.argv[3]
sys.path.insert(0, str(root / "tools"))
from compose_sdkconfig import effective_features

def color_on():
    if os.environ.get("NO_COLOR"):
        return False
    force = os.environ.get("FORCE_COLOR", "")
    if force and force != "0":
        return True
    return sys.stdout.isatty()

ORANGE = "\033[38;5;208m"
PURPLE = "\033[38;5;135m"
BLUE = "\033[38;5;33m"
RESET = "\033[0m"
USE_COLOR = color_on()

def paint(text, code):
    return f"{code}{text}{RESET}" if USE_COLOR and text else text

def cell(text, width, code=None):
    padded = f"{text:<{width}}"
    return f"{code}{padded}{RESET}" if USE_COLOR and code else padded

def variant_cell(stem, is_active, width=32):
    star = paint("*", BLUE) if is_active else " "
    pad = " " * max(0, width - len(stem) - 2)
    return f"{star} {paint(stem, PURPLE)}{pad}"

def product_apps():
    if scope != "all":
        return [current_app]
    apps = []
    for d in sorted((root / "application").iterdir()):
        if d.is_dir() and (d / "manifest.yml").is_file():
            apps.append(d.name)
    return apps

def print_product(app_name):
    app_dir = root / "application" / app_name
    variants = app_dir / "configs" / "sdkconfig" / "variants"
    dst = app_dir / "manifest.yml"
    files = sorted(variants.glob("*.yml"), key=lambda p: p.stem) if variants.is_dir() else []
    active = ""
    if dst.is_file():
        try:
            active_recipe = yaml.safe_load(dst.read_text(encoding="utf-8")) or {}
        except Exception:
            active_recipe = {}
        board = active_recipe.get("board")
        features = active_recipe.get("features")
        if board and features:
            for f in files:
                try:
                    recipe = yaml.safe_load(f.read_text(encoding="utf-8")) or {}
                except Exception:
                    continue
                if recipe.get("board") == board and recipe.get("features") == features:
                    active = f.stem
                    break

    print(f"Product: {paint(app_name, ORANGE)} (MINIHUB_APP)")
    if not files:
        print(f"  no variants under {variants}")
        return
    print(f"{'Variant':<32} {'Board':<32} {'Panel':<14} {'Depth':<8} "
          f"{'Touch':<10} {'Backlight':<14} Default style")
    for f in files:
        try:
            recipe = yaml.safe_load(f.read_text(encoding="utf-8")) or {}
        except Exception as exc:
            print(f"{f.stem:<10} ERROR: {exc}")
            continue
        board = str(recipe.get("board") or "")
        board_dir = app_dir / "boards" / board
        # Feature fragments are the single source of panel / colour / style defaults.
        # Board-suffixed fragments (e.g. lcd_<board>.defaults) are selected by board.
        lines = []
        for feat in effective_features(root, app_name, list(recipe.get("features") or []), board):
            for frag in (app_dir / "configs" / "sdkconfig" / "feature" / f"{feat}.defaults",
                         root / "configs" / "sdkconfig" / "feature" / f"{feat}.defaults"):
                if frag.is_file():
                    lines.extend(frag.read_text(encoding="utf-8").splitlines())

        def cfg(key, default=""):
            for line in lines:
                if line.startswith(key + "="):
                    return line.split("=", 1)[1].strip().strip('"')
            return default

        h_res = cfg("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_H_RES")
        v_res = cfg("CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_V_RES")
        panel = f"{h_res}x{v_res}" if h_res and v_res else "-"
        depth = ("RGB888" if cfg("CONFIG_LV_COLOR_DEPTH_24") == "y"
                 else "RGB565" if cfg("CONFIG_LV_COLOR_DEPTH_16") == "y" else "-")

        devices_path = board_dir / "board_devices.yaml"
        devices = {}
        if devices_path.is_file():
            try:
                devices = {
                    str(d.get("name")): d
                    for d in ((yaml.safe_load(devices_path.read_text(encoding="utf-8")) or {})
                              .get("devices") or [])
                }
            except Exception:
                pass
        touch_dev = next((d for d in devices.values() if d.get("type") == "lcd_touch"), {})
        touch = str(touch_dev.get("chip") or "-")
        bl = "-"
        if any(d.get("type") == "ledc_ctrl" for d in devices.values()):
            periph_path = board_dir / "board_peripherals.yaml"
            gpio = "?"
            if periph_path.is_file():
                try:
                    periphs = ((yaml.safe_load(periph_path.read_text(encoding="utf-8")) or {})
                               .get("peripherals") or [])
                    ledc = next((p for p in periphs if p.get("type") == "ledc"), {})
                    gpio = str((ledc.get("config") or {}).get("gpio_num", "?"))
                except Exception:
                    pass
            bl = f"LEDC GPIO{gpio}"
        style = "-"
        for line in lines:
            if line.startswith("CONFIG_MINIHUB_LCD_UI_DEFAULT_"):
                style = line.split("CONFIG_MINIHUB_LCD_UI_DEFAULT_", 1)[1].split("=", 1)[0].lower()
                break
        if style == "-" and any(line.startswith("CONFIG_MINIHUB_LCD_UI=y") for line in lines):
            kconfig = root / "components" / "minihub_lcd" / "Kconfig.minihub"
            if kconfig.is_file():
                text = kconfig.read_text(encoding="utf-8")
                choice = text.split("choice MINIHUB_LCD_UI_DEFAULT", 1)[-1].split("endchoice", 1)[0]
                for line in choice.splitlines():
                    stripped = line.strip()
                    if stripped.startswith("default MINIHUB_LCD_UI_DEFAULT_"):
                        style = stripped.split("MINIHUB_LCD_UI_DEFAULT_", 1)[1].lower()
                        break
        if style == "obsidian" and (h_res, v_res) != ("800", "480"):
            style = f"obsidian ({panel})"
        print(f"{variant_cell(f.stem, f.stem == active)} {cell(board, 32, PURPLE)} "
              f"{panel:<14} {depth:<8} {touch:<10} {bl:<14} {style}")

for idx, app in enumerate(product_apps()):
    if idx:
        print()
    print_product(app)
PY
}

case "${1:-}" in
  --list|"")
    list_variants all
    if [[ -z "${1:-}" ]]; then
      echo "Usage: $0 <variant>|--restore|--list"
    fi
    exit 0
    ;;
  --restore)
    TARGET="$DEFAULT_VARIANT"
    if [[ -z "$TARGET" || ! -f "$VARIANTS/${TARGET}.yml" ]]; then
      echo "no factory default variant for product '$APP_NAME'; available:" >&2
      list_variants product >&2
      exit 2
    fi
    ;;
  *)
    TARGET="$1"
    if [[ ! -f "$VARIANTS/${TARGET}.yml" ]]; then
      echo "unknown variant '$TARGET' for product '$APP_NAME'; available:" >&2
      list_variants product >&2
      exit 2
    fi
    ;;
esac

python3 "$ROOT/tools/apply_variant_overlay.py" "$VARIANTS/$TARGET.yml" "$DST"
python3 - "$ROOT" "$APP_NAME" <<'PY'
import sys
from pathlib import Path
root, app = Path(sys.argv[1]), sys.argv[2]
sys.path.insert(0, str(root / "tools"))
from compose_sdkconfig import app_feature_list, write_minihub_board_defaults
_, board = app_feature_list(root, app)
write_minihub_board_defaults(root, board)
PY
SDKCONFIG="$APP_DIR/sdkconfig"
if [[ -f "$SDKCONFIG" ]]; then
  rm -f "$SDKCONFIG"
  echo "Removed stale application/$APP_NAME/sdkconfig (Kconfig choices follow the active board)"
fi
echo "Applied variant '$TARGET' → application/$APP_NAME/manifest.yml (board + features only)"
list_variants
echo "Next: ./tools/build_firmware.py -app $APP_NAME build"
