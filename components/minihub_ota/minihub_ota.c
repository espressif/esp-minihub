/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_ota.h"
#include "minihub_http_nb.h"
#include "minihub_net.h"
#include "minihub_task.h"
#include "minihub_vibe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif

static const char *TAG = "minihub_ota";

/** Overall budget for one OTA download, including reconnect attempts. */
#define OTA_TOTAL_TIMEOUT_MS (5 * 60 * 1000)
#define OTA_HTTP_IDLE_MS     30000
#define OTA_HTTP_ATTEMPTS    3

static int ota_timeout_ms(int64_t deadline, int idle_ms)
{
    int64_t left = deadline - esp_timer_get_time();
    if (left <= 0) {
        return 0;
    }
    int ms = (int)((left + 999) / 1000);
    return (ms < idle_ms) ? ms : idle_ms;
}

static SemaphoreHandle_t s_lock;
static minihub_ota_state_t s_state = MINIHUB_OTA_IDLE;
static minihub_ota_source_t s_source = MINIHUB_OTA_SRC_NONE;
static char s_error[96];
static int s_progress = -1;
static size_t s_bytes;
static size_t s_expected;

static bool s_stage_begun;
/* Device that needs formatting when s_state == MINIHUB_OTA_NEEDS_FORMAT. */
static minihub_vibe_device_t s_format_dev = MINIHUB_VIBE_DEVICE_NONE;
/* Original URL kept across NEEDS_FORMAT so /api/ota/format can resume without
 * the web console having to re-POST (covers Store update-initiated OTA too). */
static char s_pending_url[512];

#ifndef CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
/* Internal A/B path: write the image straight to the inactive OTA slot. */
static esp_ota_handle_t s_ota_handle = 0;
static const esp_partition_t *s_ota_part = NULL;
#endif

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void set_error(const char *msg)
{
    if (msg) {
        strncpy(s_error, msg, sizeof(s_error) - 1);
        s_error[sizeof(s_error) - 1] = '\0';
    } else {
        s_error[0] = '\0';
    }
}

static void update_progress_locked(void)
{
    if (s_expected > 0) {
        size_t p = (s_bytes * 100) / s_expected;
        s_progress = (p > 100) ? 100 : (int)p;
    } else {
        s_progress = -1;
    }
}

const char *minihub_ota_source_str(minihub_ota_source_t src)
{
    switch (src) {
    case MINIHUB_OTA_SRC_URL:
        return "url";
    case MINIHUB_OTA_SRC_UPLOAD:
        return "upload";
    case MINIHUB_OTA_SRC_RAINMAKER:
        return "rainmaker";
    default:
        return "none";
    }
}

const char *minihub_ota_target_str(void)
{
    return minihub_vibe_device_str(minihub_vibe_get_device());
}

uint8_t minihub_ota_target_mask(void)
{
    uint8_t mask = MINIHUB_VIBE_DEV_MASK_ALL;
    (void)minihub_vibe_mask_from_nvs(&mask);
    return mask & minihub_vibe_mask_effective();
}

