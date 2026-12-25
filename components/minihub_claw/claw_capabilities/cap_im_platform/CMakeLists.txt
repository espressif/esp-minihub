# Included by ../../CMakeLists.txt. Not a standalone IDF component.
list(APPEND MINIHUB_CLAW_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/src/cap_im_attachment.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/cap_im_platform.c"
)
if(CONFIG_APP_CLAW_CAP_IM_FEISHU)
    list(APPEND MINIHUB_CLAW_SRCS "${CMAKE_CURRENT_LIST_DIR}/src/cap_im_feishu.c")
endif()
if(CONFIG_APP_CLAW_CAP_IM_QQ)
    list(APPEND MINIHUB_CLAW_SRCS "${CMAKE_CURRENT_LIST_DIR}/src/cap_im_qq.c")
endif()
if(CONFIG_APP_CLAW_CAP_IM_TG)
    list(APPEND MINIHUB_CLAW_SRCS "${CMAKE_CURRENT_LIST_DIR}/src/cap_im_tg.c")
endif()
if(CONFIG_APP_CLAW_CAP_IM_WECHAT)
    list(APPEND MINIHUB_CLAW_SRCS "${CMAKE_CURRENT_LIST_DIR}/src/cap_im_wechat.c")
endif()
list(APPEND MINIHUB_CLAW_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/include"
)
