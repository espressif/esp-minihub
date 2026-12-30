/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "claw_cap.h"
#include "minihub_mcp_server.h"

#include "minihub_agent_internal.h"

static const char *TAG = "minihub_agent_tools";

/* OpenAI/Anthropic tool names allow [a-zA-Z0-9_-] only — no dots.
 * Map the LLM-visible underscore name to the in-process MCP tool name. */
typedef struct {
    const char *llm_name;
    const char *mcp_name;
} tool_map_entry_t;

static const tool_map_entry_t s_tool_map[] = {
    {"minihub_points_list", "points.list"},
    {"minihub_points_get", "points.get"},
    {"minihub_points_history", "points.history"},
    {"minihub_points_set", "points.set"},
    {"minihub_command_invoke", "command.invoke"},
    {"minihub_rules_list", "rules.list"},
    {"minihub_rules_put", "rules.put"},
    {"minihub_adapters_get", "adapters.get"},
    {"minihub_hub_routes", "hub.routes"},
    {"minihub_hub_api", "hub.api"},
    {"minihub_hub_reload", "hub.reload"},
    {"minihub_store_config_get", "store.config.get"},
    {"minihub_store_config_set", "store.config.set"},
};

static const char *mcp_name_for(const char *llm_name)
{
    for (size_t i = 0; i < sizeof(s_tool_map) / sizeof(s_tool_map[0]); i++) {
        if (strcmp(s_tool_map[i].llm_name, llm_name) == 0) {
            return s_tool_map[i].mcp_name;
        }
    }
    return NULL;
}

#define MCP_SCHEMA_EMPTY  "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{}}"
#define MCP_SCHEMA_POINTS "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"type\":{\"type\":\"string\"},\"adapter\":{\"type\":\"string\"}}}"
#define MCP_SCHEMA_POINT  "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"point_id\":{\"type\":\"string\"}},\"required\":[\"point_id\"]}"
#define MCP_SCHEMA_HIST   "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"point_id\":{\"type\":\"string\"},\"limit\":{\"type\":\"string\"}},\"required\":[\"point_id\"]}"
#define MCP_SCHEMA_SET    "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"point_id\":{\"type\":\"string\"},\"value\":{\"type\":\"string\"}},\"required\":[\"point_id\",\"value\"]}"
#define MCP_SCHEMA_CMD    "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"point_id\":{\"type\":\"string\"},\"cmd\":{\"type\":\"string\"},\"params_json\":{\"type\":\"string\"}},\"required\":[\"point_id\",\"cmd\"]}"
#define MCP_SCHEMA_RULES  "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"rules_json\":{\"type\":\"string\"}},\"required\":[\"rules_json\"]}"
#define MCP_SCHEMA_API    "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"method\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"query\":{\"type\":\"string\"},\"body\":{\"type\":\"string\"}},\"required\":[\"method\",\"path\"]}"
#define MCP_SCHEMA_STORE_SET "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{\"custom_url\":{\"type\":\"string\"},\"disable_default\":{\"type\":\"string\"}}}"

#define DEFINE_TOOL_EXEC(fn_name, llm_id)                                            \
    static esp_err_t fn_name(const char *input_json,                                 \
                             const claw_cap_call_context_t *ctx,                     \
                             char *output, size_t output_size)                       \
    {                                                                                \
        (void)ctx;                                                                   \
        if (!output || output_size == 0) {                                           \
            return ESP_ERR_INVALID_ARG;                                              \
        }                                                                            \
        output[0] = '\0';                                                            \
        const char *mcp_id = mcp_name_for(llm_id);                                   \
        if (!mcp_id) {                                                               \
            return ESP_ERR_NOT_FOUND;                                                \
        }                                                                            \
        minihub_agent_note_tool_call(llm_id);                                        \
        esp_err_t err = minihub_mcp_local_call_tool(mcp_id, input_json,               \
                                                    output, output_size);            \
        if (err != ESP_OK) {                                                         \
            ESP_LOGW(TAG, "%s -> %s failed: %s", llm_id, mcp_id,                      \
                     esp_err_to_name(err));                                          \
            snprintf(output, output_size, "{\"error\":\"%s\"}",                       \
                     esp_err_to_name(err));                                          \
        }                                                                            \
        return err;                                                                  \
    }

DEFINE_TOOL_EXEC(exec_points_list, "minihub_points_list")
DEFINE_TOOL_EXEC(exec_points_get, "minihub_points_get")
DEFINE_TOOL_EXEC(exec_points_history, "minihub_points_history")
DEFINE_TOOL_EXEC(exec_points_set, "minihub_points_set")
DEFINE_TOOL_EXEC(exec_command_invoke, "minihub_command_invoke")
DEFINE_TOOL_EXEC(exec_rules_list, "minihub_rules_list")
DEFINE_TOOL_EXEC(exec_rules_put, "minihub_rules_put")
DEFINE_TOOL_EXEC(exec_adapters_get, "minihub_adapters_get")
DEFINE_TOOL_EXEC(exec_hub_routes, "minihub_hub_routes")
DEFINE_TOOL_EXEC(exec_hub_api, "minihub_hub_api")
DEFINE_TOOL_EXEC(exec_hub_reload, "minihub_hub_reload")
DEFINE_TOOL_EXEC(exec_store_config_get, "minihub_store_config_get")
DEFINE_TOOL_EXEC(exec_store_config_set, "minihub_store_config_set")

