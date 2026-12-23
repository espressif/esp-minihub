JS plugin Host API
==================

:link_to_translation:`zh_CN:[中文]`

JavaScript plugins access the Hub through the ``host`` object. For manifests and
runtime, see :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`; for install and remote calls, see
:ref:`rest-store`.

Plugin entry ``setup(host)``
----------------------------

Each time the Hub loads or reloads an enabled plugin, it calls ``setup(host)`` in
``main.js`` once, passing a ``host`` object with the APIs below. If ``setup`` is
not defined, the Host logs a warning and skips initialization. The Host does not
await a Promise returned from ``setup``. Register RPC handlers before the first
``await``.

.. code-block:: javascript

   function setup(host) {
     host.log.info("Plugin loaded");
   }

Each ``main.js`` runs in its own function scope, but all plugins share one JS
context and worker thread. Avoid writing to ``globalThis`` and keep callbacks short.
For point registration and command handling, see :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`.

APIs by topic
-------------

.. toctree::
   :maxdepth: 1

   Core: points, commands, events, timers, HTTP, config, and RPC </plugins_and_api/api_reference/js_plugin_core_host_api>
   Network and crypto: host.net, host.crypto </plugins_and_api/api_reference/js_plugin_network_and_crypto_api>
   BLE advertisement scan: host.ble </plugins_and_api/api_reference/js_plugin_ble_host_api>
   mDNS service discovery: host.mdns </plugins_and_api/api_reference/js_plugin_mdns_host_api>
   MQTT publish and subscribe: host.mqtt </plugins_and_api/api_reference/js_plugin_mqtt_host_api>
