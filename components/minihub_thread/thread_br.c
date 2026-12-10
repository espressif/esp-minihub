/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_thread.h"
#include "minihub_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_openthread.h"
#include "esp_openthread_border_router.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_ot_config.h"
#include "esp_vfs_eventfd.h"
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
#include "driver/uart.h"
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
#include "driver/gpio.h"
#endif
#endif
#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE
#include "esp_coexist.h"
#endif
#include "openthread/link.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "openthread/dataset.h"
#include "openthread/dataset_ftd.h"
#include "openthread/dns_client.h"
#include "openthread/thread.h"

static const char *TAG = "minihub_thread";

static char s_last_error[128];
static bool s_started;
static bool s_br_ready;
static bool s_eventfd_ok;
static SemaphoreHandle_t s_lock;

static bool config_enabled(void);

#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
#define RCP_PROBE_TIMEOUT_MS 3000
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL
#define RCP_PROBE_RETRY_MS   (CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC * 1000)
#endif
#define RCP_PROBE_IRQ_SETTLE_MS 300
#define RCP_PROBE_DRAIN_MS   80
#define SPINEL_FLAG          0x7e
#define SPINEL_ESC           0x7d
#define SPINEL_ESC_XOR       0x20
#define SPINEL_HDR_FLAG      0x80
#define SPINEL_CMD_VALUE_GET 2
#define SPINEL_CMD_VALUE_IS  6
#define SPINEL_PROP_NCP_VER  2

static volatile bool s_rcp_poll_active;
static TaskHandle_t s_rcp_poll_task;
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
static volatile bool s_rcp_irq_fired;
static bool s_rcp_irq_armed;
#endif
#endif

static void set_error(const char *msg)
{
    if (!msg) {
        s_last_error[0] = '\0';
        return;
    }
    strncpy(s_last_error, msg, sizeof(s_last_error) - 1);
    s_last_error[sizeof(s_last_error) - 1] = '\0';
}

#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
static uint16_t spinel_hdlc_fcs(const uint8_t *data, size_t len)
{
    uint16_t fcs = 0xffff;
    for (size_t i = 0; i < len; i++) {
        fcs ^= data[i];
        for (int b = 0; b < 8; b++) {
            fcs = (fcs & 1u) ? (uint16_t)((fcs >> 1) ^ 0x8408u) : (uint16_t)(fcs >> 1);
        }
    }
    return (uint16_t)~fcs;
}

static size_t spinel_hdlc_push(uint8_t *out, size_t out_max, size_t off, uint8_t byte)
{
    if (byte == SPINEL_FLAG || byte == SPINEL_ESC) {
        if (off + 2 > out_max) {
            return out_max + 1;
        }
        out[off++] = SPINEL_ESC;
        out[off++] = (uint8_t)(byte ^ SPINEL_ESC_XOR);
        return off;
    }
    if (off + 1 > out_max) {
        return out_max + 1;
    }
    out[off++] = byte;
    return off;
}

