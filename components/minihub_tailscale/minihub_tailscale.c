/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_tailscale.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "minihub_net.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "microlink.h"

static const char *TAG = "minihub_ts";

#define NVS_NS "minihub_ts"
#define NVS_KEY_ENABLED "enabled"
#define NVS_KEY_HOST "hostname"
#define NVS_KEY_AUTH "auth_key"

static SemaphoreHandle_t s_mu;
static bool s_inited;
static bool s_enabled;
static char s_hostname[MINIHUB_TS_HOSTNAME_MAX];
static char s_auth_key[MINIHUB_TS_AUTH_KEY_MAX];
static bool s_auth_key_set;
static bool s_force_interactive; /* begin_login: ignore stored auth key once */

static microlink_t *s_ml;
static minihub_ts_state_t s_state = MINIHUB_TS_DISABLED;
static char s_login_url[MINIHUB_TS_LOGIN_URL_MAX];
static char s_error[96];
static char s_ipv4[16];

static void lock(void)
{
    if (s_mu) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_mu) {
        xSemaphoreGive(s_mu);
    }
}

static minihub_ts_state_t map_ml_state(microlink_state_t st)
{
    switch (st) {
    case ML_STATE_IDLE:
    case ML_STATE_WIFI_WAIT:
        return MINIHUB_TS_WAITING_NET;
    case ML_STATE_CONNECTING:
    case ML_STATE_REGISTERING:
    case ML_STATE_RECONNECTING:
        return MINIHUB_TS_STARTING;
    case ML_STATE_CONNECTED:
        return MINIHUB_TS_CONNECTED;
    case ML_STATE_NEEDS_LOGIN:
        return MINIHUB_TS_NEEDS_LOGIN;
    case ML_STATE_AUTH_FAILED:
        return MINIHUB_TS_REAUTH_REQUIRED;
    case ML_STATE_ERROR:
    default:
        return MINIHUB_TS_ERROR;
    }
}

static void refresh_from_ml(void)
{
    if (!s_ml) {
        return;
    }
    microlink_state_t st = microlink_get_state(s_ml);
    s_state = map_ml_state(st);
    s_ipv4[0] = '\0';
    /* Keep the last login URL across MicroLink reconnects: after NEEDS_LOGIN the
     * stack often cycles CONNECTING again and would otherwise wipe the URL before
     * the Web UI can show/copy it. */
    if (st == ML_STATE_CONNECTED) {
        uint32_t ip = microlink_get_vpn_ip(s_ml);
        if (ip) {
            microlink_ip_to_str(ip, s_ipv4);
        }
        s_login_url[0] = '\0';
        s_error[0] = '\0';
    } else if (st == ML_STATE_NEEDS_LOGIN) {
        char url[MINIHUB_TS_LOGIN_URL_MAX];
        if (microlink_get_auth_url(s_ml, url, sizeof(url)) == ESP_OK && url[0]) {
            strncpy(s_login_url, url, sizeof(s_login_url) - 1);
            s_login_url[sizeof(s_login_url) - 1] = '\0';
        }
    } else if (st == ML_STATE_AUTH_FAILED) {
        strncpy(s_error, "reauth_required", sizeof(s_error) - 1);
    } else if (st == ML_STATE_ERROR) {
        strncpy(s_error, "microlink_error", sizeof(s_error) - 1);
    }
    /* Surface needs_login in status while a URL is cached and we are not up yet. */
    if (s_login_url[0] && s_state != MINIHUB_TS_CONNECTED && s_state != MINIHUB_TS_DISABLED) {
        s_state = MINIHUB_TS_NEEDS_LOGIN;
    }
}

static void on_ml_state(microlink_t *ml, microlink_state_t state, void *user_data)
{
    (void)ml;
    (void)user_data;
    lock();
    ESP_LOGI(TAG, "microlink state=%d", (int)state);
    refresh_from_ml();
    unlock();
}

