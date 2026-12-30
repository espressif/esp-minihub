/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "claw_http.h"

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define HTTP_POLL_MS 100U
#define HTTP_MAX_REDIRECTS 10U

static bool is_redirect(int status)
{
    return status == HttpStatus_MovedPermanently || status == HttpStatus_Found ||
           status == HttpStatus_SeeOther || status == HttpStatus_TemporaryRedirect ||
           status == HttpStatus_PermanentRedirect;
}

static esp_err_t prepare_io(esp_http_client_handle_t client,
                             const claw_endpoint_request_t *request, bool connecting)
{
    esp_err_t err = claw_endpoint_request_check(request);
    if (err != ESP_OK) return err;
    uint32_t remaining = claw_endpoint_request_remaining_ms(request);
    if (!remaining) return ESP_ERR_TIMEOUT;
    uint32_t limit = connecting ? INT_MAX : HTTP_POLL_MS;
    return esp_http_client_set_timeout_ms(client, remaining < limit ? remaining : limit);
}

static esp_err_t send_once(esp_http_client_handle_t client, const char *body,
                         const claw_endpoint_request_t *request,
                         claw_http_receive_fn receive, void *ctx)
{
    if (!client || !body || !request || !receive) return ESP_ERR_INVALID_ARG;
    size_t size = strlen(body);
    if (size > INT_MAX) return ESP_ERR_INVALID_SIZE;
    esp_err_t err;
    do {
        err = prepare_io(client, request, true);
        if (err != ESP_OK) return err;
        err = esp_http_client_open(client, (int)size);
        if (err == ESP_ERR_HTTP_EAGAIN) vTaskDelay(1);
    } while (err == ESP_ERR_HTTP_EAGAIN);
    if (err != ESP_OK) return err;

    size_t sent = 0;
    while (sent < size) {
        err = prepare_io(client, request, false);
        if (err != ESP_OK) return err;
        errno = 0;
        int written = esp_http_client_write(client, body + sent, (int)(size - sent));
        if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return ESP_FAIL;
        if (written > 0) sent += written;
        else vTaskDelay(1);
    }

    for (;;) {
        err = prepare_io(client, request, false);
        if (err != ESP_OK) return err;
        int64_t length = esp_http_client_fetch_headers(client);
        if (length >= 0) break;
        if (length != -ESP_ERR_HTTP_EAGAIN) return ESP_ERR_INVALID_RESPONSE;
        vTaskDelay(1);
    }

    const bool redirect = is_redirect(esp_http_client_get_status_code(client));
    char buffer[128];
    for (;;) {
        err = prepare_io(client, request, false);
        if (err != ESP_OK) return err;
        int received = esp_http_client_read(client, buffer, sizeof(buffer));
        if (received == -ESP_ERR_HTTP_EAGAIN) {
            vTaskDelay(1);
            continue;
        }
        if (received < 0) return ESP_FAIL;
        if (received == 0) {
            if (!esp_http_client_is_complete_data_received(client)) return ESP_ERR_INVALID_RESPONSE;
            break;
        }
        if (!redirect) {
            err = receive(buffer, received, ctx);
            if (err != ESP_OK) return err;
        }
    }
    return claw_endpoint_request_check(request);
}

esp_err_t claw_http_send(esp_http_client_handle_t client, const char *body,
                         const claw_endpoint_request_t *request,
                         claw_http_receive_fn receive, void *ctx)
{
    for (unsigned redirects = 0; ; redirects++) {
        esp_err_t err = send_once(client, body, request, receive, ctx);
        if (err != ESP_OK || !is_redirect(esp_http_client_get_status_code(client))) return err;
        if (redirects == HTTP_MAX_REDIRECTS) return ESP_ERR_HTTP_MAX_REDIRECT;
        err = esp_http_client_set_redirection(client);
        if (err != ESP_OK) return err;
        err = esp_http_client_close(client);
        if (err != ESP_OK) return err;
    }
}

#define CLAW_HTTP_NB_DEFAULT_TIMEOUT_MS 5000
#define CLAW_HTTP_NB_POLL_MS 20

static int nb_timeout_ms(int timeout_ms)
{
    return timeout_ms > 0 ? timeout_ms : CLAW_HTTP_NB_DEFAULT_TIMEOUT_MS;
}

static bool nb_expired(int64_t deadline_us)
{
    return esp_timer_get_time() >= deadline_us;
}

static void nb_pause(void)
{
    vTaskDelay(pdMS_TO_TICKS(CLAW_HTTP_NB_POLL_MS));
}

