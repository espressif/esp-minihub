/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "claw_skill.h"
#if CONFIG_MINIHUB_AGENT_IM
#include "cap_im_wechat.h"
#endif
#include "minihub_auth.h"
#include "minihub_paths.h"
#include "minihub_agent_internal.h"

static const char *TAG = "minihub_agent_http";
#define AGENT_API_PREFIX "/api/v1/agent"

static esp_err_t auth_gate(httpd_req_t *req, bool mutating)
{
    if (minihub_auth_check(req) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "unauthorized");
        return ESP_FAIL;
    }
    if (mutating) {
        minihub_auth_touch(req);
    }
    return ESP_OK;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
    free(body);
    return err;
}

static esp_err_t send_err(httpd_req_t *req, esp_err_t code, const char *msg)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "error", msg ? msg : esp_err_to_name(code));
    return send_json(req, root);
}

static char *read_body(httpd_req_t *req, size_t max_len)
{
    size_t len = req->content_len;
    if (len == 0 || len > max_len) {
        return NULL;
    }
    char *buf = calloc(1, len + 1);
    if (!buf) {
        return NULL;
    }
    size_t got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, buf + got, len - got);
        if (r <= 0) {
            free(buf);
            return NULL;
        }
        got += (size_t)r;
    }
    buf[got] = '\0';
    return buf;
}

static esp_err_t handle_status(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
    minihub_agent_status_t st;
    minihub_agent_get_status(&st);
    const char *phase = "idle";
    switch (st.phase) {
    case MINIHUB_AGENT_PHASE_THINKING:
        phase = "thinking";
        break;
    case MINIHUB_AGENT_PHASE_CALLING_TOOL:
        phase = "calling_tool";
        break;
    case MINIHUB_AGENT_PHASE_ERROR:
        phase = "error";
        break;
    default:
        break;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "phase", phase);
    cJSON_AddBoolToObject(root, "llm_configured", st.llm_configured);
    cJSON_AddNumberToObject(root, "active_request_id", st.active_request_id);
    cJSON_AddStringToObject(root, "last_tool", st.last_tool);
    cJSON_AddStringToObject(root, "last_reply_preview", st.last_reply_preview);
    return send_json(req, root);
}

static minihub_agent_cfg_t *cfg_heap_copy(void)
{
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (cfg) {
        minihub_agent_copy_config(cfg);
    }
    return cfg;
}

static minihub_agent_run_t *runs_heap_snapshot(unsigned *count)
{
    minihub_agent_run_t *runs = calloc(MINIHUB_AGENT_RUNS_MAX, sizeof(*runs));
    if (!runs) {
        if (count) {
            *count = 0;
        }
        return NULL;
    }
    unsigned n = minihub_agent_copy_runs(runs, MINIHUB_AGENT_RUNS_MAX);
    if (count) {
        *count = n;
    }
    return runs;
}

static esp_err_t handle_config_get(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
    minihub_agent_cfg_t *cfg = cfg_heap_copy();
    if (!cfg) {
        return send_err(req, ESP_ERR_NO_MEM, "no memory");
    }
    cJSON *root = minihub_agent_config_to_json(cfg, true);
    free(cfg);
    if (!root) {
        return send_err(req, ESP_ERR_NO_MEM, "config unavailable");
    }
    return send_json(req, root);
}

static esp_err_t handle_config_put(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
    char *body = read_body(req, 16384);
    if (!body) {
        return send_err(req, ESP_ERR_INVALID_SIZE, "invalid or oversized body");
    }
    cJSON *input = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(input)) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_ARG, "invalid JSON");
    }
    minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
    if (!cfg) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_NO_MEM, "no memory");
    }
    esp_err_t err = minihub_agent_config_load(cfg);
    if (err == ESP_OK) {
        err = minihub_agent_config_apply_json(cfg, input);
    }
    cJSON_Delete(input);
    if (err != ESP_OK) {
        free(cfg);
        return send_err(req, err, "failed to apply config");
    }
    err = minihub_agent_config_save(cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save agent.json failed: %s", esp_err_to_name(err));
        free(cfg);
        return send_err(req, err, "failed to save config");
    }
    minihub_agent_reload_config();
    cJSON *resp = minihub_agent_config_to_json(cfg, true);
    free(cfg);
    return send_json(req, resp);
}

