/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Attach floating-keyboard open/close handlers under `root`.
 *
 * Walks the subtree and wires textareas (and dropdowns) the same way the
 * Brookesia screens do after a mount. Safe to call more than once: already
 * watched objects are skipped.
 */
void minihub_lcd_floating_keyboard_watch(lv_obj_t *root);

/**
 * @brief Hide the floating keyboard and clear its textarea binding.
 */
void minihub_lcd_floating_keyboard_hide(void);

/**
 * @brief Show a blinking caret only on @p active (NULL = hide every caret).
 *
 * Walks the active screen and the top layer (login overlay textareas live there).
 */
void minihub_lcd_floating_keyboard_set_cursors(lv_obj_t *active);

#ifdef __cplusplus
}
#endif
