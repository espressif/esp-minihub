/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "esp_http_client.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Mark a client config as non-blocking (`is_async`). DNS on first connect stays sync. */
void http_nb_cfg_async(esp_http_client_config_t *cfg);

esp_err_t http_nb_perform(esp_http_client_handle_t client, int timeout_ms);
esp_err_t http_nb_open(esp_http_client_handle_t client, int write_len, int timeout_ms);
int64_t http_nb_fetch_headers(esp_http_client_handle_t client, int timeout_ms);
int http_nb_read(esp_http_client_handle_t client, char *buf, int len, int timeout_ms);
int http_nb_write(esp_http_client_handle_t client, const char *buf, int len, int timeout_ms);

#ifdef __cplusplus
}
#endif
