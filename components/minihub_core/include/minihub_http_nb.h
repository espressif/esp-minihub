/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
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

/**
 * @brief Mark an HTTP client config as non-blocking.
 *
 * Sets `is_async` so connect, write, and read return instead of waiting inside
 * one `select()` for the whole timeout. Callers then use the wait helpers
 * below. DNS lookup inside the first connect attempt is still synchronous.
 */
void minihub_http_cfg_async(esp_http_client_config_t *cfg);

esp_err_t minihub_http_perform(esp_http_client_handle_t client, int timeout_ms);
esp_err_t minihub_http_open(esp_http_client_handle_t client, int write_len, int timeout_ms);
int64_t minihub_http_fetch_headers(esp_http_client_handle_t client, int timeout_ms);
int minihub_http_read(esp_http_client_handle_t client, char *buf, int len, int timeout_ms);
int minihub_http_write(esp_http_client_handle_t client, const char *buf, int len, int timeout_ms);
int minihub_http_read_response(esp_http_client_handle_t client, char *buf, int len, int timeout_ms);

#ifdef __cplusplus
}
#endif
