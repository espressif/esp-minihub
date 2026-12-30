/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_littlefs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "claw_paths.h"
#include "claw_core.h"
#include "claw_cap.h"
#include "claw_skill.h"
#include "claw_event_router.h"
#include "claw_event_publisher.h"
#include "claw_agent_mgr.h"
#include "cap_skill_mgr.h"
#if CONFIG_MINIHUB_AGENT_MEMORY
#include "claw_memory.h"
#endif
#if CONFIG_MINIHUB_AGENT_IM
#include "cap_im_platform.h"
#include "cap_im_tg.h"
#include "cap_im_feishu.h"
#include "cap_im_qq.h"
#include "cap_im_wechat.h"
#endif

#include "minihub_net.h"
#include "minihub_paths.h"
#include "minihub_task.h"
#include "minihub_agent_internal.h"

static const char *TAG = "minihub_agent";

extern const uint8_t _binary_minihub_control_SKILL_md_start[] asm("_binary_minihub_control_SKILL_md_start");
extern const uint8_t _binary_minihub_control_SKILL_md_end[] asm("_binary_minihub_control_SKILL_md_end");
extern const uint8_t _binary_minihub_automation_SKILL_md_start[] asm("_binary_minihub_automation_SKILL_md_start");
extern const uint8_t _binary_minihub_automation_SKILL_md_end[] asm("_binary_minihub_automation_SKILL_md_end");

#define AGENT_ROOT_SYSTEM_PROMPT \
    "You are the MiniHub on-device home automation agent. " \
    "Use the provided tools to inspect and control real devices; never invent point IDs. " \
    "When listing devices, keep the previous grouped markdown tables: one table per device type, " \
    "with a heading such as the type name and count. Columns are only 名称, 状态, and 在线 " \
    "(or Name, State, Online in a non-Chinese reply). 名称 is the display `name`, 状态 is `value`, " \
    "and 在线 is 是 when `online` is true or 否 when false (Yes / No in a non-Chinese reply). " \
    "Do not use emoji such as checkmarks or crosses in the table, because the LCD font has no " \
    "emoji glyphs. Do not add a `point_id` column " \
    "and do not print `point_id` in the reply. If `name` is missing, use `type` as the name. " \
    "Do not switch that listing to a bullet list. Still pass the exact `point_id` to tool calls. " \
    "Keep replies concise and factual, in the same language as the user."

#define AGENT_RUN_COOLDOWN_DEFAULT_MS 30000
#define AGENT_STATUS_POLL_MS 300
#define AGENT_LAST_REPLY_MAX 4096
/* IM sends run mbedtls/TLS synchronously, so they must never execute on a
 * rule or status polling stack (rules_exec is only 4096 bytes). */
#define IM_NOTIFY_QUEUE_LEN 8
#define IM_NOTIFY_TASK_STACK 16384

typedef struct {
    uint32_t last_trigger_ms;
} rule_cooldown_t;

typedef enum {
    IM_NOTIFY_BROADCAST,
    IM_NOTIFY_WECHAT_LAST_CHAT,
} im_notify_kind_t;

typedef struct {
    im_notify_kind_t kind;
    char *text;
} im_notify_job_t;

static SemaphoreHandle_t s_lock;
static minihub_agent_cfg_t s_cfg;
static minihub_agent_status_t s_status;
static minihub_agent_status_cb_t s_status_cbs[MINIHUB_AGENT_STATUS_CBS_MAX];
static void *s_status_cb_ctx[MINIHUB_AGENT_STATUS_CBS_MAX];
static size_t s_status_cb_count;
static minihub_agent_run_t s_runs[MINIHUB_AGENT_RUNS_MAX];
static unsigned s_run_head;
static unsigned s_run_count;
static uint32_t s_next_local_request_id = 1;
static bool s_initialized;
static bool s_started;
static bool s_ip_ready;
/* sys_evt is 2304 bytes; minihub_agent_cfg_t is ~4 KiB. GOT_IP only raises this
 * flag, and mh_agent_stat (8192) applies IM from the static s_cfg. */
