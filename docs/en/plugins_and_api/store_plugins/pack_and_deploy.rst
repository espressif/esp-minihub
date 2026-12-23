Pack and deploy
===============

:link_to_translation:`zh_CN:[中文]`

``pack_store_module.py`` packs JSON configuration packs (L1) and JS plugins (L2) to a deploy directory on the dev machine.
After starting a local store server, the Hub can install or upgrade plugins over the LAN.

Prerequisites
-------------

* Dev machine: packing needs no firmware build. Plugin directories and ``MINIHUB_PLUGIN_DIRS`` are in :doc:`/plugins_and_api/store_plugins/plugin_overview`.
* Hub: installing ``.mhub`` from the store needs ``CONFIG_MINIHUB_STORE`` and ``CONFIG_MINIHUB_DYNAMIC_MODULES``.
  Running JS plugins also needs ``CONFIG_MINIHUB_JS_PLUGINS``.

.. only:: not hide_l3

   Native and hybrid plugins are not part of this pack flow; see :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

Pack commands
-------------

From the MiniHub repository root, run one of the following with ``ID`` replaced by the plugin ID:

.. code-block:: bash

   # Pack one L1 / L2 plugin by ID, or all L1 / L2 plugins found
   python3 tools/pack_store_module.py pack ID
   python3 tools/pack_store_module.py pack all

``pack`` writes both ``.mhub`` and ``catalog.json``; no separate catalog sync is required.
A successful ``build`` via ``tools/build_firmware.py`` also bulk-packs by default. Set
``MINIHUB_SKIP_MHUB=1`` to skip post-build packing.

Deploy directory and local server
---------------------------------

The deploy root ``DEPLOY`` defaults to ``~/workspace/minihub_store`` and can be set with
``MINIHUB_PLUGINS_DEPLOY_DIR`` or the ``--deploy`` CLI flag. The CLI flag wins.
Both plugin kinds live under ``Common`` even when ``targets`` limits chips:

.. code-block:: text

   DEPLOY/Stores/Common/ID/catalog.json
   DEPLOY/Stores/Common/ID/ID.mhub

Start the store server from the repository root and keep it running. The server and pack commands must share the same deploy root:

.. code-block:: bash

   python3 tools/store_server.py --port 8080

On ``GET /api/catalog``, the service aggregates each plugin ``catalog.json``; it does not rely on a static top-level index.
To rebuild directory entries from existing packages, run ``python3 tools/sync_store_catalog.py`` from the repository root.

.. only:: not hide_l3

   Keep manually published native and hybrid plugins on a separate deploy root. The sync script deletes directories for those kinds when scanning existing packages.

Install on a running Hub
------------------------

1. Open the Hub Web console and go to **MiniHub Store**.
2. Set the custom store URL to the dev machine LAN address, for example ``http://192.168.1.20:8080``.
   Do not use ``0.0.0.0`` or append ``/api/catalog``.
3. Save and refresh the catalog, then choose a plugin to install. When both stores list the same ID, the Hub prefers the custom store entry.

If the catalog is empty, check ``status`` and ``reason`` from the server. ``no_plugin_for_version`` means no applicable entry.
Check the deploy directory, ``targets``, and ``requires`` first; for ``abi_version_unknown`` or ``abi_mismatch``,
align ABI version and symbol tables between the server source and Hub firmware.

Verify installation
-------------------

Confirm the plugin is installed in **MiniHub Store**. After success the Hub reloads asynchronously by default; the install response does not mean plugin init finished.

* **JSON configuration pack:** Check merged configuration on the target adapter; see :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`. The pack does not create cards by itself.
* **JS plugin:** Check serial ``JS module 'ID' setup ok``. If the plugin registers devices, verify cards and state in **Overview**.

.. _plugin-store-rest-session:

Optional: REST session
~~~~~~~~~~~~~~~~~~~~~~

Web login is on by default. If you have not set an ``admin`` password, set it in the Web UI first. In a terminal that is not running the store server,
replace the sample IP with the Hub LAN IP and enter the password when prompted:

.. code-block:: bash

   HUB_URL='http://192.168.1.50'
   HUB_COOKIE="$(mktemp)"
   python3 -c 'import getpass, json; print(json.dumps({"username": "admin", "password": getpass.getpass("Hub Web password: ")}))' |
     curl -fsS -c "$HUB_COOKIE" -X POST "$HUB_URL/api/auth/login" \
       -H 'Content-Type: application/json' --data-binary @-

Reuse the session in the same terminal:

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/modules"
   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/packs"
   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/config/adapters"

Upgrade / uninstall
-------------------

Before releasing a new version, bump ``module.json`` version and repack. Refresh the catalog in **MiniHub Store**,
then choose upgrade or uninstall. Full reload clears timers and poll callbacks for all JS plugins, then calls ``setup`` on plugins that meet load conditions.

For REST-driven upgrade, send ``POST /api/store/refresh``, poll ``GET /api/store/refresh`` until ``result`` is ``ok``,
then submit requests using ``type`` and ``id`` from the catalog. The commands below upgrade and uninstall ``my_js`` from :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`; use one:

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/store/upgrade" \
     -H 'Content-Type: application/json' \
     -d '{"type":"module","id":"my_js"}'

   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/store/uninstall" \
     -H 'Content-Type: application/json' \
     -d '{"type":"module","id":"my_js"}'

You may pass ``"reload": false`` on install, upgrade, or uninstall to skip automatic reload; see :ref:`rest-store`.
When finished with the examples, run ``rm -- "$HUB_COOKIE"`` to delete the cookie file.

``catalog.json`` entries
------------------------

See :ref:`deploy-catalog-fields` for samples and full fields. When debugging install issues, check especially:

* ``type`` and ``runtime``: the local packer writes ``"type": "module"`` for both kinds.
  ``runtime`` ``pack`` is a configuration pack; ``js`` is a JS plugin.
* ``url``: download paths may differ between `MiniHub plugin platform <https://minihub.espressif.com/plugins/>`_ and a local server.
  Use the ``url`` from :ref:`deploy-catalog`; do not build a path from ID and version.
* ``size``: on install the Hub checks a positive ``size`` against the actual ``.mhub`` byte length;
  ``sha256`` in the catalog is not validated. ``binary_size`` is not the package size.
