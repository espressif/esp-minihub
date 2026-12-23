Plugin SDK — FreeRTOS
=====================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

``minihub_plugin_sdk/freertos.h`` provides FreeRTOS task, delay, and mutex APIs plus libgcc
integer and soft-float helpers. SDK ``configTICK_RATE_HZ`` is fixed at 100 (10 ms per tick).
When using ``pdMS_TO_TICKS()``, confirm Host tick rate matches the SDK.

.. include-build-file:: inc/freertos.inc

See also: :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`.
