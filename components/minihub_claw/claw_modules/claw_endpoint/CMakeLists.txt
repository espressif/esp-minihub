# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_endpoint.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_endpoint_static.c"
)
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
list(APPEND MINIHUB_CLAW_PRIV_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/src"
)
