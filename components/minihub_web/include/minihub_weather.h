/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MINIHUB_WEATHER_MAX_DAYS 3

typedef struct {
    char date[16];
    int weather_code;
    float temp_max_c;
    float temp_min_c;
} minihub_weather_day_t;

typedef struct {
    bool valid;
    bool is_day;
    double lat;
    double lon;
    int64_t updated_us;
    char timezone[48];
    float temperature_c;
    float apparent_temperature_c;
    int humidity_pct; /* -1 when absent */
    float wind_speed_kmh;
    int weather_code; /* WMO weather interpretation code */
    minihub_weather_day_t daily[MINIHUB_WEATHER_MAX_DAYS];
    int daily_count;
} minihub_weather_t;

/**
 * @brief Read cached weather snapshot (never blocks on HTTP).
 */
esp_err_t minihub_weather_peek(minihub_weather_t *out);

/**
 * @brief Trigger an async weather refresh using the current Hub coordinates.
 * Returns ESP_OK if scheduled, ESP_ERR_NOT_FINISHED if already in flight,
 * ESP_ERR_NOT_FOUND if no Hub coordinates exist, ESP_ERR_INVALID_STATE if offline.
 */
esp_err_t minihub_weather_refresh_async(void);

/**
 * @brief True if an async weather fetch is currently in flight.
 */
bool minihub_weather_is_pending(void);

/**
 * @brief True if cached weather is missing or past TTL.
 */
bool minihub_weather_is_stale(void);

/**
 * @brief Invalidate cached weather if coordinates moved by more than 0.01 degrees.
 * Returns true if cache was invalidated.
 */
bool minihub_weather_invalidate_if_moved(double lat, double lon);

/**
 * @brief Serialize current weather cache + location summary to cJSON. Caller deletes.
 */
cJSON *minihub_weather_to_json(void);

/**
 * @brief Pure parser for Open-Meteo /v1/forecast JSON response.
 */
esp_err_t minihub_weather_parse_open_meteo_json(const char *json, double lat, double lon,
                                                minihub_weather_t *out);

#ifdef __cplusplus
}
#endif
