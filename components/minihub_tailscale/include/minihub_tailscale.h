/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Max stored Tailscale auth key (NVS), including NUL. */
#define MINIHUB_TS_AUTH_KEY_MAX 192
/** Max hostname / device name, including NUL. */
#define MINIHUB_TS_HOSTNAME_MAX 64
/** Login URL buffer (MicroLink MICROLINK_AUTH_URL_MAX is 256). */
#define MINIHUB_TS_LOGIN_URL_MAX 256

typedef enum {
    MINIHUB_TS_DISABLED = 0,
    MINIHUB_TS_WAITING_NET,
    MINIHUB_TS_STARTING,
    MINIHUB_TS_NEEDS_LOGIN,
    MINIHUB_TS_CONNECTED,
    MINIHUB_TS_ERROR,
    MINIHUB_TS_REAUTH_REQUIRED,
} minihub_ts_state_t;

typedef struct {
    bool enabled;
    bool auth_key_set;
    minihub_ts_state_t state;
    char hostname[MINIHUB_TS_HOSTNAME_MAX];
    char ipv4[16];
    char login_url[MINIHUB_TS_LOGIN_URL_MAX];
    char error[96];
} minihub_ts_status_t;

typedef struct {
    bool enabled;
    bool have_hostname;
    char hostname[MINIHUB_TS_HOSTNAME_MAX];
    bool have_auth_key;
    char auth_key[MINIHUB_TS_AUTH_KEY_MAX];
    bool clear_auth_key;
} minihub_ts_config_t;

/**
 * @brief Load NVS and prepare the Tailscale wrapper (no tunnel yet).
 */
esp_err_t minihub_tailscale_init(void);

/**
 * @brief Start MicroLink when enabled and the Hub has IPv4.
 *
 * Safe to call repeatedly (GOT_IP / hub.ready). No-op if disabled or already up.
 */
esp_err_t minihub_tailscale_start_if_configured(void);

/**
 * @brief Weak hook from minihub_net on GOT_IP; default is start_if_configured.
 */
void minihub_tailscale_notify_got_ip(void);

/**
 * @brief Stop the tunnel without clearing NVS enable/auth_key.
 */
esp_err_t minihub_tailscale_stop(void);

/**
 * @brief Snapshot for REST / UI. login_url only when state is needs_login.
 */
esp_err_t minihub_tailscale_get_status(minihub_ts_status_t *out);

/**
 * @brief Apply enable / hostname / auth_key changes and restart if needed.
 */
esp_err_t minihub_tailscale_set_config(const minihub_ts_config_t *cfg);

/**
 * @brief Force interactive login (empty auth key path); returns login_url via status.
 */
esp_err_t minihub_tailscale_begin_login(void);

/**
 * @brief Stop tunnel and erase MicroLink node keys; keep auth_key unless clear_auth_key.
 */
esp_err_t minihub_tailscale_logout(bool clear_auth_key);

#ifdef __cplusplus
}
#endif
