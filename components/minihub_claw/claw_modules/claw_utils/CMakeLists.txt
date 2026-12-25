# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_utils_file.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_utils_string.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_utils_time.c"
)
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
