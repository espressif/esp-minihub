Plugin overview
===============

:link_to_translation:`zh_CN:[中文]`

Host firmware provides Core, radio stacks, and built-in adapters. Store plugins ship as
``.mhub`` packages to configure or extend existing behavior without replacing firmware.
L1 and L2 are plugin packaging tiers, not Host software layers.

Do not put vendor cloud credentials in plugin packages or generic factory configuration.
When credentials are needed, configure them separately after installation.

Plugin forms
------------

.. list-table::
   :header-rows: 1
   :widths: 14 38 30 18

   * - Form
     - Use for
     - Constraints
     - Details
   * - JSON (L1)
     - Default parameters for an existing adapter, such as BLE Mesh model bindings, UUID filters, or Modbus register maps.
     - Merges configuration only; runs no code and does not replace radio join or provisioning.
     - :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`
   * - JS (L2)
     - Automation, HTTP polling, device control, Web panels, without a cross compiler.
     - Requires the Host JS runtime. All JS plugins share one worker thread; callbacks run serially.
     - :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`

.. only:: not hide_l3

   .. list-table::
      :header-rows: 1
      :widths: 14 38 30 18

      * - Form
        - Use for
        - Constraints
        - Details
      * - ELF (L3)
        - Native adapters in C/C++.
        - Built for the target chip; must follow the Host ABI and symbol allowlist.
        - :doc:`/plugins_and_api/store_plugins/elf_native_plugins`
      * - Hybrid
        - One module needs both a native adapter and JS.
        - Same package provides ``.so`` and ``main.js``. Set ``runtime: hybrid``;
          set ``entry`` to ``native`` or ``js``. Add a JSON configuration pack separately if you need inject rules.
        - :doc:`/plugins_and_api/store_plugins/elf_native_plugins` and :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`

One logical device maps to one point (``protocol.device``); live parameters live in ``props.params``.
The console picks standard controls from the point ``type`` and instance parameters; see :doc:`/how_the_hub_works/points_and_adapter_configuration` and
:doc:`/how_the_hub_works/device_types_and_widgets`. Examples: :src:`examples/plugins/ble_mesh_pack` and
:src:`examples/plugins/color_bulb_js`.

.. only:: not hide_l3

   Scaffold a native plugin with ``python3 tools/new_store_module.py --tier l3 --id my_native``.

``module.json`` fields
----------------------

.. list-table::
   :header-rows: 1
   :widths: 24 76

   * - Field
     - Convention
   * - ``id``
     - Same as the source directory name, store directory entry, and install request ID. Scaffolding requires a leading
       lowercase letter, lowercase letters, digits, and underscores only, at most 31 characters.
   * - ``runtime``
     - ``pack`` for JSON configuration packs; ``js`` for JS plugins.
   * - ``adapter``
     - Adapter name for JS plugins; matches a key in ``adapters.json``. JSON packs use ``inject.adapter`` for the target.
       Adapter names are at most 15 UTF-8 bytes.
   * - ``name``, ``version``
     - Display name and version. Set an explicit version: if omitted, the loader uses ``0.0.0`` and the catalog generator uses ``1.0.0``.
   * - ``enabled``
     - Defaults to ``true``. Store first install forces enable; upgrades keep the on-device enable state.
   * - ``requires``
     - Array of required Host capability names. Use ``[]`` or omit when there are no dependencies.
   * - ``targets``
     - Applicable chip list. ``["any"]`` means all chips; when omitted, JS plugins are not chip-filtered; JSON packs default to ``esp32s31`` only.
   * - ``inject``
     - JSON configuration packs only; merge rules in :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`.
   * - ``preinstall``
     - Not used for factory bundling; see :ref:`store-preinstall`.

JS plugins prefer ``ui`` and ``capabilities`` from ``meta.json`` in the same directory, falling back to the manifest.
``capabilities.auth`` affects auth adapter selection and is not used for store filtering.

