/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * ZX7D00CE30S-102460: vendor LCD power/reset, GT911 address select, GT911 factory.
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_board_entry.h"
#include "esp_check.h"
#include "esp_log.h"
#include "gen_board_device_custom.h"
#if __has_include(<esp_lcd_touch_gt911.h>)
#define HAS_GT911  1
#include "esp_lcd_touch_gt911.h"
#endif  /* __has_include(<esp_lcd_touch_gt911.h>) */

static const char *TAG = "ZX7D00_SETUP_DEVICE";

static int zx7_gpio_out(int pin, int level)
{
    if (pin < 0) {
        return 0;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "gpio_config %d", pin);
    ESP_RETURN_ON_ERROR(gpio_set_level(pin, level), TAG, "gpio_set_level %d", pin);
    return 0;
}

static int lcd_panel_power_init(void *config, int cfg_size, void **device_handle)
{
    if (!config || !device_handle) {
        ESP_LOGE(TAG, "lcd_panel_power: invalid args");
        return -1;
    }
    if (cfg_size != (int)sizeof(dev_custom_lcd_panel_power_config_t)) {
        ESP_LOGE(TAG, "lcd_panel_power: config size %d != %u",
                 cfg_size, (unsigned)sizeof(dev_custom_lcd_panel_power_config_t));
        return -1;
    }

    const dev_custom_lcd_panel_power_config_t *cfg =
        (const dev_custom_lcd_panel_power_config_t *)config;

    /* Vendor panellan_bsp_prepare(): BL low, analog power, LCD reset. */
    if (zx7_gpio_out(cfg->bl_gpio, 0) != 0 ||
        zx7_gpio_out(cfg->power_gpio, 1) != 0) {
        ESP_LOGE(TAG, "lcd_panel_power: failed to drive BL/power");
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    if (zx7_gpio_out(cfg->lcd_rst_gpio, 0) != 0) {
        ESP_LOGE(TAG, "lcd_panel_power: failed to assert LCD reset");
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    if (zx7_gpio_out(cfg->lcd_rst_gpio, 1) != 0) {
        ESP_LOGE(TAG, "lcd_panel_power: failed to release LCD reset");
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(120));

    /* GT911 address select before I2C probe: INT low while RST rises -> 0x5D. */
    if (zx7_gpio_out(cfg->tp_int_gpio, 0) != 0 ||
        zx7_gpio_out(cfg->tp_rst_gpio, 0) != 0) {
        ESP_LOGE(TAG, "lcd_panel_power: failed to drive GT911 INT/RST");
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    if (zx7_gpio_out(cfg->tp_rst_gpio, 1) != 0) {
        ESP_LOGE(TAG, "lcd_panel_power: failed to release GT911 reset");
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    if (cfg->tp_int_gpio >= 0) {
        gpio_config_t irq = {
            .pin_bit_mask = 1ULL << cfg->tp_int_gpio,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        if (gpio_config(&irq) != ESP_OK) {
            ESP_LOGE(TAG, "lcd_panel_power: failed to release GT911 INT");
            return -1;
        }
    }

    ESP_LOGI(TAG, "LCD power and GT911 address select done (0x5D)");
    *device_handle = (void *)cfg;
    return 0;
}

static int lcd_panel_power_deinit(void *device_handle)
{
    (void)device_handle;
    return 0;
}

CUSTOM_DEVICE_IMPLEMENT(lcd_panel_power, lcd_panel_power_init, lcd_panel_power_deinit);

#if defined(HAS_GT911)
__attribute__((weak)) esp_err_t lcd_touch_factory_entry_t(esp_lcd_panel_io_handle_t io,
                                                          const esp_lcd_touch_config_t *touch_dev_config,
                                                          esp_lcd_touch_handle_t *ret_touch)
{
    static esp_lcd_touch_io_gt911_config_t gt911_cfg;
    esp_lcd_touch_config_t touch_cfg = *touch_dev_config;
    gt911_cfg.dev_addr = 0x5D;
    touch_cfg.driver_data = &gt911_cfg;

    esp_err_t ret = esp_lcd_touch_new_i2c_gt911(io, &touch_cfg, ret_touch);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create GT911 touch driver: %s", esp_err_to_name(ret));
        return ret;
    }
    return ESP_OK;
}
#endif  /* defined(HAS_GT911) */
