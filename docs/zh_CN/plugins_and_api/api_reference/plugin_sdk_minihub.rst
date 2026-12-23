Plugin SDK — MiniHub
====================

:link_to_translation:`en:[English]`

概述
----

原生 ELF 模块包含 ``minihub_plugin_sdk.h`` 后即可使用
``minihub_plugin_sdk/minihub.h`` 中的声明。调用 Core 服务时优先使用
:doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins` 中的 Host 虚表。直接引用的外部符号须在 :ref:`l3-host-export-allowlist` 中。

HTTP 工作任务
--------------

.. include-build-file:: inc/minihub_http_worker.inc

BLE GATT 客户端
---------------

以下接口用于 BLE GATT 客户端，不提供 BLE Mesh 射频控制。

.. include-build-file:: inc/minihub_ble_gatt.inc

相关
----

* 点位、命令和事件：:ref:`host-c-core`
* 适配器虚表和生命周期：:ref:`host-c-adapter`
* ``minihub_net_has_ip`` 和 ``minihub_net_dns_probe``：:ref:`host-c-net`
* 独立构建和 ABI 校验：:doc:`/plugins_and_api/api_reference/elf_host_export_sdk`
