/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_http_client.h"
#include "minihub_http_nb.h"
#ifdef CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/md.h"
#include "update_internal.h"

static const char *TAG = "minihub_update";

/* Overall deadline for the active apply run. Background device-icon fetches
 * run without a deadline, so 0 here means "no budget imposed". */
static bool s_deadline_active;
static int64_t s_deadline_us;

void mh_update_deadline_begin(void)
{
    s_deadline_us = esp_timer_get_time() + (int64_t)MH_UPDATE_TOTAL_TIMEOUT_MS * 1000;
    s_deadline_active = true;
}

void mh_update_deadline_end(void)
{
    s_deadline_active = false;
    s_deadline_us = 0;
}

int mh_update_deadline_remain_ms(void)
{
    if (!s_deadline_active) {
        return -1;
    }
    int64_t left = s_deadline_us - esp_timer_get_time();
    if (left <= 0) {
        return 0;
    }
    int ms = (int)((left + 999) / 1000);
    return ms > 0 ? ms : 1;
}

int mh_update_deadline_clamp(int timeout_ms)
{
    int remain = mh_update_deadline_remain_ms();
    if (remain < 0) {
        return timeout_ms;
    }
    return (remain < timeout_ms) ? remain : timeout_ms;
}

/* Path only, so the diagnostic logs stay readable without the device query
 * string (mac / chip / board / cur_version). */
static const char *url_path(const char *url)
{
    const char *p = strstr(url, "://");
    if (!p) {
        return url;
    }
    p += 3;
    const char *slash = strchr(p, '/');
    return slash ? slash : p;
}

static esp_err_t deadline_err(void)
{
    return (s_deadline_active && esp_timer_get_time() >= s_deadline_us)
               ? ESP_ERR_TIMEOUT : ESP_FAIL;
}

static void bytes_to_hex(const uint8_t in[32], char hex[65])
{
    static const char *digits = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        hex[i * 2] = digits[(in[i] >> 4) & 0xf];
        hex[i * 2 + 1] = digits[in[i] & 0xf];
    }
    hex[64] = '\0';
}

static int hex_eq(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    return strcasecmp(a, b) == 0;
}

static esp_err_t md_begin(mbedtls_md_context_t *ctx)
{
    mbedtls_md_init(ctx);
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info || mbedtls_md_setup(ctx, info, 0) != 0 || mbedtls_md_starts(ctx) != 0) {
        mbedtls_md_free(ctx);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t mh_update_sha256_file(const char *path, char hex[65], size_t *size_out)
{
    if (!path || !hex) {
        return ESP_ERR_INVALID_ARG;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        return ESP_ERR_NOT_FOUND;
    }
    mbedtls_md_context_t ctx;
    esp_err_t err = md_begin(&ctx);
    if (err != ESP_OK) {
        fclose(file);
        return err;
    }
    uint8_t buf[4096];
    size_t total = 0;
    while (1) {
        size_t n = fread(buf, 1, sizeof(buf), file);
        if (n == 0) {
            break;
        }
        if (mbedtls_md_update(&ctx, buf, n) != 0) {
            err = ESP_FAIL;
            break;
        }
        total += n;
    }
    int ferr = ferror(file);
    fclose(file);
    uint8_t raw[32];
    if (err == ESP_OK && mbedtls_md_finish(&ctx, raw) != 0) {
        err = ESP_FAIL;
    }
    mbedtls_md_free(&ctx);
    if (ferr) {
        err = ESP_FAIL;
    }
    if (err != ESP_OK) {
        return err;
    }
    bytes_to_hex(raw, hex);
    if (size_out) {
        *size_out = total;
    }
    return ESP_OK;
}

static esp_err_t mkdir_parents(const char *file_path)
{
    char dir[MH_UPDATE_URL_MAX];
    size_t n = strlen(file_path);
    if (n == 0 || n >= sizeof(dir)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(dir, file_path, n + 1);
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) {
        return ESP_OK;
    }
    *slash = '\0';
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
            struct stat st;
            if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
                return ESP_FAIL;
            }
        }
        *p = '/';
    }
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        struct stat st;
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static esp_err_t http_get_once(const char *url, char **body, size_t *len, size_t max_len,
                               int *status_out, int *errno_out)
{
    int timeout_ms = mh_update_deadline_clamp(15000);
    if (timeout_ms <= 0) {
        return ESP_ERR_TIMEOUT;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = timeout_ms,
        .is_async = true,
        .keep_alive_enable = true,
        .buffer_size = 4096,
#ifdef CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        .crt_bundle_attach = esp_crt_bundle_attach,
#endif
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = minihub_http_open(client, 0, timeout_ms);
    if (err != ESP_OK) {
        *errno_out = esp_http_client_get_errno(client);
        esp_http_client_cleanup(client);
        return deadline_err();
    }
    int64_t headers_len = minihub_http_fetch_headers(client, timeout_ms);
    if (headers_len < 0) {
        *errno_out = (int)(-headers_len);
    }
    int status = esp_http_client_get_status_code(client);
    *status_out = status;
    if (status != 200) {
        *errno_out = esp_http_client_get_errno(client);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        /* 404 = nothing published at this URL (empty catalog / no icon). */
        return (status == 404) ? ESP_ERR_NOT_FOUND : deadline_err();
    }
    char *buf = malloc(max_len);
    if (!buf) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }
    size_t total = 0;
    while (total + 1 < max_len) {
        timeout_ms = mh_update_deadline_clamp(15000);
        if (timeout_ms <= 0) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        int n = minihub_http_read(client, buf + total, (int)(max_len - total - 1), timeout_ms);
        if (n < 0) {
            *errno_out = esp_http_client_get_errno(client);
            err = deadline_err();
            break;
        }
        if (n == 0) {
            err = ESP_OK;
            break;
        }
        total += (size_t)n;
    }
    if (err == ESP_OK && total + 1 >= max_len) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK) {
        esp_http_client_close(client);
    }
    esp_http_client_cleanup(client);
    if (err != ESP_OK) {
        free(buf);
        return err;
    }
    buf[total] = '\0';
    *body = buf;
    if (len) {
        *len = total;
    }
    return ESP_OK;
}

