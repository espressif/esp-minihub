/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "minihub_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MINIHUB_LCD_FAVORITES_MAX 4

/** Load favorites from /data/config/favorites.json (lazy, cached). */
esp_err_t minihub_lcd_favorites_reload(void);

/** Ordered point_ids; returns count (0..MAX). */
size_t minihub_lcd_favorites_list(char out[][MINIHUB_POINT_ID_MAX], size_t max_out);

bool minihub_lcd_favorites_contains(const char *point_id);

/**
 * Toggle favorite. If adding would exceed MAX, returns ESP_ERR_NO_MEM
 * (caller shows toast). ESP_OK on success.
 */
esp_err_t minihub_lcd_favorites_toggle(const char *point_id);

#ifdef __cplusplus
}
#endif
