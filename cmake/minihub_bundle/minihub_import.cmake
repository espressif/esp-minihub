# Include this file before include($ENV{IDF_PATH}/tools/cmake/project.cmake).
# After that include, call minihub_register_kconfig() before project().
# After project() (DEFER): L3 .so targets and CHIP -fno-rtti.
#
#   set(MINIHUB_IMPORT_STORE_MODULES_DISABLED ON)  # skip L3 .so from MINIHUB_PLUGIN_DIRS
#   include("${MINIHUB_REPO_ROOT}/cmake/minihub_bundle/minihub_import.cmake")
#   include($ENV{IDF_PATH}/tools/cmake/project.cmake)
#   minihub_register_kconfig()
#   project(my_app)
#
# menu "MiniHub" is cmake/minihub_bundle/Kconfig.projbuild. The product must
# have minihub_bundle in the build graph (Host: require + EXTRA below;
# Mosaic: main yml path: …/cmake/minihub_bundle).

include_guard(GLOBAL)

get_filename_component(MINIHUB_IMPORT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
get_filename_component(MINIHUB_BUNDLE_DIR "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
if(NOT MINIHUB_REPO_ROOT)
    set(MINIHUB_REPO_ROOT "${MINIHUB_IMPORT_ROOT}")
endif()

if(NOT EXISTS "${MINIHUB_IMPORT_ROOT}/components/minihub_core")
    message(FATAL_ERROR "minihub_import: Core missing at ${MINIHUB_IMPORT_ROOT}/components")
endif()

list(APPEND EXTRA_COMPONENT_DIRS
    "${MINIHUB_IMPORT_ROOT}/components"
    "${MINIHUB_IMPORT_ROOT}/components/minihub_protocol_adapters"
    "${MINIHUB_BUNDLE_DIR}"
)
# espressif__brookesia_gui_lvgl is a local override of the registry component
# (relaxes lvgl to >=9.5,<10 so the LCD product can use LVGL 9.6). It lives in
# the shared components/ tree discovered by EXTRA_COMPONENT_DIRS above, so
# exclude it from products that do not declare espressif/brookesia_gui_lvgl;
# otherwise an ordinary Host would resolve Brookesia/LVGL into its graph.
set(_mh_main_yml "${CMAKE_SOURCE_DIR}/main/idf_component.yml")
if(EXISTS "${_mh_main_yml}")
    file(READ "${_mh_main_yml}" _mh_main_yml_content)
    if(NOT _mh_main_yml_content MATCHES "espressif/brookesia_gui_lvgl")
        list(APPEND EXCLUDE_COMPONENTS espressif__brookesia_gui_lvgl)
    endif()
endif()
if(NOT MINIHUB_IMPORT_STORE_MODULES_DISABLED)
    # L3 sources come from MINIHUB_PLUGIN_DIRS (plugin dir or parent). Demos:
    # examples/plugins via that env — not a Host builtin component tree.
    set(_mh_store_ids "")
    set(_mh_store_reals "")
    if(DEFINED ENV{MINIHUB_PLUGIN_DIRS} AND NOT "$ENV{MINIHUB_PLUGIN_DIRS}" STREQUAL "")
        string(REPLACE ":" ";" _mh_env_pl "$ENV{MINIHUB_PLUGIN_DIRS}")
        foreach(_pd ${_mh_env_pl})
            if(NOT EXISTS "${_pd}")
                message(WARNING "MINIHUB_PLUGIN_DIRS entry not found: ${_pd}")
                continue()
            endif()
            # Native L3 only: need CMakeLists.txt. L1/L2 (runtime js/pack, main.js
            # only) must not enter EXTRA_COMPONENT_DIRS or ninja will demand idf::<id>.
            if(EXISTS "${_pd}/module.json" AND EXISTS "${_pd}/CMakeLists.txt")
                get_filename_component(_id ${_pd} NAME)
                get_filename_component(_real ${_pd} REALPATH)
                if(_id IN_LIST _mh_store_ids OR _real IN_LIST _mh_store_reals)
                    continue()
                endif()
                list(APPEND _mh_store_ids "${_id}")
                list(APPEND _mh_store_reals "${_real}")
                list(APPEND EXTRA_COMPONENT_DIRS "${_pd}")
            elseif(NOT EXISTS "${_pd}/module.json")
                file(GLOB _pd_sub "${_pd}/*/CMakeLists.txt")
                foreach(_c ${_pd_sub})
                    get_filename_component(_d ${_c} DIRECTORY)
                    get_filename_component(_id ${_d} NAME)
                    get_filename_component(_real ${_d} REALPATH)
                    if(_id IN_LIST _mh_store_ids OR _real IN_LIST _mh_store_reals)
                        continue()
                    endif()
                    list(APPEND _mh_store_ids "${_id}")
                    list(APPEND _mh_store_reals "${_real}")
                    list(APPEND EXTRA_COMPONENT_DIRS "${_d}")
                endforeach()
            endif()
        endforeach()
    endif()
endif()

# MiniHub claw compatibility lives in components/minihub_claw (one IDF
# component). Latest esp-claw is a clean submodule: do not import its Lua
# MCP / agent trees, and do not add Host-only modules back into that repo.
# components/ is already on EXTRA_COMPONENT_DIRS above.

# Same gate as minihub_matter: ESP_MATTER_PATH and MINIHUB_BUILD_MATTER != 0.
# Product opt-out: set(MINIHUB_BUILD_MATTER OFF) before this include, or env=0.
set(MINIHUB_MATTER_SDK_IMPORTED 0)
set(_mh_matter_off "$ENV{MINIHUB_BUILD_MATTER}")
if(DEFINED MINIHUB_BUILD_MATTER AND (
        MINIHUB_BUILD_MATTER STREQUAL "OFF" OR MINIHUB_BUILD_MATTER STREQUAL "0"))
    set(_mh_matter_off "0")
endif()
if(DEFINED ENV{ESP_MATTER_PATH} AND NOT "${_mh_matter_off}" STREQUAL "0")
    set(ESP_MATTER_PATH "$ENV{ESP_MATTER_PATH}")
    set(MATTER_SDK_PATH "${ESP_MATTER_PATH}/connectedhomeip/connectedhomeip")
    if(NOT EXISTS "${ESP_MATTER_PATH}/components")
        message(FATAL_ERROR
            "ESP_MATTER_PATH has no components/: ${ESP_MATTER_PATH}")
    endif()
    list(APPEND EXTRA_COMPONENT_DIRS
        "${MATTER_SDK_PATH}/config/esp32/components"
        "${ESP_MATTER_PATH}/components")
    set(_mh_gn_dir "${MATTER_SDK_PATH}/.environment/cipd/packages/pigweed")
    if(EXISTS "${_mh_gn_dir}/gn")
        set(ENV{PATH} "${_mh_gn_dir}:$ENV{PATH}")
    endif()
    # `gn gen` runs under ninja, so it inherits the shell env, not this one:
    # _PW_ACTUAL_ENVIRONMENT_ROOT must come from export.sh or CHIP fails to
    # import build_overrides/pigweed_environment.gni.
    if("$ENV{_PW_ACTUAL_ENVIRONMENT_ROOT}" STREQUAL "")
        message(FATAL_ERROR
            "esp-matter env not sourced. Run in this shell:\n"
            "  source \"${ESP_MATTER_PATH}/export.sh\"\n"
            "Or build without Matter: MINIHUB_BUILD_MATTER=0")
    endif()
    set(MINIHUB_MATTER_SDK_IMPORTED 1)
endif()

# Collect NATIVE (L3) plugin SOURCE dirs (module.json + CMakeLists.txt) into <out>.
# Only MINIHUB_PLUGIN_DIRS (;/:-separated). Export examples/plugins there to
# compile in-tree demos — they are not a Host builtin tree.
# A MINIHUB_PLUGIN_DIRS entry may be a single plugin dir or a parent dir.
# L1/L2 (no CMakeLists.txt) are excluded — use minihub_store_module_dirs for
# .mhub staging. Deduplicate by plugin id and REALPATH.
function(minihub_plugin_dirs out)
    set(_dirs "")
    set(_seen_ids "")
    set(_seen_reals "")
    if(DEFINED ENV{MINIHUB_PLUGIN_DIRS} AND NOT "$ENV{MINIHUB_PLUGIN_DIRS}" STREQUAL "")
        string(REPLACE ":" ";" _env_pl "$ENV{MINIHUB_PLUGIN_DIRS}")
        foreach(_pd ${_env_pl})
            if(NOT EXISTS "${_pd}")
                message(WARNING "MINIHUB_PLUGIN_DIRS entry not found: ${_pd}")
                continue()
            endif()
            if(EXISTS "${_pd}/module.json")
                # Single plugin entry: L3 only (needs CMakeLists.txt for idf::<id>).
                if(NOT EXISTS "${_pd}/CMakeLists.txt")
                    continue()
                endif()
                set(_cand "${_pd}")
                get_filename_component(_id ${_cand} NAME)
                get_filename_component(_real ${_cand} REALPATH)
                if(_id IN_LIST _seen_ids OR _real IN_LIST _seen_reals)
                    continue()
                endif()
                list(APPEND _seen_ids "${_id}")
                list(APPEND _seen_reals "${_real}")
                list(APPEND _dirs "${_cand}")
            else()
                file(GLOB _sub "${_pd}/*/CMakeLists.txt")
                foreach(_c ${_sub})
                    get_filename_component(_d ${_c} DIRECTORY)
                    get_filename_component(_id ${_d} NAME)
                    get_filename_component(_real ${_d} REALPATH)
                    if(_id IN_LIST _seen_ids OR _real IN_LIST _seen_reals)
                        continue()
                    endif()
                    list(APPEND _seen_ids "${_id}")
                    list(APPEND _seen_reals "${_real}")
                    list(APPEND _dirs "${_d}")
                endforeach()
            endif()
        endforeach()
    endif()
    set(${out} ${_dirs} PARENT_SCOPE)
endfunction()

# All Store module dirs with module.json (L1/L2/L3) for .mhub staging / catalog.
# Unlike minihub_plugin_dirs, includes runtime js/pack plugins that have no
# CMakeLists.txt. Sources: MINIHUB_PLUGIN_DIRS only. Dedupes by id and REALPATH.
function(minihub_store_module_dirs out)
    set(_dirs "")
    set(_seen_ids "")
    set(_seen_reals "")
    if(DEFINED ENV{MINIHUB_PLUGIN_DIRS} AND NOT "$ENV{MINIHUB_PLUGIN_DIRS}" STREQUAL "")
        string(REPLACE ":" ";" _env_pl "$ENV{MINIHUB_PLUGIN_DIRS}")
        foreach(_pd ${_env_pl})
            if(NOT EXISTS "${_pd}")
                continue()
            endif()
            if(EXISTS "${_pd}/module.json")
                set(_cand_list "${_pd}")
            else()
                file(GLOB _sub_json "${_pd}/*/module.json")
                set(_cand_list "")
                foreach(_j ${_sub_json})
                    get_filename_component(_d ${_j} DIRECTORY)
                    list(APPEND _cand_list "${_d}")
                endforeach()
            endif()
            foreach(_cand ${_cand_list})
                get_filename_component(_id ${_cand} NAME)
                if(_id MATCHES "^_")
                    continue()
                endif()
                get_filename_component(_real ${_cand} REALPATH)
                if(_id IN_LIST _seen_ids OR _real IN_LIST _seen_reals)
                    continue()
                endif()
                list(APPEND _seen_ids "${_id}")
                list(APPEND _seen_reals "${_real}")
                list(APPEND _dirs "${_cand}")
            endforeach()
        endforeach()
    endif()
    set(${out} ${_dirs} PARENT_SCOPE)
endfunction()

function(minihub_register_kconfig)
    if(NOT COMMAND idf_build_set_property)
        message(FATAL_ERROR
            "minihub_register_kconfig() must run after include(project.cmake) "
            "and before project()")
    endif()
    if(MINIHUB_MATTER_SDK_IMPORTED)
        idf_build_set_property(
            COMPILE_OPTIONS "-Wno-error=format;-Wno-error=unused-result" APPEND)
    endif()

    # Host image lives in ota_0; app,factory is the Vibe Mode maintenance
    # binary. IDF's default app_check_size compares the Host .bin against every
    # app partition and warns that vibe_mode (1 MiB) is too small — noise.
    # Replace that check with an ota_0-only one (same helper IDF uses for TEE).
    function(__idf_build_setup_post_build_validation)
        partition_table_get_partition_info(factory_offset
            "--partition-type app --partition-subtype factory" "offset")
        partition_table_get_partition_info(test_offset
            "--partition-type app --partition-subtype test" "offset")
        if(CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK AND (factory_offset OR test_offset))
            fail_at_build_time(check_table_contents "\
            ERROR: Anti-rollback option is enabled. Partition table should \
            consist of two ota app without factory or test partitions.")
            add_dependencies(app check_table_contents)
        endif()

        if(CONFIG_APP_BUILD_TYPE_APP_2NDBOOT)
            idf_build_get_property(build_dir BUILD_DIR)
            idf_build_get_property(project_bin PROJECT_BIN)
            partition_table_add_check_size_target(app_check_size
                DEPENDS gen_project_binary
                BINARY_PATH "${build_dir}/${project_bin}"
                PARTITION_TYPE app
                PARTITION_SUBTYPE ota_0)
            add_dependencies(app app_check_size)
        endif()
    endfunction()
endfunction()

# CONFIG_* and BUILD_COMPONENTS exist only after project().
function(minihub_after_project)
    # ESP32-S31 in IDF 6.2 enables Zcmp (cm.push/cm.pop) by default, unlike
    # chips defining SOC_CPU_ZCMP_WORKAROUND. With PSRAM XIP on, this caused
    # intermittent "Load address misaligned" (MCAUSE=4, MTVAL=0x1d, MEPC=RA in
    # QuickJS js_parse_logical_and_or) while parsing large L2 scripts.
    # GCC 16.1.0 has no -mno-zcmp; drop _zcmp from -march in the toolchain
    # response files (C/C++/ASM) instead.
    if(EXISTS "${CMAKE_BINARY_DIR}/toolchain/cflags")
        file(STRINGS "${CMAKE_BINARY_DIR}/toolchain/cflags" _minihub_toolchain_flags)
        foreach(_flag IN LISTS _minihub_toolchain_flags)
            if(_flag MATCHES "^-march=.*_zcmp")
                string(REPLACE "_zcmp" "" _flag_no_zcmp "${_flag}")
                idf_toolchain_remove_flags(COMPILE_OPTIONS "${_flag}")
                idf_toolchain_add_flags(COMPILE_OPTIONS "${_flag_no_zcmp}")
            endif()
        endforeach()
    endif()

    if(NOT MINIHUB_IMPORT_STORE_MODULES_DISABLED AND CONFIG_MINIHUB_DYNAMIC_MODULES)
        include("${MINIHUB_IMPORT_ROOT}/cmake/minihub_module_so.cmake")
        minihub_register_module_sos()
    endif()
    if(CONFIG_MINIHUB_MATTER_ADAPTER)
        include("${MINIHUB_IMPORT_ROOT}/cmake/matter_no_rtti.cmake")
    endif()
    if(CONFIG_MINIHUB_MQTT_BROKER)
        # espressif/mosquitto 2.0.20~9 ships port/sysconf.c with a *strong*
        # sysconf() that returns 64 for _SC_OPEN_MAX; its mux_poll.c calls it.
        # IDF esp_libc defines sysconf() in the same object as pathconf(), which
        # libstdc++ <filesystem> (pulled in by the LCD's brookesia storage
        # service) references. Linking both gives "multiple definition of
        # sysconf". Keep both semantics by renaming only mosquitto's private
        # override: its own declaration, definition and calls all become
        # mosq_sysconf, while IDF's sysconf stays the single global symbol.
        # This touches no registry source and no product feature set.
        idf_build_get_property(_minihub_build_components BUILD_COMPONENTS)
        if("espressif__mosquitto" IN_LIST _minihub_build_components)
            idf_component_get_property(_mosq_lib espressif__mosquitto COMPONENT_LIB)
            if(_mosq_lib)
                get_target_property(_mosq_lib_type ${_mosq_lib} TYPE)
                if(NOT _mosq_lib_type STREQUAL "INTERFACE_LIBRARY")
                    target_compile_definitions(${_mosq_lib} PRIVATE "sysconf=mosq_sysconf")
                endif()
            endif()
        endif()
    endif()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL minihub_after_project)
