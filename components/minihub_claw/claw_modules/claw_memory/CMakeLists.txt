# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_cap.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_extract.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_lightweight.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_profile.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_session.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_storage.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_memory_utils.c"
)
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
