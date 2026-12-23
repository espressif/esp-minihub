简介
====

:link_to_translation:`en:[English]`

MiniHub 是运行在 ESP32-S31 上的多协议物联网中枢。开发者可通过 Web 控制台管理设备，
用 :doc:`/local_automation/rules_engine` 和 :doc:`/local_automation/scenes` 实现本地自动化。互联网中断时，只要局域网和设备链路正常，
仍可控制本地设备；依赖云服务的操作需要恢复外网连接。

通用产品 ``minihub`` 支持以太网和 Wi-Fi，默认启用 :doc:`MQTT Broker </device_connectivity/mqtt>`。
如需使用 Modbus，须在构建时启用 ``CONFIG_MINIHUB_MODBUS``，再在控制台启用该适配器。

设备如何接入
------------

MiniHub 的 Host 固件由共享核心（Core）和内置适配器等组件组成。适配器与设备通信，
Core 为每个逻辑设备维护一个 :ref:`点位 <point>`，并将控制命令交给相应的适配器。
例如，一盏灯的开关和亮度是同一个点位的两个参数，不是两个设备。

控制台根据 :doc:`设备类型目录 </how_the_hub_works/device_types_and_widgets>` 和点位实际提供的参数显示控件。
控制台与外部应用共用 :doc:`/plugins_and_api/api_reference/rest_api` 和 WebSocket 事件流。设备端
:doc:`MCP 服务 </plugins_and_api/api_reference/mcp_api>` 还可将这些操作提供给 AI 助手。

如何选择扩展方式
----------------

* **扩展已有适配器或接入云服务**：安装 :doc:`商店插件 </plugins_and_api/store_plugins/plugin_overview>`。
  JSON 配置包向已有适配器注入配置，JavaScript 模块可调用 :doc:`/plugins_and_api/api_reference/js_plugin_host_api`。
  所需能力已编入固件时，安装插件无需重新编译 Host。
* **更换开发板、调整分区或添加协议栈**：修改 :doc:`产品配置 </products_and_field/host_products/index>` 并重新构建。
  Zigbee、BLE Mesh、Matter 和 Thread 可按需编入固件，通用产品的出厂配置默认关闭这些适配器。
  同时使用多个协议栈时，还需核对 :doc:`片上射频和外接协处理器的使用限制 </device_connectivity/radios_and_access_overview>`。

.. only:: not hide_l3

   原生模块通过 :doc:`模块 ABI </plugins_and_api/api_reference/module_abi_elf_native_plugins>` 调用 Host 接口，不作为商店包发布。

首次使用请按 :doc:`/quick_start/getting_started` 编译、烧录并获取 Hub 地址，再打开 :doc:`/quick_start/web_console`。
参考产品使用明文 HTTP，请在可信局域网内完成初始化，见 :doc:`/products_and_field/security_model`。
