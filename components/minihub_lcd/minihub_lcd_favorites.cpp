/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_lcd_favorites.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "minihub_core.h"

static const char *TAG = "lcd_fav";

#define FAV_PATH     "/data/config/favorites.json"
#define FAV_TMP_PATH "/data/config/favorites.json.tmp"
#define FAV_FILE_MAX 4096

static SemaphoreHandle_t s_lock;
static char s_ids[MINIHUB_LCD_FAVORITES_MAX][MINIHUB_POINT_ID_MAX];
static size_t s_count;
static bool s_loaded;

static bool lock_fav(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    return true;
}

static void unlock_fav(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void clear_locked(void)
{
    s_count = 0;
    memset(s_ids, 0, sizeof(s_ids));
}

static void load_locked(void)
{
    if (s_loaded) {
        return;
    }
    clear_locked();
    FILE *f = fopen(FAV_PATH, "r");
    if (!f) {
        s_loaded = true;
        return;
    }
    char *buf = static_cast<char *>(malloc(FAV_FILE_MAX));
    if (!buf) {
        fclose(f);
        s_loaded = true;
        return;
    }
    size_t n = fread(buf, 1, FAV_FILE_MAX - 1, f);
    fclose(f);
    buf[n] = '\0';
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    cJSON *arr = root ? cJSON_GetObjectItem(root, "point_ids") : nullptr;
    if (cJSON_IsArray(arr)) {
        const int m = cJSON_GetArraySize(arr);
        for (int i = 0; i < m && s_count < MINIHUB_LCD_FAVORITES_MAX; i++) {
            cJSON *it = cJSON_GetArrayItem(arr, i);
            if (!cJSON_IsString(it) || !it->valuestring || !it->valuestring[0]) {
                continue;
            }
            strncpy(s_ids[s_count], it->valuestring, MINIHUB_POINT_ID_MAX - 1);
            s_ids[s_count][MINIHUB_POINT_ID_MAX - 1] = '\0';
            s_count++;
        }
    }
    cJSON_Delete(root);
    s_loaded = true;
}

static esp_err_t save_locked(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "point_ids");
    if (!root || !arr) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < s_count; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(s_ids[i]));
    }
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    FILE *f = fopen(FAV_TMP_PATH, "w");
    if (!f) {
        free(text);
        return ESP_FAIL;
    }
    const size_t len = strlen(text);
    const size_t w = fwrite(text, 1, len, f);
    const int bad = ferror(f);
    fclose(f);
    free(text);
    if (w != len || bad) {
        remove(FAV_TMP_PATH);
        return ESP_FAIL;
    }
    if (rename(FAV_TMP_PATH, FAV_PATH) != 0) {
        remove(FAV_TMP_PATH);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "saved %u favorite(s)", (unsigned)s_count);
    return ESP_OK;
}

esp_err_t minihub_lcd_favorites_reload(void)
{
    if (!lock_fav()) {
        return ESP_ERR_NO_MEM;
    }
    s_loaded = false;
    load_locked();
    unlock_fav();
    return ESP_OK;
}

size_t minihub_lcd_favorites_list(char out[][MINIHUB_POINT_ID_MAX], size_t max_out)
{
    if (!out || max_out == 0) {
        return 0;
    }
    if (!lock_fav()) {
        return 0;
    }
    load_locked();
    const size_t n = s_count < max_out ? s_count : max_out;
    for (size_t i = 0; i < n; i++) {
        strncpy(out[i], s_ids[i], MINIHUB_POINT_ID_MAX - 1);
        out[i][MINIHUB_POINT_ID_MAX - 1] = '\0';
    }
    unlock_fav();
    return n;
}

bool minihub_lcd_favorites_contains(const char *point_id)
{
    if (!point_id || !point_id[0]) {
        return false;
    }
    if (!lock_fav()) {
        return false;
    }
    load_locked();
    bool hit = false;
    for (size_t i = 0; i < s_count; i++) {
        if (strcmp(s_ids[i], point_id) == 0) {
            hit = true;
            break;
        }
    }
    unlock_fav();
    return hit;
}

esp_err_t minihub_lcd_favorites_toggle(const char *point_id)
{
    if (!point_id || !point_id[0] || strlen(point_id) >= MINIHUB_POINT_ID_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_fav()) {
        return ESP_ERR_NO_MEM;
    }
    load_locked();
    int found = -1;
    for (size_t i = 0; i < s_count; i++) {
        if (strcmp(s_ids[i], point_id) == 0) {
            found = static_cast<int>(i);
            break;
        }
    }
    esp_err_t err = ESP_OK;
    if (found >= 0) {
        for (size_t i = static_cast<size_t>(found) + 1; i < s_count; i++) {
            memcpy(s_ids[i - 1], s_ids[i], MINIHUB_POINT_ID_MAX);
        }
        s_count--;
        memset(s_ids[s_count], 0, MINIHUB_POINT_ID_MAX);
        err = save_locked();
    } else if (s_count >= MINIHUB_LCD_FAVORITES_MAX) {
        err = ESP_ERR_NO_MEM;
    } else {
        strncpy(s_ids[s_count], point_id, MINIHUB_POINT_ID_MAX - 1);
        s_ids[s_count][MINIHUB_POINT_ID_MAX - 1] = '\0';
        s_count++;
        err = save_locked();
        if (err != ESP_OK) {
            s_count--;
            memset(s_ids[s_count], 0, MINIHUB_POINT_ID_MAX);
        }
    }
    unlock_fav();
    return err;
}