esp_err_t minihub_ota_set_targets(const char *const *targets, size_t n)
{
    if (!targets || n == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t mask = 0;
    for (size_t i = 0; i < n; ++i) {
        if (strcmp(targets[i], MINIHUB_VIBE_DEVICE_SDMMC) == 0) {
            mask |= MINIHUB_VIBE_DEV_SDMMC_BIT;
        } else if (strcmp(targets[i], MINIHUB_VIBE_DEVICE_USB) == 0) {
            mask |= MINIHUB_VIBE_DEV_USB_BIT;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (mask == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return minihub_vibe_mask_to_nvs(mask);
}

esp_err_t minihub_ota_set_target(const char *target)
{
    const char *arr[1] = { target };
    return minihub_ota_set_targets(arr, 1);
}

const char *minihub_ota_get_format_target(void)
{
    if (s_state != MINIHUB_OTA_NEEDS_FORMAT) {
        return "";
    }
    return minihub_vibe_device_str(s_format_dev);
}

esp_err_t minihub_ota_format_target(const char *target)
{
    minihub_vibe_device_t dev = MINIHUB_VIBE_DEVICE_NONE;
    if (strcmp(target, MINIHUB_VIBE_DEVICE_SDMMC) == 0) {
        dev = MINIHUB_VIBE_DEVICE_SDMMC_ID;
    } else if (strcmp(target, MINIHUB_VIBE_DEVICE_USB) == 0) {
        dev = MINIHUB_VIBE_DEVICE_USB_ID;
    } else {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = minihub_vibe_media_format(dev);
    if (err != ESP_OK) {
        return err;
    }

    /* Clear NEEDS_FORMAT so the web modal does not reappear and re-format. */
    char resume[sizeof(s_pending_url)];
    lock();
    s_state = MINIHUB_OTA_IDLE;
    s_format_dev = MINIHUB_VIBE_DEVICE_NONE;
    set_error(NULL);
    memcpy(resume, s_pending_url, sizeof(resume));
    s_pending_url[0] = '\0';
    unlock();

    if (resume[0]) {
        ESP_LOGI(TAG, "format done; resuming URL OTA");
        err = minihub_ota_start_url(resume);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "resume after format: %s", esp_err_to_name(err));
        }
        /* Format itself succeeded; resume failure is reported via OTA state. */
        return ESP_OK;
    }
    return ESP_OK;
}

/* Forward declaration: defined later as the shared staging-abort helper. */
static void writer_abort_locked(const char *err);

void minihub_ota_abort(void)
{
    lock();
    if (s_state == MINIHUB_OTA_IN_PROGRESS) {
        writer_abort_locked("aborted");
    } else {
        s_state = MINIHUB_OTA_IDLE;
        set_error(NULL);
    }
    s_format_dev = MINIHUB_VIBE_DEVICE_NONE;
    s_pending_url[0] = '\0';
    unlock();
}

esp_err_t minihub_ota_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }
    s_state = MINIHUB_OTA_IDLE;
    s_source = MINIHUB_OTA_SRC_NONE;
    s_progress = -1;
    s_bytes = 0;
    s_expected = 0;
    s_stage_begun = false;
    set_error(NULL);

    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t img_state;
    if (running && esp_ota_get_state_partition(running, &img_state) == ESP_OK) {
        if (img_state == ESP_OTA_IMG_PENDING_VERIFY) {
            esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "mark_app_valid: %s", esp_err_to_name(err));
            } else {
                ESP_LOGI(TAG, "marked running app valid (cancel rollback)");
            }
        }
    }
    return ESP_OK;
}

minihub_ota_state_t minihub_ota_get_state(void)
{
    return s_state;
}

const char *minihub_ota_get_error(void)
{
    return s_error;
}

minihub_ota_source_t minihub_ota_get_source(void)
{
    return s_source;
}

int minihub_ota_get_progress(void)
{
    return s_progress;
}

size_t minihub_ota_get_bytes_written(void)
{
    return s_bytes;
}

bool minihub_ota_is_busy(void)
{
    return s_state == MINIHUB_OTA_IN_PROGRESS;
}

