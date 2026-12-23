Plugin SDK — FreeRTOS
=====================

:link_to_translation:`en:[English]`

概述
----

``minihub_plugin_sdk/freertos.h`` 提供 FreeRTOS 任务、延时和互斥量接口，以及 libgcc
整数和软浮点辅助函数。SDK 的 ``configTICK_RATE_HZ`` 固定为 100，即每个时钟节拍为
10 ms。使用 ``pdMS_TO_TICKS()`` 时，确认 Host 的节拍频率与 SDK 一致。

.. include-build-file:: inc/freertos.inc

另见：:doc:`/plugins_and_api/api_reference/elf_host_export_sdk`。
