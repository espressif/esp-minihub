/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_log.h"

#include "minihub_paths.h"
#if CONFIG_MINIHUB_LCD_UI
#include "minihub_lcd.h"
#endif
#include "minihub_agent_internal.h"

static const char *TAG = "minihub_agent_cfg";

static void set_str(char *dst, size_t dst_size, const cJSON *obj, const char *key,
                    const char *fallback)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(it) && it->valuestring) {
        strncpy(dst, it->valuestring, dst_size - 1);
    } else if (fallback) {
        strncpy(dst, fallback, dst_size - 1);
    }
    dst[dst_size - 1] = '\0';
}

static void set_bool(bool *dst, const cJSON *obj, const char *key, bool fallback)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsBool(it)) {
        *dst = cJSON_IsTrue(it);
    } else {
        *dst = fallback;
    }
}

static void set_u32(uint32_t *dst, const cJSON *obj, const char *key, uint32_t fallback)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(it) && it->valuedouble >= 0) {
        *dst = (uint32_t)it->valuedouble;
    } else {
        *dst = fallback;
    }
}

static void apply_secret(char *dst, size_t dst_size, const cJSON *obj, const char *key)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsString(it) || !it->valuestring) {
        return;
    }
    const char *val = it->valuestring;
    if (val[0] == '\0') {
        return; /* empty means "keep stored value" */
    }
    size_t len = strlen(val);
    if (len >= 3 && strcmp(val + len - 3, "***") == 0) {
        /* Masked placeholder from GET /config: keep stored value. */
        return;
    }
    strncpy(dst, val, dst_size - 1);
    dst[dst_size - 1] = '\0';
}

static void mask_secret(const char *val, char *out, size_t out_size)
{
    if (!val || val[0] == '\0') {
        out[0] = '\0';
        return;
    }
    (void)val;
    snprintf(out, out_size, "***");
}

static void config_defaults(minihub_agent_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->enabled = true;
    strcpy(cfg->llm.backend_type, "openai_compatible");
    strcpy(cfg->llm.base_url, "https://api.openai.com/v1");
    strcpy(cfg->llm.model, "gpt-4o-mini");
    cfg->llm.timeout_ms = 30000;
    cfg->llm.max_tokens = 1024;
    const char *default_groups[] = {"minihub_devices", "minihub_automation", "skill_mgr"};
    for (size_t i = 0; i < 3; i++) {
        strncpy(cfg->enabled_cap_groups[i], default_groups[i],
                sizeof(cfg->enabled_cap_groups[i]) - 1);
    }
    cfg->enabled_cap_group_count = 3;
    strcpy(cfg->shortcuts[0].id, "goodnight");
    strcpy(cfg->shortcuts[0].label, "晚安检查");
    strcpy(cfg->shortcuts[0].prompt, "检查所有灯和插座状态，关闭忘关的灯并汇报");
    strcpy(cfg->shortcuts[1].id, "summary");
    strcpy(cfg->shortcuts[1].label, "全屋概览");
    strcpy(cfg->shortcuts[1].prompt, "简要汇报当前在线设备与温湿度传感器状态");
    cfg->shortcut_count = 2;
}

