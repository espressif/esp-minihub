Plugin SDK — lwIP
=================

:link_to_translation:`en:[English]`

概述
----

``minihub_plugin_sdk/lwip.h`` 声明套接字创建、选项设置、数据报收发和地址转换接口。
工具链提供 ``sys/socket.h`` 时，SDK 使用其中的地址类型；否则使用头文件内的
``socklen_t`` 和 ``struct sockaddr`` 定义。

.. include-build-file:: inc/lwip.inc

另见：:doc:`/plugins_and_api/api_reference/elf_host_export_sdk`。