static volatile bool s_im_apply_pending;
static rule_cooldown_t s_rule_cooldowns[16];
static TaskHandle_t s_status_task;
static char s_active_session_id[64];
static char s_active_user_text[512];
static char s_active_source_channel[24];
static char s_active_target_channel[24];
static struct {
    uint32_t request_id;
    char tool_calls[256];
    char reply[1024];
} s_last_completion;
static char s_handle_session_id[64];
static char s_handle_user_text[512];
static char s_handle_tool_calls[256];
static char s_handle_reply[1024];
static char s_last_reply[AGENT_LAST_REPLY_MAX];
static QueueHandle_t s_im_notify_queue;

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static void lock_acquire(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void lock_release(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void apply_im_config(const minihub_agent_cfg_t *cfg);
static esp_err_t im_notify_enqueue(im_notify_kind_t kind, const char *text);
static void im_notify_task(void *arg);

esp_err_t minihub_agent_recursive_mkdir(const char *path)
{
    if (!path || !path[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    char buf[256];
    size_t len = strlen(path);
    if (len >= sizeof(buf)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(buf, path, len + 1);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t littlefs_space_provider(void *ctx, uint64_t *total_bytes, uint64_t *free_bytes)
{
    (void)ctx;
    size_t total = 0, used = 0;
    esp_err_t err = esp_littlefs_info("storage", &total, &used);
    if (err != ESP_OK) {
        return err;
    }
    *total_bytes = total;
    *free_bytes = used <= total ? (uint64_t)(total - used) : 0;
    return ESP_OK;
}

static void release_embedded_skill(const char *id, const uint8_t *start, const uint8_t *end)
{
    char dir[160];
    char path[200];
    snprintf(dir, sizeof(dir), "%s/%s", MINIHUB_AGENT_SKILLS_DIR, id);
    snprintf(path, sizeof(path), "%s/SKILL.md", dir);
    struct stat st;
    if (stat(path, &st) == 0) {
        return; /* never overwrite user edits */
    }
    minihub_agent_recursive_mkdir(dir);
    FILE *f = fopen(path, "w");
    if (!f) {
        ESP_LOGW(TAG, "cannot write built-in skill %s", path);
        return;
    }
    size_t len = (size_t)(end - start);
    fwrite(start, 1, len, f);
    fclose(f);
    ESP_LOGI(TAG, "released built-in skill %s (%u bytes)", id, (unsigned)len);
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} skills_builder_t;

static esp_err_t append_skill_entry(const claw_skill_catalog_entry_t *entry, void *user_ctx)
{
    skills_builder_t *b = (skills_builder_t *)user_ctx;
    if (!b || !entry || !entry->id) {
        return ESP_OK;
    }
    char line[384];
    int n = snprintf(line, sizeof(line), "- %s: %s (cap_groups:",
                     entry->id, entry->summary ? entry->summary : "");
    if (n <= 0) {
        return ESP_OK;
    }
    size_t len = (size_t)n;
    for (size_t i = 0; i < entry->cap_group_count && i < 8; i++) {
        int m = snprintf(line + len, sizeof(line) - len, "%s%s",
                         i ? "," : "", entry->cap_groups[i] ? entry->cap_groups[i] : "");
        if (m <= 0 || (size_t)m >= sizeof(line) - len) {
            break;
        }
        len += (size_t)m;
    }
    int tail = snprintf(line + len, sizeof(line) - len, ")\n");
    if (tail > 0) {
        len += (size_t)tail;
    }
    if (b->len + len + 1 > b->cap) {
        size_t next_cap = b->cap + len + 256;
        char *next = realloc(b->buf, next_cap);
        if (!next) {
            return ESP_ERR_NO_MEM;
        }
        b->buf = next;
        b->cap = next_cap;
    }
    memcpy(b->buf + b->len, line, len + 1);
    b->len += len;
    return ESP_OK;
}

static esp_err_t skills_list_collect(const claw_core_request_t *request,
                                     claw_core_context_t *out_context, void *user_ctx)
{
    (void)request;
    (void)user_ctx;
    if (!out_context) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out_context, 0, sizeof(*out_context));
    skills_builder_t builder = {0};
    builder.cap = 256;
    builder.buf = malloc(builder.cap);
    if (!builder.buf) {
        return ESP_ERR_NO_MEM;
    }
    static const char heading[] = "Available MiniHub skills:\n";
    memcpy(builder.buf, heading, sizeof(heading));
    builder.len = sizeof(heading) - 1;
    esp_err_t err = claw_skill_foreach_catalog_entry(append_skill_entry, &builder);
    if (err != ESP_OK) {
        free(builder.buf);
        return err;
    }
    out_context->kind = CLAW_CORE_CONTEXT_KIND_SYSTEM_PROMPT;
    out_context->content = builder.buf;
    return ESP_OK;
}

static const claw_core_context_provider_t s_skills_list_provider = {
    .name = "Skills List",
    .collect = skills_list_collect,
};

static void copy_utf8(char *dst, size_t dst_sz, const char *src)
{
    size_t n;

    if (!dst || dst_sz == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src) {
        return;
    }
    n = strlen(src);
    if (n >= dst_sz) {
        n = dst_sz - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void record_run(uint32_t request_id, const char *session_id,
                       const char *user_text, const char *tool_calls,
                       const char *status, const char *reply, const char *error)
{
    lock_acquire();
    minihub_agent_run_t *r = &s_runs[s_run_head];
    memset(r, 0, sizeof(*r));
    r->request_id = request_id ? request_id : s_next_local_request_id++;
    if (session_id) {
        strncpy(r->session_id, session_id, sizeof(r->session_id) - 1);
    }
    strncpy(r->status, status, sizeof(r->status) - 1);
    r->phase = strcmp(status, "error") == 0 ? MINIHUB_AGENT_PHASE_ERROR : MINIHUB_AGENT_PHASE_IDLE;
    if (tool_calls) {
        strncpy(r->tool_calls, tool_calls, sizeof(r->tool_calls) - 1);
    }
    if (user_text) {
        strncpy(r->user_text, user_text, sizeof(r->user_text) - 1);
    }
    if (reply) {
        strncpy(r->reply, reply, sizeof(r->reply) - 1);
    }
    if (error) {
        strncpy(r->error, error, sizeof(r->error) - 1);
    }
    r->ts_ms = (int64_t)time(NULL) * 1000;
    s_run_head = (s_run_head + 1) % MINIHUB_AGENT_RUNS_MAX;
    if (s_run_count < MINIHUB_AGENT_RUNS_MAX) {
        s_run_count++;
    }

    /* A later run may already have started (IM/router). Do not clobber it. */
    if (s_status.active_request_id == 0 || s_status.active_request_id == r->request_id) {
        s_status.active_request_id = 0;
        s_status.phase = strcmp(status, "error") == 0 ? MINIHUB_AGENT_PHASE_ERROR : MINIHUB_AGENT_PHASE_IDLE;
    }
    if (reply) {
        copy_utf8(s_last_reply, sizeof(s_last_reply), reply);
        strncpy(s_status.last_reply_preview, reply,
                sizeof(s_status.last_reply_preview) - 1);
        s_status.last_reply_preview[sizeof(s_status.last_reply_preview) - 1] = '\0';
    } else if (error) {
        copy_utf8(s_last_reply, sizeof(s_last_reply), error);
        snprintf(s_status.last_reply_preview, sizeof(s_status.last_reply_preview), "%s", error);
    }
    lock_release();
    minihub_agent_notify_status();
}

static bool channel_is_im(const char *channel)
{
    return channel && channel[0] &&
           (strcmp(channel, "wechat") == 0 || strcmp(channel, "qq") == 0 ||
            strcmp(channel, "telegram") == 0 || strcmp(channel, "tg") == 0 ||
            strcmp(channel, "feishu") == 0);
}

/* LCD / Web / local rule runs have no IM target, so the router never delivers
 * their reply. If WeChat already has a saved inbound chat, send that reply
 * there as well. IM-originated runs already publish out_message. Queue the
 * send so no TLS runs on the agent status polling stack. */
static void forward_local_reply_to_wechat(void)
{
#if CONFIG_MINIHUB_AGENT_IM
    char source[24];
    char target[24];

    lock_acquire();
    strlcpy(source, s_active_source_channel, sizeof(source));
    strlcpy(target, s_active_target_channel, sizeof(target));
    if (s_last_reply[0] && !target[0] && !channel_is_im(source)) {
        (void)im_notify_enqueue(IM_NOTIFY_WECHAT_LAST_CHAT, s_last_reply);
    }
    lock_release();
#endif
}

static void completion_observer(const claw_core_completion_summary_t *summary, void *user_ctx)
{
    (void)user_ctx;
    if (!summary) {
        return;
    }
    ESP_LOGI(TAG, "run %" PRIu32 " completed, tools=[%s], reply_len=%zu",
             summary->request_id,
             summary->tool_calls_csv ? summary->tool_calls_csv : "",
             summary->final_text ? strlen(summary->final_text) : 0);
    lock_acquire();
    s_last_completion.request_id = summary->request_id;
    s_last_completion.tool_calls[0] = '\0';
    s_last_completion.reply[0] = '\0';
    if (summary->tool_calls_csv) {
        strncpy(s_last_completion.tool_calls, summary->tool_calls_csv,
                sizeof(s_last_completion.tool_calls) - 1);
        s_last_completion.tool_calls[sizeof(s_last_completion.tool_calls) - 1] = '\0';
    }
    if (summary->final_text) {
        strncpy(s_last_completion.reply, summary->final_text,
                sizeof(s_last_completion.reply) - 1);
        s_last_completion.reply[sizeof(s_last_completion.reply) - 1] = '\0';
    }
    lock_release();
}

static esp_err_t on_request_start(const claw_core_request_t *request, void *user_ctx)
{
    (void)user_ctx;
    lock_acquire();
    s_status.active_request_id = request ? request->request_id : 0;
    s_status.phase = MINIHUB_AGENT_PHASE_THINKING;
    s_status.last_tool[0] = '\0';
    s_active_session_id[0] = '\0';
    s_active_user_text[0] = '\0';
    s_active_source_channel[0] = '\0';
    s_active_target_channel[0] = '\0';
    if (request && request->session_id) {
        strncpy(s_active_session_id, request->session_id, sizeof(s_active_session_id) - 1);
        s_active_session_id[sizeof(s_active_session_id) - 1] = '\0';
    }
    if (request && request->user_text) {
        strncpy(s_active_user_text, request->user_text, sizeof(s_active_user_text) - 1);
        s_active_user_text[sizeof(s_active_user_text) - 1] = '\0';
    }
    if (request && request->source_channel) {
        strncpy(s_active_source_channel, request->source_channel, sizeof(s_active_source_channel) - 1);
        s_active_source_channel[sizeof(s_active_source_channel) - 1] = '\0';
    }
    if (request && request->target_channel) {
        strncpy(s_active_target_channel, request->target_channel, sizeof(s_active_target_channel) - 1);
        s_active_target_channel[sizeof(s_active_target_channel) - 1] = '\0';
    }
    lock_release();
    minihub_agent_notify_status();
    return ESP_OK;
}

/* LCD / REST / rule submits push a response in finish_request(). IM, the event
 * router and some manager paths set SKIP_RESPONSE_QUEUE, so they never appear
 * on that queue. completion_observer still fires on success for every run. */
static void handle_response(const claw_core_response_t *response)
{
    uint32_t request_id = response->request_id;
    bool ok = (response->status == CLAW_CORE_RESPONSE_STATUS_OK && response->text);
    lock_acquire();
    s_handle_session_id[0] = '\0';
    s_handle_user_text[0] = '\0';
    s_handle_tool_calls[0] = '\0';
    if (s_status.active_request_id == request_id) {
        strncpy(s_handle_session_id, s_active_session_id, sizeof(s_handle_session_id) - 1);
        strncpy(s_handle_user_text, s_active_user_text, sizeof(s_handle_user_text) - 1);
    }
    if (s_last_completion.request_id == request_id) {
        strncpy(s_handle_tool_calls, s_last_completion.tool_calls, sizeof(s_handle_tool_calls) - 1);
        s_last_completion.request_id = 0;
    }
    lock_release();
    record_run(request_id, s_handle_session_id[0] ? s_handle_session_id : NULL,
               s_handle_user_text[0] ? s_handle_user_text : NULL, s_handle_tool_calls,
               ok ? "done" : "error", ok ? response->text : NULL,
               ok ? NULL : response->error_message);
    if (ok) {
        forward_local_reply_to_wechat();
    }
}

static bool receive_response(claw_core_handle_t core, uint32_t timeout_ms)
{
    claw_core_response_t response;
    memset(&response, 0, sizeof(response));
    /* timeout_ms must be > 0: claw_core_response_receive_for() checks
     * elapsed >= pdMS_TO_TICKS(timeout_ms) before reading the queue, so 0
     * always returns ESP_ERR_TIMEOUT without dequeuing anything. */
    if (claw_core_receive(core, &response, timeout_ms) != ESP_OK) {
        return false;
    }
    handle_response(&response);
    claw_core_response_free(&response);
    return true;
}

/* Runs that skip the response queue still call on_request_start(), which marks
 * the LCD/Web status thinking. When the core returns to idle with no queued
 * response, close that run from the completion observer (success) or as error. */
static void finish_skipped_queue_run(claw_core_handle_t core)
{
    uint32_t request_id = 0;
    bool ok = false;

    lock_acquire();
    request_id = s_status.active_request_id;
    lock_release();
    if (request_id == 0) {
        return;
    }
    if (claw_core_get_agent_loop_phase(core) != CLAW_CORE_AGENT_LOOP_PHASE_IDLE) {
        return;
    }
    /* Queued runs go idle and then push the response. Give that a short window
     * so a late LCD/REST completion is not mistaken for a skipped-queue run. */
    if (receive_response(core, 50)) {
        return;
    }

    lock_acquire();
    if (s_status.active_request_id != request_id) {
        lock_release();
        return;
    }
    s_handle_session_id[0] = '\0';
    s_handle_user_text[0] = '\0';
    s_handle_tool_calls[0] = '\0';
    s_handle_reply[0] = '\0';
    strncpy(s_handle_session_id, s_active_session_id, sizeof(s_handle_session_id) - 1);
    s_handle_session_id[sizeof(s_handle_session_id) - 1] = '\0';
    strncpy(s_handle_user_text, s_active_user_text, sizeof(s_handle_user_text) - 1);
    s_handle_user_text[sizeof(s_handle_user_text) - 1] = '\0';
    ok = (s_last_completion.request_id == request_id);
    if (ok) {
        strncpy(s_handle_tool_calls, s_last_completion.tool_calls, sizeof(s_handle_tool_calls) - 1);
        s_handle_tool_calls[sizeof(s_handle_tool_calls) - 1] = '\0';
        strncpy(s_handle_reply, s_last_completion.reply, sizeof(s_handle_reply) - 1);
        s_handle_reply[sizeof(s_handle_reply) - 1] = '\0';
        s_last_completion.request_id = 0;
    }
    lock_release();

    ESP_LOGI(TAG, "run %" PRIu32 " finished without response queue, status=%s",
             request_id, ok ? "done" : "error");
    record_run(request_id,
               s_handle_session_id[0] ? s_handle_session_id : NULL,
               s_handle_user_text[0] ? s_handle_user_text : NULL,
               s_handle_tool_calls,
               ok ? "done" : "error",
               ok ? s_handle_reply : NULL,
               ok ? NULL : "request failed");
    if (ok) {
        forward_local_reply_to_wechat();
    }
}

void minihub_agent_note_tool_call(const char *tool_name)
{
    if (!tool_name) {
        return;
    }
    lock_acquire();
    strncpy(s_status.last_tool, tool_name, sizeof(s_status.last_tool) - 1);
    s_status.last_tool[sizeof(s_status.last_tool) - 1] = '\0';
    s_status.phase = MINIHUB_AGENT_PHASE_CALLING_TOOL;
    lock_release();
    minihub_agent_notify_status();
}

void minihub_agent_notify_status(void)
{
    minihub_agent_status_cb_t cbs[MINIHUB_AGENT_STATUS_CBS_MAX];
    void *ctxs[MINIHUB_AGENT_STATUS_CBS_MAX];
    size_t count;
    minihub_agent_status_t snapshot;
    lock_acquire();
    snapshot = s_status;
    count = s_status_cb_count;
    for (size_t i = 0; i < count; i++) {
        cbs[i] = s_status_cbs[i];
        ctxs[i] = s_status_cb_ctx[i];
    }
    lock_release();
    for (size_t i = 0; i < count; i++) {
        cbs[i](&snapshot, ctxs[i]);
    }
}

static void status_poll_task(void *arg)
{
    (void)arg;
    while (s_started) {
        if (s_im_apply_pending) {
            s_im_apply_pending = false;
            if (s_ip_ready) {
                apply_im_config(&s_cfg);
            }
        }
        claw_core_handle_t core = claw_agent_mgr_get_root_core();
        if (!core) {
            vTaskDelay(pdMS_TO_TICKS(AGENT_STATUS_POLL_MS));
            continue;
        }
        if (receive_response(core, AGENT_STATUS_POLL_MS)) {
            continue;
        }
        lock_acquire();
        bool active = (s_status.active_request_id != 0);
        lock_release();
        if (!active) {
            continue;
        }
        claw_core_agent_loop_phase_t phase = claw_core_get_agent_loop_phase(core);
        minihub_agent_phase_t next;
        if (phase == CLAW_CORE_AGENT_LOOP_PHASE_RUNNING_TOOL) {
            next = MINIHUB_AGENT_PHASE_CALLING_TOOL;
        } else if (phase == CLAW_CORE_AGENT_LOOP_PHASE_IDLE) {
            finish_skipped_queue_run(core);
            continue;
        } else {
            next = MINIHUB_AGENT_PHASE_THINKING;
        }
        lock_acquire();
        bool changed = (s_status.phase != next);
        s_status.phase = next;
        lock_release();
        if (changed) {
            minihub_agent_notify_status();
        }
    }
    s_status_task = NULL;
    vTaskDelete(NULL);
}

static void build_core_config(const minihub_agent_cfg_t *cfg, claw_core_config_t *out)
{
    memset(out, 0, sizeof(*out));
    out->instance_id = 0;
    out->api_key = cfg->llm.api_key;
    out->backend_type = cfg->llm.backend_type[0] ? cfg->llm.backend_type : "openai_compatible";
    out->model = cfg->llm.model[0] ? cfg->llm.model : "gpt-4o-mini";
    out->base_url = cfg->llm.base_url[0] ? cfg->llm.base_url : "https://api.openai.com/v1";
    out->timeout_ms = cfg->llm.timeout_ms ? cfg->llm.timeout_ms : 30000;
    out->max_tokens = cfg->llm.max_tokens ? cfg->llm.max_tokens : 1024;
    out->supports_tools = true;
    out->system_prompt = AGENT_ROOT_SYSTEM_PROMPT;
    out->call_cap = claw_cap_call_from_core;
    out->cap_user_ctx = NULL;
#if CONFIG_MINIHUB_AGENT_MEMORY
    out->persist_context = claw_memory_persist_context_callback;
    out->request_gate = claw_memory_request_gate_callback;
    out->on_request_start = on_request_start;
    out->collect_stage_note = claw_memory_stage_note_callback;
#else
    out->on_request_start = on_request_start;
#endif
    out->task_stack_size = CONFIG_MINIHUB_AGENT_TASK_STACK_SIZE;
    out->task_priority = 5;
    out->task_core = tskNO_AFFINITY;
    out->max_tool_iterations = CONFIG_MINIHUB_AGENT_MAX_TOOL_ITERATIONS;
    out->request_queue_len = 4;
    out->response_queue_len = 4;
    out->max_context_providers = 8;
}

static void apply_im_config(const minihub_agent_cfg_t *cfg)
{
#if CONFIG_MINIHUB_AGENT_IM
    if (!s_ip_ready) {
        return;
    }
    if (cfg->tg.enabled && cfg->tg.bot_token[0]) {
        cap_im_tg_set_token(cfg->tg.bot_token);
        cap_im_tg_start();
    }
    if (cfg->feishu.enabled && cfg->feishu.app_id[0] && cfg->feishu.app_secret[0]) {
        cap_im_feishu_set_credentials(cfg->feishu.app_id, cfg->feishu.app_secret);
        cap_im_feishu_start();
    }
    if (cfg->qq.enabled && cfg->qq.app_id[0] && cfg->qq.app_secret[0]) {
        cap_im_qq_set_credentials(cfg->qq.app_id, cfg->qq.app_secret);
        cap_im_qq_start();
    }
    if (cfg->wechat.enabled && cfg->wechat.token[0]) {
        cap_im_wechat_client_config_t wc = {0};
        wc.token = cfg->wechat.token;
        wc.base_url = cfg->wechat.base_url[0] ? cfg->wechat.base_url : "https://ilinkai.weixin.qq.com";
        wc.account_id = cfg->wechat.account_id[0] ? cfg->wechat.account_id : NULL;
        cap_im_wechat_set_client_config(&wc);
        cap_im_wechat_qr_login_mark_persisted();
        esp_err_t werr = cap_im_wechat_start();
        ESP_LOGI(TAG, "wechat IM configured (account=%s, base=%s, start=%s)",
                 wc.account_id ? wc.account_id : "", wc.base_url, esp_err_to_name(werr));
    } else {
        cap_im_wechat_client_config_t wc = {0};
        cap_im_wechat_set_client_config(&wc);
    }
#else
    (void)cfg;
#endif
}

void minihub_agent_apply_runtime_config(const minihub_agent_cfg_t *cfg)
{
    if (!s_started || !cfg) {
        return;
    }
    claw_core_handle_t core = claw_agent_mgr_get_root_core();
    if (core) {
        claw_core_config_t core_cfg;
        build_core_config(cfg, &core_cfg);
        esp_err_t err = claw_agent_mgr_update_core_config(&core_cfg);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "update core config failed: %s", esp_err_to_name(err));
        }
    }
    minihub_agent_tools_apply_visibility(cfg);
    apply_im_config(cfg);
    lock_acquire();
    s_status.llm_configured = minihub_agent_config_llm_ready(cfg);
    lock_release();
    minihub_agent_notify_status();
}

esp_err_t minihub_agent_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    esp_err_t err = minihub_agent_config_load(&s_cfg);
    if (err != ESP_OK) {
        return err;
    }
    s_status.llm_configured = minihub_agent_config_llm_ready(&s_cfg);
    s_initialized = true;
    ESP_LOGI(TAG, "initialized (llm=%s)", s_status.llm_configured ? "configured" : "unconfigured");
    return ESP_OK;
}

esp_err_t minihub_agent_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (!s_initialized) {
        esp_err_t err = minihub_agent_init();
        if (err != ESP_OK) {
            return err;
        }
    }
    /* 1. Storage directories. */
    const char *dirs[] = {
        MINIHUB_AGENT_DIR, MINIHUB_AGENT_SYSTEM_DIR, MINIHUB_AGENT_SKILLS_DIR,
        MINIHUB_AGENT_SESSIONS_DIR, MINIHUB_AGENT_MEMORY_DIR,
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        esp_err_t err = minihub_agent_recursive_mkdir(dirs[i]);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "mkdir %s failed: %s", dirs[i], esp_err_to_name(err));
        }
    }

    /* 2. Paths and space provider. */
    claw_paths_set(CLAW_PATH_DATA, MINIHUB_AGENT_DIR);
    claw_paths_set(CLAW_PATH_SYSTEM, MINIHUB_AGENT_SYSTEM_DIR);
    claw_paths_set_space_provider(CLAW_PATH_DATA, littlefs_space_provider, NULL);

    /* 3. Event router. Seed default out_message -> IM rule if missing so
     * agent replies are delivered back to WeChat / Telegram / Feishu / QQ. */
    struct stat rst;
    if (stat(MINIHUB_AGENT_ROUTER_JSON, &rst) != 0 || rst.st_size == 0) {
        static const char *kDefaultRouterRules =
            "[\n"
            "  {\n"
            "    \"id\": \"agent_out_message_send_message\",\n"
            "    \"description\": \"Deliver agent output messages to the original IM chat.\",\n"
            "    \"enabled\": true,\n"
            "    \"consume_on_match\": true,\n"
            "    \"ack\": \"{{event.source_channel}} agent output sent\",\n"
            "    \"match\": {\n"
            "      \"source_cap\": \"claw_core\",\n"
            "      \"event_type\": \"out_message\",\n"
            "      \"content_type\": \"text\"\n"
            "    },\n"
            "    \"actions\": [\n"
            "      {\n"
            "        \"type\": \"send_message\",\n"
            "        \"input\": {\n"
            "          \"channel\": \"{{event.source_channel}}\",\n"
            "          \"chat_id\": \"{{event.chat_id}}\",\n"
            "          \"message\": \"{{event.text}}\"\n"
            "        }\n"
            "      }\n"
            "    ]\n"
            "  }\n"
            "]\n";
        FILE *rf = fopen(MINIHUB_AGENT_ROUTER_JSON, "w");
        if (rf) {
            fwrite(kDefaultRouterRules, 1, strlen(kDefaultRouterRules), rf);
            fclose(rf);
            ESP_LOGI(TAG, "seeded default %s", MINIHUB_AGENT_ROUTER_JSON);
        }
    }
    claw_event_router_config_t router_cfg = {0};
    router_cfg.default_route_messages_to_agent = true;
    router_cfg.rules_path = MINIHUB_AGENT_ROUTER_JSON;
    /* send_message runs the IM HTTP/TLS client on this task; 8 KiB overflowed
     * in mbedtls_sha512 during a Feishu send. */
    router_cfg.task_stack_size = CONFIG_MINIHUB_AGENT_ROUTER_STACK_SIZE;
    router_cfg.task_priority = 5;
    router_cfg.agent_submit_timeout_ms = 1000;
    esp_err_t err = claw_event_router_init(&router_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_event_router_init: %s", esp_err_to_name(err));
        return err;
    }

    /* 4. Optional memory. */
#if CONFIG_MINIHUB_AGENT_MEMORY
    claw_memory_config_t mem_cfg = {0};
    mem_cfg.session_root_dir = MINIHUB_AGENT_SESSIONS_DIR;
    mem_cfg.memory_root_dir = MINIHUB_AGENT_MEMORY_DIR;
    mem_cfg.max_message_chars = 4096;
    mem_cfg.max_tool_iterations = CONFIG_MINIHUB_AGENT_MAX_TOOL_ITERATIONS;
    err = claw_memory_init(&mem_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_memory_init: %s", esp_err_to_name(err));
        return err;
    }
#endif

    /* 5. Built-in Skills (non-destructive) + skill registry. */
    release_embedded_skill("minihub_control", _binary_minihub_control_SKILL_md_start,
                           _binary_minihub_control_SKILL_md_end);
    release_embedded_skill("minihub_automation", _binary_minihub_automation_SKILL_md_start,
                           _binary_minihub_automation_SKILL_md_end);
    claw_skill_config_t skill_cfg = {
        .session_state_root_dir = MINIHUB_AGENT_SESSIONS_DIR,
        .max_file_bytes = 16384,
    };
    err = claw_skill_init(&skill_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_skill_init: %s", esp_err_to_name(err));
        return err;
    }
    claw_skill_add_directory(MINIHUB_AGENT_SKILLS_DIR);
    claw_skill_reload_registry();

    /* 6. Capabilities. */
    err = claw_cap_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_cap_init: %s", esp_err_to_name(err));
        return err;
    }
    cap_skill_mgr_register_group();
    minihub_agent_tools_register_groups();
#if CONFIG_MINIHUB_AGENT_IM
    cap_im_platform_register_groups();
#endif
    minihub_agent_tools_apply_visibility(&s_cfg);
    /* Set IM credentials before claw_cap_start_all triggers gateway .start. */
    apply_im_config(&s_cfg);
    err = claw_cap_start_all();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_cap_start_all: %s", esp_err_to_name(err));
        return err;
    }

    /* 7. IM outbound bindings. */
