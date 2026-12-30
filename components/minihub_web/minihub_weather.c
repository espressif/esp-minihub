/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_weather.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "minihub_geo.h"
#include "minihub_http_nb.h"
#include "minihub_http_worker.h"

extern void minihub_lcd_request_refresh(void);

static const char *TAG = "minihub_weather";

#define WEATHER_CACHE_TTL_US      (30LL * 60LL * 1000000LL)
#define WEATHER_RETRY_BACKOFF_US  (60LL * 1000000LL)
#define WEATHER_MOVE_EPSILON      0.01
#define WEATHER_HTTP_BUF_MAX      4096

static SemaphoreHandle_t s_weather_mu;
static minihub_weather_t s_weather_cache;
static bool s_weather_inflight;
static int64_t s_weather_last_fail_us;

static void weather_lock(void)
{
    if (!s_weather_mu) {
        s_weather_mu = xSemaphoreCreateMutex();
    }
    if (s_weather_mu) {
        xSemaphoreTake(s_weather_mu, portMAX_DELAY);
    }
}

static void weather_unlock(void)
{
    if (s_weather_mu) {
        xSemaphoreGive(s_weather_mu);
    }
}

esp_err_t minihub_weather_parse_open_meteo_json(const char *json, double lat, double lon,
                                                minihub_weather_t *out)
{
    if (!json || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->humidity_pct = -1;

    cJSON *root = cJSON_Parse(json);
    if (!root) {
        return ESP_FAIL;
    }

    const cJSON *cur = cJSON_GetObjectItem(root, "current");
    if (!cJSON_IsObject(cur)) {
        cJSON_Delete(root);
        return ESP_FAIL;
    }

    const cJSON *temp = cJSON_GetObjectItem(cur, "temperature_2m");
    const cJSON *wcode = cJSON_GetObjectItem(cur, "weather_code");
    if (!cJSON_IsNumber(temp) || !cJSON_IsNumber(wcode)) {
        cJSON_Delete(root);
        return ESP_FAIL;
    }

    out->lat = lat;
    out->lon = lon;
    out->temperature_c = (float)temp->valuedouble;
    out->weather_code = wcode->valueint;

    const cJSON *apparent = cJSON_GetObjectItem(cur, "apparent_temperature");
    out->apparent_temperature_c = cJSON_IsNumber(apparent) ? (float)apparent->valuedouble : out->temperature_c;

    const cJSON *hum = cJSON_GetObjectItem(cur, "relative_humidity_2m");
    if (cJSON_IsNumber(hum)) {
        out->humidity_pct = hum->valueint;
    }

    const cJSON *wind = cJSON_GetObjectItem(cur, "wind_speed_10m");
    out->wind_speed_kmh = cJSON_IsNumber(wind) ? (float)wind->valuedouble : 0.0f;

    const cJSON *is_day = cJSON_GetObjectItem(cur, "is_day");
    out->is_day = cJSON_IsNumber(is_day) ? (is_day->valueint != 0) : true;

    const cJSON *tz = cJSON_GetObjectItem(root, "timezone");
    if (cJSON_IsString(tz) && tz->valuestring) {
        strncpy(out->timezone, tz->valuestring, sizeof(out->timezone) - 1);
    }

    const cJSON *daily = cJSON_GetObjectItem(root, "daily");
    if (cJSON_IsObject(daily)) {
        const cJSON *dates = cJSON_GetObjectItem(daily, "time");
        const cJSON *dcodes = cJSON_GetObjectItem(daily, "weather_code");
        const cJSON *tmax = cJSON_GetObjectItem(daily, "temperature_2m_max");
        const cJSON *tmin = cJSON_GetObjectItem(daily, "temperature_2m_min");
        if (cJSON_IsArray(dates) && cJSON_IsArray(dcodes) && cJSON_IsArray(tmax) && cJSON_IsArray(tmin)) {
            int n = cJSON_GetArraySize(dates);
            int n2 = cJSON_GetArraySize(dcodes);
            int n3 = cJSON_GetArraySize(tmax);
            int n4 = cJSON_GetArraySize(tmin);
            if (n2 < n) n = n2;
            if (n3 < n) n = n3;
            if (n4 < n) n = n4;
            if (n > MINIHUB_WEATHER_MAX_DAYS) {
                n = MINIHUB_WEATHER_MAX_DAYS;
            }
            int count = 0;
            for (int i = 0; i < n; i++) {
                const cJSON *d = cJSON_GetArrayItem(dates, i);
                const cJSON *c = cJSON_GetArrayItem(dcodes, i);
                const cJSON *hi = cJSON_GetArrayItem(tmax, i);
                const cJSON *lo = cJSON_GetArrayItem(tmin, i);
                if (!cJSON_IsString(d) || !d->valuestring || !cJSON_IsNumber(c) ||
                    !cJSON_IsNumber(hi) || !cJSON_IsNumber(lo)) {
                    continue;
                }
                strncpy(out->daily[count].date, d->valuestring, sizeof(out->daily[count].date) - 1);
                out->daily[count].weather_code = c->valueint;
                out->daily[count].temp_max_c = (float)hi->valuedouble;
                out->daily[count].temp_min_c = (float)lo->valuedouble;
                count++;
            }
            out->daily_count = count;
        }
    }

    out->valid = true;
    out->updated_us = esp_timer_get_time();
    cJSON_Delete(root);
    return ESP_OK;
}

typedef struct {
    double lat;
    double lon;
    minihub_weather_t result;
} weather_worker_ctx_t;

static esp_err_t weather_fetch_open_meteo(double lat, double lon, minihub_weather_t *out)
{
    if (!minihub_web_sta_has_ip()) {
        return ESP_ERR_INVALID_STATE;
    }

    char url[384];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast"
             "?latitude=%.5f&longitude=%.5f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,wind_speed_10m"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min"
             "&timezone=auto&forecast_days=%d",
             lat, lon, MINIHUB_WEATHER_MAX_DAYS);

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 10000,
        .is_async = true,
        .buffer_size = 1024,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_FAIL;
    }

    esp_err_t err = minihub_http_open(client, 0, cfg.timeout_ms);
    if (err == ESP_ERR_HTTP_CONNECT) {
        esp_http_client_close(client);
        vTaskDelay(pdMS_TO_TICKS(2000));
        err = minihub_http_open(client, 0, cfg.timeout_ms);
    }
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }

    (void)minihub_http_fetch_headers(client, cfg.timeout_ms);
    const int status = esp_http_client_get_status_code(client);

    char *body = calloc(1, WEATHER_HTTP_BUF_MAX);
    if (!body) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }

    size_t total = 0;
    while (total < WEATHER_HTTP_BUF_MAX - 1) {
        int r = minihub_http_read(client, body + total, WEATHER_HTTP_BUF_MAX - 1 - total, cfg.timeout_ms);
        if (r < 0) {
            err = ESP_FAIL;
            break;
        }
        if (r == 0) {
            break;
        }
        total += (size_t)r;
    }
    body[total] = '\0';

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200 || total == 0) {
        ESP_LOGW(TAG, "open-meteo HTTP failed status=%d len=%u", status, (unsigned)total);
        free(body);
        return ESP_FAIL;
    }

    err = minihub_weather_parse_open_meteo_json(body, lat, lon, out);
    free(body);
    return err;
}

