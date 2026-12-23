JSON plugins (configuration packs)
==================================

:link_to_translation:`zh_CN:[中文]`

A JSON configuration pack (L1) supplies default parameters for an existing adapter through ``inject`` in ``module.json``,
with no compile step. After install the Hub saves the manifest as ``/data/config/packs/ID.json``; it does not read a separate ``inject.json``.

When to use
-----------

Configuration packs can set BLE Mesh UUID filters and model bindings, Modbus register maps, or MQTT Broker parameters.
They run no code and do not register points directly. Listing devices in a ``devices`` array does not replace Zigbee, Matter,
or BLE Mesh join or provisioning flows.

For cloud access or extending existing points, use :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`. For example, use ``host.point.mergeProps`` to write
``manufacturer``, ``category``, ``owner``, or ``ota`` at the top level of ``props`` on a point.

.. only:: not hide_l3

   Native plugins can update those fields via the Host vtable ``point_merge_props``; see :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

Configuration merge rules
-------------------------

On Hub boot or full reload (``POST /api/hub/reload``), the Host merges enabled packs that satisfy ``requires`` into memory.
A single-adapter soft reload does not re-merge. Merging does not rewrite ``adapters.json``; saving the full adapter configuration later also writes merge results to disk.

``inject.adapter`` names the target key under ``adapters``. The pack is skipped when the target is explicitly ``enabled: false``;
when the key is missing, a new configuration is created and enabled by default. While merging:

* The ``devices`` array is appended as-is; device IDs are not deduplicated.
* ``provision.uuid_filters`` and ``provision.bind_models`` append to their arrays.
  ``uuid_filters`` and ``bind_models`` written directly under ``inject`` also append under ``provision``.
* Other fields under ``provision`` and other configuration keys under ``inject`` replace by key; there is no deep merge.

Example: append BLE Mesh model bindings
---------------------------------------

From the repository root, generate a scaffold:

.. code-block:: bash

   python3 tools/new_store_module.py --tier l1 --id my_pack

The scaffold defaults to MQTT Broker. Replace ``examples/plugins/my_pack/module.json`` with:

.. code-block:: JSON

   {
     "id": "my_pack",
     "name": "BLE Mesh default parameters pack",
     "version": "1.0.0",
     "runtime": "pack",
     "enabled": true,
     "requires": ["BLE_mesh"],
     "inject": {
       "adapter": "ble_mesh",
       "provision": {
         "bind_models": [
           { "model_id": "0x1000", "name": "gen_onoff_srv" }
         ]
       }
     }
   }

``BLE_mesh`` is a capability name; ``ble_mesh`` is the adapter key. Enable the BLE Mesh adapter first.
Capability checks run before config merge; this pack cannot enable adapters it depends on. See also :doc:`/plugins_and_api/store_plugins/plugin_overview`
and :src:`examples/plugins/ble_mesh_pack`.

Pack, install, and verify
-------------------------

.. code-block:: bash

   python3 tools/pack_store_module.py pack my_pack

Start a local server per :doc:`/plugins_and_api/store_plugins/pack_and_deploy`, refresh the catalog in **MiniHub Store** on the Hub, and install ``my_pack``.
After reload, use ``GET /api/config/adapters`` from :ref:`plugin-store-rest-session` to confirm
``adapters.ble_mesh.provision.bind_models`` contains the sample entry. You do not need to find a new device card.

To ship a configuration pack with the product, place the manifest as ``ID.json`` under the product ``configs/packs/``
and flash it with the ``storage`` image. Do not list manifest-only packs in ``store_preinstall``; see :ref:`store-preinstall`.