static esp_err_t handle_chat(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
    char *body = read_body(req, 8192);
    if (!body) {
        return send_err(req, ESP_ERR_INVALID_SIZE, "invalid or oversized body");
    }
    cJSON *input = cJSON_Parse(body);
    free(body);
    cJSON *msg = cJSON_IsObject(input) ? cJSON_GetObjectItemCaseSensitive(input, "message") : NULL;
    cJSON *sess = cJSON_IsObject(input) ? cJSON_GetObjectItemCaseSensitive(input, "session_id") : NULL;
    if (!cJSON_IsString(msg) || !msg->valuestring || !msg->valuestring[0]) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_ARG, "message is required");
    }
    uint32_t request_id = 0;
    esp_err_t err = minihub_agent_submit(
        (cJSON_IsString(sess) && sess->valuestring) ? sess->valuestring : "web_default",
        msg->valuestring, "web", NULL, NULL, &request_id);
    cJSON_Delete(input);
    if (err != ESP_OK) {
        return send_err(req, err, "failed to submit prompt");
    }
    httpd_resp_set_status(req, "202 Accepted");
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "request_id", request_id);
    cJSON_AddStringToObject(resp, "status", "queued");
    return send_json(req, resp);
}

static cJSON *run_to_json(const minihub_agent_run_t *r)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "request_id", r->request_id);
    cJSON_AddStringToObject(o, "session_id", r->session_id);
    cJSON_AddStringToObject(o, "status", r->status);
    cJSON_AddStringToObject(o, "phase", r->phase == MINIHUB_AGENT_PHASE_ERROR ? "error" : "idle");
    cJSON_AddStringToObject(o, "tool_calls", r->tool_calls);
    cJSON_AddStringToObject(o, "user_text", r->user_text);
    cJSON_AddStringToObject(o, "reply", r->reply);
    cJSON_AddStringToObject(o, "error", r->error);
    cJSON_AddNumberToObject(o, "ts_ms", (double)r->ts_ms);
    return o;
}

static esp_err_t handle_runs(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
    unsigned count = 0;
    minihub_agent_run_t *runs = runs_heap_snapshot(&count);
    if (!runs) {
        return send_err(req, ESP_ERR_NO_MEM, "no memory");
    }
    cJSON *arr = cJSON_CreateArray();
    for (unsigned i = 0; i < count; i++) {
        cJSON_AddItemToArray(arr, run_to_json(&runs[i]));
    }
    free(runs);
    return send_json(req, arr);
}

static esp_err_t handle_run_get(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
    const char *prefix = AGENT_API_PREFIX "/runs/";
    const char *tail = req->uri;
    if (strncmp(tail, prefix, strlen(prefix)) != 0) {
        return send_err(req, ESP_ERR_INVALID_ARG, "invalid run id");
    }
    unsigned id = (unsigned)strtoul(tail + strlen(prefix), NULL, 10);
    unsigned count = 0;
    minihub_agent_run_t *runs = runs_heap_snapshot(&count);
    if (!runs) {
        return send_err(req, ESP_ERR_NO_MEM, "no memory");
    }
    for (unsigned i = 0; i < count; i++) {
        if (runs[i].request_id == id) {
            cJSON *one = run_to_json(&runs[i]);
            free(runs);
            return send_json(req, one);
        }
    }
    free(runs);
    return send_err(req, ESP_ERR_NOT_FOUND, "run not found");
}

typedef struct {
    cJSON *arr;
} skills_json_ctx_t;

