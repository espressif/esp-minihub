# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
#
# Always export include/ so minihub_web / main can #include the header.
# MicroLink is only linked when CONFIG_MINIHUB_TAILSCALE=y.

set(_ts_srcs minihub_tailscale_stub.c)
set(_ts_requires nvs_flash freertos minihub_net esp_event)

if(CONFIG_MINIHUB_TAILSCALE)
    set(_ts_srcs minihub_tailscale.c)
endif()

if(CONFIG_MINIHUB_TAILSCALE)
    idf_component_register(
        SRCS ${_ts_srcs}
        INCLUDE_DIRS "include"
        REQUIRES ${_ts_requires}
        PRIV_REQUIRES camm2325__microlink
    )
else()
    idf_component_register(
        SRCS ${_ts_srcs}
        INCLUDE_DIRS "include"
        REQUIRES ${_ts_requires}
    )
endif()

if(CONFIG_MINIHUB_TAILSCALE)
    # Survive Component Manager REQUIRES pruning (same pattern as MCP / prior leaf).
    target_link_libraries(${COMPONENT_LIB} PUBLIC idf::minihub_net)
    message(STATUS "minihub_tailscale: MicroLink leaf enabled")
else()
    message(STATUS "minihub_tailscale: stub only")
endif()

target_link_options(${COMPONENT_LIB} INTERFACE "LINKER:-u,minihub_tailscale_init")
