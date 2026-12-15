# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.16)

set(COMPONENTS main)

if(NOT DEFINED IDF_TARGET)
    set(IDF_TARGET "esp32s31" CACHE STRING "ESP-IDF target")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(minihub_lcd_param_style_test)