static esp_err_t append_skill_json(const claw_skill_catalog_entry_t *entry, void *user_ctx)
{
    skills_json_ctx_t *ctx = (skills_json_ctx_t *)user_ctx;
    if (!ctx || !entry || !entry->id) {
        return ESP_OK;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", entry->id);
    cJSON_AddStringToObject(o, "summary", entry->summary ? entry->summary : "");
    cJSON_AddStringToObject(o, "manage_mode",
                            entry->manage_mode == CLAW_SKILL_MANAGE_MODE_RUNTIME
                                ? "runtime" : "readonly");
    cJSON *groups = cJSON_AddArrayToObject(o, "cap_groups");
    for (size_t i = 0; i < entry->cap_group_count; i++) {
        cJSON_AddItemToArray(groups, cJSON_CreateString(entry->cap_groups[i]));
    }
    cJSON_AddItemToArray(ctx->arr, o);
    return ESP_OK;
}

static esp_err_t handle_skills_get(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
    skills_json_ctx_t ctx = {.arr = cJSON_CreateArray()};
    esp_err_t err = claw_skill_foreach_catalog_entry(append_skill_json, &ctx);
    if (err != ESP_OK) {
        cJSON_Delete(ctx.arr);
        return send_err(req, err, "failed to list skills");
    }
    return send_json(req, ctx.arr);
}

static esp_err_t handle_skills_post(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
    char *body = read_body(req, 32768);
    if (!body) {
        return send_err(req, ESP_ERR_INVALID_SIZE, "invalid or oversized body");
    }
    cJSON *input = cJSON_Parse(body);
    free(body);
    cJSON *id = cJSON_IsObject(input) ? cJSON_GetObjectItemCaseSensitive(input, "id") : NULL;
    cJSON *content = cJSON_IsObject(input) ? cJSON_GetObjectItemCaseSensitive(input, "content") : NULL;
    if (!cJSON_IsString(id) || !id->valuestring || !claw_skill_id_is_valid(id->valuestring) ||
        !cJSON_IsString(content) || !content->valuestring) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_ARG, "valid id and SKILL.md content are required");
    }
    char skill_id[64];
    snprintf(skill_id, sizeof(skill_id), "%s", id->valuestring);
    char dir[160];
    char path[200];
    char tmp[208];
    snprintf(dir, sizeof(dir), "%s/%s", MINIHUB_AGENT_SKILLS_DIR, skill_id);
    snprintf(path, sizeof(path), "%s/SKILL.md", dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    minihub_agent_recursive_mkdir(dir);
    esp_err_t err = ESP_ERR_NO_MEM;
    FILE *f = fopen(tmp, "w");
    if (f) {
        size_t len = strlen(content->valuestring);
        if (fwrite(content->valuestring, 1, len, f) == len && fflush(f) == 0) {
            err = ESP_OK;
        } else {
            err = ESP_ERR_INVALID_STATE;
        }
        fclose(f);
        if (err == ESP_OK && rename(tmp, path) != 0) {
            err = ESP_ERR_INVALID_STATE;
        }
        if (err != ESP_OK) {
            remove(tmp);
        }
    }
    cJSON_Delete(input);
    if (err != ESP_OK) {
        return send_err(req, err, "failed to write skill");
    }
    err = claw_skill_publish(skill_id);
    if (err != ESP_OK) {
        return send_err(req, err, "invalid SKILL.md frontmatter or publish failed");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddStringToObject(resp, "id", skill_id);
    return send_json(req, resp);
}

static esp_err_t handle_skill_delete(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
    const char *prefix = AGENT_API_PREFIX "/skills/";
    const char *tail = req->uri;
    if (strncmp(tail, prefix, strlen(prefix)) != 0 || !claw_skill_id_is_valid(tail + strlen(prefix))) {
        return send_err(req, ESP_ERR_INVALID_ARG, "invalid skill id");
    }
    esp_err_t err = claw_skill_remove(tail + strlen(prefix));
    if (err != ESP_OK) {
        return send_err(req, err, "failed to remove skill");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    return send_json(req, resp);
}

static const struct {
    const char *name;
    bool editable;
} s_memory_files[] = {
    {"memory.md", false},
    {"soul.md", true},
    {"identity.md", true},
    {"user.md", true},
};

static char *read_text_file(const char *path, size_t max_bytes, bool *exists_out)
{
    if (exists_out) {
        *exists_out = false;
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return NULL;
    }
    if (exists_out) {
        *exists_out = true;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return NULL;
    }
    size_t sz = (size_t)st.st_size;
    if (sz > max_bytes) {
        sz = max_bytes;
    }
    char *buf = calloc(1, sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, sz, f);
    buf[n] = '\0';
    fclose(f);
    return buf;
}

static esp_err_t handle_memory_get(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON *files = cJSON_AddArrayToObject(root, "files");
    for (size_t i = 0; i < sizeof(s_memory_files) / sizeof(s_memory_files[0]); i++) {
        char path[160];
        snprintf(path, sizeof(path), "%s/%s", MINIHUB_AGENT_MEMORY_DIR, s_memory_files[i].name);
        bool exists = false;
        char *content = read_text_file(path, 16384, &exists);
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", s_memory_files[i].name);
        cJSON_AddBoolToObject(item, "exists", exists);
        cJSON_AddBoolToObject(item, "editable", s_memory_files[i].editable);
        cJSON_AddStringToObject(item, "content", content ? content : "");
        free(content);
        cJSON_AddItemToArray(files, item);
    }
    return send_json(req, root);
}

static esp_err_t handle_memory_put(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
    char *body = read_body(req, 20480);
    if (!body) {
        return send_err(req, ESP_ERR_INVALID_SIZE, "invalid or oversized body");
    }
    cJSON *input = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(input)) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_ARG, "invalid JSON");
    }
    const cJSON *name_item = cJSON_GetObjectItemCaseSensitive(input, "name");
    const cJSON *content_item = cJSON_GetObjectItemCaseSensitive(input, "content");
    if (!cJSON_IsString(name_item) || !name_item->valuestring ||
        !cJSON_IsString(content_item) || !content_item->valuestring) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_ARG, "name and content required");
    }
    const char *matched_name = NULL;
    for (size_t i = 0; i < sizeof(s_memory_files) / sizeof(s_memory_files[0]); i++) {
        if (strcmp(s_memory_files[i].name, name_item->valuestring) == 0) {
            if (!s_memory_files[i].editable) {
                cJSON_Delete(input);
                return send_err(req, ESP_ERR_INVALID_STATE, "memory file is read-only");
            }
            matched_name = s_memory_files[i].name;
            break;
        }
    }
    if (!matched_name) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_ARG, "unsupported memory file");
    }
    minihub_agent_recursive_mkdir(MINIHUB_AGENT_MEMORY_DIR);
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", MINIHUB_AGENT_MEMORY_DIR, matched_name);
    FILE *f = fopen(path, "w");
    if (!f) {
        cJSON_Delete(input);
        return send_err(req, ESP_ERR_INVALID_STATE, "failed to open memory file");
    }
    size_t len = strlen(content_item->valuestring);
    esp_err_t err = (len == 0 || fwrite(content_item->valuestring, 1, len, f) == len)
                        ? ESP_OK
                        : ESP_ERR_INVALID_STATE;
    fclose(f);
    cJSON_Delete(input);
    if (err != ESP_OK) {
        return send_err(req, err, "failed to write memory file");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddStringToObject(resp, "name", matched_name);
    return send_json(req, resp);
}

