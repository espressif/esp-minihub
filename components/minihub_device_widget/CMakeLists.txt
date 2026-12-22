# model/*.csv is the source of truth. The application's storage image stages
# the device and parameter source tables at /data/config/{devices,parameters}.csv;
# the runtime joins them into the flat registry on load. The generator is kept
# for the optional embedded fallback (CONFIG_MINIHUB_DW_EMBEDDED_CSV), host tests,
# and the ui_controls.json fixture.
idf_component_register(
    SRCS
        "src/minihub_device_widget.c"
        "src/minihub_device_widget_model.c"
    INCLUDE_DIRS
        "include"
    REQUIRES
        espressif__cjson
)

if(CMAKE_BUILD_EARLY_EXPANSION)
    return()
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(MINIHUB_DW_GEN_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_device_widget.py")
set(MINIHUB_DW_GEN_CSV "${CMAKE_CURRENT_BINARY_DIR}/devices.csv")
set(MINIHUB_DW_GEN_JSON "${CMAKE_CURRENT_BINARY_DIR}/ui_controls.json")
set(MINIHUB_DW_GEN_C "${CMAKE_CURRENT_BINARY_DIR}/minihub_device_widget_gen.c")
set(MINIHUB_DW_MODEL_CSV
    "${CMAKE_CURRENT_SOURCE_DIR}/model/devices.csv"
    "${CMAKE_CURRENT_SOURCE_DIR}/model/services.csv"
    "${CMAKE_CURRENT_SOURCE_DIR}/model/parameters.csv"
    "${CMAKE_CURRENT_SOURCE_DIR}/model/ui_elements.csv"
)

add_custom_command(
    OUTPUT "${MINIHUB_DW_GEN_CSV}" "${MINIHUB_DW_GEN_JSON}" "${MINIHUB_DW_GEN_C}"
    COMMAND ${Python3_EXECUTABLE} "${MINIHUB_DW_GEN_SCRIPT}"
            --out-dir "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ${MINIHUB_DW_MODEL_CSV} "${MINIHUB_DW_GEN_SCRIPT}"
    COMMENT "Generating minihub_device_widget runtime CSV from model/*.csv"
    VERBATIM
)

# The generator also writes the optional embedded C string. Keep it as a
# by-product of the same command (it always emits all three files) but only
# compile it in when the Kconfig fallback is enabled.
if(CONFIG_MINIHUB_DW_EMBEDDED_CSV)
    add_custom_target(minihub_device_widget_gen DEPENDS "${MINIHUB_DW_GEN_C}")
    target_sources(${COMPONENT_LIB} PRIVATE "${MINIHUB_DW_GEN_C}")
    add_dependencies(${COMPONENT_LIB} minihub_device_widget_gen)
else()
    add_custom_target(minihub_device_widget_gen DEPENDS "${MINIHUB_DW_GEN_CSV}" "${MINIHUB_DW_GEN_JSON}")
endif()

# Export the source-table paths so application CMake can stage them into the
# LittleFS storage image (the runtime joins them there).
set_property(GLOBAL PROPERTY MINIHUB_DW_SRC_DEVICES
    "${CMAKE_CURRENT_SOURCE_DIR}/model/devices.csv")
set_property(GLOBAL PROPERTY MINIHUB_DW_SRC_PARAMETERS
    "${CMAKE_CURRENT_SOURCE_DIR}/model/parameters.csv")
