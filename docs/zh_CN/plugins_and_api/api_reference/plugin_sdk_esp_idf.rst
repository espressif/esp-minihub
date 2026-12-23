Plugin SDK — ESP-IDF
====================

:link_to_translation:`en:[English]`

概述
----

``minihub_plugin_sdk/esp_idf.h`` 提供错误码、日志、HTTP 客户端、NVS、堆查询、
定时器、随机数和证书包接口。原生 ELF 模块只能引用 :ref:`l3-host-export-allowlist`
中的符号。接口行为见 Host 所用版本的 ESP-IDF 编程指南。

.. include-build-file:: inc/esp_idf.inc

另见：:doc:`/plugins_and_api/api_reference/elf_host_export_sdk`。
