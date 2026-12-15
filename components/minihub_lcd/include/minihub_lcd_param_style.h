/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Map a catalog/instance ui_element id to a normalized LCD widget name.
 *
 * @param ui Element id (e.g. "ui.toggle", "ui.dropdown", "ui.hidden").
 * @return Normalized widget string ("toggle", "slider", "dropdown", "button",
 *         "text", "hidden"), or "" when unrecognized.
 */
const char *minihub_lcd_ui_element_to_widget(const char *ui);

/**
 * @brief Read the effective normalized widget name from a merged style object.
 *
 * Prefers "widget" (which instance ui_element overwrites during merge), then
 * falls back to "ui_element".
 *
 * @param style Style JSON object (may be NULL).
 * @return Widget string, or "" if absent.
 */
const char *minihub_lcd_style_widget(const cJSON *style);

/**
 * @brief Merge instance-level parameter overrides into a style JSON object.
 *
 * Allocates *style_ptr on demand when *style_ptr is NULL and entry contains
 * any override key (min, max, step, unit, access, ui_element, options).
 * When entry carries a valid ui_element, its mapped widget overwrites
 * (*style_ptr)->widget so instance declarations override catalog defaults.
 *
 * @param style_ptr Pointer to style cJSON* (in/out; caller owns *style_ptr).
 * @param entry     Instance parameter JSON object (props.params.<NAME>).
 */
void minihub_lcd_merge_instance_style(cJSON **style_ptr, const cJSON *entry);

#ifdef __cplusplus
}
#endif