static esp_err_t spinel_hdlc_write(uart_port_t port, const uint8_t *payload, size_t payload_len)
{
    uint8_t frame[32];
    size_t n = 0;
    uint16_t fcs = spinel_hdlc_fcs(payload, payload_len);
    frame[n++] = SPINEL_FLAG;
    for (size_t i = 0; i < payload_len; i++) {
        n = spinel_hdlc_push(frame, sizeof(frame), n, payload[i]);
        if (n > sizeof(frame)) {
            return ESP_ERR_NO_MEM;
        }
    }
    n = spinel_hdlc_push(frame, sizeof(frame), n, (uint8_t)(fcs & 0xff));
    n = spinel_hdlc_push(frame, sizeof(frame), n, (uint8_t)((fcs >> 8) & 0xff));
    if (n + 1 > sizeof(frame)) {
        return ESP_ERR_NO_MEM;
    }
    frame[n++] = SPINEL_FLAG;
    if (uart_write_bytes(port, (const char *)frame, n) < 0) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t spinel_hdlc_read_frame(uart_port_t port, uint8_t *out, size_t out_max, size_t *out_len,
                                        TickType_t deadline)
{
    uint8_t raw[192];
    size_t raw_n = 0;
    bool in_frame = false;
    bool esc = false;

    while (xTaskGetTickCount() <= deadline) {
        uint8_t b = 0;
        int r = uart_read_bytes(port, &b, 1, pdMS_TO_TICKS(50));
        if (r <= 0) {
            continue;
        }
        if (b == SPINEL_FLAG) {
            if (in_frame && raw_n >= 3) {
                /* Unescape already applied into raw[]; last 2 bytes are FCS. */
                uint16_t got_fcs = (uint16_t)raw[raw_n - 2] | ((uint16_t)raw[raw_n - 1] << 8);
                uint16_t exp_fcs = spinel_hdlc_fcs(raw, raw_n - 2);
                if (got_fcs != exp_fcs) {
                    /* Bad FCS — resync and keep looking. */
                    raw_n = 0;
                    esc = false;
                    continue;
                }
                size_t plen = raw_n - 2;
                if (plen > out_max) {
                    return ESP_ERR_INVALID_SIZE;
                }
                memcpy(out, raw, plen);
                *out_len = plen;
                return ESP_OK;
            }
            in_frame = true;
            raw_n = 0;
            esc = false;
            continue;
        }
        if (!in_frame) {
            continue;
        }
        if (esc) {
            b ^= SPINEL_ESC_XOR;
            esc = false;
        } else if (b == SPINEL_ESC) {
            esc = true;
            continue;
        }
        if (raw_n >= sizeof(raw)) {
            in_frame = false;
            raw_n = 0;
            esc = false;
            continue;
        }
        raw[raw_n++] = b;
    }
    return ESP_ERR_TIMEOUT;
}

static void uart_drain_quiet(uart_port_t port, int quiet_ms)
{
    uint8_t sink[32];
    TickType_t quiet_need = pdMS_TO_TICKS(quiet_ms);
    TickType_t last = xTaskGetTickCount();
    while ((xTaskGetTickCount() - last) < quiet_need) {
        int r = uart_read_bytes(port, sink, sizeof(sink), pdMS_TO_TICKS(20));
        if (r > 0) {
            last = xTaskGetTickCount();
        }
    }
    (void)uart_flush(port);
}

static esp_err_t probe_uart_rcp(void)
{
    const uart_port_t port = (uart_port_t)CONFIG_MINIHUB_THREAD_RCP_UART_PORT;
    uart_config_t uart_cfg = {
        .baud_rate = CONFIG_MINIHUB_THREAD_RCP_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t err = uart_driver_install(port, 512, 0, 0, NULL, 0);
    if (err == ESP_ERR_INVALID_STATE) {
        err = ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RCP probe: uart_driver_install failed: %s", esp_err_to_name(err));
        return err;
    }

    err = uart_param_config(port, &uart_cfg);
    if (err != ESP_OK) {
        (void)uart_driver_delete(port);
        return err;
    }
    err = uart_set_pin(port, CONFIG_MINIHUB_THREAD_RCP_UART_TX_GPIO, CONFIG_MINIHUB_THREAD_RCP_UART_RX_GPIO,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        (void)uart_driver_delete(port);
        return err;
    }
    (void)uart_flush(port);

    const uint8_t payload[] = {
        (uint8_t)(SPINEL_HDR_FLAG | 1), /* IID0 + TID1 */
        SPINEL_CMD_VALUE_GET,
        SPINEL_PROP_NCP_VER,
    };
    err = spinel_hdlc_write(port, payload, sizeof(payload));
    if (err != ESP_OK) {
        (void)uart_driver_delete(port);
        return err;
    }

    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(RCP_PROBE_TIMEOUT_MS);
    uint8_t spinel[160];
    size_t spinel_len = 0;
    bool ok = false;
    while (xTaskGetTickCount() <= deadline) {
        err = spinel_hdlc_read_frame(port, spinel, sizeof(spinel), &spinel_len, deadline);
        if (err != ESP_OK) {
            break;
        }
        if (spinel_len >= 3 && (spinel[0] & SPINEL_HDR_FLAG) && spinel[1] == SPINEL_CMD_VALUE_IS &&
            spinel[2] == SPINEL_PROP_NCP_VER) {
            ok = true;
            break;
        }
    }

    if (ok) {
        uart_drain_quiet(port, RCP_PROBE_DRAIN_MS);
    }
    (void)uart_driver_delete(port);

    if (!ok) {
        ESP_LOGW(TAG, "UART RCP probe: no valid NCP_VERSION on UART%d (TX=%d RX=%d @%d)",
                 (int)port, CONFIG_MINIHUB_THREAD_RCP_UART_TX_GPIO, CONFIG_MINIHUB_THREAD_RCP_UART_RX_GPIO,
                 CONFIG_MINIHUB_THREAD_RCP_UART_BAUD);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "UART RCP probe: NCP_VERSION ok");
    return ESP_OK;
}

#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
static inline bool rcp_irq_pin_configured(void)
{
    return CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO >= 0;
}

static inline gpio_num_t rcp_irq_gpio(void)
{
    return (gpio_num_t)CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO;
}

static gpio_int_type_t rcp_irq_intr_type(void)
{
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_HIGH_LEVEL
    return GPIO_INTR_HIGH_LEVEL;
#else
    return GPIO_INTR_LOW_LEVEL;
#endif
}

static bool rcp_irq_pin_asserted(void)
{
    if (!rcp_irq_pin_configured()) {
        return true;
    }
    const gpio_num_t pin = rcp_irq_gpio();
    const bool active_high = (rcp_irq_intr_type() == GPIO_INTR_HIGH_LEVEL);
    if (!s_rcp_irq_armed) {
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = active_high ? GPIO_PULLUP_DISABLE : GPIO_PULLUP_ENABLE,
            .pull_down_en = active_high ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        if (gpio_config(&io) != ESP_OK) {
            return true;
        }
    }
    int level = gpio_get_level(pin);
    return active_high ? (level != 0) : (level == 0);
}

static void IRAM_ATTR rcp_rx_gpio_isr(void *arg)
{
    (void)arg;
    gpio_intr_disable(rcp_irq_gpio());
    s_rcp_irq_fired = true;
    BaseType_t higher_woken = pdFALSE;
    TaskHandle_t task = s_rcp_poll_task;
    if (task) {
        vTaskNotifyGiveFromISR(task, &higher_woken);
    }
    if (higher_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void rcp_irq_disarm(void)
{
    if (!s_rcp_irq_armed) {
        return;
    }
    const gpio_num_t pin = rcp_irq_gpio();
    (void)gpio_intr_disable(pin);
    (void)gpio_isr_handler_remove(pin);
    s_rcp_irq_armed = false;
}

static void rcp_irq_arm(void)
{
    if (!rcp_irq_pin_configured()) {
        static bool warned;
        if (!warned) {
            warned = true;
            ESP_LOGW(TAG, "UART RCP probe: IRQ needs a detect GPIO; UART RX is not used");
        }
        return;
    }
    if (s_rcp_irq_armed) {
        return;
    }
    const gpio_num_t pin = rcp_irq_gpio();
    const gpio_int_type_t intr = rcp_irq_intr_type();
    const bool active_high = (intr == GPIO_INTR_HIGH_LEVEL);
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = active_high ? GPIO_PULLUP_DISABLE : GPIO_PULLUP_ENABLE,
        .pull_down_en = active_high ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = intr,
    };
    if (gpio_config(&io) != ESP_OK) {
        ESP_LOGW(TAG, "UART RCP probe: failed to config GPIO%d IRQ", (int)pin);
        return;
    }
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "UART RCP probe: gpio_install_isr_service failed: %s", esp_err_to_name(err));
        return;
    }
    s_rcp_irq_fired = false;
    err = gpio_isr_handler_add(pin, rcp_rx_gpio_isr, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UART RCP probe: gpio_isr_handler_add failed: %s", esp_err_to_name(err));
        return;
    }
    (void)gpio_intr_enable(pin);
    s_rcp_irq_armed = true;
}
#endif

static void rcp_poll_stop(void)
{
    s_rcp_poll_active = false;
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
    rcp_irq_disarm();
#endif
    if (s_rcp_poll_task) {
        xTaskNotifyGive(s_rcp_poll_task);
    }
}

#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL || CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
static void rcp_poll_task(void *arg)
{
    (void)arg;
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL && CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
    ESP_LOGI(TAG, "UART RCP probe: waiting (poll every %d s + GPIO%d IRQ)",
             CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC,
             (int)rcp_irq_gpio());
    const TickType_t wait_ticks = pdMS_TO_TICKS(RCP_PROBE_RETRY_MS);
#elif CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL
    ESP_LOGI(TAG, "UART RCP probe: retry every %d s until present",
             CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC);
    const TickType_t wait_ticks = pdMS_TO_TICKS(RCP_PROBE_RETRY_MS);
#elif CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
    ESP_LOGI(TAG, "UART RCP probe: waiting for GPIO%d IRQ",
             (int)rcp_irq_gpio());
    const TickType_t wait_ticks = portMAX_DELAY;
#else
    const TickType_t wait_ticks = 0;
#endif
    while (s_rcp_poll_active) {
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
        rcp_irq_arm();
#endif
        (void)ulTaskNotifyTake(pdTRUE, wait_ticks);
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
        bool by_irq = s_rcp_irq_fired;
        s_rcp_irq_fired = false;
        rcp_irq_disarm();
#endif
        if (!s_rcp_poll_active) {
            break;
        }
        if (!config_enabled()) {
            continue;
        }
        if (s_started && s_br_ready) {
            break;
        }
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
        if (by_irq) {
            ESP_LOGI(TAG, "UART RCP probe: woken by GPIO%d IRQ", (int)rcp_irq_gpio());
            vTaskDelay(pdMS_TO_TICKS(RCP_PROBE_IRQ_SETTLE_MS));
        } else {
            ESP_LOGI(TAG, "UART RCP probe: retry (poll)");
        }
#else
        ESP_LOGI(TAG, "UART RCP probe: retry");
#endif
        esp_err_t err = minihub_thread_start();
        if (err == ESP_OK && s_br_ready) {
            break;
        }
    }
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
    rcp_irq_disarm();
#endif
    s_rcp_poll_task = NULL;
    s_rcp_poll_active = false;
    vTaskDelete(NULL);
}
#endif

static void rcp_poll_start(void)
{
#if !CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL && !CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ
    return;
#else
    if (s_rcp_poll_active && s_rcp_poll_task) {
        return;
    }
    s_rcp_poll_active = true;
    if (s_rcp_poll_task) {
        return;
    }
    BaseType_t ok = xTaskCreate(rcp_poll_task, "rcp_probe", 10240, NULL, 5, &s_rcp_poll_task);
    if (ok != pdPASS) {
        s_rcp_poll_task = NULL;
        s_rcp_poll_active = false;
        ESP_LOGW(TAG, "UART RCP probe: failed to start retry task");
    }
#endif
}
#endif

static void hex_encode(const uint8_t *in, size_t in_len, char *out, size_t out_len)
{
    static const char *hex = "0123456789abcdef";
    size_t need = in_len * 2 + 1;
    if (out_len < need) {
        out[0] = '\0';
        return;
    }
    for (size_t i = 0; i < in_len; i++) {
        out[i * 2] = hex[(in[i] >> 4) & 0xf];
        out[i * 2 + 1] = hex[in[i] & 0xf];
    }
    out[in_len * 2] = '\0';
}

static esp_err_t hex_decode(const char *hex, uint8_t *out, size_t out_max, size_t *out_len)
{
    if (!hex || !out || !out_len) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t n = strlen(hex);
    if (n % 2 != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t bytes = n / 2;
    if (bytes > out_max) {
        return ESP_ERR_INVALID_SIZE;
    }
    for (size_t i = 0; i < bytes; i++) {
        unsigned int v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) {
            return ESP_ERR_INVALID_ARG;
        }
        out[i] = (uint8_t)v;
    }
    *out_len = bytes;
    return ESP_OK;
}

static cJSON *thread_cfg_object(bool create)
{
    cJSON *root = minihub_config_get_adapters();
    if (!root) {
        return NULL;
    }
    cJSON *adapters = cJSON_GetObjectItem(root, "adapters");
    if (!cJSON_IsObject(adapters)) {
        if (!create) {
            return NULL;
        }
        adapters = cJSON_CreateObject();
        cJSON_AddItemToObject(root, "adapters", adapters);
    }
    cJSON *thread = cJSON_GetObjectItem(adapters, "thread");
    if (!cJSON_IsObject(thread) && create) {
        thread = cJSON_CreateObject();
        cJSON_AddItemToObject(adapters, "thread", thread);
        cJSON_AddBoolToObject(thread, "enabled", false);
    }
    return cJSON_IsObject(thread) ? thread : NULL;
}

static bool config_enabled(void)
{
    cJSON *thread = thread_cfg_object(false);
    if (!thread) {
        return false;
    }
    const cJSON *en = cJSON_GetObjectItem(thread, "enabled");
    return cJSON_IsTrue(en);
}

static esp_err_t persist_enabled(bool enabled)
{
    cJSON *thread = thread_cfg_object(true);
    if (!thread) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_DeleteItemFromObject(thread, "enabled");
    cJSON_AddBoolToObject(thread, "enabled", enabled);
    return minihub_config_save_adapters(minihub_config_get_adapters());
}

static esp_err_t persist_dataset_hex(const char *hex)
{
    cJSON *thread = thread_cfg_object(true);
    if (!thread) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_DeleteItemFromObject(thread, "dataset");
    if (hex && hex[0]) {
        cJSON_AddStringToObject(thread, "dataset", hex);
    } else {
        cJSON_AddNullToObject(thread, "dataset");
    }
    return minihub_config_save_adapters(minihub_config_get_adapters());
}

static esp_err_t load_dataset_from_config(otOperationalDatasetTlvs *tlvs, bool *have)
{
    *have = false;
    cJSON *thread = thread_cfg_object(false);
    if (!thread) {
        return ESP_OK;
    }
    const cJSON *ds = cJSON_GetObjectItem(thread, "dataset");
    if (!cJSON_IsString(ds) || !ds->valuestring || !ds->valuestring[0]) {
        return ESP_OK;
    }
    size_t len = 0;
    esp_err_t err = hex_decode(ds->valuestring, tlvs->mTlvs, sizeof(tlvs->mTlvs), &len);
    if (err != ESP_OK) {
        set_error("invalid adapters.thread.dataset hex");
        return err;
    }
    tlvs->mLength = (uint8_t)len;
    *have = true;
    return ESP_OK;
}

static esp_netif_t *pick_backbone_netif(void)
{
    esp_netif_t *eth = esp_netif_get_handle_from_ifkey("ETH_DEF");
    if (eth && esp_netif_is_netif_up(eth)) {
        return eth;
    }
    esp_netif_t *wifi = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (wifi && esp_netif_is_netif_up(wifi)) {
        return wifi;
    }
    return eth ? eth : wifi;
}

static const char *role_str(otDeviceRole role)
{
    switch (role) {
    case OT_DEVICE_ROLE_DISABLED:
        return "disabled";
    case OT_DEVICE_ROLE_DETACHED:
        return "detached";
    case OT_DEVICE_ROLE_CHILD:
        return "child";
    case OT_DEVICE_ROLE_ROUTER:
        return "router";
    case OT_DEVICE_ROLE_LEADER:
        return "leader";
    default:
        return "unknown";
    }
}

static esp_err_t ensure_eventfd(void)
{
    if (s_eventfd_ok) {
        return ESP_OK;
    }
    esp_vfs_eventfd_config_t cfg = {
        .max_fds = 4,
    };
    esp_err_t err = esp_vfs_eventfd_register(&cfg);
    if (err == ESP_ERR_INVALID_STATE) {
        /* Already registered by another component. */
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        s_eventfd_ok = true;
    }
    return err;
}



static esp_err_t apply_or_form_dataset(otOperationalDatasetTlvs *from_cfg, bool have_cfg)
{
    otInstance *inst = esp_openthread_get_instance();
    if (!inst) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_openthread_lock_acquire(portMAX_DELAY);
    otError oerr;
    if (have_cfg) {
        oerr = otDatasetSetActiveTlvs(inst, from_cfg);
    } else {
        otOperationalDataset dataset;
        memset(&dataset, 0, sizeof(dataset));
        oerr = otDatasetCreateNewNetwork(inst, &dataset);
        if (oerr == OT_ERROR_NONE) {
            oerr = otDatasetSetActive(inst, &dataset);
        }
    }
    if (oerr == OT_ERROR_NONE) {
        oerr = otIp6SetEnabled(inst, true);
    }
    if (oerr == OT_ERROR_NONE) {
        oerr = otThreadSetEnabled(inst, true);
    }
    esp_openthread_lock_release();

    if (oerr != OT_ERROR_NONE) {
        set_error("dataset/thread enable failed");
        return ESP_FAIL;
    }

    otOperationalDatasetTlvs active = {0};
    esp_openthread_lock_acquire(portMAX_DELAY);
    oerr = otDatasetGetActiveTlvs(inst, &active);
    esp_openthread_lock_release();
    if (oerr == OT_ERROR_NONE && active.mLength > 0) {
        char *hex = calloc(1, (size_t)active.mLength * 2 + 1);
        if (hex) {
            hex_encode(active.mTlvs, active.mLength, hex, (size_t)active.mLength * 2 + 1);
            (void)persist_dataset_hex(hex);
            free(hex);
        }
    }
    return ESP_OK;
}

static void configure_local_dns_client(void)
{
#if CONFIG_OPENTHREAD_DNS_CLIENT
    /* Point OT DNS client at local DNSSD (ML-EID:53), not public resolvers. */
    otInstance *inst = esp_openthread_get_instance();
    const otIp6Address *ml = inst ? otThreadGetMeshLocalEid(inst) : NULL;
    if (inst && ml) {
        otDnsQueryConfig cfg = {0};
        const otDnsQueryConfig *cur = otDnsClientGetDefaultConfig(inst);
        if (cur) {
            cfg = *cur;
        }
        cfg.mServerSockAddr.mAddress = *ml;
        cfg.mServerSockAddr.mPort = 53;
        cfg.mRecursionFlag = OT_DNS_FLAG_NO_RECURSION;
        if (cfg.mResponseTimeout < 8000) {
            cfg.mResponseTimeout = 8000;
        }
        if (cfg.mMaxTxAttempts < 5) {
            cfg.mMaxTxAttempts = 5;
        }
        otDnsClientSetDefaultConfig(inst, &cfg);
        ESP_LOGI(TAG, "DNS client -> local DNSSD (ML-EID:53)");
    } else {
        ESP_LOGW(TAG, "DNS client: no ML-EID yet");
    }
#endif
}

static esp_err_t configure_br_after_ot(void)
{
    esp_netif_t *backbone = pick_backbone_netif();
    if (!backbone) {
        set_error("no backbone netif (Wi-Fi/ETH)");
        return ESP_ERR_INVALID_STATE;
    }
    esp_openthread_set_backbone_netif(backbone);

    esp_openthread_lock_acquire(portMAX_DELAY);
    esp_err_t err = esp_openthread_border_router_init();
    esp_openthread_lock_release();
    if (err == ESP_ERR_INVALID_STATE) {
        /* Already inited (reload re-enable / adopt path). */
        err = ESP_OK;
    }
    if (err != ESP_OK) {
        set_error("border_router_init failed");
        return err;
    }

#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE && CONFIG_SOC_IEEE802154_SUPPORTED && \
    (CONFIG_OPENTHREAD_RADIO_NATIVE || CONFIG_MINIHUB_THREAD_RADIO_NATIVE)
    {
        esp_err_t coex_err = esp_coex_wifi_i154_enable();
        if (coex_err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi↔802.15.4 coexistence enable failed: %s",
                     esp_err_to_name(coex_err));
        } else {
            ESP_LOGI(TAG, "Wi-Fi↔802.15.4 coexistence enabled (native radio)");
        }
    }
#endif

    otOperationalDatasetTlvs tlvs = {0};
    bool have = false;
    err = load_dataset_from_config(&tlvs, &have);
    if (err != ESP_OK) {
        return err;
    }
    err = apply_or_form_dataset(have ? &tlvs : NULL, have);
    if (err != ESP_OK) {
        return err;
    }

    configure_local_dns_client();

    s_br_ready = true;
    set_error(NULL);
    ESP_LOGI(TAG, "OpenThread Border Router started");
    return ESP_OK;
}

