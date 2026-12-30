/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "http_nb.h"

#include <stdbool.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define HTTP_NB_DEFAULT_TIMEOUT_MS 5000
#define HTTP_NB_POLL_MS 20

static int nb_timeout_ms(int timeout_ms)
{
    return timeout_ms > 0 ? timeout_ms : HTTP_NB_DEFAULT_TIMEOUT_MS;
}

static bool nb_expired(int64_t deadline_us)
{
    return esp_timer_get_time() >= deadline_us;
}

static void nb_pause(void)
{
    vTaskDelay(pdMS_TO_TICKS(HTTP_NB_POLL_MS));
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
    /* IDF async TLS copies timeout_ms at connect start and does not re-arm the
     * CONNECTING fd_set after a timed-out select. Arm the remaining deadline. */
    int ms = nb_remain_ms(deadline_us);
    if (ms < 1) {
        ms = 1;
    }
    (void)esp_http_client_set_timeout_ms(client, ms);
}

static bool nb_would_block(int n)
{
    return n == 0 || n == -ESP_ERR_HTTP_EAGAIN;
}

void http_nb_cfg_async(esp_http_client_config_t *cfg)
{
    if (cfg) {
        cfg->is_async = true;
    }
}

esp_err_t http_nb_perform(esp_http_client_handle_t client, int timeout_ms)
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

esp_err_t http_nb_open(esp_http_client_handle_t client, int write_len, int timeout_ms)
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

int64_t http_nb_fetch_headers(esp_http_client_handle_t client, int timeout_ms)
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

int http_nb_read(esp_http_client_handle_t client, char *buf, int len, int timeout_ms)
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
        if (!nb_would_block(n)) {
            return n;
        }
        if (nb_expired(deadline)) {
            return -1;
        }
        nb_pause();
    }
}

int http_nb_write(esp_http_client_handle_t client, const char *buf, int len, int timeout_ms)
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
        if (n < 0 && !nb_would_block(n)) {
            return sent > 0 ? sent : n;
        }
        if (nb_expired(deadline)) {
            return sent > 0 ? sent : -1;
        }
        nb_pause();
    }
    return sent;
}