static void config_from_json(minihub_agent_cfg_t *cfg, const cJSON *root)
{
    if (!cJSON_IsObject(root)) {
        return;
    }
    set_bool(&cfg->enabled, root, "enabled", cfg->enabled);

    const cJSON *llm = cJSON_GetObjectItemCaseSensitive(root, "llm");
    if (cJSON_IsObject(llm)) {
        set_str(cfg->llm.backend_type, sizeof(cfg->llm.backend_type), llm,
                "backend_type", cfg->llm.backend_type);
        set_str(cfg->llm.base_url, sizeof(cfg->llm.base_url), llm,
                "base_url", cfg->llm.base_url);
        set_str(cfg->llm.model, sizeof(cfg->llm.model), llm, "model", cfg->llm.model);
        set_str(cfg->llm.api_key, sizeof(cfg->llm.api_key), llm, "api_key", cfg->llm.api_key);
        set_u32(&cfg->llm.timeout_ms, llm, "timeout_ms", cfg->llm.timeout_ms);
        set_u32(&cfg->llm.max_tokens, llm, "max_tokens", cfg->llm.max_tokens);
    }

    const cJSON *groups = cJSON_GetObjectItemCaseSensitive(root, "enabled_cap_groups");
    if (cJSON_IsArray(groups)) {
        size_t n = 0;
        const cJSON *g = NULL;
        cJSON_ArrayForEach(g, groups) {
            if (cJSON_IsString(g) && g->valuestring && g->valuestring[0] &&
                n < MINIHUB_AGENT_CAP_GROUPS_MAX) {
                strncpy(cfg->enabled_cap_groups[n], g->valuestring,
                        sizeof(cfg->enabled_cap_groups[n]) - 1);
                cfg->enabled_cap_groups[n][sizeof(cfg->enabled_cap_groups[n]) - 1] = '\0';
                n++;
            }
        }
        cfg->enabled_cap_group_count = n;
    }

    const cJSON *im = cJSON_GetObjectItemCaseSensitive(root, "im");
    if (cJSON_IsObject(im)) {
        const cJSON *tg = cJSON_GetObjectItemCaseSensitive(im, "telegram");
        if (cJSON_IsObject(tg)) {
            set_bool(&cfg->tg.enabled, tg, "enabled", cfg->tg.enabled);
            set_str(cfg->tg.bot_token, sizeof(cfg->tg.bot_token), tg, "bot_token", cfg->tg.bot_token);
            set_str(cfg->tg.default_chat_id, sizeof(cfg->tg.default_chat_id), tg,
                    "default_chat_id", cfg->tg.default_chat_id);
        }
        const cJSON *feishu = cJSON_GetObjectItemCaseSensitive(im, "feishu");
        if (cJSON_IsObject(feishu)) {
            set_bool(&cfg->feishu.enabled, feishu, "enabled", cfg->feishu.enabled);
            set_str(cfg->feishu.app_id, sizeof(cfg->feishu.app_id), feishu,
                    "app_id", cfg->feishu.app_id);
            set_str(cfg->feishu.app_secret, sizeof(cfg->feishu.app_secret), feishu,
                    "app_secret", cfg->feishu.app_secret);
            set_str(cfg->feishu.default_chat_id, sizeof(cfg->feishu.default_chat_id), feishu,
                    "default_chat_id", cfg->feishu.default_chat_id);
        }
        const cJSON *qq = cJSON_GetObjectItemCaseSensitive(im, "qq");
        if (cJSON_IsObject(qq)) {
            set_bool(&cfg->qq.enabled, qq, "enabled", cfg->qq.enabled);
            set_str(cfg->qq.app_id, sizeof(cfg->qq.app_id), qq, "app_id", cfg->qq.app_id);
            set_str(cfg->qq.app_secret, sizeof(cfg->qq.app_secret), qq,
                    "app_secret", cfg->qq.app_secret);
        }
        const cJSON *wechat = cJSON_GetObjectItemCaseSensitive(im, "wechat");
        if (cJSON_IsObject(wechat)) {
            set_bool(&cfg->wechat.enabled, wechat, "enabled", cfg->wechat.enabled);
            set_str(cfg->wechat.token, sizeof(cfg->wechat.token), wechat, "token", cfg->wechat.token);
            set_str(cfg->wechat.base_url, sizeof(cfg->wechat.base_url), wechat,
                    "base_url", cfg->wechat.base_url);
            set_str(cfg->wechat.account_id, sizeof(cfg->wechat.account_id), wechat,
                    "account_id", cfg->wechat.account_id);
        }
    }

    const cJSON *shortcuts = cJSON_GetObjectItemCaseSensitive(root, "lcd_shortcuts");
    if (cJSON_IsArray(shortcuts)) {
        size_t n = 0;
        const cJSON *sc = NULL;
        cJSON_ArrayForEach(sc, shortcuts) {
            if (!cJSON_IsObject(sc) || n >= MINIHUB_AGENT_SHORTCUTS_MAX) {
                continue;
            }
            minihub_agent_shortcut_t *dst = &cfg->shortcuts[n];
            set_str(dst->id, sizeof(dst->id), sc, "id", "");
            set_str(dst->label, sizeof(dst->label), sc, "label", "");
            set_str(dst->prompt, sizeof(dst->prompt), sc, "prompt", "");
            if (dst->id[0] && dst->prompt[0]) {
                n++;
            }
        }
        cfg->shortcut_count = n;
    }
}

