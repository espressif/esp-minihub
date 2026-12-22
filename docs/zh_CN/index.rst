MiniHub 编程指南
================

:link_to_translation:`en:[English]`

.. image:: ../_static/hero/hero.zh_CN.svg
   :align: center
   :alt: MiniHub —— 把多种协议设备聚成一台 Hub 的 Host 固件

MiniHub 将不同协议的设备接入同一台 Hub。你可以通过 Web 控制台管理设备，
用规则和场景实现本地自动化，也可以通过 REST API、WebSocket 或 MCP 接入其他应用。

首次使用，请先阅读 :doc:`introduction`，按 :doc:`getting_started` 编译并烧录固件，
再打开 :doc:`web_console` 完成配网和设备验证。

按任务查阅
----------

* **接入设备**：先确认 :doc:`网络连接 <networking>` 和 :doc:`射频组合 <radios>`，
  再按设备协议配网。使用 MQTT 的设备见 :doc:`mqtt`。
* **理解设备状态**：从 :doc:`data_model` 了解点位，再看 :doc:`data_flow` 和 :doc:`device_widgets`。
* **配置自动化**：满足条件时执行 :doc:`规则 <rules>`，按需调用 :doc:`场景 <scenes>`。
* **开发插件或外部应用**：从 :doc:`plugins/first_plugin` 开始，或按调用方式查阅 :doc:`api/index`。
* **定制和交付产品**：选择 :doc:`参考产品 <application/index>`，再查阅
  :doc:`host_customization`、:doc:`production` 和 :doc:`ota`。
* **排查问题**：按症状查阅 :doc:`troubleshooting`，或核对 :doc:`limits` 和 :doc:`on_device_storage`。

上游文档：`ESP-IDF 编程指南 <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/index.html>`_、
`ESP-Matter 编程指南 <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/index.html>`_。

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 快速上手

   introduction
   getting_started
   web_console

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Hub 如何工作

   architecture
   data_model
   data_flow
   device_widgets
   on_device_storage

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 设备接入

   radios
   zigbee
   ble_mesh
   thread
   matter
   mqtt

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 网络与远程访问

   networking
   rainmaker
   tailscale

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 本地自动化

   time
   rules
   scenes

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 插件与 API

   plugins/index
   vibe_coding
   api/index

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: 产品与现场

   application/index
   host_customization
   kconfig
   tools
   security
   production
   ota
   versions
   releases/index

.. toctree::
   :hidden:
   :maxdepth: 1
   :caption: 附录

   glossary
   source_tree
   devices_catalog
   parameters_catalog
   limits
   faq
   troubleshooting
   contributing
