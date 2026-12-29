/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MINIHUB_AGENT_PHASE_IDLE = 0,
    MINIHUB_AGENT_PHASE_THINKING,
    MINIHUB_AGENT_PHASE_CALLING_TOOL,
    MINIHUB_AGENT_PHASE_ERROR,
} minihub_agent_phase_t;

typedef struct {
    minihub_agent_phase_t phase;
    bool llm_configured;
    uint32_t active_request_id;
    char last_tool[48];
    char last_reply_preview[160];
} minihub_agent_status_t;

typedef void (*minihub_agent_status_cb_t)(const minihub_agent_status_t *status, void *ctx);

/**
 * @brief Prepare the agent subsystem (config load, status observers).
 */
esp_err_t minihub_agent_init(void);

/**
 * @brief Start the esp-claw light core and its registered capabilities.
 * Safe to call even when no LLM API key is configured yet.
 */
esp_err_t minihub_agent_start(void);

/**
 * @brief Register /api/v1/agent/... handlers on the main httpd.
 */
esp_err_t minihub_agent_register_http(void *httpd);

/**
 * @brief Reload /data/config/agent.json and hot-update LLM/IM/tool visibility.
 */
esp_err_t minihub_agent_reload_config(void);

/**
 * @brief Submit a user prompt asynchronously. Returns immediately with the run id.
 */
esp_err_t minihub_agent_submit(const char *session_id, const char *user_text,
                               const char *source_channel, const char *target_channel,
                               const char *target_chat_id, uint32_t *out_request_id);

/**
 * @brief Snapshot of the current agent status.
 */
esp_err_t minihub_agent_get_status(minihub_agent_status_t *out_status);

/**
 * @brief Register a status observer invoked whenever phase/reply changes.
 */
esp_err_t minihub_agent_register_status_cb(minihub_agent_status_cb_t cb, void *ctx);

/**
 * @brief Notify the agent that IPv4 is up (IM long connections may start now).
 * Overrides the weak stub in minihub_net.
 */
void minihub_agent_notify_got_ip(void);

/**
 * @brief Queue a text notification for configured IM channels (strong override
 * of the weak symbol declared in minihub_rules.c). Non-blocking: TLS sends run
 * on the dedicated im_notify task; returns ESP_ERR_NOT_FINISHED when the queue
 * is full and the message is dropped.
 */
esp_err_t minihub_im_notify_text(const char *text);

/**
 * @brief Triggered by minihub_rules when then.type == "agent".
 * Enforces a per-rule cooldown and drops requests when the core is busy.
 */
esp_err_t minihub_agent_rule_trigger(const char *rule_id, const char *prompt,
                                     const char *session_id, const char *target_channel,
                                     const char *target_chat_id);

/**
 * @brief Read an LCD shortcut (label / prompt) from agent.json.
 */
esp_err_t minihub_agent_get_shortcut(size_t index, char *label, size_t label_size,
                                     char *prompt, size_t prompt_size);

/**
 * @brief Copy the full last reply (or error text). REST status still exposes
 * only the 160-byte ``last_reply_preview``.
 */
esp_err_t minihub_agent_copy_last_reply(char *out, size_t out_size);

/**
 * @brief Submit the prompt of an LCD shortcut as an "lcd" source run.
 */
esp_err_t minihub_agent_run_shortcut(size_t index);

#ifdef __cplusplus
}
#endif