esp_err_t minihub_agent_config_load(minihub_agent_cfg_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    config_defaults(cfg);
    FILE *f = fopen(MINIHUB_AGENT_JSON, "r");
    if (!f) {
        ESP_LOGI(TAG, "%s missing, using defaults", MINIHUB_AGENT_JSON);
        return ESP_OK;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return ESP_ERR_INVALID_STATE;
    }
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0 || sz > 16384) {
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    char *buf = calloc(1, (size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    (void)fread(buf, 1, (size_t)sz, f);
    fclose(f);
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        ESP_LOGW(TAG, "invalid JSON in %s, using defaults", MINIHUB_AGENT_JSON);
        return ESP_OK;
    }
    config_from_json(cfg, root);
    cJSON_Delete(root);
    return ESP_OK;
}

cJSON *minihub_agent_config_to_json(const minihub_agent_cfg_t *cfg, bool mask_secrets)
{
    if (!cfg) {
        return NULL;
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    char masked[256];
    cJSON_AddBoolToObject(root, "enabled", cfg->enabled);

    cJSON *llm = cJSON_AddObjectToObject(root, "llm");
    cJSON_AddStringToObject(llm, "backend_type", cfg->llm.backend_type);
    cJSON_AddStringToObject(llm, "base_url", cfg->llm.base_url);
    cJSON_AddStringToObject(llm, "model", cfg->llm.model);
    if (mask_secrets) {
        mask_secret(cfg->llm.api_key, masked, sizeof(masked));
        cJSON_AddStringToObject(llm, "api_key", masked);
        cJSON_AddBoolToObject(llm, "configured", cfg->llm.api_key[0] != '\0');
    } else {
        cJSON_AddStringToObject(llm, "api_key", cfg->llm.api_key);
    }
    cJSON_AddNumberToObject(llm, "timeout_ms", cfg->llm.timeout_ms);
    cJSON_AddNumberToObject(llm, "max_tokens", cfg->llm.max_tokens);

    cJSON *groups = cJSON_AddArrayToObject(root, "enabled_cap_groups");
    for (size_t i = 0; i < cfg->enabled_cap_group_count; i++) {
        cJSON_AddItemToArray(groups, cJSON_CreateString(cfg->enabled_cap_groups[i]));
    }

    cJSON *im = cJSON_AddObjectToObject(root, "im");
    cJSON *tg = cJSON_AddObjectToObject(im, "telegram");
    cJSON_AddBoolToObject(tg, "enabled", cfg->tg.enabled);
    if (mask_secrets) {
        mask_secret(cfg->tg.bot_token, masked, sizeof(masked));
        cJSON_AddStringToObject(tg, "bot_token", masked);
        cJSON_AddBoolToObject(tg, "configured", cfg->tg.bot_token[0] != '\0');
    } else {
        cJSON_AddStringToObject(tg, "bot_token", cfg->tg.bot_token);
    }
    cJSON_AddStringToObject(tg, "default_chat_id", cfg->tg.default_chat_id);

    cJSON *feishu = cJSON_AddObjectToObject(im, "feishu");
    cJSON_AddBoolToObject(feishu, "enabled", cfg->feishu.enabled);
    cJSON_AddStringToObject(feishu, "app_id", cfg->feishu.app_id);
    if (mask_secrets) {
        mask_secret(cfg->feishu.app_secret, masked, sizeof(masked));
        cJSON_AddStringToObject(feishu, "app_secret", masked);
        cJSON_AddBoolToObject(feishu, "configured", cfg->feishu.app_secret[0] != '\0');
    } else {
        cJSON_AddStringToObject(feishu, "app_secret", cfg->feishu.app_secret);
    }
    cJSON_AddStringToObject(feishu, "default_chat_id", cfg->feishu.default_chat_id);

    cJSON *qq = cJSON_AddObjectToObject(im, "qq");
    cJSON_AddBoolToObject(qq, "enabled", cfg->qq.enabled);
    cJSON_AddStringToObject(qq, "app_id", cfg->qq.app_id);
    if (mask_secrets) {
        mask_secret(cfg->qq.app_secret, masked, sizeof(masked));
        cJSON_AddStringToObject(qq, "app_secret", masked);
        cJSON_AddBoolToObject(qq, "configured", cfg->qq.app_secret[0] != '\0');
    } else {
        cJSON_AddStringToObject(qq, "app_secret", cfg->qq.app_secret);
    }

    cJSON *wechat = cJSON_AddObjectToObject(im, "wechat");
    cJSON_AddBoolToObject(wechat, "enabled", cfg->wechat.enabled);
    if (mask_secrets) {
        mask_secret(cfg->wechat.token, masked, sizeof(masked));
        cJSON_AddStringToObject(wechat, "token", masked);
        cJSON_AddBoolToObject(wechat, "configured", cfg->wechat.token[0] != '\0');
    } else {
        cJSON_AddStringToObject(wechat, "token", cfg->wechat.token);
    }
    cJSON_AddStringToObject(wechat, "base_url", cfg->wechat.base_url);
    cJSON_AddStringToObject(wechat, "account_id", cfg->wechat.account_id);

    cJSON *shortcuts = cJSON_AddArrayToObject(root, "lcd_shortcuts");
    for (size_t i = 0; i < cfg->shortcut_count; i++) {
        cJSON *sc = cJSON_CreateObject();
        cJSON_AddStringToObject(sc, "id", cfg->shortcuts[i].id);
        cJSON_AddStringToObject(sc, "label", cfg->shortcuts[i].label);
        cJSON_AddStringToObject(sc, "prompt", cfg->shortcuts[i].prompt);
        cJSON_AddItemToArray(shortcuts, sc);
    }
    return root;
}

esp_err_t minihub_agent_config_apply_json(minihub_agent_cfg_t *cfg, const cJSON *body)
{
    if (!cfg || !cJSON_IsObject(body)) {
        return ESP_ERR_INVALID_ARG;
    }
    set_bool(&cfg->enabled, body, "enabled", cfg->enabled);
    const cJSON *llm = cJSON_GetObjectItemCaseSensitive(body, "llm");
    if (cJSON_IsObject(llm)) {
        set_str(cfg->llm.backend_type, sizeof(cfg->llm.backend_type), llm,
                "backend_type", cfg->llm.backend_type);
        set_str(cfg->llm.base_url, sizeof(cfg->llm.base_url), llm,
                "base_url", cfg->llm.base_url);
        set_str(cfg->llm.model, sizeof(cfg->llm.model), llm, "model", cfg->llm.model);
        apply_secret(cfg->llm.api_key, sizeof(cfg->llm.api_key), llm, "api_key");
        set_u32(&cfg->llm.timeout_ms, llm, "timeout_ms", cfg->llm.timeout_ms);
        set_u32(&cfg->llm.max_tokens, llm, "max_tokens", cfg->llm.max_tokens);
        if (cfg->llm.timeout_ms < 1000) {
            cfg->llm.timeout_ms = 1000;
        } else if (cfg->llm.timeout_ms > 120000) {
            cfg->llm.timeout_ms = 120000;
        }
        if (cfg->llm.max_tokens < 16) {
            cfg->llm.max_tokens = 16;
        } else if (cfg->llm.max_tokens > 8192) {
            cfg->llm.max_tokens = 8192;
        }
    }
    const cJSON *groups = cJSON_GetObjectItemCaseSensitive(body, "enabled_cap_groups");
    if (cJSON_IsArray(groups)) {
        size_t n = 0;
        const cJSON *g = NULL;
        cJSON_ArrayForEach(g, groups) {
            if (cJSON_IsString(g) && g->valuestring && g->valuestring[0] &&
                n < MINIHUB_AGENT_CAP_GROUPS_MAX) {
                strncpy(cfg->enabled_cap_groups[n], g->valuestring,
                        sizeof(cfg->enabled_cap_groups[n]) - 1);
                cfg->enabled_cap_groups[n][sizeof(cfg->enabled_cap_groups[n]) - 1] = '\0';
                n++;
            }
        }
        cfg->enabled_cap_group_count = n;
    }
    const cJSON *im = cJSON_GetObjectItemCaseSensitive(body, "im");
    if (cJSON_IsObject(im)) {
        const cJSON *tg = cJSON_GetObjectItemCaseSensitive(im, "telegram");
        if (cJSON_IsObject(tg)) {
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(tg, "clear"))) {
                memset(&cfg->tg, 0, sizeof(cfg->tg));
            } else {
                set_bool(&cfg->tg.enabled, tg, "enabled", cfg->tg.enabled);
                apply_secret(cfg->tg.bot_token, sizeof(cfg->tg.bot_token), tg, "bot_token");
                set_str(cfg->tg.default_chat_id, sizeof(cfg->tg.default_chat_id), tg,
                        "default_chat_id", cfg->tg.default_chat_id);
            }
        }
        const cJSON *feishu = cJSON_GetObjectItemCaseSensitive(im, "feishu");
        if (cJSON_IsObject(feishu)) {
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(feishu, "clear"))) {
                memset(&cfg->feishu, 0, sizeof(cfg->feishu));
            } else {
                set_bool(&cfg->feishu.enabled, feishu, "enabled", cfg->feishu.enabled);
                set_str(cfg->feishu.app_id, sizeof(cfg->feishu.app_id), feishu,
                        "app_id", cfg->feishu.app_id);
                apply_secret(cfg->feishu.app_secret, sizeof(cfg->feishu.app_secret), feishu,
                             "app_secret");
                set_str(cfg->feishu.default_chat_id, sizeof(cfg->feishu.default_chat_id), feishu,
                        "default_chat_id", cfg->feishu.default_chat_id);
            }
        }
        const cJSON *qq = cJSON_GetObjectItemCaseSensitive(im, "qq");
        if (cJSON_IsObject(qq)) {
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(qq, "clear"))) {
                memset(&cfg->qq, 0, sizeof(cfg->qq));
            } else {
                set_bool(&cfg->qq.enabled, qq, "enabled", cfg->qq.enabled);
                set_str(cfg->qq.app_id, sizeof(cfg->qq.app_id), qq, "app_id", cfg->qq.app_id);
                apply_secret(cfg->qq.app_secret, sizeof(cfg->qq.app_secret), qq, "app_secret");
            }
        }
        const cJSON *wechat = cJSON_GetObjectItemCaseSensitive(im, "wechat");
        if (cJSON_IsObject(wechat)) {
            if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(wechat, "clear"))) {
                memset(&cfg->wechat, 0, sizeof(cfg->wechat));
            } else {
                set_bool(&cfg->wechat.enabled, wechat, "enabled", cfg->wechat.enabled);
                apply_secret(cfg->wechat.token, sizeof(cfg->wechat.token), wechat, "token");
                set_str(cfg->wechat.base_url, sizeof(cfg->wechat.base_url), wechat,
                        "base_url", cfg->wechat.base_url);
                set_str(cfg->wechat.account_id, sizeof(cfg->wechat.account_id), wechat,
                        "account_id", cfg->wechat.account_id);
            }
        }
    }
    const cJSON *shortcuts = cJSON_GetObjectItemCaseSensitive(body, "lcd_shortcuts");
    if (cJSON_IsArray(shortcuts)) {
        size_t n = 0;
        const cJSON *sc = NULL;
        cJSON_ArrayForEach(sc, shortcuts) {
            if (!cJSON_IsObject(sc) || n >= MINIHUB_AGENT_SHORTCUTS_MAX) {
                continue;
            }
            minihub_agent_shortcut_t *dst = &cfg->shortcuts[n];
            set_str(dst->id, sizeof(dst->id), sc, "id", "");
            set_str(dst->label, sizeof(dst->label), sc, "label", "");
            set_str(dst->prompt, sizeof(dst->prompt), sc, "prompt", "");
            if (dst->id[0] && dst->prompt[0]) {
                n++;
            }
        }
        cfg->shortcut_count = n;
    }
    return ESP_OK;
}

