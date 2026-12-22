JS plugin Host API
==================

:link_to_translation:`zh_CN:[中文]`

JavaScript plugins access the Hub through the ``host`` object. For manifests and
runtime, see :doc:`../plugins/develop_js`; for install and remote calls, see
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
For point registration and command handling, see :doc:`../plugins/first_plugin`.

APIs by topic
-------------

.. toctree::
   :maxdepth: 1

   Core: points, commands, events, timers, HTTP, config, and RPC <js_host_core>
   Network and crypto: host.net, host.crypto <js_host_net>
   BLE advertisement scan: host.ble <js_host_ble>
   mDNS service discovery: host.mdns <js_host_mdns>
   MQTT publish and subscribe: host.mqtt <js_host_mqtt>
