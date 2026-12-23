API 参考
========

:link_to_translation:`en:[English]`

* :doc:`/plugins_and_api/api_reference/host_c_api`：在 Host 固件中管理点位、实现适配器和配置网络。
* :doc:`/plugins_and_api/api_reference/rest_api`：通过 HTTP :ref:`操作 Hub <rest-host>` 或 :ref:`管理插件 <rest-store>`。
  实现部署服务器见 :ref:`rest-deploy-index`。请求失败时查阅 :ref:`rest-http-errors`。
* :doc:`/plugins_and_api/api_reference/mcp_api`：通过设备端 MCP 工具操作 Hub。网关支持的操作见 :ref:`mcp-allowlist`，
  调用失败时查阅 :ref:`mcp-tool-errors`。
* :doc:`/plugins_and_api/api_reference/js_plugin_host_api`：在 JavaScript 插件中使用 ``setup(host)`` 接收的接口。

.. toctree::
   :maxdepth: 2
   :hidden:
   :caption: Host API

   /plugins_and_api/api_reference/host_c_api
   /plugins_and_api/api_reference/rest_api
   /plugins_and_api/api_reference/mcp_api

.. toctree::
   :maxdepth: 2
   :hidden:
   :caption: 商店插件 API

   /plugins_and_api/api_reference/js_plugin_host_api

.. only:: not hide_l3

   .. toctree::
      :maxdepth: 2
      :caption: 原生 ELF 模块 API

      /plugins_and_api/api_reference/module_abi_elf_native_plugins
      /plugins_and_api/api_reference/elf_host_export_sdk
      /plugins_and_api/api_reference/plugin_sdk_minihub
      /plugins_and_api/api_reference/plugin_sdk_esp_idf
      /plugins_and_api/api_reference/plugin_sdk_cjson
      /plugins_and_api/api_reference/plugin_sdk_mbed_tls
      /plugins_and_api/api_reference/plugin_sdk_psa_crypto
      /plugins_and_api/api_reference/plugin_sdk_lwip
      /plugins_and_api/api_reference/plugin_sdk_freertos
