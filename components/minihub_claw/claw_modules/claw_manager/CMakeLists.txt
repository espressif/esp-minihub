# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_agent_mgr.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_session_mgr.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_session_catalog.c"
)
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
