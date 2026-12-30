/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_http_nb.h"

#include <stdbool.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define MINIHUB_HTTP_NB_DEFAULT_TIMEOUT_MS 5000
#define MINIHUB_HTTP_NB_POLL_MS 20

/* Set by minihub_net's gateway health probe. One flag in minihub_core lets every
 * outbound HTTP caller (JS, update, store, OTA, weather, web) fast-fail without
 * adding a minihub_net -> ... -> minihub_js component dependency cycle. */
static volatile bool s_uplink_stalled;

void minihub_http_set_uplink_stalled(bool stalled)
{
    s_uplink_stalled = stalled;
}

bool minihub_http_uplink_stalled(void)
{
    return s_uplink_stalled;
}

static bool nb_host_is(const char *host, const char *name)
{
    const size_t n = strlen(name);
    return strncmp(host, name, n) == 0 &&
           (host[n] == '\0' || host[n] == ':' || host[n] == '/');
}

/* Local loopback requests (e.g. JS calling the Hub's own REST API) do not use
 * the WAN uplink and must keep working while it is stalled. */
static bool nb_client_is_local(esp_http_client_handle_t client)
{
    char url[256];
    if (esp_http_client_get_url(client, url, sizeof(url)) != ESP_OK) {
        return false;
    }
    const char *host = strstr(url, "://");
    host = host ? host + 3 : url;
    return nb_host_is(host, "127.0.0.1") ||
           nb_host_is(host, "localhost") ||
           nb_host_is(host, "[::1]");
}

static bool nb_stalled_for_client(esp_http_client_handle_t client)
{
    return s_uplink_stalled && !nb_client_is_local(client);
}

static int nb_timeout_ms(int timeout_ms)
{
    return timeout_ms > 0 ? timeout_ms : MINIHUB_HTTP_NB_DEFAULT_TIMEOUT_MS;
}

static bool nb_expired(int64_t deadline_us)
{
    return esp_timer_get_time() >= deadline_us;
}

static void nb_pause(void)
{
    vTaskDelay(pdMS_TO_TICKS(MINIHUB_HTTP_NB_POLL_MS));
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
    /*
     * IDF async TLS copies client timeout_ms into esp_tls_cfg at connect start
     * and does not re-arm the select fd_set after a timed-out CONNECTING poll.
     * A 20 ms select is shorter than typical WAN SYN-ACK RTT, so the handshake
     * never starts and ClientHello never leaves the device. Arm the remaining
     * deadline instead; the wait loop still owns the overall timeout.
     */
    int ms = nb_remain_ms(deadline_us);
    if (ms < 1) {
        ms = 1;
    }
    (void)esp_http_client_set_timeout_ms(client, ms);
}

void minihub_http_cfg_async(esp_http_client_config_t *cfg)
{
    if (cfg) {
        cfg->is_async = true;
    }
}

esp_err_t minihub_http_perform(esp_http_client_handle_t client, int timeout_ms)
{
    if (!client) {
        return ESP_ERR_INVALID_ARG;
    }
    if (nb_stalled_for_client(client)) {
        return ESP_ERR_HTTP_CONNECT;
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

esp_err_t minihub_http_open(esp_http_client_handle_t client, int write_len, int timeout_ms)
{
    if (!client) {
        return ESP_ERR_INVALID_ARG;
    }
    if (nb_stalled_for_client(client)) {
        return ESP_ERR_HTTP_CONNECT;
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

int64_t minihub_http_fetch_headers(esp_http_client_handle_t client, int timeout_ms)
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

int minihub_http_read(esp_http_client_handle_t client, char *buf, int len, int timeout_ms)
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

int minihub_http_write(esp_http_client_handle_t client, const char *buf, int len, int timeout_ms)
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

int minihub_http_read_response(esp_http_client_handle_t client, char *buf, int len, int timeout_ms)
{
    if (!client || !buf || len <= 0) {
        return -1;
    }
    int total = 0;
    while (total < len) {
        int n = minihub_http_read(client, buf + total, len - total, timeout_ms);
        if (n < 0) {
            return total > 0 ? total : -1;
        }
        if (n == 0) {
            break;
        }
        total += n;
    }
    return total;
}