#if CONFIG_MINIHUB_AGENT_IM
    claw_event_router_register_outbound_binding("telegram", "tg_send_message");
    claw_event_router_register_outbound_binding("feishu", "feishu_send_message");
    claw_event_router_register_outbound_binding("qq", "qq_send_message");
    claw_event_router_register_outbound_binding("wechat", "wechat_send_message");
#endif

    /* 8. Core + root agent. */
    claw_core_config_t core_cfg;
    build_core_config(&s_cfg, &core_cfg);
    const claw_core_context_provider_t base_providers[] = {
        s_skills_list_provider,
#if CONFIG_MINIHUB_AGENT_MEMORY
        claw_memory_profile_provider,
        claw_memory_long_term_lightweight_provider,
        claw_memory_session_history_provider,
#endif
    };
    claw_agent_mgr_config_t mgr_cfg = {
        .core_config = &core_cfg,
        .base_context_providers = base_providers,
        .base_context_provider_count = sizeof(base_providers) / sizeof(base_providers[0]),
        .root_agent_system_prompt = AGENT_ROOT_SYSTEM_PROMPT,
    };
    err = claw_agent_mgr_init(&mgr_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_agent_mgr_init: %s", esp_err_to_name(err));
        return err;
    }
    const char *root_id = NULL;
    err = claw_agent_mgr_create_root_agent(&root_id);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_agent_mgr_create_root_agent: %s", esp_err_to_name(err));
        return err;
    }
    claw_core_handle_t core = claw_agent_mgr_get_root_core();
    if (core) {
        claw_core_add_completion_observer(core, completion_observer, NULL);
    }

    /* 9. Router and status polling. */
    err = claw_event_router_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "claw_event_router_start: %s", esp_err_to_name(err));
        return err;
    }
    s_im_notify_queue = xQueueCreate(IM_NOTIFY_QUEUE_LEN, sizeof(im_notify_job_t *));
    if (!s_im_notify_queue) {
        ESP_LOGE(TAG, "IM notify queue create failed");
        return ESP_ERR_NO_MEM;
    }
    if (minihub_task_create_psram(im_notify_task, "im_notify", IM_NOTIFY_TASK_STACK,
                                  NULL, 2, NULL) != pdPASS) {
        s_im_notify_queue = NULL;
        ESP_LOGE(TAG, "IM notify task create failed");
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    xTaskCreate(status_poll_task, "mh_agent_stat", 8192, NULL, 2, &s_status_task);
    s_ip_ready = minihub_net_has_ip();
    if (s_ip_ready) {
        apply_im_config(&s_cfg);
    }
    ESP_LOGI(TAG, "started (root=%s, memory=%d, im=%d)", root_id ? root_id : "?",
             CONFIG_MINIHUB_AGENT_MEMORY, CONFIG_MINIHUB_AGENT_IM);
    /* LCD registers its observer before agent init, so the first paint still
     * sees empty shortcuts. Notify now that agent.json is loaded. */
    minihub_agent_notify_status();
    return ESP_OK;
}