static esp_err_t start_stack(void)
{
    if (s_started && s_br_ready) {
        return ESP_OK;
    }

    /* Failed stop can leave OT up with s_started true; do not double-start. */
    if (s_started) {
        ESP_LOGW(TAG, "re-binding Border Router to existing OpenThread platform");
        return configure_br_after_ot();
    }

    esp_err_t err = ensure_eventfd();
    if (err != ESP_OK) {
        set_error("eventfd register failed");
        return err;
    }

    static esp_openthread_config_t config = {
        .netif_config = ESP_NETIF_DEFAULT_OPENTHREAD(),
        .platform_config =
            {
                .radio_config = ESP_OPENTHREAD_DEFAULT_RADIO_CONFIG(),
                .host_config = ESP_OPENTHREAD_DEFAULT_HOST_CONFIG(),
                .port_config = ESP_OPENTHREAD_DEFAULT_PORT_CONFIG(),
            },
    };
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ && (CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO >= 0)
    if (!rcp_irq_pin_asserted()) {
        ESP_LOGI(TAG, "UART RCP probe: GPIO%d not asserted — waiting for IRQ",
                 (int)rcp_irq_gpio());
        set_error("UART RCP not present (waiting for GPIO)");
        rcp_poll_start();
        return ESP_OK;
    }
#endif
    err = probe_uart_rcp();
    if (err != ESP_OK) {
        set_error("UART RCP not responding (will retry)");
        rcp_poll_start();
        return ESP_OK;
    }
    rcp_poll_stop();
    vTaskDelay(pdMS_TO_TICKS(50));
#endif
    err = esp_openthread_start(&config);
    if (err == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "esp_openthread_start: already running — adopting");
        s_started = true;
        return configure_br_after_ot();
    }
    if (err != ESP_OK) {
        set_error("esp_openthread_start failed");
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
        rcp_poll_start();
#endif
        return err;
    }
    s_started = true;
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
    rcp_poll_stop();