static esp_err_t writer_begin_locked(minihub_ota_source_t src, size_t expected)
{
    /* Allow continue when start_url already reserved the job (not yet staged). */
    if (s_state == MINIHUB_OTA_IN_PROGRESS) {
        if (!(s_source == src && !s_stage_begun)) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    s_format_dev = MINIHUB_VIBE_DEVICE_NONE;
    esp_err_t err;
#ifdef CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    err = minihub_vibe_stage_begin(expected);
    if (err != ESP_OK) {
        minihub_vibe_device_t nf = minihub_vibe_media_needs_format();
        if (nf != MINIHUB_VIBE_DEVICE_NONE) {
            s_format_dev = nf;
            s_state = MINIHUB_OTA_NEEDS_FORMAT;
            s_source = src;
            set_error(minihub_vibe_device_str(nf));
            /* Keep s_pending_url so format_target can resume a URL job. */
            return err;
        }
        /* Distinguish "stick not present" from "present but not LittleFS"
         * (the latter sets NEEDS_FORMAT above). */
        set_error(err == ESP_ERR_NOT_FOUND ? "no USB/SD medium present"
                                           : "no external firmware volume");
        s_state = MINIHUB_OTA_FAILED;
        s_source = src;
        s_pending_url[0] = '\0';
        return err;
    }
#else
    s_ota_part = esp_ota_get_next_update_partition(NULL);
    if (!s_ota_part) {
        set_error("no OTA slot available");
        s_state = MINIHUB_OTA_FAILED;
        s_source = src;
        return ESP_ERR_NOT_FOUND;
    }
    err = esp_ota_begin(s_ota_part, expected ? expected : OTA_SIZE_UNKNOWN, &s_ota_handle);
    if (err != ESP_OK) {
        set_error("internal OTA begin failed");
        s_state = MINIHUB_OTA_FAILED;
        s_source = src;
        return err;
    }
#endif
    s_stage_begun = true;
    s_source = src;
    s_state = MINIHUB_OTA_IN_PROGRESS;
    s_bytes = 0;
    s_expected = expected;
    s_progress = expected > 0 ? 0 : -1;
    set_error(NULL);
    ESP_LOGI(TAG, "OTA stage begin src=%s size=%u",
             minihub_ota_source_str(src), (unsigned)expected);
    return ESP_OK;
}

static esp_err_t writer_write_locked(const void *data, size_t len)
{
    if (!s_stage_begun || s_state != MINIHUB_OTA_IN_PROGRESS) {
        return ESP_ERR_INVALID_STATE;
    }
    if (len == 0) {
        return ESP_OK;
    }
    esp_err_t err;
#ifdef CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    err = minihub_vibe_stage_write(data, len);
#else
    err = esp_ota_write(s_ota_handle, data, len);
#endif
    if (err != ESP_OK) {
        set_error("firmware staging failed");
        return err;
    }
    s_bytes += len;
    update_progress_locked();
    return ESP_OK;
}

static void writer_abort_locked(const char *err)
{
    if (s_stage_begun) {
#ifdef CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
        minihub_vibe_stage_abort();
#else
        esp_ota_abort(s_ota_handle);
        s_ota_handle = 0;
#endif
        s_stage_begun = false;
    }
    s_state = MINIHUB_OTA_FAILED;
    set_error(err ? err : "aborted");
}

static esp_err_t writer_finish_locked(void)
{
    if (!s_stage_begun) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err;
#ifdef CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    err = minihub_vibe_stage_finish();
#else
    err = esp_ota_end(s_ota_handle);
    s_ota_handle = 0;
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(s_ota_part);
    }
    s_ota_part = NULL;
#endif
    s_stage_begun = false;
    if (err != ESP_OK) {
        set_error("firmware staging failed");
        s_state = MINIHUB_OTA_FAILED;
        return err;
    }
    s_progress = 100;
    s_state = MINIHUB_OTA_SUCCESS;
    s_pending_url[0] = '\0';
    set_error(NULL);
    return ESP_OK;
}

static void schedule_reboot(void)
{
#ifdef CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE
    /* Selecting app,factory erases otadata, so the bootloader starts Vibe Mode.
     * The staged image, not this app, is what Vibe Mode copies into ota_0. */
    esp_err_t err = minihub_vibe_enter();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "enter Vibe Mode: %s", esp_err_to_name(err));
        (void)minihub_vibe_set_pending(false);
        lock();
        s_state = MINIHUB_OTA_FAILED;
        set_error("cannot enter Vibe Mode");
        unlock();
    }
#else
    /* Internal A/B: the image is already in the inactive slot and otadata has
     * been pointed at it. A plain restart boots the updated application. */
    ESP_LOGI(TAG, "internal A/B: rebooting into updated slot");
    esp_restart();
#endif
}

esp_err_t minihub_ota_upload_begin(size_t expected_size)
{
    lock();
    esp_err_t err = writer_begin_locked(MINIHUB_OTA_SRC_UPLOAD, expected_size);
    unlock();
    return err;
}

esp_err_t minihub_ota_upload_write(const void *data, size_t len)
{
    lock();
    esp_err_t err = writer_write_locked(data, len);
    if (err != ESP_OK && s_stage_begun) {
        writer_abort_locked("ota_write failed");
    }
    unlock();
    return err;
}

esp_err_t minihub_ota_upload_finish(void)
{
    lock();
    esp_err_t err = writer_finish_locked();
    unlock();
    if (err == ESP_OK) {
        schedule_reboot();
    }
    return err;
}

void minihub_ota_upload_abort(const char *err)
{
    lock();
    if (s_state == MINIHUB_OTA_IN_PROGRESS && s_source == MINIHUB_OTA_SRC_UPLOAD) {
        writer_abort_locked(err);
    } else if (err) {
        set_error(err);
        s_state = MINIHUB_OTA_FAILED;
    }
    unlock();
}