static esp_err_t nvs_load(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        s_enabled = false;
        s_hostname[0] = '\0';
        s_auth_key[0] = '\0';
        s_auth_key_set = false;
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(err, TAG, "nvs_open");

    uint8_t en = 0;
    if (nvs_get_u8(h, NVS_KEY_ENABLED, &en) == ESP_OK) {
        s_enabled = en != 0;
    }
    size_t len = sizeof(s_hostname);
    if (nvs_get_str(h, NVS_KEY_HOST, s_hostname, &len) != ESP_OK) {
        s_hostname[0] = '\0';
    }
    len = sizeof(s_auth_key);
    if (nvs_get_str(h, NVS_KEY_AUTH, s_auth_key, &len) == ESP_OK && s_auth_key[0]) {
        s_auth_key_set = true;
    } else {
        s_auth_key[0] = '\0';
        s_auth_key_set = false;
    }
    nvs_close(h);

    if (!s_hostname[0] && CONFIG_MINIHUB_TAILSCALE_HOSTNAME[0]) {
        strncpy(s_hostname, CONFIG_MINIHUB_TAILSCALE_HOSTNAME, sizeof(s_hostname) - 1);
    }
    return ESP_OK;
}

static esp_err_t nvs_save(void)
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NVS_NS, NVS_READWRITE, &h), TAG, "nvs_open rw");
    esp_err_t err = nvs_set_u8(h, NVS_KEY_ENABLED, s_enabled ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_set_str(h, NVS_KEY_HOST, s_hostname);
    }
    if (err == ESP_OK) {
        if (s_auth_key_set && s_auth_key[0]) {
            err = nvs_set_str(h, NVS_KEY_AUTH, s_auth_key);
        } else {
            err = nvs_erase_key(h, NVS_KEY_AUTH);
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void destroy_ml(void)
{
    if (!s_ml) {
        return;
    }
    (void)microlink_stop(s_ml);
    microlink_destroy(s_ml);
    s_ml = NULL;
    s_login_url[0] = '\0';
    s_ipv4[0] = '\0';
}

static esp_err_t start_ml_locked(void)
{
    if (!s_enabled) {
        s_state = MINIHUB_TS_DISABLED;
        return ESP_OK;
    }
    if (!minihub_net_has_ip()) {
        s_state = MINIHUB_TS_WAITING_NET;
        return ESP_ERR_INVALID_STATE;
    }

    destroy_ml();
    s_state = MINIHUB_TS_STARTING;
    s_error[0] = '\0';

    const char *auth = NULL;
    if (!s_force_interactive && s_auth_key_set && s_auth_key[0]) {
        auth = s_auth_key;
    }
    /* Empty / NULL auth_key → interactive login (CamM2325 MicroLink). */

    microlink_config_t cfg = {
        .auth_key = auth,
        .device_name = s_hostname[0] ? s_hostname : NULL,
        .enable_derp = true,
        .enable_stun = true,
        .enable_disco = true,
        .max_peers = 0,
    };

    s_ml = microlink_init(&cfg);
    if (!s_ml) {
        s_state = MINIHUB_TS_ERROR;
        strncpy(s_error, "microlink_init_failed", sizeof(s_error) - 1);
        return ESP_FAIL;
    }
    microlink_set_state_callback(s_ml, on_ml_state, NULL);
    esp_err_t err = microlink_start(s_ml);
    if (err != ESP_OK) {
        destroy_ml();
        s_state = MINIHUB_TS_ERROR;
        snprintf(s_error, sizeof(s_error), "start:%s", esp_err_to_name(err));
        return err;
    }
    refresh_from_ml();
    return ESP_OK;
}

esp_err_t minihub_tailscale_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    s_mu = xSemaphoreCreateMutex();
    if (!s_mu) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = nvs_load();
    if (err != ESP_OK) {
        return err;
    }
    s_state = s_enabled ? MINIHUB_TS_WAITING_NET : MINIHUB_TS_DISABLED;
    s_inited = true;
    ESP_LOGI(TAG, "init enabled=%d auth_key_set=%d", (int)s_enabled, (int)s_auth_key_set);
    return ESP_OK;
}

esp_err_t minihub_tailscale_start_if_configured(void)
{
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(minihub_tailscale_init(), TAG, "init");
    }
    lock();
    esp_err_t err = ESP_OK;
    if (!s_enabled) {
        s_state = MINIHUB_TS_DISABLED;
    } else if (s_ml && (s_state == MINIHUB_TS_CONNECTED || s_state == MINIHUB_TS_NEEDS_LOGIN ||
                        s_state == MINIHUB_TS_STARTING)) {
        refresh_from_ml();
    } else {
        err = start_ml_locked();
        /* waiting for IP is not fatal for callers */
        if (err == ESP_ERR_INVALID_STATE) {
            err = ESP_OK;
        }
    }
    unlock();
    return err;
}

