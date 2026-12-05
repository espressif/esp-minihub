# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0

# Do NOT gate REQUIRES/SRCS on CONFIG_* here. Component CMakeLists is evaluated
# during early requirement expansion when Kconfig values are unavailable; that
# leaves commissioner sources (second pass) without esp_matter/minihub_provision
# in REQUIRES (first pass). Same pattern as minihub_rainmaker.
set(_matter_requires espressif__cjson nvs_flash minihub_config)

set(_matter_real 0)
if(DEFINED ENV{ESP_MATTER_PATH} AND NOT "$ENV{MINIHUB_BUILD_MATTER}" STREQUAL "0")
    # ENV=1 from build_firmware, or unset during board-manager cmake re-entry.
    # Explicit ENV=0 → stub even when sdkconfig has MATTER_ADAPTER=y.
    set(_matter_real 1)
endif()

set(_matter_srcs matter_sync.c)
if(_matter_real)
    # Both role sources are listed; CONFIG_MINIHUB_MATTER_ROLE_* gates the bodies.
    # Early CMake cannot read Kconfig, so do not split REQUIRES by role here.
    list(APPEND _matter_srcs
        matter_ctrl.cpp matter_bridge.cpp matter_wifi_bootstrap.c matter_ota.cpp)
    # Always REQUIRES minihub_thread (stub when Thread off). Conditioning on
    # CONFIG_MINIHUB_THREAD_ADAPTER desyncs with sdkconfig and breaks
    # #include "minihub_thread.h" in matter_ctrl.cpp.
    list(APPEND _matter_requires
        esp_matter esp_matter_controller esp_matter_bridge chip minihub_provision
        esp_wifi minihub_thread minihub_core esp_http_server)
    message(STATUS "minihub_matter: linking esp-matter (commissioner and/or bridge)")
else()
    list(APPEND _matter_srcs matter_stub.c)
    message(STATUS "minihub_matter: stub only")
endif()

idf_component_register(
    SRCS ${_matter_srcs}
    INCLUDE_DIRS include
    REQUIRES ${_matter_requires}
)

if(_matter_real)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        -Wno-format-nonliteral -Wno-format-security)
    # Only needed when Matter shares MiniHub Wi-Fi STA init with CHIP.
    if(CONFIG_MINIHUB_NET_WIFI_STA)
        target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_wifi_init")
    endif()
    # Bridge: DYNAMIC endpoints must cover root + aggregator + every Hub point.
    if(CONFIG_MINIHUB_MATTER_ROLE_BRIDGE)
        if(NOT DEFINED CONFIG_MINIHUB_MAX_POINTS)
            set(CONFIG_MINIHUB_MAX_POINTS 64)
        endif()
        if(NOT DEFINED CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT)
            set(CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT 1)
        endif()
        math(EXPR _mh_matter_ep_need
            "${CONFIG_MINIHUB_MAX_POINTS}+${CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT}+1")
        if(CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT LESS _mh_matter_ep_need)
            message(FATAL_ERROR
                "CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT="
                "${CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT} < "
                "MINIHUB_MAX_POINTS+AGGREGATOR+1=${_mh_matter_ep_need}. "
                "Raise DYNAMIC (or lower CONFIG_MINIHUB_MAX_POINTS); "
                "see configs/sdkconfig/feature/matter_bridge.defaults.")
        endif()
    endif()
endif()

# ESP-IDF scans component CMakeLists in script mode for REQUIRES first;
# generation / find_package must not run in that pass.
if(CMAKE_BUILD_EARLY_EXPANSION)
    return()
endif()

# Bridge type/param map: model/*.csv → matter_bridge_map.gen.h (build dir).
if(_matter_real)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(MINIHUB_MATTER_BRIDGE_GEN_H "${CMAKE_CURRENT_BINARY_DIR}/matter_bridge_map.gen.h")
    set(MINIHUB_MATTER_BRIDGE_GEN_SCRIPT
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_matter_bridge_map.py")
    set(MINIHUB_MATTER_BRIDGE_MODEL_CSV
        "${CMAKE_CURRENT_SOURCE_DIR}/model/matter_bridge_types.csv"
        "${CMAKE_CURRENT_SOURCE_DIR}/model/matter_bridge_params.csv"
    )
    add_custom_command(
        OUTPUT "${MINIHUB_MATTER_BRIDGE_GEN_H}"
        COMMAND ${Python3_EXECUTABLE} "${MINIHUB_MATTER_BRIDGE_GEN_SCRIPT}"
                --out-dir "${CMAKE_CURRENT_BINARY_DIR}"
        DEPENDS ${MINIHUB_MATTER_BRIDGE_MODEL_CSV} "${MINIHUB_MATTER_BRIDGE_GEN_SCRIPT}"
        COMMENT "Generating matter_bridge_map.gen.h from model/*.csv"
        VERBATIM
    )
    add_custom_target(minihub_matter_bridge_map_gen DEPENDS "${MINIHUB_MATTER_BRIDGE_GEN_H}")
    add_dependencies(${COMPONENT_LIB} minihub_matter_bridge_map_gen)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endif()
