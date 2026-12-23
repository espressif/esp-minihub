Plugin SDK — ESP-IDF
====================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

``minihub_plugin_sdk/esp_idf.h`` covers errors, logging, HTTP client, NVS, heap queries,
timers, random numbers, and certificate bundle. Native ELF modules may reference only symbols
in :ref:`l3-host-export-allowlist`. Behavior follows the ESP-IDF version linked into Host.

.. include-build-file:: inc/esp_idf.inc

See also: :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`.