esp_err_t minihub_agent_config_save(const minihub_agent_cfg_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *root = minihub_agent_config_to_json(cfg, false);
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    const char *tmp_path = MINIHUB_AGENT_JSON ".tmp";
#if CONFIG_MINIHUB_LCD_UI
    minihub_lcd_flash_write_begin();
#endif
    esp_err_t err = ESP_ERR_NO_MEM;
    FILE *f = fopen(tmp_path, "w");
    if (f) {
        size_t len = strlen(text);
        if (fwrite(text, 1, len, f) == len && fflush(f) == 0) {
            err = ESP_OK;
        } else {
            err = ESP_ERR_INVALID_STATE;
        }
        fclose(f);
        if (err == ESP_OK) {
            if (rename(tmp_path, MINIHUB_AGENT_JSON) != 0) {
                err = ESP_ERR_INVALID_STATE;
            }
        } else {
            unlink(tmp_path);
        }
    }
#if CONFIG_MINIHUB_LCD_UI
    minihub_lcd_flash_write_end();
#endif
    free(text);
    return err;
}

bool minihub_agent_config_llm_ready(const minihub_agent_cfg_t *cfg)
{
    return cfg && cfg->enabled && cfg->llm.api_key[0] != '\0' &&
           cfg->llm.base_url[0] != '\0' && cfg->llm.model[0] != '\0';
}
