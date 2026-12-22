/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>

#include "cJSON.h"
#include "minihub_lcd_param_style.h"
#include "unity.h"

TEST_CASE("lcd param style: catalog-unknown dropdown allocates style and keeps instance options",
          "[minihub_lcd][param_style]")
{
    cJSON *style = NULL;
    cJSON *entry = cJSON_Parse(
        "{"
        "  \"value\": \"previous\","
        "  \"access\": \"RW\","
        "  \"ui_element\": \"ui.dropdown\","
        "  \"options\": ["
        "    {\"value\": \"off\", \"labels\": {\"zh\": \"关闭\", \"en\": \"Off\"}},"
        "    {\"value\": \"previous\", \"labels\": {\"zh\": \"上次状态\", \"en\": \"Previous\"}}"
        "  ]"
        "}");
    TEST_ASSERT_NOT_NULL(entry);

    minihub_lcd_merge_instance_style(&style, entry);

    TEST_ASSERT_NOT_NULL(style);
    TEST_ASSERT_EQUAL_STRING("dropdown", minihub_lcd_style_widget(style));

    const cJSON *opts = cJSON_GetObjectItem(style, "options");
    TEST_ASSERT_TRUE(cJSON_IsArray(opts));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(opts));
    const cJSON *first = cJSON_GetArrayItem(opts, 0);
    TEST_ASSERT_EQUAL_STRING("off", cJSON_GetStringValue(cJSON_GetObjectItem(first, "value")));

    cJSON_Delete(style);
    cJSON_Delete(entry);
}

TEST_CASE("lcd param style: catalog-unknown ui.hidden resolves to hidden",
          "[minihub_lcd][param_style]")
{
    cJSON *style = NULL;
    cJSON *entry = cJSON_Parse("{\"value\": 42, \"ui_element\": \"ui.hidden\"}");
    TEST_ASSERT_NOT_NULL(entry);

    minihub_lcd_merge_instance_style(&style, entry);

    TEST_ASSERT_NOT_NULL(style);
    TEST_ASSERT_EQUAL_STRING("hidden", minihub_lcd_style_widget(style));

    cJSON_Delete(style);
    cJSON_Delete(entry);
}

TEST_CASE("lcd param style: instance ui_element and bounds override catalog defaults",
          "[minihub_lcd][param_style]")
{
    cJSON *style = cJSON_Parse(
        "{\"widget\": \"slider\", \"min\": 0, \"max\": 100, \"step\": 1}");
    cJSON *entry = cJSON_Parse(
        "{\"value\": \"low\", \"ui_element\": \"ui.dropdown\", "
        "\"options\": [{\"value\": \"low\"}, {\"value\": \"high\"}]}");
    TEST_ASSERT_NOT_NULL(style);
    TEST_ASSERT_NOT_NULL(entry);

    minihub_lcd_merge_instance_style(&style, entry);

    TEST_ASSERT_EQUAL_STRING("dropdown", minihub_lcd_style_widget(style));
    const cJSON *opts = cJSON_GetObjectItem(style, "options");
    TEST_ASSERT_TRUE(cJSON_IsArray(opts));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(opts));

    cJSON_Delete(style);
    cJSON_Delete(entry);
}

TEST_CASE("lcd param style: unknown ui_element outside closed set does not overwrite widget",
          "[minihub_lcd][param_style]")
{
    cJSON *style = NULL;
    cJSON *entry = cJSON_Parse("{\"value\": \"eco\", \"ui_element\": \"ui.custom_unknown\"}");
    TEST_ASSERT_NOT_NULL(entry);

    minihub_lcd_merge_instance_style(&style, entry);

    TEST_ASSERT_NOT_NULL(style);
    TEST_ASSERT_EQUAL_STRING("", minihub_lcd_style_widget(style));

    cJSON_Delete(style);
    cJSON_Delete(entry);
}