esp_err_t minihub_agent_reload_config(void)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = minihub_agent_config_load(cfg);
    if (err != ESP_OK) {
        free(cfg);
        return err;
    }
    lock_acquire();
    s_cfg = *cfg;
    lock_release();
    /* Runtime apply keeps pointers into the live config; use the static copy. */
    minihub_agent_apply_runtime_config(&s_cfg);
    free(cfg);
    return ESP_OK;
}

void minihub_agent_copy_config(minihub_agent_cfg_t *out)
{
    if (!out) {
        return;
    }
    lock_acquire();
    *out = s_cfg;
    lock_release();
}

bool minihub_agent_is_ip_ready(void)
{
    return s_ip_ready;
}

unsigned minihub_agent_copy_runs(minihub_agent_run_t *out, unsigned max)
{
    unsigned n = 0;
    lock_acquire();
    n = s_run_count;
    if (n > max) {
        n = max;
    }
    if (out && n) {
        unsigned start = (s_run_head + MINIHUB_AGENT_RUNS_MAX - s_run_count) % MINIHUB_AGENT_RUNS_MAX;
        for (unsigned i = 0; i < n; i++) {
            out[i] = s_runs[(start + i) % MINIHUB_AGENT_RUNS_MAX];
        }
    }
    lock_release();
    return n;
}

