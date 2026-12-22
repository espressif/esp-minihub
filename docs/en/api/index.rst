API Reference
=============

:link_to_translation:`zh_CN:[中文]`

* :doc:`host_c_api` — Manage points, implement adapters, and configure networking in Host firmware.
* :doc:`rest_api` — Operate the Hub over HTTP via :ref:`rest-host` or :ref:`rest-store`.
  For the deployment server, see :ref:`rest-deploy-index`. On failure, see :ref:`rest-http-errors`.
* :doc:`mcp` — Operate the Hub through on-device MCP tools. Allowed operations: :ref:`mcp-allowlist`.
  On failure, see :ref:`mcp-tool-errors`.
* :doc:`js_host` — APIs passed to JavaScript plugins in ``setup(host)``.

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
   :caption: Store plugin API

   js_host

.. only:: not hide_l3

   .. toctree::
      :maxdepth: 2
      :caption: Native ELF module API

      module_abi
      plugin_host
      plugin_sdk_minihub
      plugin_sdk_esp_idf
      plugin_sdk_cjson
      plugin_sdk_mbedtls
      plugin_sdk_psa
      plugin_sdk_lwip
      plugin_sdk_freertos
