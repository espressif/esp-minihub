/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdint.h>

#include "claw_endpoint.h"
#include "esp_http_client.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef esp_err_t (*claw_http_receive_fn)(const char *data, size_t size, void *ctx);

/** Send one request using an async ESP HTTP client owned by the caller.
 * The client must have is_async=true and its method/headers already configured.
 * Every I/O stage shares the caller's deadline and cancellation. Received body
 * bytes are borrowed only during receive(). Follows at most ten redirects
 * within the same budget. Callers inspect status and own credential retries.
 * The caller cleans up the client on every outcome.
 */
esp_err_t claw_http_send(esp_http_client_handle_t client, const char *body,
                         const claw_endpoint_request_t *request,
                         claw_http_receive_fn receive, void *ctx);

/** Mark a client config as non-blocking (`is_async`). DNS on first connect stays sync. */
void claw_http_cfg_async(esp_http_client_config_t *cfg);

esp_err_t claw_http_perform(esp_http_client_handle_t client, int timeout_ms);
esp_err_t claw_http_open(esp_http_client_handle_t client, int write_len, int timeout_ms);
int64_t claw_http_fetch_headers(esp_http_client_handle_t client, int timeout_ms);
int claw_http_read(esp_http_client_handle_t client, char *buf, int len, int timeout_ms);
int claw_http_write(esp_http_client_handle_t client, const char *buf, int len, int timeout_ms);

#ifdef __cplusplus
}
#endif