esp_err_t minihub_agent_submit(const char *session_id, const char *user_text,
                               const char *source_channel, const char *target_channel,
                               const char *target_chat_id, uint32_t *out_request_id)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        return ESP_ERR_NO_MEM;
    }
    minihub_agent_copy_config(cfg);
    if (!s_started || !cfg->enabled || !minihub_agent_config_llm_ready(cfg) ||
        !user_text || !user_text[0]) {
        ESP_LOGW(TAG, "submit rejected started=%d enabled=%d llm=%d text=%d",
                 s_started ? 1 : 0, cfg->enabled ? 1 : 0,
                 minihub_agent_config_llm_ready(cfg) ? 1 : 0,
                 (user_text && user_text[0]) ? 1 : 0);
        free(cfg);
        return ESP_ERR_INVALID_STATE;
    }
    free(cfg);
    lock_acquire();
    bool busy = s_status.active_request_id != 0;
    lock_release();
    if (busy) {
        ESP_LOGW(TAG, "submit dropped: core busy");
        return ESP_ERR_INVALID_STATE;
    }
    uint32_t request_id = 0;
    esp_err_t err;
    if (target_channel && target_channel[0]) {
        claw_agent_mgr_root_input_t input = {0};
        claw_core_message_receipt_t receipt = {0};
        input.session_id = session_id;
        input.session_policy = CLAW_SESSION_POLICY_CHAT;
        input.user_text = user_text;
        input.source_channel = source_channel;
        input.target_channel = target_channel;
        input.target_chat_id = target_chat_id;
        input.flags = CLAW_CORE_REQUEST_FLAG_PUBLISH_OUT_MESSAGE;
        err = claw_agent_mgr_post_root_message(&input, 0, &receipt);
        request_id = receipt.run_id;
    } else {
        err = claw_agent_mgr_start_root_run_text(user_text, session_id, 0, 0, &request_id);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "submit failed: %s", esp_err_to_name(err));
        return err;
    }
    if (out_request_id) {
        *out_request_id = request_id;
    }
    /* on_request_start() sets active_request_id/phase; drain_responses() clears
     * them from the response queue on both success and failure. */
    ESP_LOGI(TAG, "submitted request %" PRIu32 " (session=%s target=%s)", request_id,
             session_id ? session_id : "default",
             (target_channel && target_channel[0]) ? target_channel : "-");
    return ESP_OK;
}

