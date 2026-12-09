/* SPDX-FileCopyrightText: 2026 MiniHub Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_lcd_ui_contract.h"

#include "cJSON.h"
#include "esp_log.h"
#include "ui_contract.gen.h"

#include <cstddef>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace {

const char *const TAG = "lcd_ui_contract";

std::unordered_map<std::string, std::string> s_view_paths;
std::unordered_map<std::string, std::string> s_action_paths;
lcd_ui_runtime_counts_t s_counts{};
bool s_loaded = false;

template <size_t N>
void add_entries(cJSON *object, const LcdUiContractEntry (&entries)[N],
                 std::unordered_map<std::string, std::string> &out)
{
    if (!cJSON_IsObject(object)) {
        return;
    }
    for (const auto &entry : entries) {
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, entry.key);
        if (cJSON_IsString(value) && value->valuestring && value->valuestring[0]) {
            out.emplace(entry.baked, value->valuestring);
        }
    }
}

void fill_default_counts()
{
    s_counts.adapter_filter_slots = LCD_COUNT_ADAPTER_FILTER_SLOTS;
    s_counts.device_seg_slots = LCD_COUNT_DEVICE_SEG_SLOTS;
    s_counts.device_slots = LCD_COUNT_DEVICE_SLOTS;
    s_counts.device_tile_slots = LCD_COUNT_DEVICE_TILE_SLOTS;
    s_counts.overview_device_tiles = LCD_COUNT_OVERVIEW_DEVICE_TILES;
    s_counts.overview_metric_tiles = LCD_COUNT_OVERVIEW_METRIC_TILES;
    s_counts.overview_tiles = LCD_COUNT_OVERVIEW_TILES;
    s_counts.pair_radio_slots = LCD_COUNT_PAIR_RADIO_SLOTS;
    s_counts.param_slots = LCD_COUNT_PARAM_SLOTS;
    s_counts.adapter_device_slots = LCD_COUNT_ADAPTER_DEVICE_SLOTS;
    s_counts.adapter_slots = LCD_COUNT_ADAPTER_SLOTS;
    s_counts.rule_slots = LCD_COUNT_RULE_SLOTS;
    s_counts.scene_slots = LCD_COUNT_SCENE_SLOTS;
    s_counts.store_avail_rows = LCD_COUNT_STORE_AVAIL_ROWS;
    s_counts.store_row_slots = LCD_COUNT_STORE_ROW_SLOTS;
    s_counts.store_rows = LCD_COUNT_STORE_ROWS;
    s_counts.store_upd_rows = LCD_COUNT_STORE_UPD_ROWS;
}

int read_count(const cJSON *counts, const char *key, int cap)
{
    const cJSON *value = counts ? cJSON_GetObjectItemCaseSensitive(counts, key) : nullptr;
    if (!cJSON_IsNumber(value)) {
        return cap;
    }
    int n = static_cast<int>(value->valuedouble);
    if (n < 0) {
        n = 0;
    }
    if (n > cap) {
        ESP_LOGW(TAG, "counts.%s=%d exceeds firmware cap %d; clamped", key, n, cap);
        n = cap;
    }
    return n;
}

} // namespace

bool lcd_ui_contract_load(const char *style_id)
{
    lcd_ui_contract_reset();
    if (!style_id || !style_id[0]) {
        return false;
    }

    char path[160];
    snprintf(path, sizeof(path), "/data/ui/styles/%s/ui_contract.json", style_id);
    FILE *file = fopen(path, "r");
    if (!file) {
        ESP_LOGW(TAG, "no pack contract at %s; using baked fallback paths", path);
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    const long size = ftell(file);
    if (size <= 0 || size > 262144) {
        fclose(file);
        ESP_LOGW(TAG, "pack contract %s has invalid size %ld", path, size);
        return false;
    }
    fseek(file, 0, SEEK_SET);
    std::string buf(static_cast<size_t>(size), '\0');
    const bool read_ok = fread(buf.data(), 1, buf.size(), file) == buf.size();
    fclose(file);
    if (!read_ok) {
        return false;
    }

    cJSON *doc = cJSON_ParseWithLength(buf.data(), buf.size());
    if (!doc) {
        ESP_LOGE(TAG, "pack contract %s is not valid JSON", path);
        return false;
    }

    add_entries(cJSON_GetObjectItemCaseSensitive(doc, "views"),
                kLcdViewContract, s_view_paths);
    add_entries(cJSON_GetObjectItemCaseSensitive(doc, "actions"),
                kLcdActionContract, s_action_paths);

    const cJSON *counts = cJSON_GetObjectItemCaseSensitive(doc, "counts");
    s_counts.adapter_filter_slots = read_count(counts, "adapter_filter_slots", LCD_COUNT_ADAPTER_FILTER_SLOTS);
    s_counts.device_seg_slots = read_count(counts, "device_seg_slots", LCD_COUNT_DEVICE_SEG_SLOTS);
    s_counts.device_slots = read_count(counts, "device_slots", LCD_COUNT_DEVICE_SLOTS);
    s_counts.device_tile_slots = read_count(counts, "device_tile_slots", LCD_COUNT_DEVICE_TILE_SLOTS);
    s_counts.overview_device_tiles = read_count(counts, "overview_device_tiles", LCD_COUNT_OVERVIEW_DEVICE_TILES);
    s_counts.overview_metric_tiles = read_count(counts, "overview_metric_tiles", LCD_COUNT_OVERVIEW_METRIC_TILES);
    s_counts.overview_tiles = read_count(counts, "overview_tiles", LCD_COUNT_OVERVIEW_TILES);
    s_counts.pair_radio_slots = read_count(counts, "pair_radio_slots", LCD_COUNT_PAIR_RADIO_SLOTS);
    s_counts.param_slots = read_count(counts, "param_slots", LCD_COUNT_PARAM_SLOTS);
    /* Legacy packs used room_* keys for these adapter group slots. */
    s_counts.adapter_device_slots = read_count(
        counts,
        cJSON_GetObjectItemCaseSensitive(counts, "adapter_device_slots")
            ? "adapter_device_slots" : "room_device_slots",
        LCD_COUNT_ADAPTER_DEVICE_SLOTS);
    s_counts.adapter_slots = read_count(
        counts,
        cJSON_GetObjectItemCaseSensitive(counts, "adapter_slots")
            ? "adapter_slots" : "room_slots",
        LCD_COUNT_ADAPTER_SLOTS);
    s_counts.rule_slots = read_count(counts, "rule_slots", LCD_COUNT_RULE_SLOTS);
    s_counts.scene_slots = read_count(counts, "scene_slots", LCD_COUNT_SCENE_SLOTS);
    s_counts.store_avail_rows = read_count(counts, "store_avail_rows", LCD_COUNT_STORE_AVAIL_ROWS);
    s_counts.store_row_slots = read_count(counts, "store_row_slots", LCD_COUNT_STORE_ROW_SLOTS);
    s_counts.store_rows = read_count(counts, "store_rows", LCD_COUNT_STORE_ROWS);
    s_counts.store_upd_rows = read_count(counts, "store_upd_rows", LCD_COUNT_STORE_UPD_ROWS);

    const cJSON *version = cJSON_GetObjectItemCaseSensitive(doc, "root_version");
    if (cJSON_IsString(version) && version->valuestring) {
        ESP_LOGI(TAG, "pack contract '%s' v%s: %zu views, %zu actions",
                 style_id, version->valuestring, s_view_paths.size(), s_action_paths.size());
    }
    cJSON_Delete(doc);
    s_loaded = true;
    return true;
}

void lcd_ui_contract_reset(void)
{
    s_view_paths.clear();
    s_action_paths.clear();
    fill_default_counts();
    s_loaded = false;
}

bool lcd_ui_contract_loaded(void)
{
    return s_loaded;
}

const char *lcd_ui_remap_view(const char *baked_path)
{
    if (!baked_path || !s_loaded) {
        return baked_path;
    }
    const auto it = s_view_paths.find(baked_path);
    return it == s_view_paths.end() ? baked_path : it->second.c_str();
}

const char *lcd_ui_remap_action(const char *baked_name)
{
    if (!baked_name || !s_loaded) {
        return baked_name;
    }
    const auto it = s_action_paths.find(baked_name);
    return it == s_action_paths.end() ? baked_name : it->second.c_str();
}

const lcd_ui_runtime_counts_t *lcd_ui_runtime_counts(void)
{
    return &s_counts;
}
