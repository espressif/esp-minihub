// SPDX-FileCopyrightText: 2026 MiniHub Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdint.h>
#include "sdkconfig.h"

#define LCD_SC_FONT_PATH "/data/ui/shared/fonts/minihub_sc.otf"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t requests;
    uint32_t reads;
    uint32_t io_us;
} lcd_font_io_stats_t;

#if CONFIG_MINIHUB_LCD_FONT_PAGE_CACHE
lcd_font_io_stats_t lcd_font_io_stats(void);
#else
static inline lcd_font_io_stats_t lcd_font_io_stats(void)
{
    const lcd_font_io_stats_t empty = {0, 0, 0};
    return empty;
}
#endif

#ifdef __cplusplus
}
#endif
