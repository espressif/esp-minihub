模块 ABI（ELF 原生插件）
========================

:link_to_translation:`en:[English]`

概述
----

Host 根据 ``module.json`` 加载带 MHMD 头的 ELF 模块（``.so``）。模块须导出
``minihub_module_entry``。Host 调用入口时传入 ``minihub_module_host_api_t`` 虚表和适配器配置。
入口通过 ``out_adapter`` 返回适配器虚表指针，成功时返回 ``ESP_OK``。
适配器虚表在模块卸载前必须保持有效。

原生模块不通过公共商店分发。构建与加载见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`，
模块 RPC 见 :ref:`rest-module-rpc`。JavaScript 插件使用 :doc:`/plugins_and_api/api_reference/js_plugin_host_api`。

兼容性要求：

* **目标芯片：** 使用与 Host 相同的 ESP-IDF 编译目标，如 ``esp32s31``。
* **清单 ABI：** ``module.json`` 中的 ``abi_version`` 须等于 Host 模块 ABI；
  省略时清单字段采用 Host 值。
* **Core API 区间：** Host Core API 版本须位于 ``core_api_min`` 到 ``core_api_max``
  之间，含两个端点。下界默认取 Host 值；上界默认 0，表示不设上界。
* **二进制 ABI：** MHMD 头的 ABI 必须精确匹配 ``MINIHUB_MODULE_ABI_VERSION``。
  省略清单字段不能跳过这项独立检查，也不能让不兼容的二进制加载。
* **符号解析：** 所有未定义符号都必须在 :ref:`l3-host-export-allowlist` 中。
* **虚表布局：** 仅在 ``minihub_module_host_api_t`` 尾部追加字段。访问新增字段前，
  检查 ``host->struct_size`` 是否覆盖该字段，并确认函数指针非空。
  更改已有槽位的顺序或签名等不兼容变更需要提高 ABI 版本号。

API 参考
--------

.. include-build-file:: inc/minihub_module_abi.inc

.. _l3-host-export-allowlist:

符号白名单
----------

原生模块不得链接 Host 应用或硬编码函数地址。Host 通过 ``esp_elf_register_symbol``
注册导出符号，在加载时解析模块引用。白名单按完整符号名匹配，不按前缀匹配。
函数声明见 :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`，不要在模块中自行声明。

* **Core 服务**：通过虚表的 ``point_unregister`` 和 ``command_register_adapter`` 调用
  对应服务。Host 根据入口返回的 ``out_adapter`` 注册适配器，虚表没有 ``adapter_register`` 槽位。
* **日志和任务**：使用 SDK 提供的 ``ESP_LOGI`` 等日志宏和 ``xSemaphoreTake`` 等信号量宏。
  宏名本身不必是导出符号。创建任务使用 ``xTaskCreatePinnedToCore``。
* **文件操作**：使用 ``fopen``、``fread``、``fwrite`` 等已导出函数。
  ``open``、``read``、``write`` 和 ``printf`` 不在白名单内。
* **射频与网络**：可使用 BLE GATT 客户端，不导出 Wi-Fi、Zigbee、BLE Mesh、Matter、
  OpenThread 的射频控制接口或 ``httpd`` URI 注册接口。

若要从已构建的模块生成 C 文件供检查，又不修改 SDK 白名单快照，在仓库根目录执行
（按需替换输入目录）：

.. code-block:: bash

   python3 tools/gen_host_export_symbols.py --modules-dir build/modules \
     --out /tmp/minihub_host_elf_symbols.c --skip-allowlist

链接选项：``cmake/minihub_module_so.cmake``。

以下为 ``docs/module_sdk/host_export_allowlist.json`` 中的符号快照。
运行时可用的符号取决于目标固件实际注册的导出表。

.. literalinclude:: ../../../module_sdk/host_export_allowlist.json
   :language: JSON
