# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_version.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_paths.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_agent_loop.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_context.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_control.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_events.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_messages.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_context_persist.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_utils.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_task.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/claw_core_llm.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/claw_llm_runtime.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/claw_llm_http_transport.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/backends/claw_llm_backend_anthropic.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/backends/claw_llm_backend_openai_compatible.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/backends/claw_llm_backend_openai_responses.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/backends/claw_llm_backend_custom.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/llm/media/claw_media_pipeline.c"
)
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
list(APPEND MINIHUB_CLAW_PRIV_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/src"
)