esp_err_t mh_update_http_get(const char *url, char **body, size_t *len, size_t max_len)
{
    if (!url || !body || max_len < 2) {
        return ESP_ERR_INVALID_ARG;
    }
    *body = NULL;
    esp_err_t err = ESP_ERR_TIMEOUT;
    for (int attempt = 1; attempt <= MH_UPDATE_DL_ATTEMPTS; attempt++) {
        int status = 0, c_errno = 0;
        int64_t t0 = esp_timer_get_time();
        err = http_get_once(url, body, len, max_len, &status, &c_errno);
        if (err == ESP_OK) {
            if (attempt > 1) {
                ESP_LOGI(TAG, "GET %s ok on attempt %d (%u B, %d ms)",
                         url_path(url), attempt, (unsigned)(len ? *len : 0),
                         (int)((esp_timer_get_time() - t0) / 1000));
            }
            return ESP_OK;
        }
        ESP_LOGW(TAG, "GET %s fail attempt %d/%d: %s (http=%d, detail=%d, %u B, %d ms)",
                 url_path(url), attempt, MH_UPDATE_DL_ATTEMPTS, esp_err_to_name(err),
                 status, c_errno, (unsigned)(len ? *len : 0),
                 (int)((esp_timer_get_time() - t0) / 1000));
        if (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_INVALID_ARG ||
            err == ESP_ERR_NO_MEM || err == ESP_ERR_INVALID_SIZE ||
            mh_update_deadline_remain_ms() == 0) {
            return (err == ESP_ERR_NOT_FOUND) ? ESP_ERR_NOT_FOUND
                                              : ((mh_update_deadline_remain_ms() == 0)
                                                     ? ESP_ERR_TIMEOUT : err);
        }
        if (attempt < MH_UPDATE_DL_ATTEMPTS) {
            vTaskDelay(pdMS_TO_TICKS(500 * attempt));
        }
    }
    return err;
}

typedef struct {
    int http_status;
    int err_detail;
    int64_t content_len;
    size_t received;
} mh_dl_diag_t;

/* One fresh HTTP connection writing to <dest>.part. Any failure leaves the
 * temp file for the caller to unlink; the caller decides whether to reconnect. */