static esp_err_t weather_async_worker_fn(void *arg)
{
    weather_worker_ctx_t *ctx = arg;
    return weather_fetch_open_meteo(ctx->lat, ctx->lon, &ctx->result);
}

static void weather_async_done(esp_err_t err, void *user_ctx)
{
    weather_worker_ctx_t *ctx = user_ctx;
    bool refreshed = false;
    weather_lock();
    s_weather_inflight = false;
    if (err == ESP_OK && ctx->result.valid) {
        s_weather_cache = ctx->result;
        s_weather_last_fail_us = 0;
        refreshed = true;
        ESP_LOGI(TAG, "weather refreshed (%.4f, %.4f): %.1fC code=%d days=%d",
                 ctx->result.lat, ctx->result.lon,
                 ctx->result.temperature_c, ctx->result.weather_code, ctx->result.daily_count);
    } else {
        s_weather_last_fail_us = esp_timer_get_time();
        ESP_LOGW(TAG, "weather refresh failed: %s", esp_err_to_name(err));
    }
    weather_unlock();
    if (refreshed) {
        minihub_lcd_request_refresh();
    }
    free(ctx);
}

esp_err_t minihub_weather_peek(minihub_weather_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    weather_lock();
    if (!s_weather_cache.valid) {
        weather_unlock();
        return ESP_ERR_NOT_FOUND;
    }
    *out = s_weather_cache;
    weather_unlock();
    return ESP_OK;
}

bool minihub_weather_is_pending(void)
{
    weather_lock();
    bool p = s_weather_inflight;
    weather_unlock();
    return p;
}

bool minihub_weather_is_stale(void)
{
    weather_lock();
    bool stale = !s_weather_cache.valid ||
                 (esp_timer_get_time() - s_weather_cache.updated_us) > WEATHER_CACHE_TTL_US;
    weather_unlock();
    return stale;
}

