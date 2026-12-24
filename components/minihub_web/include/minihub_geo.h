/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

typedef struct {
    bool valid;
    bool is_manual;
    double lat;
    double lon;
    char source[16];
    char city[64];
    char region[64];
    char country[64];
    char public_ip[48];
} minihub_geo_t;

esp_err_t minihub_web_get_geo(minihub_geo_t *out);

/**
 * @brief Read cached geolocation only (never blocks on HTTP).
 */
esp_err_t minihub_web_peek_geo(minihub_geo_t *out);

/**
 * @brief Persist a phone/manual coordinate and trigger reverse geocode + weather refresh.
 */
esp_err_t minihub_web_set_geo(double lat, double lon, const char *source,
                              const char *city, const char *region, const char *country);

/**
 * @brief Clear persisted manual coordinate (resumes IP fallback when LOCAL_MAP is enabled).
 */
esp_err_t minihub_web_clear_manual_geo(void);

/**
 * @brief Load persisted coordinate from /data/config/location.json if present.
 */
void minihub_web_load_saved_geo(void);

/**
 * @brief True if STA netif exists and has a non-zero IPv4 address (safe for HTTP/DNS); false otherwise.
 */
bool minihub_web_sta_has_ip(void);

/**
 * @brief Copy STA IPv4 dotted string into buf (empty if unavailable). Returns true when written.
 */
bool minihub_web_get_sta_ip(char *buf, size_t len);

/**
 * @brief Re-fetch IP geolocation after network is up (async; safe from Wi-Fi event handlers).
 */
esp_err_t minihub_web_refresh_geo_async(void);