static int nb_remain_ms(int64_t deadline_us)
{
    const int64_t left_us = deadline_us - esp_timer_get_time();
    if (left_us <= 0) {
        return 0;
    }
    int ms = (int)((left_us + 999) / 1000);
    return ms > 0 ? ms : 1;
}

static void nb_arm_remain(esp_http_client_handle_t client, int64_t deadline_us)
{
    /* Same IDF async-connect constraint as minihub_http_nb: do not arm a 20 ms
     * select before TLS starts. See transport CONNECTING fd_set handling. */
    int ms = nb_remain_ms(deadline_us);
    if (ms < 1) {
        ms = 1;
    }
    (void)esp_http_client_set_timeout_ms(client, ms);
}

void claw_http_cfg_async(esp_http_client_config_t *cfg)
{
    if (cfg) {
        cfg->is_async = true;
    }
}

esp_err_t claw_http_perform(esp_http_client_handle_t client, int timeout_ms)
{
    if (!client) {
        return ESP_ERR_INVALID_ARG;
    }
    /* perform() covers the whole transfer, so timeout_ms is a total deadline.
     * A poll that waits the short select timeout is not progress. */
    const int64_t deadline = esp_timer_get_time() + (int64_t)nb_timeout_ms(timeout_ms) * 1000;
    while (true) {
        if (nb_remain_ms(deadline) <= 0) {
            return ESP_ERR_HTTP_CONNECT;
        }
        nb_arm_remain(client, deadline);
        esp_err_t err = esp_http_client_perform(client);
        if (err != ESP_ERR_HTTP_EAGAIN && err != ESP_ERR_HTTP_CONNECTING) {
            return err;
        }
        if (nb_expired(deadline)) {
            return ESP_ERR_HTTP_CONNECT;
        }
        nb_pause();
    }
}

esp_err_t claw_http_open(esp_http_client_handle_t client, int write_len, int timeout_ms)
{
    if (!client) {
        return ESP_ERR_INVALID_ARG;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)nb_timeout_ms(timeout_ms) * 1000;
    while (true) {
        if (nb_remain_ms(deadline) <= 0) {
            return ESP_ERR_HTTP_CONNECT;
        }
        nb_arm_remain(client, deadline);
        esp_err_t err = esp_http_client_open(client, write_len);
        if (err != ESP_ERR_HTTP_EAGAIN && err != ESP_ERR_HTTP_CONNECTING) {
            return err;
        }
        if (nb_expired(deadline)) {
            return ESP_ERR_HTTP_CONNECT;
        }
        nb_pause();
    }
}

int64_t claw_http_fetch_headers(esp_http_client_handle_t client, int timeout_ms)
{
    if (!client) {
        return -ESP_ERR_INVALID_ARG;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)nb_timeout_ms(timeout_ms) * 1000;
    while (true) {
        if (nb_remain_ms(deadline) <= 0) {
            return -ESP_ERR_HTTP_EAGAIN;
        }
        nb_arm_remain(client, deadline);
        int64_t n = esp_http_client_fetch_headers(client);
        if (n != -ESP_ERR_HTTP_EAGAIN) {
            return n;
        }
        if (nb_expired(deadline)) {
            return -ESP_ERR_HTTP_EAGAIN;
        }
        nb_pause();
    }
}

int claw_http_read(esp_http_client_handle_t client, char *buf, int len, int timeout_ms)
{
    if (!client || !buf || len <= 0) {
        return -1;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)nb_timeout_ms(timeout_ms) * 1000;
    while (true) {
        if (nb_remain_ms(deadline) <= 0) {
            return -1;
        }
        nb_arm_remain(client, deadline);
        int n = esp_http_client_read(client, buf, len);
        if (n != -ESP_ERR_HTTP_EAGAIN) {
            return n;
        }
        if (nb_expired(deadline)) {
            return -1;
        }
        nb_pause();
    }
}

int claw_http_write(esp_http_client_handle_t client, const char *buf, int len, int timeout_ms)
{
    if (!client || len < 0 || (len > 0 && !buf)) {
        return -1;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)nb_timeout_ms(timeout_ms) * 1000;
    int sent = 0;
    while (sent < len) {
        if (nb_remain_ms(deadline) <= 0) {
            return sent > 0 ? sent : -1;
        }
        nb_arm_remain(client, deadline);
        int n = esp_http_client_write(client, buf + sent, len - sent);
        if (n > 0) {
            sent += n;
            continue;
        }
        if (n < 0) {
            return sent > 0 ? sent : n;
        }
        if (nb_expired(deadline)) {
            return sent > 0 ? sent : -1;
        }
        nb_pause();
    }
    return sent;
}
