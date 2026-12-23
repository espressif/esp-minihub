API Reference
=============

:link_to_translation:`zh_CN:[中文]`

* :doc:`/plugins_and_api/api_reference/host_c_api` — Manage points, implement adapters, and configure networking in Host firmware.
* :doc:`/plugins_and_api/api_reference/rest_api` — Operate the Hub over HTTP via :ref:`rest-host` or :ref:`rest-store`.
  For the deployment server, see :ref:`rest-deploy-index`. On failure, see :ref:`rest-http-errors`.
* :doc:`/plugins_and_api/api_reference/mcp_api` — Operate the Hub through on-device MCP tools. Allowed operations: :ref:`mcp-allowlist`.
  On failure, see :ref:`mcp-tool-errors`.
* :doc:`/plugins_and_api/api_reference/js_plugin_host_api` — APIs passed to JavaScript plugins in ``setup(host)``.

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
   :caption: Store plugin API

   /plugins_and_api/api_reference/js_plugin_host_api

.. only:: not hide_l3

   .. toctree::
      :maxdepth: 2
      :caption: Native ELF module API

      /plugins_and_api/api_reference/module_abi_elf_native_plugins
      /plugins_and_api/api_reference/elf_host_export_sdk
      /plugins_and_api/api_reference/plugin_sdk_minihub
      /plugins_and_api/api_reference/plugin_sdk_esp_idf
      /plugins_and_api/api_reference/plugin_sdk_cjson
      /plugins_and_api/api_reference/plugin_sdk_mbed_tls
      /plugins_and_api/api_reference/plugin_sdk_psa_crypto
      /plugins_and_api/api_reference/plugin_sdk_lwip
      /plugins_and_api/api_reference/plugin_sdk_freertos