.. only:: not hide_l3

   Native and hybrid plugins also need ``binary``, the unpacked ``.so`` file name. See :doc:`/plugins_and_api/store_plugins/elf_native_plugins` for manifest examples.

Capabilities and chip filtering
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

``requires`` is case-sensitive capability names, not adapter names. Allowed values:

* ``WiFi`` — Wi-Fi STA uplink. ``WiFi_SoftAP`` is reserved and not available today.
* ``Zigbee``, ``Thread_Matter``, and ``Matter`` map to the Zigbee, Thread, and Matter adapters.
* ``BLE`` and ``BLE_mesh`` both depend on the BLE Mesh adapter. Use ``BLE`` for BLE advertisement scanning only.
* ``MQTT_Broker`` and ``Modbus`` map to the built-in MQTT Broker and Modbus adapters.

The Hub reports chip and capabilities via ``chip`` and ``caps`` on ``GET /api/catalog``.
The local store filters entries by ``targets`` and ``requires``. After install, the Host rechecks capabilities on boot or reload:
if any dependency is missing, it skips the corresponding config merge or plugin load without deleting installed files.

Source and on-device paths
--------------------------

Plugin sources live under ``examples/plugins/ID/`` or an external directory. ``MINIHUB_PLUGIN_DIRS`` may point at
plugin directories or their parent; separate multiple paths with ``:`` or ``;``. For example, from the repo root:

.. code-block:: bash

   export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins:$PWD/../my_plugins"

When packing by ID, tools search the given paths first, then repository examples. Bulk packing scans repository examples by default;
after setting valid paths, only those paths are scanned. Host builds that must include examples also need an explicit examples directory.

Installing a JSON configuration pack from the store saves the manifest as ``/data/config/packs/ID.json``. JS plugins install to:

.. code-block:: text

   /store/modules/ID/
     module.json
     main.js
     meta.json         # optional: ui + capabilities

.. only:: not hide_l3

   .. code-block:: text

      /store/modules/ID/ID.so        # ELF / Hybrid (file name from manifest ``binary``)
      /store/modules/ID/.load_guard  # written while the Host loads a native module

.. _store-preinstall:

Factory preinstall
------------------

JS plugins can be preinstalled via ``store_preinstall`` in the product manifest; see :ref:`factory-preinstall`.
Manifest-only JSON configuration packs do not support this path; see :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`.

.. only:: not hide_l3

   Reference products do not copy native build artifacts into ``modstore`` automatically. Deploy native and hybrid plugins per :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

Developer scripts
-----------------

.. list-table::
   :header-rows: 1
   :widths: 46 54

   * - Script
     - Role
   * - ``tools/new_store_module.py``
     - Scaffold L1 / L2; does not compile or install

       .. only:: not hide_l3

          Also scaffolds L3.
   * - ``tools/pack_store_module.py``
     - Pack JSON and JS plugins; produce ``.mhub`` and ``catalog.json``
   * - ``tools/sync_store_catalog.py``
     - Rebuild ``catalog.json`` from existing packages; with ``all``, pack L1 and L2 from sources first
   * - ``tools/store_server.py``
     - Serve the deploy root over HTTP; ``GET /api/catalog`` aggregates catalogs at request time
   * - ``tools/minihub_plugin_mcp.py``
     - IDE scaffold, validate, and pack tools; see :doc:`/plugins_and_api/developing_minihub_with_ai_assistants`

Pack commands, deploy paths, and catalog sync caveats are in :doc:`/plugins_and_api/store_plugins/pack_and_deploy`.

.. only:: not hide_l3

   ABI contract
   ------------

   ``abi_version`` must match the Host; ``core_api_min`` and ``core_api_max`` must bracket the Host Core API version.
   ``abi_version`` and ``core_api_min`` default to the Host values; ``core_api_max`` defaults to 0 (no upper bound).
   Symbol allowlist and vtable: :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.