#endif
    return configure_br_after_ot();
}

esp_err_t minihub_thread_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!config_enabled()) {
        ESP_LOGI(TAG, "Thread BR skipped (adapters.thread.enabled=false)");
        set_error(NULL);
        return ESP_OK;
    }
    return minihub_thread_start();
}

bool minihub_thread_ready(void)
{
    return s_br_ready;
}

esp_err_t minihub_thread_start(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    esp_err_t err = start_stack();
    if (err == ESP_OK) {
        (void)persist_enabled(true);
    }
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return err;
}

esp_err_t minihub_thread_stop(void)
{
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
    rcp_poll_stop();
#endif
    if (!s_started) {
        (void)persist_enabled(false);
        return ESP_OK;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *inst = esp_openthread_get_instance();
    if (inst) {
        (void)otThreadSetEnabled(inst, false);
        (void)otIp6SetEnabled(inst, false);
    }
    (void)esp_openthread_border_router_deinit();
    esp_openthread_lock_release();

    esp_err_t err = esp_openthread_stop();
    (void)persist_enabled(false);
    if (err != ESP_OK) {
        set_error("esp_openthread_stop failed");
        /* Keep s_started so the next start() adopts instead of double-init abort. */
        s_started = true;
        ESP_LOGW(TAG, "stop failed (%s) — leaving stack marked running", esp_err_to_name(err));
    } else {
        s_started = false;
        s_br_ready = false;
        set_error(NULL);
    }
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return err;
}

cJSON *minihub_thread_status_json(void)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    cJSON_AddBoolToObject(root, "ready", s_br_ready);
    cJSON_AddBoolToObject(root, "enabled_in_firmware", true);
    cJSON_AddBoolToObject(root, "config_enabled", config_enabled());
    cJSON_AddBoolToObject(root, "border_router", true);
#if CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND
    cJSON_AddBoolToObject(root, "rcp_probe_pending", s_rcp_poll_active && !s_br_ready);
#endif

    const char *role = "disabled";
    int channel = -1;
    bool dataset_set = false;
    if (s_started) {
        esp_openthread_lock_acquire(portMAX_DELAY);
        otInstance *inst = esp_openthread_get_instance();
        if (inst) {
            role = role_str(otThreadGetDeviceRole(inst));
            channel = otLinkGetChannel(inst);
            otOperationalDatasetTlvs tlvs = {0};
            if (otDatasetGetActiveTlvs(inst, &tlvs) == OT_ERROR_NONE && tlvs.mLength > 0) {
                dataset_set = true;
            }
        }
        esp_openthread_lock_release();
    }
    cJSON_AddStringToObject(root, "role", role);
    if (channel >= 0) {
        cJSON_AddNumberToObject(root, "channel", channel);
    } else {
        cJSON_AddNullToObject(root, "channel");
    }
    cJSON_AddBoolToObject(root, "dataset_set", dataset_set);
    if (s_last_error[0]) {
        cJSON_AddStringToObject(root, "last_error", s_last_error);
    } else {
        cJSON_AddNullToObject(root, "last_error");
    }
    return root;
}

