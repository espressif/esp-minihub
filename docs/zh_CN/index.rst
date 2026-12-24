MiniHub 编程指南
================

:link_to_translation:`en:[English]`

.. image:: ../_static/hero/hero.zh_CN.svg
   :align: center
   :alt: MiniHub —— 把多种协议设备聚成一台 Hub 的 Host 固件

MiniHub 将不同协议的设备接入同一台 Hub。你可以通过 Web 控制台管理设备，
用规则和场景实现本地自动化，也可以通过 REST API、WebSocket 或 MCP 接入其他应用。

首次使用，请先阅读 :doc:`/quick_start/introduction`，按 :doc:`/quick_start/getting_started` 编译并烧录固件，
再打开 :doc:`/quick_start/web_console` 完成配网和设备验证。

按任务查阅
----------

* **接入设备**：先确认 :doc:`网络连接 </networking_and_remote_access/networking_and_routing>` 和 :doc:`射频组合 </device_connectivity/radios_and_access_overview>`，
  再按设备协议配网。使用 MQTT 的设备见 :doc:`/device_connectivity/mqtt`。
* **理解设备状态**：从 :doc:`/how_the_hub_works/points_and_adapter_configuration` 了解点位，再看 :doc:`/how_the_hub_works/commands_and_state_updates` 和 :doc:`/how_the_hub_works/device_types_and_widgets`。
* **配置自动化**：满足条件时执行 :doc:`规则 </local_automation/rules_engine>`，按需调用 :doc:`场景 </local_automation/scenes>`。
* **开发插件或外部应用**：从 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin` 开始，或按调用方式查阅 :doc:`/plugins_and_api/api_reference/index`。
* **定制和交付产品**：选择 :doc:`参考产品 </products_and_field/host_products/index>`，再查阅
  :doc:`/products_and_field/host_customization`、:doc:`/products_and_field/deployment_and_production` 和 :doc:`/products_and_field/hub_firmware_upgrade`。
* **排查问题**：按症状查阅 :doc:`/appendix/troubleshooting`，或核对 :doc:`/appendix/capacity_limits_and_defaults` 和 :doc:`/how_the_hub_works/on_device_persistent_storage`。

上游文档：`ESP-IDF 编程指南 <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/index.html>`_、
`ESP-Matter 编程指南 <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/index.html>`_。

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 快速上手

   /quick_start/introduction
   /quick_start/getting_started
   /quick_start/web_console

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Hub 如何工作

   /how_the_hub_works/host_architecture_and_runtime
   /how_the_hub_works/points_and_adapter_configuration
   /how_the_hub_works/commands_and_state_updates
   /how_the_hub_works/device_types_and_widgets
   /how_the_hub_works/on_device_persistent_storage

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 设备接入

   /device_connectivity/radios_and_access_overview
   /device_connectivity/zigbee
   /device_connectivity/ble_mesh
   /device_connectivity/thread
   /device_connectivity/matter
   /device_connectivity/mqtt

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 网络与远程访问

   /networking_and_remote_access/networking_and_routing
   /networking_and_remote_access/rainmaker
   /networking_and_remote_access/tailscale

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 本地自动化

   /local_automation/system_time
   /local_automation/rules_engine
   /local_automation/scenes

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 插件与 API

   /plugins_and_api/store_plugins/index
   /plugins_and_api/developing_minihub_with_ai_assistants
   /plugins_and_api/api_reference/index

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 产品与现场

   /products_and_field/host_products/index
   /products_and_field/host_customization
   /products_and_field/kconfig_options
   /products_and_field/pc_tools
   /products_and_field/security_model
   /products_and_field/deployment_and_production
   /products_and_field/hub_firmware_upgrade
   /products_and_field/versions
   /products_and_field/release_notes/index

.. toctree::
   :hidden:
   :maxdepth: 1
   :caption: 附录

   /appendix/glossary
   /appendix/source_tree
   /appendix/built_in_device_types
   /appendix/built_in_parameters
   /appendix/weather_icons
   /appendix/capacity_limits_and_defaults
   /appendix/faqs
   /appendix/troubleshooting
   /appendix/contributing