static esp_err_t download_once(const char *url, const char *tmp,
                               const char *dest, const char *expect_sha, size_t expect_size,
                               mh_update_download_progress_fn progress, mh_dl_diag_t *diag)
{
    memset(diag, 0, sizeof(*diag));
    diag->content_len = -1;
    int timeout_ms = mh_update_deadline_clamp(MH_UPDATE_HTTP_IDLE_MS);
    if (timeout_ms <= 0) {
        return ESP_ERR_TIMEOUT;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = timeout_ms,
        .is_async = true,
        .keep_alive_enable = true,
        .buffer_size = 1024,
#ifdef CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        .crt_bundle_attach = esp_crt_bundle_attach,
#endif
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = minihub_http_open(client, 0, timeout_ms);
    if (err != ESP_OK) {
        diag->err_detail = esp_http_client_get_errno(client);
        esp_http_client_cleanup(client);
        return deadline_err();
    }
    int64_t headers_len = minihub_http_fetch_headers(client, timeout_ms);
    diag->content_len = headers_len;
    if (headers_len < 0) {
        diag->err_detail = (int)(-headers_len);
    }
    diag->http_status = esp_http_client_get_status_code(client);
    if (diag->http_status != 200) {
        diag->err_detail = esp_http_client_get_errno(client);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return (diag->http_status == 404) ? ESP_ERR_NOT_FOUND : deadline_err();
    }
    size_t content_len = (headers_len > 0) ? (size_t)headers_len : 0;
    /* Reset the per-file byte counter on every connection attempt, so a
     * reconnect cannot double-count bytes in the LCD progress bar. */
    if (progress) {
        progress(0, content_len ? content_len : expect_size);
    }
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }
    mbedtls_md_context_t ctx;
    err = md_begin(&ctx);
    if (err != ESP_OK) {
        fclose(out);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return err;
    }
    char *chunk = malloc(1024);
    if (!chunk) {
        mbedtls_md_free(&ctx);
        fclose(out);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }
    size_t total = 0;
    while (1) {
        timeout_ms = mh_update_deadline_clamp(MH_UPDATE_HTTP_IDLE_MS);
        if (timeout_ms <= 0) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        int n = minihub_http_read(client, chunk, 1024, timeout_ms);
        if (n < 0) {
            diag->err_detail = esp_http_client_get_errno(client);
            err = deadline_err();
            break;
        }
        if (n == 0) {
            err = ESP_OK;
            break;
        }
        if (fwrite(chunk, 1, (size_t)n, out) != (size_t)n ||
            mbedtls_md_update(&ctx, (const unsigned char *)chunk, (size_t)n) != 0) {
            err = ESP_FAIL;
            break;
        }
        total += (size_t)n;
        if (progress) {
            progress(total, content_len ? content_len : expect_size);
        }
    }
    diag->received = total;
    free(chunk);
    fclose(out);
    if (err != ESP_OK) {
        esp_http_client_close(client);
    }
    esp_http_client_cleanup(client);
    uint8_t raw[32];
    char hex[65];
    if (err == ESP_OK && mbedtls_md_finish(&ctx, raw) != 0) {
        err = ESP_FAIL;
    }
    mbedtls_md_free(&ctx);
    if (err != ESP_OK) {
        return err;
    }
    bytes_to_hex(raw, hex);
    if (expect_size != 0 && total != expect_size) {
        ESP_LOGW(TAG, "size mismatch %s: got %u want %u", dest,
                 (unsigned)total, (unsigned)expect_size);
        return ESP_ERR_INVALID_SIZE;
    }
    if (expect_sha && expect_sha[0] && !hex_eq(hex, expect_sha)) {
        ESP_LOGW(TAG, "sha256 mismatch %s: got %s want %s", dest, hex, expect_sha);
        return ESP_ERR_INVALID_CRC;
    }
    return ESP_OK;
}

esp_err_t mh_update_download_verified(const char *url, const char *dest,
                                      const char *expect_sha, size_t expect_size,
                                      mh_update_download_progress_fn progress)
{
    if (!url || !dest) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = mkdir_parents(dest);
    if (err != ESP_OK) {
        return err;
    }
    char tmp[MH_UPDATE_URL_MAX];
    int wrote = snprintf(tmp, sizeof(tmp), "%s.part", dest);
    if (wrote < 0 || (size_t)wrote >= sizeof(tmp)) {
        return ESP_ERR_INVALID_SIZE;
    }

    err = ESP_ERR_TIMEOUT;
    for (int attempt = 1; attempt <= MH_UPDATE_DL_ATTEMPTS; attempt++) {
        int remain = mh_update_deadline_remain_ms();
        if (remain == 0) {
            ESP_LOGE(TAG, "download abort %s: overall 5 min budget expired", url_path(url));
            break;
        }
        mh_dl_diag_t diag;
        int64_t t0 = esp_timer_get_time();
        ESP_LOGI(TAG, "download attempt %d/%d %s -> %s (expect %u B, budget %d ms)",
                 attempt, MH_UPDATE_DL_ATTEMPTS, url_path(url), dest,
                 (unsigned)expect_size, remain);
        err = download_once(url, tmp, dest, expect_sha, expect_size, progress, &diag);
        int elapsed = (int)((esp_timer_get_time() - t0) / 1000);
        if (err == ESP_OK) {
            if (rename(tmp, dest) != 0) {
                unlink(tmp);
                err = ESP_FAIL;
                ESP_LOGW(TAG, "download rename failed %s (attempt %d)", dest, attempt);
            } else {
                if (attempt > 1) {
                    ESP_LOGI(TAG, "download ok %s (%u B, %d ms, attempt %d)",
                             url_path(url), (unsigned)diag.received, elapsed, attempt);
                }
                return ESP_OK;
            }
        } else {
            int want = (int)(expect_size ? expect_size
                                         : (diag.content_len > 0 ? (size_t)diag.content_len : 0));
            ESP_LOGW(TAG, "download fail attempt %d/%d %s: %s "
                     "(http=%d, detail=%d, got %u/%u B, %d ms)",
                     attempt, MH_UPDATE_DL_ATTEMPTS, url_path(url), esp_err_to_name(err),
                     diag.http_status, diag.err_detail, (unsigned)diag.received,
                     (unsigned)want, elapsed);
        }
        if (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_INVALID_ARG ||
            err == ESP_ERR_NO_MEM || mh_update_deadline_remain_ms() == 0) {
            break;
        }
        if (attempt < MH_UPDATE_DL_ATTEMPTS) {
            int delay = 500 * attempt;
            int left = mh_update_deadline_remain_ms();
            if (left > 0 && delay > left) {
                delay = left;
            }
            vTaskDelay(pdMS_TO_TICKS(delay));
        }
    }
    unlink(tmp);
    if (mh_update_deadline_remain_ms() == 0 && err != ESP_ERR_NOT_FOUND) {
        return ESP_ERR_TIMEOUT;
    }
    return err;
}