const char *minihub_thread_last_error(void)
{
    return s_last_error;
}

esp_err_t minihub_thread_dataset_set(const uint8_t *tlvs, size_t len)
{
    if (!s_started) {
        esp_err_t err = minihub_thread_start();
        if (err != ESP_OK) {
            return err;
        }
    }

    otOperationalDatasetTlvs ds = {0};
    bool have = false;
    if (tlvs && len > 0) {
        if (len > sizeof(ds.mTlvs)) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(ds.mTlvs, tlvs, len);
        ds.mLength = (uint8_t)len;
        have = true;
    }
    return apply_or_form_dataset(have ? &ds : NULL, have);
}

esp_err_t minihub_thread_dataset_get(uint8_t **out_tlvs, size_t *out_len)
{
    if (!out_tlvs || !out_len) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_tlvs = NULL;
    *out_len = 0;
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    otOperationalDatasetTlvs tlvs = {0};
    esp_openthread_lock_acquire(portMAX_DELAY);
    otError oerr = otDatasetGetActiveTlvs(esp_openthread_get_instance(), &tlvs);
    esp_openthread_lock_release();
    if (oerr != OT_ERROR_NONE || tlvs.mLength == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t *buf = malloc(tlvs.mLength);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(buf, tlvs.mTlvs, tlvs.mLength);
    *out_tlvs = buf;
    *out_len = tlvs.mLength;
    return ESP_OK;
}

esp_err_t minihub_thread_dataset_copy(uint8_t *buf, size_t buf_len, size_t *out_len)
{
    if (!buf || !out_len) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t *tmp = NULL;
    size_t len = 0;
    esp_err_t err = minihub_thread_dataset_get(&tmp, &len);
    if (err != ESP_OK) {
        return err;
    }
    if (len > buf_len) {
        free(tmp);
        *out_len = len;
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(buf, tmp, len);
    *out_len = len;
    free(tmp);
    return ESP_OK;
}
