/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Linked when CONFIG_MINIHUB_TAILSCALE is unset so headers stay in the
 * dependency graph without pulling MicroLink.
 */

#include "minihub_tailscale.h"

#include <string.h>

esp_err_t minihub_tailscale_init(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t minihub_tailscale_start_if_configured(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

void minihub_tailscale_notify_got_ip(void)
{
}

esp_err_t minihub_tailscale_stop(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t minihub_tailscale_get_status(minihub_ts_status_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->state = MINIHUB_TS_DISABLED;
    return ESP_OK;
}

esp_err_t minihub_tailscale_set_config(const minihub_ts_config_t *cfg)
{
    (void)cfg;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t minihub_tailscale_begin_login(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t minihub_tailscale_logout(bool clear_auth_key)
{
    (void)clear_auth_key;
    return ESP_ERR_NOT_SUPPORTED;
}
