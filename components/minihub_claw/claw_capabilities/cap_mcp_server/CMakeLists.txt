# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/cap_mcp_server.c"
)
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