static esp_err_t handle_wechat_login_start(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
#if CONFIG_MINIHUB_AGENT_IM
    char account_id[64] = {0};
    bool force = true;
    if (req->content_len > 0) {
        char *body = read_body(req, 1024);
        if (body) {
            cJSON *in = cJSON_Parse(body);
            free(body);
            if (cJSON_IsObject(in)) {
                const cJSON *aid = cJSON_GetObjectItemCaseSensitive(in, "account_id");
                if (cJSON_IsString(aid) && aid->valuestring) {
                    strncpy(account_id, aid->valuestring, sizeof(account_id) - 1);
                }
                const cJSON *f = cJSON_GetObjectItemCaseSensitive(in, "force");
                if (cJSON_IsBool(f)) {
                    force = cJSON_IsTrue(f);
                }
            }
            cJSON_Delete(in);
        }
    }
    esp_err_t err = cap_im_wechat_qr_login_start(account_id[0] ? account_id : NULL, force);
    if (err != ESP_OK) {
        return send_err(req, err, "failed to start WeChat QR login");
    }
    cap_im_wechat_qr_login_status_t *st = calloc(1, sizeof(*st));
    if (!st) {
        return send_err(req, ESP_ERR_NO_MEM, "no memory");
    }
    err = cap_im_wechat_qr_login_get_status(st);
    if (err != ESP_OK) {
        free(st);
        return send_err(req, err, "failed to fetch WeChat login status");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddBoolToObject(resp, "active", st->active);
    cJSON_AddBoolToObject(resp, "completed", st->completed);
    cJSON_AddStringToObject(resp, "status", st->status);
    cJSON_AddStringToObject(resp, "message", st->message);
    cJSON_AddStringToObject(resp, "qr_data_url", st->qr_data_url);
    free(st);
    return send_json(req, resp);
#else
    return send_err(req, ESP_ERR_NOT_SUPPORTED, "IM support is disabled in firmware");
#endif
}

static esp_err_t handle_wechat_login_status(httpd_req_t *req)
{
    if (auth_gate(req, false) != ESP_OK) {
        return ESP_FAIL;
    }
#if CONFIG_MINIHUB_AGENT_IM
    cap_im_wechat_qr_login_status_t *st = calloc(1, sizeof(*st));
    if (!st) {
        return send_err(req, ESP_ERR_NO_MEM, "no memory");
    }
    esp_err_t err = cap_im_wechat_qr_login_get_status(st);
    if (err != ESP_OK) {
        free(st);
        return send_err(req, err, "failed to read WeChat login status");
    }
    if (st->completed && st->token[0] && !st->persisted) {
        minihub_agent_cfg_t *cfg = malloc(sizeof(*cfg));
        if (cfg && minihub_agent_config_load(cfg) == ESP_OK) {
            cfg->wechat.enabled = true;
            strncpy(cfg->wechat.token, st->token, sizeof(cfg->wechat.token) - 1);
            cfg->wechat.token[sizeof(cfg->wechat.token) - 1] = '\0';
            strncpy(cfg->wechat.base_url,
                    st->base_url[0] ? st->base_url : "https://ilinkai.weixin.qq.com",
                    sizeof(cfg->wechat.base_url) - 1);
            cfg->wechat.base_url[sizeof(cfg->wechat.base_url) - 1] = '\0';
            strncpy(cfg->wechat.account_id, st->account_id, sizeof(cfg->wechat.account_id) - 1);
            cfg->wechat.account_id[sizeof(cfg->wechat.account_id) - 1] = '\0';
            if (minihub_agent_config_save(cfg) == ESP_OK) {
                st->persisted = true;
                minihub_agent_reload_config();
            }
        }
        free(cfg);
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddBoolToObject(resp, "active", st->active);
    cJSON_AddBoolToObject(resp, "completed", st->completed);
    cJSON_AddBoolToObject(resp, "persisted", st->persisted);
    cJSON_AddBoolToObject(resp, "configured", st->configured);
    cJSON_AddStringToObject(resp, "status", st->status);
    cJSON_AddStringToObject(resp, "message", st->message);
    cJSON_AddStringToObject(resp, "qr_data_url", st->qr_data_url);
    cJSON_AddStringToObject(resp, "account_id", st->account_id);
    cJSON_AddStringToObject(resp, "user_id", st->user_id);
    cJSON_AddStringToObject(resp, "base_url", st->base_url);
    free(st);
    return send_json(req, resp);
#else
    return send_err(req, ESP_ERR_NOT_SUPPORTED, "IM support is disabled in firmware");
#endif
}

static esp_err_t handle_wechat_login_cancel(httpd_req_t *req)
{
    if (auth_gate(req, true) != ESP_OK) {
        return ESP_FAIL;
    }
#if CONFIG_MINIHUB_AGENT_IM
    esp_err_t err = cap_im_wechat_qr_login_cancel();
    if (err != ESP_OK) {
        return send_err(req, err, "failed to cancel WeChat login");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddStringToObject(resp, "status", "cancelled");
    return send_json(req, resp);
#else
    return send_err(req, ESP_ERR_NOT_SUPPORTED, "IM support is disabled in firmware");
#endif
}

esp_err_t minihub_agent_register_http(void *httpd_handle)
{
    if (!httpd_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    httpd_handle_t server = (httpd_handle_t)httpd_handle;
    struct {
        const char *uri;
        httpd_method_t method;
        esp_err_t (*handler)(httpd_req_t *);
    } routes[] = {
        {AGENT_API_PREFIX "/status", HTTP_GET, handle_status},
        {AGENT_API_PREFIX "/config", HTTP_GET, handle_config_get},
        {AGENT_API_PREFIX "/config", HTTP_PUT, handle_config_put},
        {AGENT_API_PREFIX "/chat", HTTP_POST, handle_chat},
        {AGENT_API_PREFIX "/runs", HTTP_GET, handle_runs},
        {AGENT_API_PREFIX "/runs/*", HTTP_GET, handle_run_get},
        {AGENT_API_PREFIX "/skills", HTTP_GET, handle_skills_get},
        {AGENT_API_PREFIX "/skills", HTTP_POST, handle_skills_post},
        {AGENT_API_PREFIX "/skills/*", HTTP_DELETE, handle_skill_delete},
        {AGENT_API_PREFIX "/memory", HTTP_GET, handle_memory_get},
        {AGENT_API_PREFIX "/memory", HTTP_PUT, handle_memory_put},
        {AGENT_API_PREFIX "/im/wechat/login/start", HTTP_POST, handle_wechat_login_start},
        {AGENT_API_PREFIX "/im/wechat/login/status", HTTP_GET, handle_wechat_login_status},
        {AGENT_API_PREFIX "/im/wechat/login/cancel", HTTP_POST, handle_wechat_login_cancel},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_uri_t uri = {
            .uri = routes[i].uri,
            .method = routes[i].method,
            .handler = routes[i].handler,
            .user_ctx = NULL,
        };
        esp_err_t err = httpd_register_uri_handler(server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s %s failed: %s",
                     routes[i].method == HTTP_GET ? "GET" :
                     (routes[i].method == HTTP_POST ? "POST" :
                      (routes[i].method == HTTP_PUT ? "PUT" : "DELETE")),
                     routes[i].uri, esp_err_to_name(err));
            return err;
        }
    }
    ESP_LOGI(TAG, "registered %zu /api/v1/agent/* routes", sizeof(routes) / sizeof(routes[0]));
    return ESP_OK;
}
