# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0

idf_component_register(
    SRCS
        "test_app_main.c"
        "test_lcd_param_style.c"
        "../../minihub_lcd_param_style.c"
    INCLUDE_DIRS
        "."
        "../../include"
    PRIV_REQUIRES
        espressif__cjson
        unity
    WHOLE_ARCHIVE
)
