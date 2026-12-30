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

#include "minihub_agent.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MINIHUB_AGENT_CAP_GROUPS_MAX 8
#define MINIHUB_AGENT_SHORTCUTS_MAX  4
#define MINIHUB_AGENT_RUNS_MAX       16
#define MINIHUB_AGENT_STATUS_CBS_MAX 8

typedef struct {
    char backend_type[48];
    char base_url[192];
    char model[96];
    char api_key[256];
    uint32_t timeout_ms;
    uint32_t max_tokens;
} minihub_agent_llm_cfg_t;

typedef struct {
    char id[32];
    char label[64];
    char prompt[256];
} minihub_agent_shortcut_t;

typedef struct {
    bool enabled;
    minihub_agent_llm_cfg_t llm;
    char enabled_cap_groups[MINIHUB_AGENT_CAP_GROUPS_MAX][48];
    size_t enabled_cap_group_count;
    struct {
        bool enabled;
        char bot_token[192];
        char default_chat_id[96];
    } tg;
    struct {
        bool enabled;
        char app_id[96];
        char app_secret[192];
        char default_chat_id[96];
    } feishu;
    struct {
        bool enabled;
        char app_id[96];
        char app_secret[192];
    } qq;
    struct {
        bool enabled;
        char token[256];
        char base_url[192];
        char account_id[96];
    } wechat;
    minihub_agent_shortcut_t shortcuts[MINIHUB_AGENT_SHORTCUTS_MAX];
    size_t shortcut_count;
} minihub_agent_cfg_t;

typedef struct {
    uint32_t request_id;
    char session_id[64];
    char status[16];
    minihub_agent_phase_t phase;
    char tool_calls[256];
    char user_text[512];
    char reply[1024];
    char error[256];
    int64_t ts_ms;
} minihub_agent_run_t;

esp_err_t minihub_agent_config_load(minihub_agent_cfg_t *cfg);
esp_err_t minihub_agent_config_save(const minihub_agent_cfg_t *cfg);
cJSON *minihub_agent_config_to_json(const minihub_agent_cfg_t *cfg, bool mask_secrets);
esp_err_t minihub_agent_config_apply_json(minihub_agent_cfg_t *cfg, const cJSON *body);
bool minihub_agent_config_llm_ready(const minihub_agent_cfg_t *cfg);

esp_err_t minihub_agent_tools_register_groups(void);
esp_err_t minihub_agent_tools_apply_visibility(const minihub_agent_cfg_t *cfg);

esp_err_t minihub_agent_register_http(void *httpd);

/* Shared runtime state owned by minihub_agent.c */
void minihub_agent_copy_config(minihub_agent_cfg_t *out);
bool minihub_agent_is_ip_ready(void);
esp_err_t minihub_agent_recursive_mkdir(const char *path);
unsigned minihub_agent_copy_runs(minihub_agent_run_t *out, unsigned max);
void minihub_agent_notify_status(void);
void minihub_agent_note_tool_call(const char *tool_name);
void minihub_agent_apply_runtime_config(const minihub_agent_cfg_t *cfg);

#ifdef __cplusplus
}
#endif
