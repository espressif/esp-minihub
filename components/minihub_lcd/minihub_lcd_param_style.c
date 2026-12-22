/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_lcd_param_style.h"

#include <string.h>

const char *minihub_lcd_ui_element_to_widget(const char *ui)
{
    if (!ui || !ui[0]) {
        return "";
    }
    if (strcmp(ui, "ui.toggle") == 0 || strcmp(ui, "toggle") == 0) {
        return "toggle";
    }
    if (strcmp(ui, "ui.slider") == 0 || strcmp(ui, "slider") == 0 ||
        strcmp(ui, "hue-slider") == 0 || strcmp(ui, "hue_slider") == 0) {
        return "slider";
    }
    if (strcmp(ui, "ui.dropdown") == 0 || strcmp(ui, "dropdown") == 0) {
        return "dropdown";
    }
    if (strcmp(ui, "ui.button") == 0 || strcmp(ui, "button") == 0) {
        return "button";
    }
    if (strcmp(ui, "ui.text") == 0 || strcmp(ui, "text") == 0) {
        return "text";
    }
    if (strcmp(ui, "ui.hidden") == 0 || strcmp(ui, "hidden") == 0) {
        return "hidden";
    }
    return "";
}

const char *minihub_lcd_style_widget(const cJSON *style)
{
    if (!cJSON_IsObject(style)) {
        return "";
    }
    const cJSON *w = cJSON_GetObjectItem(style, "widget");
    if (cJSON_IsString(w) && w->valuestring) {
        const char *mapped = minihub_lcd_ui_element_to_widget(w->valuestring);
        return mapped[0] ? mapped : w->valuestring;
    }
    const cJSON *ui = cJSON_GetObjectItem(style, "ui_element");
    if (cJSON_IsString(ui) && ui->valuestring) {
        return minihub_lcd_ui_element_to_widget(ui->valuestring);
    }
    return "";
}

void minihub_lcd_merge_instance_style(cJSON **style_ptr, const cJSON *entry)
{
    if (!style_ptr || !cJSON_IsObject(entry)) {
        return;
    }
    static const char *keys[] = {"min", "max", "step", "unit", "access", "ui_element",
                                 "options"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const char *key = keys[i];
        const cJSON *v = cJSON_GetObjectItem(entry, key);
        if (!v) {
            continue;
        }
        if (!*style_ptr) {
            *style_ptr = cJSON_CreateObject();
            if (!*style_ptr) {
                return;
            }
        } else if (!cJSON_IsObject(*style_ptr)) {
            return;
        }
        cJSON_DeleteItemFromObject(*style_ptr, key);
        cJSON_AddItemToObject(*style_ptr, key, cJSON_Duplicate(v, 1));
    }
    /* Instance ui_element overrides catalog widget (same as Web). */
    const cJSON *ue = cJSON_GetObjectItem(entry, "ui_element");
    if (cJSON_IsString(ue) && ue->valuestring && ue->valuestring[0]) {
        const char *mapped = minihub_lcd_ui_element_to_widget(ue->valuestring);
        if (mapped[0] && cJSON_IsObject(*style_ptr)) {
            cJSON_DeleteItemFromObject(*style_ptr, "widget");
            cJSON_AddStringToObject(*style_ptr, "widget", mapped);
        }
    }
}