bool minihub_weather_invalidate_if_moved(double lat, double lon)
{
    bool invalidated = false;
    weather_lock();
    if (s_weather_cache.valid &&
        (fabs(s_weather_cache.lat - lat) > WEATHER_MOVE_EPSILON ||
         fabs(s_weather_cache.lon - lon) > WEATHER_MOVE_EPSILON)) {
        s_weather_cache.valid = false;
        s_weather_last_fail_us = 0;
        invalidated = true;
    }
    weather_unlock();
    return invalidated;
}

esp_err_t minihub_weather_refresh_async(void)
{
    minihub_geo_t geo = {0};
    if (minihub_web_peek_geo(&geo) != ESP_OK || !geo.valid) {
        (void)minihub_web_refresh_geo_async();
        return ESP_ERR_NOT_FOUND;
    }
    if (!minihub_web_sta_has_ip()) {
        return ESP_ERR_INVALID_STATE;
    }

    const int64_t now = esp_timer_get_time();
    weather_lock();
    if (s_weather_inflight) {
        weather_unlock();
        return ESP_ERR_NOT_FINISHED;
    }
    if (s_weather_last_fail_us != 0 && (now - s_weather_last_fail_us) < WEATHER_RETRY_BACKOFF_US) {
        weather_unlock();
        return ESP_OK;
    }
    weather_worker_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        weather_unlock();
        return ESP_ERR_NO_MEM;
    }
    ctx->lat = geo.lat;
    ctx->lon = geo.lon;
    s_weather_inflight = true;
    weather_unlock();

    esp_err_t err = minihub_http_run_worker_async(weather_async_worker_fn, ctx, weather_async_done, ctx);
    if (err != ESP_OK) {
        weather_lock();
        s_weather_inflight = false;
        weather_unlock();
        free(ctx);
    }
    return err;
}

cJSON *minihub_weather_to_json(void)
{
    minihub_geo_t geo = {0};
    const bool has_geo = (minihub_web_peek_geo(&geo) == ESP_OK && geo.valid);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }

    if (!has_geo) {
        cJSON_AddBoolToObject(root, "ok", false);
        cJSON_AddBoolToObject(root, "pending", false);
        cJSON_AddStringToObject(root, "error", "no_location");
        return root;
    }

    minihub_weather_t w = {0};
    const bool has_w = (minihub_weather_peek(&w) == ESP_OK && w.valid);
    const bool pending = minihub_weather_is_pending();
    const bool stale = minihub_weather_is_stale();

    cJSON_AddBoolToObject(root, "ok", has_w);
    cJSON_AddBoolToObject(root, "pending", pending);
    if (has_w && stale) {
        cJSON_AddBoolToObject(root, "stale", true);
    }

    cJSON *loc = cJSON_AddObjectToObject(root, "location");
    if (loc) {
        cJSON_AddNumberToObject(loc, "lat", geo.lat);
        cJSON_AddNumberToObject(loc, "lon", geo.lon);
        if (geo.city[0]) {
            cJSON_AddStringToObject(loc, "city", geo.city);
        }
        if (geo.region[0]) {
            cJSON_AddStringToObject(loc, "region", geo.region);
        }
        if (geo.country[0]) {
            cJSON_AddStringToObject(loc, "country", geo.country);
        }
        if (geo.source[0]) {
            cJSON_AddStringToObject(loc, "source", geo.source);
        }
    }

    if (!has_w) {
        return root;
    }

    if (w.timezone[0]) {
        cJSON_AddStringToObject(root, "timezone", w.timezone);
    }

    cJSON *cur = cJSON_AddObjectToObject(root, "current");
    if (cur) {
        cJSON_AddNumberToObject(cur, "temperature_c", w.temperature_c);
        cJSON_AddNumberToObject(cur, "apparent_temperature_c", w.apparent_temperature_c);
        if (w.humidity_pct >= 0) {
            cJSON_AddNumberToObject(cur, "humidity_pct", w.humidity_pct);
        }
        cJSON_AddNumberToObject(cur, "wind_speed_kmh", w.wind_speed_kmh);
        cJSON_AddNumberToObject(cur, "weather_code", w.weather_code);
        cJSON_AddBoolToObject(cur, "is_day", w.is_day);
    }

    cJSON *daily = cJSON_AddArrayToObject(root, "daily");
    if (daily) {
        for (int i = 0; i < w.daily_count; i++) {
            cJSON *item = cJSON_CreateObject();
            if (!item) {
                continue;
            }
            cJSON_AddStringToObject(item, "date", w.daily[i].date);
            cJSON_AddNumberToObject(item, "weather_code", w.daily[i].weather_code);
            cJSON_AddNumberToObject(item, "temp_max_c", w.daily[i].temp_max_c);
            cJSON_AddNumberToObject(item, "temp_min_c", w.daily[i].temp_min_c);
            cJSON_AddItemToArray(daily, item);
        }
    }

    return root;
}
