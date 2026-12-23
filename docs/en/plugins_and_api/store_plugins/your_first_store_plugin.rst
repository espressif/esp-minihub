Your first Store plugin
=======================

:link_to_translation:`zh_CN:[中文]`

Create a JS plugin ``my_js`` that simulates a lamp on the Hub. After install you can turn it on and off in the Web console,
and upgrade the plugin from a local store without reflashing firmware.

Before you start
----------------

Confirm the Host has the store enabled, ``CONFIG_MINIHUB_DYNAMIC_MODULES`` and ``CONFIG_MINIHUB_JS_PLUGINS``,
and that the Hub can reach port 8080 on your dev machine. Run all commands from the MiniHub repository root.

1. Generate the scaffold
------------------------

.. code-block:: bash

   python3 tools/new_store_module.py --tier l2 --id my_js
   # -> examples/plugins/my_js/{module.json,main.js,meta.json}

The scaffold sets ``"runtime": "js"`` and ``"adapter": "my_js"`` in ``module.json``.
The simulated lamp needs no radio or MQTT; keep ``"requires": []``. You do not need to change ``meta.json`` for this walkthrough.

2. Implement the logic
----------------------

Replace ``examples/plugins/my_js/main.js`` with:

.. code-block:: javascript

   function setup(host) {
     const id = "my_js.lamp";
     const params = { power: { value: false, access: "RW" } };
     host.point.register({
       point_id: id, type: "light", adapter: "my_js",
       online: true, value: "off", params
     });
     host.command.on("my_js", function ({ point_id, cmd, params: args }) {
       if (point_id !== id) return false;
       if (cmd === "turn_on" || cmd === "turn_off") {
         params.power.value = cmd === "turn_on";
       } else if (cmd === "toggle" && args?.parameter === "power" &&
                  typeof args.value === "boolean") {
         params.power.value = args.value;
       } else {
         return false;
       }
       host.point.mergeParams(id, params, params.power.value ? "on" : "off");
       return true;
     });
     host.log.info("my_js ready");
   }

The Host calls ``setup(host)`` to register the point and routes commands to the handler named like ``adapter``.
``turn_on`` and ``turn_off`` set power directly; device controls send ``toggle`` with the target boolean,
so you do not invert the current state. ``mergeParams`` updates the full parameter set and the point summary.

3. Pack and start the store server
----------------------------------

.. code-block:: bash

   python3 tools/pack_store_module.py pack my_js
   python3 tools/store_server.py --port 8080

By default the first command writes ``my_js.mhub`` and ``catalog.json`` under
``~/workspace/minihub_store/Stores/Common/my_js/``. Keep the second command running. To change the deploy directory, see :doc:`/plugins_and_api/store_plugins/pack_and_deploy`.

4. Install on the Hub
---------------------

Open the Hub Web console. In **MiniHub Store**, set the custom store URL to your dev machine LAN address and port 8080
(for example ``http://192.168.1.20:8080``), save, refresh the catalog, and install ``my_js``.

5. Confirm the plugin runs
--------------------------

Open **Overview** and use the standard lamp card to turn the light on and off. Serial logs should show ``my_js ready``.

Optional: establish a session per :ref:`plugin-store-rest-session`, then use REST to inspect the point and send commands:

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/points" | grep -F my_js.lamp
   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/command" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"my_js.lamp","cmd":"turn_on"}'

6. Update the plugin
--------------------

Change the log message to ``my_js v0.1.1 ready`` and bump the version in ``module.json`` to ``0.1.1``.
In another terminal rerun the pack command from step 3. In **MiniHub Store**, refresh the catalog and upgrade ``my_js``;
confirm the new log line on serial. After reload, the simulated lamp returns to the initial off state from ``setup``.
Automated upgrade and uninstall are in :doc:`/plugins_and_api/store_plugins/pack_and_deploy`.

When results differ
-------------------

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - Symptom
     - Check
   * - ``my_js`` missing from the store
     - Packing and the server must use the same deploy root; confirm ``my_js`` appears in the ``plugins`` array from ``GET /api/catalog``.
   * - Browser console logs ``type not in catalog``
     - Confirm ``type`` is defined in the type catalog (:doc:`/how_the_hub_works/device_types_and_widgets`)
   * - Lamp card does not control the device
     - Confirm the point is online and ``point.register`` and ``command.on`` use the same adapter name.

JS runtime and troubleshooting: :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`. To configure an existing adapter only, see :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`.
