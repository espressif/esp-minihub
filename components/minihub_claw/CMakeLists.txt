# One Host component. Subfolders keep the original claw sources; each
# subdirectory CMakeLists.txt only appends SRCS / INCLUDE_DIRS here.
set(MINIHUB_CLAW_SRCS "")
set(MINIHUB_CLAW_INCLUDE_DIRS "")
set(MINIHUB_CLAW_PRIV_INCLUDE_DIRS "")

include("${CMAKE_CURRENT_LIST_DIR}/http_reuse/CMakeLists.txt")

if(CONFIG_MINIHUB_MCP_SERVER)
    include("${CMAKE_CURRENT_LIST_DIR}/mcp_mdns/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_capabilities/cap_mcp_server/CMakeLists.txt")
endif()

if(CONFIG_MINIHUB_AGENT)
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_utils/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_endpoint/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_http/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_skill/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_cap/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_core/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_manager/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_event_router/CMakeLists.txt")
    include("${CMAKE_CURRENT_LIST_DIR}/claw_capabilities/cap_skill_mgr/CMakeLists.txt")
    if(CONFIG_MINIHUB_AGENT_MEMORY)
        include("${CMAKE_CURRENT_LIST_DIR}/claw_modules/claw_memory/CMakeLists.txt")
    endif()
    if(CONFIG_MINIHUB_AGENT_IM)
        include("${CMAKE_CURRENT_LIST_DIR}/claw_capabilities/cap_im_platform/CMakeLists.txt")
    endif()
endif()

# REQUIRES is resolved before Kconfig, so keep the full Host set here.
set(_MINIHUB_CLAW_REQUIRES
    esp_http_client
    esp_http_server
    esp_timer
    freertos
    http_parser
    espressif__mcp-c-sdk
    mdns
    json
    espressif__cjson
    esp_netif
    lwip
    esp-tls
    mbedtls
    console
    esp_event
    espressif__esp_websocket_client
)

idf_component_register(
    SRCS ${MINIHUB_CLAW_SRCS}
    INCLUDE_DIRS ${MINIHUB_CLAW_INCLUDE_DIRS}
    PRIV_INCLUDE_DIRS ${MINIHUB_CLAW_PRIV_INCLUDE_DIRS}
    REQUIRES ${_MINIHUB_CLAW_REQUIRES}
)

if(CONFIG_MINIHUB_AGENT)
    set(CLAW_GIT_VERSION "unknown")
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../esp-claw")
        execute_process(
            COMMAND git -C "${CMAKE_CURRENT_LIST_DIR}/../esp-claw" describe --always --tags --dirty
            OUTPUT_VARIABLE CLAW_GIT_VERSION
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
    endif()
    if(NOT CLAW_GIT_VERSION)
        set(CLAW_GIT_VERSION "unknown")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CLAW_GIT_VERSION="${CLAW_GIT_VERSION}")
endif()

# Only redirect esp_http_client_init/open/cleanup/perform through the
# pool wrappers when the reuse feature is enabled in Kconfig.
if(CONFIG_HTTP_REUSE_ENABLE)
    idf_build_set_property(LINK_OPTIONS
        "-Wl,--wrap=esp_http_client_init;-Wl,--wrap=esp_http_client_open;-Wl,--wrap=esp_http_client_cleanup;-Wl,--wrap=esp_http_client_perform"
        APPEND)
endif()
