#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
#
# Re-apply local patches under patches/ after component re-download or
# resetting a sibling tree (e.g. ../esp-rainmaker).
#
# Patch headers may include:
#   Apply-Root: <path-relative-to-MiniHub>   # default: application/<app>
#
# Usage:
#   ./tools/apply_component_patches.sh
#   ./tools/apply_component_patches.sh --check   # dry-run, exit 1 if patch needed
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PATCH_DIR="$ROOT/patches"
CHECK=0
# Prefer application project managed_components (monorepo layout).
APP_DIR="${MINIHUB_APP_DIR:-$ROOT/application/minihub}"

if [[ "${1:-}" == "--check" ]]; then
  CHECK=1
fi

patch_apply_root() {
  local rel
  rel="$(grep -E '^Apply-Root:' "$1" | head -1 | sed 's/^Apply-Root:[[:space:]]*//' || true)"
  if [[ -z "$rel" ]]; then
    if [[ -d "$APP_DIR/managed_components" ]]; then
      echo "$APP_DIR"
    else
      echo "$ROOT"
    fi
  else
    # Rainmaker (and other Component Manager deps) live under each product's
    # managed_components/. Older patches hard-code application/minihub/...;
    # remap that prefix onto the app currently being built (MINIHUB_APP_DIR).
    if [[ "$rel" == application/minihub/* ]]; then
      rel="$APP_DIR/${rel#application/minihub/}"
      # Strip the MiniHub root prefix if APP_DIR was absolute.
      rel="${rel#"$ROOT"/}"
    fi
    # Resolve relative to MiniHub (supports ../esp-matter)
    (cd "$ROOT" && cd "$rel" && pwd)
  fi
}

# All paths touched by the patch (may be more than one).
patch_targets() {
  grep -E '^--- a/' "$1" | sed 's|^--- a/||'
}

# First non-empty added line in the hunk for one path (multi-file idempotency).
patch_marker_for_rel() {
  local patch="$1"
  local rel="$2"
  awk -v rel="$rel" '
    $0 == "--- a/" rel { grab = 1; next }
    grab && /^--- a\// { exit }
    grab && /^\+[^+]/ {
      line = $0
      sub(/^\+/, "", line)
      if (line ~ /[^[:space:]]/) {
        print line
        exit
      }
    }
  ' "$patch"
}

patch_marker() {
  # Prefer a distinctive added line (not a lone #if) for idempotency checks.
  local m
  m="$(grep -E '^\+.*force software crypto' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  # Match the distinctive phrase only — log level (LOGI/LOGW) may differ in a
  # previously hand-edited managed_components tree without changing the patch.
  m="$(grep -E '^\+.*Deferring Challenge Response init' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "Deferring Challenge Response init until self claiming completes"
    return
  fi
  m="$(grep -E '^\+.*Client certificate not provisioned yet' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "Client certificate not provisioned yet; waiting for claim"
    return
  fi
  m="$(grep -E '^\+.*Peer not found for CHIPoBLE write' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  m="$(grep -E '^\+.*minihub_psram_text_exec' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  m="$(grep -E '^\+.*value-init EspOtaRequestorEntry' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  m="$(grep -E '^\+.*CHIP UpperCamelCase rename' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  m="$(grep -E '^\+.*MiniHub: server-cluster .cpp already in libCHIP' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  m="$(grep -E '^\+.*BLE host down before central scan' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  m="$(grep -E '^\+.*refuse ChipDeviceScanner::StartScan' "$1" | head -1 | sed 's/^+//' || true)"
  if [[ -n "$m" ]]; then
    echo "$m"
    return
  fi
  grep -E '^\+[^+]' "$1" | head -1 | sed 's/^+//'
}

is_applied() {
  local target="$1"
  local marker="$2"
  grep -qF "$marker" "$target"
}

apply_one() {
  local patch_file="$1"
  local apply_root
  local -a targets=()
  local rel target marker
  local present=0 need_apply=0

  apply_root="$(patch_apply_root "$patch_file")"

  while IFS= read -r rel; do
    [[ -n "$rel" ]] && targets+=("$rel")
  done < <(patch_targets "$patch_file")

  if [[ ${#targets[@]} -eq 0 ]]; then
    echo "skip (no path): $(basename "$patch_file")" >&2
    return 0
  fi

  # Multi-file: every present target must carry its own hunk marker, or a
  # partial revert would report "already applied" and leave a Load-fault path.
  # Single-file: keep patch_marker() specials (rainmaker / ota-provider, …).
  for rel in "${targets[@]}"; do
    target="$apply_root/$rel"
    if [[ ! -f "$target" ]]; then
      continue
    fi
    present=$((present + 1))
    if [[ ${#targets[@]} -eq 1 ]]; then
      marker="$(patch_marker "$patch_file")"
    else
      marker="$(patch_marker_for_rel "$patch_file" "$rel")"
    fi
    if [[ -z "$marker" ]]; then
      echo "skip (no marker for $rel): $(basename "$patch_file")" >&2
      return 1
    fi
    if ! is_applied "$target" "$marker"; then
      need_apply=1
    fi
  done

  if [[ "$present" -eq 0 ]]; then
    # Component may be absent for this profile (e.g. esp-boost only with LCD/GUI).
    echo "skip (missing target): $(basename "$patch_file") → $apply_root/${targets[0]}" >&2
    return 0
  fi

  if [[ "$need_apply" -eq 0 ]]; then
    echo "already applied: $(basename "$patch_file")"
    return 0
  fi
  if [[ "$CHECK" -eq 1 ]]; then
    echo "needs apply: $(basename "$patch_file")"
    return 2
  fi
  echo "applying: $(basename "$patch_file") (root=$apply_root)"
  patch -p1 -N -d "$apply_root" -i "$patch_file"
}

status=0
shopt -s nullglob

for patch_file in "$PATCH_DIR"/*.patch; do
  apply_one "$patch_file" || status=$?
done

if [[ "$CHECK" -eq 1 && "$status" -eq 0 ]]; then
  echo "all managed patches applied"
fi

exit "$status"