#define DESCRIPTOR(cap_id, desc, schema, exec)                                       \
    {                                                                                \
        .id = cap_id, .name = cap_id, .family = "minihub", .description = desc,       \
        .kind = CLAW_CAP_KIND_CALLABLE,                                               \
        .cap_flags = CLAW_CAP_FLAG_CALLABLE_BY_LLM,                                   \
        .input_schema_json = schema, .execute = exec,                                 \
    }

static const claw_cap_descriptor_t s_devices_descriptors[] = {
    DESCRIPTOR("minihub_points_list", "List MiniHub points with display name, value, online state, and exact point_id for later tool calls. When listing devices in a reply, keep a markdown table per type with columns 名称, 状态, and 在线 only; mark online as 是 and offline as 否 (Yes / No in English); never use emoji in the table because the LCD font has no emoji glyphs; never include point_id. Optional type and adapter filters.", MCP_SCHEMA_POINTS, exec_points_list),
    DESCRIPTOR("minihub_points_get", "Read the current value and properties of one point.", MCP_SCHEMA_POINT, exec_points_get),
    DESCRIPTOR("minihub_points_history", "Read recent history samples of one point.", MCP_SCHEMA_HIST, exec_points_history),
    DESCRIPTOR("minihub_points_set", "Write a value to one point.", MCP_SCHEMA_SET, exec_points_set),
    DESCRIPTOR("minihub_command_invoke", "Invoke a command on one point (point_id, cmd, optional params_json).", MCP_SCHEMA_CMD, exec_command_invoke),
};

static const claw_cap_descriptor_t s_automation_descriptors[] = {
    DESCRIPTOR("minihub_rules_list", "Read all existing MiniHub automation rules.", MCP_SCHEMA_EMPTY, exec_rules_list),
    DESCRIPTOR("minihub_rules_put", "Replace the whole MiniHub automation rule set; merge with rules.list first.", MCP_SCHEMA_RULES, exec_rules_put),
};

static const claw_cap_descriptor_t s_system_descriptors[] = {
    DESCRIPTOR("minihub_adapters_get", "Inspect configured adapters.", MCP_SCHEMA_EMPTY, exec_adapters_get),
    DESCRIPTOR("minihub_hub_routes", "Inspect Hub routes.", MCP_SCHEMA_EMPTY, exec_hub_routes),
    DESCRIPTOR("minihub_hub_api", "Call an internal MiniHub Hub API endpoint.", MCP_SCHEMA_API, exec_hub_api),
    DESCRIPTOR("minihub_hub_reload", "Reload the Hub configuration.", MCP_SCHEMA_EMPTY, exec_hub_reload),
    DESCRIPTOR("minihub_store_config_get", "Read Store configuration.", MCP_SCHEMA_EMPTY, exec_store_config_get),
    DESCRIPTOR("minihub_store_config_set", "Update Store configuration.", MCP_SCHEMA_STORE_SET, exec_store_config_set),
};

static const claw_cap_group_t s_devices_group = {
    .group_id = "minihub_devices",
    .descriptors = s_devices_descriptors,
    .descriptor_count = sizeof(s_devices_descriptors) / sizeof(s_devices_descriptors[0]),
};
static const claw_cap_group_t s_automation_group = {
    .group_id = "minihub_automation",
    .descriptors = s_automation_descriptors,
    .descriptor_count = sizeof(s_automation_descriptors) / sizeof(s_automation_descriptors[0]),
};
static const claw_cap_group_t s_system_group = {
    .group_id = "minihub_system",
    .descriptors = s_system_descriptors,
    .descriptor_count = sizeof(s_system_descriptors) / sizeof(s_system_descriptors[0]),
};

esp_err_t minihub_agent_tools_register_groups(void)
{
    const claw_cap_group_t *groups[] = {&s_devices_group, &s_automation_group, &s_system_group};
    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        if (claw_cap_group_exists(groups[i]->group_id)) {
            continue;
        }
        esp_err_t err = claw_cap_register_group(groups[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: %s", groups[i]->group_id, esp_err_to_name(err));
            return err;
        }
    }
    ESP_LOGI(TAG, "registered %d tool groups / %zu MCP mappings",
             (int)(sizeof(groups) / sizeof(groups[0])),
             sizeof(s_tool_map) / sizeof(s_tool_map[0]));
    return ESP_OK;
}

esp_err_t minihub_agent_tools_apply_visibility(const minihub_agent_cfg_t *cfg)
{
    const char *groups[MINIHUB_AGENT_CAP_GROUPS_MAX + 2];
    size_t count = 0;
    if (cfg) {
        for (size_t i = 0; i < cfg->enabled_cap_group_count &&
                            count < MINIHUB_AGENT_CAP_GROUPS_MAX; i++) {
            if (cfg->enabled_cap_groups[i][0] &&
                claw_cap_group_exists(cfg->enabled_cap_groups[i])) {
                groups[count++] = cfg->enabled_cap_groups[i];
            }
        }
    }
    /* Always expose the skill activation tool so Skills can be activated. */
    if (count < sizeof(groups) / sizeof(groups[0])) {
        groups[count++] = "cap_skill";
    }
    esp_err_t err = claw_cap_set_llm_visible_groups(groups, count);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set_llm_visible_groups failed: %s", esp_err_to_name(err));
    }
    return err;
}