esp_err_t minihub_agent_get_status(minihub_agent_status_t *out_status)
{
    if (!out_status) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_acquire();
    *out_status = s_status;
    lock_release();
    return ESP_OK;
}

esp_err_t minihub_agent_register_status_cb(minihub_agent_status_cb_t cb, void *ctx)
{
    if (!cb) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_acquire();
    esp_err_t err = ESP_OK;
    if (s_status_cb_count >= MINIHUB_AGENT_STATUS_CBS_MAX) {
        err = ESP_ERR_NO_MEM;
    } else {
        s_status_cbs[s_status_cb_count] = cb;
        s_status_cb_ctx[s_status_cb_count] = ctx;
        s_status_cb_count++;
    }
    lock_release();
    return err;
}

void minihub_agent_notify_got_ip(void)
{
    s_ip_ready = true;
    if (s_started) {
        s_im_apply_pending = true;
    }
}

#if CONFIG_MINIHUB_AGENT_IM
static void im_notify_send_broadcast(const char *text)
{
    minihub_agent_cfg_t *cfg_copy = malloc(sizeof(*cfg_copy));
    if (!cfg_copy) {
        return;
    }
    minihub_agent_copy_config(cfg_copy);
    const minihub_agent_cfg_t *cfg = cfg_copy;
    esp_err_t last_err = ESP_ERR_NOT_FOUND;
    if (cfg->tg.enabled && cfg->tg.bot_token[0] && cfg->tg.default_chat_id[0]) {
        last_err = cap_im_tg_send_text(cfg->tg.default_chat_id, text);
    }
    if (cfg->feishu.enabled && cfg->feishu.app_id[0] && cfg->feishu.default_chat_id[0]) {
        esp_err_t err = cap_im_feishu_send_text(cfg->feishu.default_chat_id, text);
        if (err == ESP_OK) {
            last_err = ESP_OK;
        }
    }
    if (cfg->qq.enabled && cfg->qq.app_id[0] && cfg->qq.app_secret[0]) {
        char chat_id[96] = {0};
        if (cap_im_qq_copy_last_chat_id(chat_id, sizeof(chat_id)) == ESP_OK) {
            esp_err_t err = cap_im_qq_send_text(chat_id, text);
            if (err == ESP_OK) {
                last_err = ESP_OK;
            } else if (last_err == ESP_ERR_NOT_FOUND) {
                last_err = err;
            }
        }
    }
    if (cfg->wechat.enabled && cfg->wechat.token[0]) {
        char chat_id[72] = {0};
        if (cap_im_wechat_copy_last_chat_id(chat_id, sizeof(chat_id)) == ESP_OK) {
            esp_err_t err = cap_im_wechat_send_text(chat_id, text);
            if (err == ESP_OK) {
                last_err = ESP_OK;
            } else if (last_err == ESP_ERR_NOT_FOUND) {
                last_err = err;
            }
        }
    }
    free(cfg_copy);
    ESP_LOGI(TAG, "IM notify sent err=%s", esp_err_to_name(last_err));
}