void minihub_tailscale_notify_got_ip(void)
{
    (void)minihub_tailscale_start_if_configured();
}

esp_err_t minihub_tailscale_stop(void)
{
    lock();
    destroy_ml();
    s_state = s_enabled ? MINIHUB_TS_WAITING_NET : MINIHUB_TS_DISABLED;
    unlock();
    return ESP_OK;
}

esp_err_t minihub_tailscale_get_status(minihub_ts_status_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(minihub_tailscale_init(), TAG, "init");
    }
    lock();
    if (s_ml) {
        refresh_from_ml();
    }
    memset(out, 0, sizeof(*out));
    out->enabled = s_enabled;
    out->auth_key_set = s_auth_key_set;
    out->state = s_state;
    strncpy(out->hostname, s_hostname, sizeof(out->hostname) - 1);
    strncpy(out->ipv4, s_ipv4, sizeof(out->ipv4) - 1);
    strncpy(out->login_url, s_login_url, sizeof(out->login_url) - 1);
    strncpy(out->error, s_error, sizeof(out->error) - 1);
    unlock();
    return ESP_OK;
}

esp_err_t minihub_tailscale_set_config(const minihub_ts_config_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(minihub_tailscale_init(), TAG, "init");
    }
    lock();
    s_enabled = cfg->enabled;
    if (cfg->have_hostname) {
        strncpy(s_hostname, cfg->hostname, sizeof(s_hostname) - 1);
        s_hostname[sizeof(s_hostname) - 1] = '\0';
    }
    if (cfg->clear_auth_key) {
        s_auth_key[0] = '\0';
        s_auth_key_set = false;
    } else if (cfg->have_auth_key) {
        strncpy(s_auth_key, cfg->auth_key, sizeof(s_auth_key) - 1);
        s_auth_key[sizeof(s_auth_key) - 1] = '\0';
        s_auth_key_set = s_auth_key[0] != '\0';
    }
    s_force_interactive = false;
    esp_err_t err = nvs_save();
    if (err != ESP_OK) {
        unlock();
        return err;
    }
    if (!s_enabled) {
        destroy_ml();
        s_state = MINIHUB_TS_DISABLED;
        unlock();
        return ESP_OK;
    }
    err = start_ml_locked();
    if (err == ESP_ERR_INVALID_STATE) {
        err = ESP_OK;
    }
    unlock();
    return err;
}

esp_err_t minihub_tailscale_begin_login(void)
{
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(minihub_tailscale_init(), TAG, "init");
    }
    lock();
    s_enabled = true;
    s_force_interactive = true;
    esp_err_t err = nvs_save();
    if (err == ESP_OK) {
        /* Drop prior node session so control plane issues a fresh login URL. */
        destroy_ml();
        (void)microlink_factory_reset();
        err = start_ml_locked();
        if (err == ESP_ERR_INVALID_STATE) {
            err = ESP_OK;
        }
    }
    unlock();
    return err;
}

esp_err_t minihub_tailscale_logout(bool clear_auth_key)
{
    if (!s_inited) {
        ESP_RETURN_ON_ERROR(minihub_tailscale_init(), TAG, "init");
    }
    lock();
    destroy_ml();
    (void)microlink_factory_reset();
    s_force_interactive = false;
    if (clear_auth_key) {
        s_auth_key[0] = '\0';
        s_auth_key_set = false;
    }
    s_enabled = false;
    s_state = MINIHUB_TS_DISABLED;
    s_error[0] = '\0';
    s_login_url[0] = '\0';
    esp_err_t err = nvs_save();
    unlock();
    return err;
}
