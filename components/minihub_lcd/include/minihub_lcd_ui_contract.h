/* SPDX-FileCopyrightText: 2026 MiniHub Contributors
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Runtime slot counts declared by the active UI pack. */
typedef struct {
    int adapter_filter_slots;
    int device_seg_slots;
    int device_slots;
    int device_tile_slots;
    int overview_device_tiles;
    int overview_metric_tiles;
    int overview_tiles;
    int pair_radio_slots;
    int param_slots;
    int adapter_device_slots;
    int adapter_slots;
    int rule_slots;
    int scene_slots;
    int store_avail_rows;
    int store_row_slots;
    int store_rows;
    int store_upd_rows;
} lcd_ui_runtime_counts_t;

/**
 * Load the ui_contract.json shipped inside the active UI pack.
 *
 * Only the selected style is loaded; other styles on /data/ui stay untouched.
 * Missing or malformed contracts keep the compile-time fallback paths.
 */
bool lcd_ui_contract_load(const char *style_id);

/** Drop the loaded contract (call before switching styles). */
void lcd_ui_contract_reset(void);

/** Return true when a pack contract was loaded successfully. */
bool lcd_ui_contract_loaded(void);

/**
 * Map a baked view/action path to the path declared by the active pack.
 * Returns the input unchanged when no mapping exists (pattern-generated paths,
 * or a pack that omits the key).
 */
const char *lcd_ui_remap_view(const char *baked_path);
const char *lcd_ui_remap_action(const char *baked_name);

/** Slot counts declared by the active pack (fallbacks when no pack loaded). */
const lcd_ui_runtime_counts_t *lcd_ui_runtime_counts(void);

#ifdef __cplusplus
}
#endif