static void im_notify_send_wechat_last_chat(const char *text)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        return;
    }
    minihub_agent_copy_config(cfg);
    bool wechat_ready = cfg->wechat.enabled && cfg->wechat.token[0];
    free(cfg);
    if (!wechat_ready) {
        return;
    }
    char chat_id[72] = {0};
    if (cap_im_wechat_copy_last_chat_id(chat_id, sizeof(chat_id)) != ESP_OK || !chat_id[0]) {
        ESP_LOGW(TAG, "local reply not sent to WeChat: no saved chat");
        return;
    }
    esp_err_t err = cap_im_wechat_send_text(chat_id, text);
    ESP_LOGI(TAG, "local reply forwarded to WeChat chat=%s err=%s",
             chat_id, esp_err_to_name(err));
}
#endif

static void im_notify_task(void *arg)
{
    (void)arg;
    im_notify_job_t *job = NULL;
    while (xQueueReceive(s_im_notify_queue, &job, portMAX_DELAY) == pdTRUE) {
#if CONFIG_MINIHUB_AGENT_IM
        if (job->kind == IM_NOTIFY_WECHAT_LAST_CHAT) {
            im_notify_send_wechat_last_chat(job->text);
        } else {
            im_notify_send_broadcast(job->text);
        }
#else
        (void)job;
#endif
        free(job->text);
        free(job);
    }
    vTaskDelete(NULL);
}

