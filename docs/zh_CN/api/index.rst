API 参考
========

:link_to_translation:`en:[English]`

* :doc:`host_c_api`：在 Host 固件中管理点位、实现适配器和配置网络。
* :doc:`rest_api`：通过 HTTP :ref:`操作 Hub <rest-host>` 或 :ref:`管理插件 <rest-store>`。
  实现部署服务器见 :ref:`rest-deploy-index`。请求失败时查阅 :ref:`rest-http-errors`。
* :doc:`mcp`：通过设备端 MCP 工具操作 Hub。网关支持的操作见 :ref:`mcp-allowlist`，
  调用失败时查阅 :ref:`mcp-tool-errors`。
* :doc:`js_host`：在 JavaScript 插件中使用 ``setup(host)`` 接收的接口。

.. toctree::
   :maxdepth: 2
   :hidden:
   :caption: Host API

   host_c_api
   rest_api
   mcp

.. toctree::
   :maxdepth: 2
   :hidden:
   :caption: 商店插件 API

   js_host

.. only:: not hide_l3

   .. toctree::
      :maxdepth: 2
      :caption: 原生 ELF 模块 API

      module_abi
      plugin_host
      plugin_sdk_minihub
      plugin_sdk_esp_idf
      plugin_sdk_cjson
      plugin_sdk_mbedtls
      plugin_sdk_psa
      plugin_sdk_lwip
      plugin_sdk_freertos