bool minihub_ota_rainmaker_try_begin(size_t expected_size)
{
    (void)expected_size;
    /* esp_rmaker_ota_default_cb() writes esp_ota_get_next_update_partition(),
     * which under the single-slot ota_0 layout resolves to the running app.
     * Reject the job up front instead of letting it fail after erasing flash.
     * URL and upload OTA stage to external media for Vibe Mode instead. */
    return false;
}

void minihub_ota_rainmaker_set_progress(int progress_0_100, size_t bytes_written)
{
    lock();
    if (s_source == MINIHUB_OTA_SRC_RAINMAKER && s_state == MINIHUB_OTA_IN_PROGRESS) {
        s_bytes = bytes_written;
        if (progress_0_100 >= 0 && progress_0_100 <= 100) {
            s_progress = progress_0_100;
        } else {
            update_progress_locked();
        }
    }
    unlock();
}

void minihub_ota_rainmaker_finish(bool success, const char *err)
{
    lock();
    if (success) {
        s_progress = 100;
        s_state = MINIHUB_OTA_SUCCESS;
        set_error(NULL);
    } else {
        s_state = MINIHUB_OTA_FAILED;
        set_error(err ? err : "rainmaker OTA failed");
    }
    unlock();
}

static void url_ota_task(void *arg)
{
    char *url = (char *)arg;
    const int64_t deadline = esp_timer_get_time() + (int64_t)OTA_TOTAL_TIMEOUT_MS * 1000;
    esp_err_t err = ESP_ERR_TIMEOUT;

    for (int attempt = 1; attempt <= OTA_HTTP_ATTEMPTS; attempt++) {
        int timeout_ms = ota_timeout_ms(deadline, OTA_HTTP_IDLE_MS);
        if (timeout_ms <= 0) {
            ESP_LOGE(TAG, "OTA download abort: overall 5 min budget expired");
            break;
        }
        /* A reconnect restarts the OTA staging writer from byte 0. */
        lock();
        err = writer_begin_locked(MINIHUB_OTA_SRC_URL, 0);
        unlock();
        if (err != ESP_OK) {
            free(url);
            vTaskDelete(NULL);
            return;
        }
        const int64_t t0 = esp_timer_get_time();
        int status = 0, content_length = 0, c_errno = 0;
        size_t got = 0;
        ESP_LOGI(TAG, "OTA download attempt %d/%d (budget %d ms)",
                 attempt, OTA_HTTP_ATTEMPTS, timeout_ms);

        esp_http_client_config_t config = {
            .url = url,
            .timeout_ms = timeout_ms,
            .is_async = true,
            .buffer_size = 4096,
            .keep_alive_enable = true,
        };
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        config.crt_bundle_attach = esp_crt_bundle_attach;
#endif
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) {
            lock();
            writer_abort_locked("http client init failed");
            unlock();
            ESP_LOGE(TAG, "OTA download attempt %d: http client init failed", attempt);
            break;
        }

        err = minihub_http_open(client, 0, timeout_ms);
        if (err != ESP_OK) {
            c_errno = esp_http_client_get_errno(client);
            ESP_LOGE(TAG, "OTA download attempt %d http open: %s (errno=%d)",
                     attempt, esp_err_to_name(err), c_errno);
            esp_http_client_cleanup(client);
            lock();
            writer_abort_locked("http open failed");
            unlock();
            goto next_attempt;
        }

        int64_t hdr = minihub_http_fetch_headers(client, timeout_ms);
        status = esp_http_client_get_status_code(client);
        if (status != 200) {
            c_errno = esp_http_client_get_errno(client);
            ESP_LOGE(TAG, "OTA download attempt %d HTTP status %d (errno=%d)",
                     attempt, status, c_errno);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            lock();
            writer_abort_locked("bad HTTP status");
            unlock();
            goto next_attempt;
        }
        content_length = (hdr > 0) ? (int)hdr : 0;
        if (content_length > 0) {
            lock();
            s_expected = (size_t)content_length;
            update_progress_locked();
            unlock();
        }

        char *buf = malloc(4096);
        if (!buf) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            lock();
            writer_abort_locked("no mem");
            unlock();
            break;
        }

        while (1) {
            timeout_ms = ota_timeout_ms(deadline, OTA_HTTP_IDLE_MS);
            if (timeout_ms <= 0) {
                err = ESP_ERR_TIMEOUT;
                break;
            }
            int n = minihub_http_read(client, buf, 4096, timeout_ms);
            if (n < 0) {
                c_errno = esp_http_client_get_errno(client);
                err = (ota_timeout_ms(deadline, OTA_HTTP_IDLE_MS) <= 0)
                          ? ESP_ERR_TIMEOUT : ESP_FAIL;
                break;
            }
            if (n == 0) {
                err = ESP_OK;
                break;
            }
            lock();
            err = writer_write_locked(buf, (size_t)n);
            unlock();
            if (err != ESP_OK) {
                break;
            }
            got += (size_t)n;
        }
        free(buf);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);

        if (err == ESP_OK) {
            ESP_LOGI(TAG, "OTA download ok (%u B, %d ms, attempt %d)",
                     (unsigned)got, (int)((esp_timer_get_time() - t0) / 1000), attempt);
            free(url);
            lock();
            err = writer_finish_locked();
            unlock();
            if (err != ESP_OK) {
                vTaskDelete(NULL);
                return;
            }
            schedule_reboot();
            vTaskDelete(NULL);
            return;
        }
        ESP_LOGW(TAG, "OTA download fail attempt %d/%d: %s "
                 "(http=%d, content=%d, got %u B, errno=%d, %d ms)",
                 attempt, OTA_HTTP_ATTEMPTS, esp_err_to_name(err), status,
                 content_length, (unsigned)got, c_errno,
                 (int)((esp_timer_get_time() - t0) / 1000));
        lock();
        writer_abort_locked((ota_timeout_ms(deadline, OTA_HTTP_IDLE_MS) <= 0)
                                ? "firmware download timed out (5 min)"
                                : (s_error[0] ? s_error : "download failed"));
        unlock();
    next_attempt:
        if (attempt == OTA_HTTP_ATTEMPTS ||
            ota_timeout_ms(deadline, OTA_HTTP_IDLE_MS) <= 0) {
            break;
        }
        int delay = 500 * attempt;
        int left_ms = (int)((deadline - esp_timer_get_time() + 999) / 1000);
        if (left_ms > 0 && delay > left_ms) {
            delay = left_ms;
        }
        vTaskDelay(pdMS_TO_TICKS(delay));
    }
    free(url);
    vTaskDelete(NULL);
}

