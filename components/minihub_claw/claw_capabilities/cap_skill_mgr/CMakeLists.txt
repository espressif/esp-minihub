# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/cap_skill_mgr.c"
)
if(CONFIG_APP_CLAW_ENABLE_CLI)
    list(APPEND MINIHUB_CLAW_SRCS
        "${CMAKE_CURRENT_LIST_DIR}/src/cmd_cap_skill.c"
    )
endif()
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
