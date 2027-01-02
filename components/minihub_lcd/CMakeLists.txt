# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0

if(CONFIG_MINIHUB_LCD_UI)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    # Brookesia/LVGL come from application/minihub_lcd main idf_component.yml
    # (not this shared component's yml — that stays empty so ordinary minihub
    # never downloads lvgl). The espressif/brookesia_gui_lvgl local override
    # lives in the shared components/ tree, so lvgl__lvgl in managed_components
    # is the check that the LCD product actually pulled the stack.
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/managed_components/lvgl__lvgl")
        message(FATAL_ERROR
            "MINIHUB_LCD_UI is enabled but lvgl is not in managed_components.\n"
            "  Build product application/minihub_lcd (its main idf_component.yml pulls Brookesia/LVGL).\n"
            "  Ordinary application/minihub must leave CONFIG_MINIHUB_LCD_UI unset.")
    endif()
    idf_component_register(
        SRCS "minihub_lcd.c" "minihub_lcd_param_style.c" "minihub_lcd_app.cpp"
             "minihub_lcd_module_auth.cpp" "minihub_lcd_i18n.cpp" "minihub_lcd_favorites.cpp"
             "minihub_lcd_ui_contract.cpp"
        INCLUDE_DIRS "include" "."
        REQUIRES minihub_core minihub_pack minihub_module minihub_web minihub_hub
        PRIV_REQUIRES espressif__esp_lvgl_adapter minihub_net
                 espressif__brookesia_lib_utils espressif__brookesia_hal_adaptor espressif__brookesia_service_manager espressif__brookesia_service_helper espressif__brookesia_service_display espressif__brookesia_gui_interface espressif__brookesia_gui_lvgl lvgl__lvgl
    )
    if(CONFIG_MINIHUB_LCD_FONT_PAGE_CACHE)
        # Use the same FreeType target as LVGL; only the shared CJK file is cached.
        idf_component_get_property(_lcd_ft_lib espressif__freetype COMPONENT_LIB)
        target_link_libraries(${COMPONENT_LIB} PRIVATE ${_lcd_ft_lib})
        target_sources(${COMPONENT_LIB} PRIVATE "lcd_font_stream.c")
        target_link_options(${COMPONENT_LIB} INTERFACE
            "-Wl,--wrap=FT_New_Face" "-Wl,-u,__wrap_FT_New_Face")
    endif()
    # DEFAULT style → factory shell/theme macros; PACK ∪ CONTRACT → union contract.
    set(_LCD_PACK_STYLES "")
    if(CONFIG_MINIHUB_LCD_UI_PACK_AURORA)
        list(APPEND _LCD_PACK_STYLES aurora)
    endif()
    if(CONFIG_MINIHUB_LCD_UI_PACK_COBALT)
        list(APPEND _LCD_PACK_STYLES cobalt)
    endif()
    if(CONFIG_MINIHUB_LCD_UI_PACK_HALO)
        list(APPEND _LCD_PACK_STYLES halo)
    endif()
    if(CONFIG_MINIHUB_LCD_UI_PACK_OBSIDIAN)
        list(APPEND _LCD_PACK_STYLES obsidian)
    endif()
    if(NOT _LCD_PACK_STYLES)
        message(FATAL_ERROR
            "MINIHUB_LCD_UI is on but no MINIHUB_LCD_UI_PACK_* style is selected.")
    endif()

    set(_LCD_STYLE_ID "cobalt")
    if(CONFIG_MINIHUB_LCD_UI_DEFAULT_AURORA)
        set(_LCD_STYLE_ID "aurora")
    elseif(CONFIG_MINIHUB_LCD_UI_DEFAULT_HALO)
        set(_LCD_STYLE_ID "halo")
    elseif(CONFIG_MINIHUB_LCD_UI_DEFAULT_OBSIDIAN)
        set(_LCD_STYLE_ID "obsidian")
    elseif(CONFIG_MINIHUB_LCD_UI_DEFAULT_COBALT)
        set(_LCD_STYLE_ID "cobalt")
    endif()
    list(FIND _LCD_PACK_STYLES "${_LCD_STYLE_ID}" _lcd_default_idx)
    if(_lcd_default_idx LESS 0)
        message(FATAL_ERROR
            "DEFAULT LCD style '${_LCD_STYLE_ID}' is not in PACK (${_LCD_PACK_STYLES}).")
    endif()

    # DEFAULT first so its paths win the compile-time #defines; other PACK /
    # CONTRACT styles only contribute keys the DEFAULT contract lacks.
    set(_LCD_UNION_STYLES ${_LCD_STYLE_ID})
    list(APPEND _LCD_UNION_STYLES ${_LCD_PACK_STYLES})
    if(CONFIG_MINIHUB_LCD_UI_CONTRACT_AURORA)
        list(APPEND _LCD_UNION_STYLES aurora)
    endif()
    if(CONFIG_MINIHUB_LCD_UI_CONTRACT_COBALT)
        list(APPEND _LCD_UNION_STYLES cobalt)
    endif()
    if(CONFIG_MINIHUB_LCD_UI_CONTRACT_HALO)
        list(APPEND _LCD_UNION_STYLES halo)
    endif()
    if(CONFIG_MINIHUB_LCD_UI_CONTRACT_OBSIDIAN)
        list(APPEND _LCD_UNION_STYLES obsidian)
    endif()
    list(REMOVE_DUPLICATES _LCD_UNION_STYLES)
    string(REPLACE ";" "," _LCD_UNION_STYLES_CSV "${_LCD_UNION_STYLES}")

    # Relative/variant style packs are expanded to absolute dp/sp by
    # tools/lcd_ui_style.py; depend on the whole style source tree + expander.
    set(_LCD_SHARED_DIR "${CMAKE_CURRENT_LIST_DIR}/ui_styles/_shared")
    file(GLOB_RECURSE _LCD_STYLE_SOURCES CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_LIST_DIR}/ui_styles/*")

    set(LCD_CONTRACT_GEN ${CMAKE_CURRENT_BINARY_DIR}/include/ui_contract.gen.h)
    add_custom_command(
        OUTPUT ${LCD_CONTRACT_GEN}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_lcd_ui_contract.py
                --styles ${_LCD_UNION_STYLES_CSV}
                --out ${LCD_CONTRACT_GEN}
        DEPENDS ${_LCD_STYLE_SOURCES}
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_lcd_ui_contract.py
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/lcd_ui_style.py
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/expand_lcd_ui_style.py
        COMMENT "Generating LCD UI union contract header (${_LCD_UNION_STYLES_CSV})"
    )
    add_custom_target(minihub_lcd_contract DEPENDS ${LCD_CONTRACT_GEN})
    add_dependencies(${COMPONENT_LIB} minihub_lcd_contract)
    # ui_styles/_shared/i18n/strings.json is the single source for both the
    # Brookesia language constants (checked in, verified by gen_lcd_i18n.py
    # --check) and the firmware-side lcd_tr() dictionary. All styles share it;
    # generate the header into the build dir so the checked-in tree stays clean.
    set(LCD_I18N_GEN ${CMAKE_CURRENT_BINARY_DIR}/include/lcd_strings.gen.h)
    add_custom_command(
        OUTPUT ${LCD_I18N_GEN}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_lcd_i18n.py
                --source ${_LCD_SHARED_DIR}/i18n/strings.json
                --constants ${_LCD_SHARED_DIR}/constants
                --header ${LCD_I18N_GEN}
        DEPENDS ${_LCD_SHARED_DIR}/i18n/strings.json
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_lcd_i18n.py
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/lcd_ui_style.py
        COMMENT "Generating LCD i18n strings header"
    )
    add_custom_target(minihub_lcd_i18n DEPENDS ${LCD_I18N_GEN})
    add_dependencies(${COMPONENT_LIB} minihub_lcd_i18n)
    # Shell geometry (left rail / bottom tabs / grid) comes from the selected
    # style's manifest so pin_shell_geometry() stays compile-time per image.
    set(LCD_SHELL_LAYOUT_GEN ${CMAKE_CURRENT_BINARY_DIR}/include/lcd_shell_layout.gen.h)
    add_custom_command(
        OUTPUT ${LCD_SHELL_LAYOUT_GEN}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_lcd_shell_layout.py
                --style ${_LCD_STYLE_ID}
                --panel-w ${CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_H_RES}
                --panel-h ${CONFIG_BROOKESIA_HAL_ADAPTOR_DISPLAY_LCD_PANEL_V_RES}
                --out ${LCD_SHELL_LAYOUT_GEN}
        DEPENDS ${_LCD_STYLE_SOURCES}
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/gen_lcd_shell_layout.py
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/lcd_ui_style.py
                ${CMAKE_CURRENT_LIST_DIR}/../../tools/expand_lcd_ui_style.py
        COMMENT "Generating LCD shell layout header"
    )
    add_custom_target(minihub_lcd_shell_layout DEPENDS ${LCD_SHELL_LAYOUT_GEN})
    add_dependencies(${COMPONENT_LIB} minihub_lcd_shell_layout)
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
    target_include_directories(${COMPONENT_LIB} PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/include"
        "${CMAKE_CURRENT_LIST_DIR}"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_pack/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_module/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_hub/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_adapter/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_web/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_device_widget/include"
        # minihub_ota is a main component whose public REQUIRES edge is dropped
        # by IDF's cycle resolution (ota -> net -> ... -> store -> lcd). We only
        # read minihub_ota_is_busy() from app.cpp, so an include path is enough;
        # do not add a component dependency edge back into the cycle.
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_ota/include"
        # Same cycle-resolution situation as minihub_ota: only an include path
        # for mask / device string constants used by the System OTA target UI.
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_vibe/include"
        # Same cycle-resolution situation as minihub_ota above: a REQUIRES edge
        # from minihub_lcd into these components is dropped by IDF, so only the
        # include path is added here. The symbols themselves are already in the
        # final link closure through minihub_web / minihub_store.
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_config/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_rules/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_scenes/include"
        # Agent status / shortcuts (symbols come from the final link closure).
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_agent/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_net/include"
        # minihub_store REQUIRES minihub_lcd, so a REQUIRES edge back from
        # minihub_lcd would be a cycle and gets dropped by IDF. Only the include
        # path is added; the store symbols are in the final link closure via
        # minihub_web -> minihub_store.
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_store/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_update/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_usb_msc/include"
        # Radio permit APIs: REQUIRES edges into zigbee/ble_mesh are dropped by
        # cycle resolution; symbols remain in the final link via adapters.
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_zigbee/include"
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_ble_mesh/include"
        # Matter status / commissioning window (bridge vs commissioner by Kconfig).
        "${CMAKE_CURRENT_LIST_DIR}/../minihub_matter/include"
    )
    # Brookesia/LVGL: PRIV_REQUIRES above is stripped by IDF cycle resolution
    # (same as pack/web/store). Main's idf_component.yml still pulls them into
    # the project for application/minihub_lcd; re-attach the component libs so
    # INTERFACE includes (and transitive ones like boost/json) reach this
    # compile. Ordinary minihub keeps an empty component yml so Component
    # Manager never downloads them there.
    foreach(_lcd_dep IN ITEMS
            espressif__brookesia_gui_interface
            espressif__brookesia_lib_utils
            espressif__brookesia_gui_lvgl
            espressif__brookesia_hal_adaptor
            espressif__brookesia_service_manager
            espressif__brookesia_service_helper
            espressif__brookesia_service_display
            espressif__esp_lvgl_adapter
            lvgl__lvgl)
        idf_component_get_property(_lcd_dep_lib ${_lcd_dep} COMPONENT_LIB)
        if(_lcd_dep_lib)
            target_link_libraries(${COMPONENT_LIB} PRIVATE ${_lcd_dep_lib})
        endif()
    endforeach()
else()
    idf_component_register(
        SRCS "minihub_lcd.c" "minihub_lcd_param_style.c"
        INCLUDE_DIRS "include"
        REQUIRES minihub_core
    )
endif()
