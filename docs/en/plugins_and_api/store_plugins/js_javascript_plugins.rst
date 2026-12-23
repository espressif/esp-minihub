JS (JavaScript) plugins
=======================

:link_to_translation:`zh_CN:[中文]`

A JS plugin (L2) runs ``main.js`` on the Hub. The Host loads the script after the adapter starts and recreates the shared JS runtime on full reload.
The full simulated lamp walkthrough is in :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`.

Runtime
-------

With ``CONFIG_MINIHUB_DYNAMIC_MODULES`` enabled, ``CONFIG_MINIHUB_JS_PLUGINS`` is on by default.
The Host uses `espressif/quickjs-ng <https://components.espressif.com/components/espressif/quickjs-ng>`_
0.14.0 with ``async`` / ``await`` and optional chaining. Worker stack size and QuickJS C stack budget are in :doc:`/appendix/capacity_limits_and_defaults`.

Unlike a browser or Node.js, a plugin runs a single script: no ``import``, ``require``, or filesystem API.
Bundle dependencies into ``main.js``; keep the file under 1 MiB. Use ``host.log`` for logging and ``host.http`` for HTTP.
``host.config`` reads and writes the full adapter configuration, not private plugin storage.

Timers, polling, commands, and event callbacks for all plugins run on one JS worker thread.
``setTimeout`` and ``host.adapter.poll`` only schedule work; they do not move long operations to another thread.
Prefer ``host.http.requestAsync`` for HTTP; see :doc:`/plugins_and_api/api_reference/js_plugin_core_host_api`.

Directory layout
----------------

.. code-block:: text

   examples/plugins/ID/
     module.json
     main.js              # defines setup(host)
     meta.json            # optional: ui and capabilities
     web/                 # optional static assets

``module.json`` example
-----------------------

.. code-block:: JSON

   {
     "id": "demo_js",
     "name": "Demo JS module",
     "version": "0.1.0",
     "enabled": true,
     "type": "module",
     "runtime": "js",
     "adapter": "demo_js",
     "targets": ["any"],
     "requires": []
   }

Use lowercase ``js`` for ``runtime``. ``adapter`` names the configuration key in ``adapters.json``;
use a distinct non-empty name. For the built-in MQTT Broker, add ``MQTT_Broker`` to ``requires``.
For BLE advertisement scanning only, use ``BLE``. Capability names and filtering are in :doc:`/plugins_and_api/store_plugins/plugin_overview`.

``main.js`` conventions
-----------------------

In ``setup(host)``, register points, command handlers, and event subscriptions. This example registers a read-only point:

.. code-block:: javascript

   function setup(host) {
     host.point.register({
       point_id: "demo_js.door",
       adapter: "demo_js",
       type: "sensor_contact",
       online: true,
       value: "closed",
       params: { contact: { value: false, access: "R" } }
     });
   }

* **Create points:** One point per device; ``point_id`` is unique on the Hub.
  ``type`` uses ``device_id`` from :doc:`/how_the_hub_works/device_types_and_widgets`. The default ``sensor`` is not in the built-in catalog;
  the point still works for rules and REST, but the console uses fallback styling only.
* **Handle commands:** Use the same adapter name as the point in ``host.command.on``.
  Submit the full parameter set with ``host.point.mergeParams``; see :src:`examples/plugins/color_bulb_js`.
* **Extend existing points:** Keep the Host ``point_id`` and use ``host.point.mergeProps`` to write
  ``manufacturer``, ``category``, ``ota``, or ``owner`` at the top level of ``props``.
  Do not register the point again or you overwrite the original adapter and parameters.

To expose plugin-specific actions, register with ``host.module.registerRpc`` before ``setup`` returns synchronously.
Signatures and return values are in :doc:`/plugins_and_api/api_reference/js_plugin_host_api`.

``adapters.json`` integration
------------------------------

First install from the store creates or enables the configuration entry named by ``adapter`` in the catalog entry. Upgrades keep existing configuration.
Products may pre-seed this configuration; ``devices`` may be empty:

.. code-block:: JSON

   {
     "adapters": {
       "demo_js": { "enabled": true, "devices": [] }
     }
   }

Pack and verify
---------------

.. code-block:: bash

   python3 tools/pack_store_module.py pack demo_js

Install ``demo_js`` per :doc:`/plugins_and_api/store_plugins/pack_and_deploy`. Confirm serial output ``JS module 'demo_js' setup ok``
and inspect ``demo_js.door`` in **Overview**. ``loaded: true`` on ``GET /api/modules`` only means the loader found the script,
not that ``setup`` succeeded.

Troubleshooting
---------------

* **Installed but not running:** Check JS build options, plugin enable state, ``requires``, and ``main.js``.
  ``no setup(host) function`` means the entry function is missing. The script is function-wrapped; line numbers in exception logs are one higher than in source.
* **Setup OK but no card:** Check that the point is registered, the adapter is enabled, and ``type`` and
  ``props.params`` match the type catalog.
* **Several JS plugins stop responding:** Look for long-running callbacks. While a callback does not return, reload may block too.
  If the console still responds, disable the faulty plugin and restart; otherwise disable or remove the plugin through the device maintenance channel.

.. only:: not hide_l3

   ELF RPC: :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.