/* Version currently running: CONFIG_MINIHUB_VERSION when set, else the app
 * descriptor version. Static string, valid for the lifetime of the firmware. */
static const char *ota_running_version(void)
{
#ifdef CONFIG_MINIHUB_VERSION
    if (CONFIG_MINIHUB_VERSION[0]) {
        return CONFIG_MINIHUB_VERSION;
    }
#endif
    const esp_app_desc_t *app = esp_app_get_description();
    if (app && app->version[0]) {
        return app->version;
    }
    return NULL;
}

esp_err_t minihub_ota_start_url(const char *url)
{
    if (!url || url[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    lock();
    if (s_state == MINIHUB_OTA_IN_PROGRESS) {
        unlock();
        return ESP_ERR_INVALID_STATE;
    }
    /* Reserve before task create to close the race with upload / RainMaker. */
    s_state = MINIHUB_OTA_IN_PROGRESS;
    s_source = MINIHUB_OTA_SRC_URL;
    s_stage_begun = false;
    s_bytes = 0;
    s_expected = 0;
    s_progress = -1;
    set_error(NULL);
    /* Stash the caller URL (not the mac-augmented copy) for format resume. */
    snprintf(s_pending_url, sizeof(s_pending_url), "%s", url);
    unlock();

    /* mac=, chip=, board=, cur_version= — same set as /api/firmware. */
    char *url_copy = minihub_net_url_with_device_queries(url, ota_running_version());
    if (!url_copy) {
        lock();
        s_state = MINIHUB_OTA_FAILED;
        set_error("no mem");
        unlock();
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = minihub_task_create_psram(url_ota_task, "minihub_ota", 8192, url_copy, 5, NULL);
    if (ok != pdPASS) {
        free(url_copy);
        lock();
        s_state = MINIHUB_OTA_FAILED;
        set_error("task create failed");
        unlock();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