static esp_err_t im_notify_enqueue(im_notify_kind_t kind, const char *text)
{
    if (!text || !text[0] || !s_im_notify_queue) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t cap = strlen(text) + 1;
    if (cap > AGENT_LAST_REPLY_MAX) {
        cap = AGENT_LAST_REPLY_MAX;
    }
    im_notify_job_t *job = calloc(1, sizeof(*job));
    if (!job) {
        return ESP_ERR_NO_MEM;
    }
    job->kind = kind;
    job->text = malloc(cap);
    if (!job->text) {
        free(job);
        return ESP_ERR_NO_MEM;
    }
    copy_utf8(job->text, cap, text);
    if (xQueueSend(s_im_notify_queue, &job, 0) != pdTRUE) {
        free(job->text);
        free(job);
        ESP_LOGW(TAG, "IM notify queue full, dropping message (kind=%d)", (int)kind);
        return ESP_ERR_NOT_FINISHED;
    }
    return ESP_OK;
}

esp_err_t minihub_im_notify_text(const char *text)
{
    if (!text || !text[0]) {
        return ESP_ERR_INVALID_ARG;
    }
#if CONFIG_MINIHUB_AGENT_IM
    return im_notify_enqueue(IM_NOTIFY_BROADCAST, text);
#else
    (void)text;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t minihub_agent_rule_trigger(const char *rule_id, const char *prompt,
                                     const char *session_id, const char *target_channel,
                                     const char *target_chat_id)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        return ESP_ERR_NO_MEM;
    }
    minihub_agent_copy_config(cfg);
    if (!s_started || !prompt || !prompt[0] || !minihub_agent_config_llm_ready(cfg)) {
        free(cfg);
        return ESP_ERR_INVALID_STATE;
    }
    free(cfg);
    uint32_t now = now_ms();
    size_t slot = 0;
    if (rule_id) {
        uint32_t hash = 0;
        for (const char *p = rule_id; *p; p++) {
            hash = hash * 31 + (uint32_t)(unsigned char)*p;
        }
        slot = hash % (sizeof(s_rule_cooldowns) / sizeof(s_rule_cooldowns[0]));
        if (s_rule_cooldowns[slot].last_trigger_ms &&
            now - s_rule_cooldowns[slot].last_trigger_ms < AGENT_RUN_COOLDOWN_DEFAULT_MS) {
            ESP_LOGW(TAG, "rule '%s' agent trigger suppressed by %us cooldown",
                     rule_id, AGENT_RUN_COOLDOWN_DEFAULT_MS / 1000);
            return ESP_ERR_NOT_FINISHED;
        }
    }
    /* Do not queue when the core is already busy (anti-storm). */
    lock_acquire();
    bool busy = s_status.active_request_id != 0;
    lock_release();
    if (busy) {
        ESP_LOGW(TAG, "rule '%s' agent trigger dropped: core busy", rule_id ? rule_id : "?");
        return ESP_ERR_INVALID_STATE;
    }
    if (rule_id) {
        s_rule_cooldowns[slot].last_trigger_ms = now;
    }
    char sess[64];
    if (session_id && session_id[0]) {
        snprintf(sess, sizeof(sess), "%s", session_id);
    } else {
        snprintf(sess, sizeof(sess), "rule_%s", rule_id ? rule_id : "anon");
    }
    return minihub_agent_submit(sess, prompt, "rule", target_channel, target_chat_id, NULL);
}

esp_err_t minihub_agent_get_shortcut(size_t index, char *label, size_t label_size,
                                     char *prompt, size_t prompt_size)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        return ESP_ERR_NO_MEM;
    }
    minihub_agent_copy_config(cfg);
    if (index >= cfg->shortcut_count) {
        free(cfg);
        return ESP_ERR_NOT_FOUND;
    }
    if (label && label_size) {
        strncpy(label, cfg->shortcuts[index].label, label_size - 1);
        label[label_size - 1] = '\0';
    }
    if (prompt && prompt_size) {
        strncpy(prompt, cfg->shortcuts[index].prompt, prompt_size - 1);
        prompt[prompt_size - 1] = '\0';
    }
    free(cfg);
    return ESP_OK;
}

esp_err_t minihub_agent_copy_last_reply(char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    lock_acquire();
    copy_utf8(out, out_size, s_last_reply);
    lock_release();
    return ESP_OK;
}

esp_err_t minihub_agent_run_shortcut(size_t index)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        return ESP_ERR_NO_MEM;
    }
    minihub_agent_copy_config(cfg);
    if (!s_started || index >= cfg->shortcut_count) {
        free(cfg);
        return ESP_ERR_INVALID_STATE;
    }
    char prompt[sizeof(cfg->shortcuts[index].prompt)];
    strncpy(prompt, cfg->shortcuts[index].prompt, sizeof(prompt) - 1);
    prompt[sizeof(prompt) - 1] = '\0';
    free(cfg);
    return minihub_agent_submit("lcd_default", prompt, "lcd", NULL, NULL, NULL);
}
