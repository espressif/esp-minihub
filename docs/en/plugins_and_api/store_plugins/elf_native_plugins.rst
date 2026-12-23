ELF (native) plugins
====================

:link_to_translation:`zh_CN:[中文]`

Native plugins (L3) must be built for the target chip and Host ABI. The Host checks the MHMD header on ``.so``,
then loads the ELF and calls ``minihub_module_entry``. The ABI is not converted at install time.

End-to-end flow
---------------

1. **Prepare sources:** Use a standalone CMake project outside the repo, or the L3 scaffold inside it. The two layouts are not interchangeable.
2. **Build:** Use one of the paths below to produce an MHMD-wrapped ``.so``. The raw ELF is an intermediate artifact only.
3. **Deploy:** Deploy the manifest and image to the device, or pack with the IDE and publish manually. The usual ``pack`` command skips native plugins.
4. **Verify:** On a target Host with ``CONFIG_MINIHUB_DYNAMIC_MODULES`` enabled, check load status and adapter behavior.

Two build paths
---------------

Standalone (outside the repo)
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Standalone projects use
:download:`module_sdk.zip <../../../_static/module_sdk.zip>` from :doc:`/plugins_and_api/api_reference/elf_host_export_sdk` and a cross compiler for the target chip,
without ESP-IDF or the MiniHub source tree. Mixing SDK and ESP-IDF headers in one translation unit causes conflicting definitions.

Standalone CMake setup
^^^^^^^^^^^^^^^^^^^^^^^^

Keep the extracted SDK tree intact. The L3 scaffold is an ESP-IDF component and cannot be configured as a standalone project directly.
To verify a standalone build, create a ``my_native`` directory and save the following as ``module_entry.c``:

.. code-block:: c

   #include "minihub_plugin_sdk.h"

   static const minihub_adapter_t adapter = { .name = "my_native" };

   esp_err_t minihub_module_entry(const minihub_module_host_api_t *host,
                                 const cJSON *config,
                                 const minihub_adapter_t **out_adapter)
   {
       (void)host;
       (void)config;
       if (!out_adapter) {
           return ESP_ERR_INVALID_ARG;
       }
       *out_adapter = &adapter;
       return ESP_OK;
   }

Save the ``CMakeLists.txt`` below in the same directory. The CMake snippet needs an explicit source list;
add new sources to the list when you extend the example.

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(my_native C)
   set(MINIHUB_MODULE_ID my_native)
   set(MINIHUB_MODULE_SRCS module_entry.c)
   include("${MINIHUB_MODULE_SDK_PATH}/minihub_plugin_standalone.cmake")

Run the following inside ``my_native``. Ensure ``PATH`` includes CMake, Python 3, and the cross compiler,
and set the SDK path to the extracted ``module_sdk`` directory:

.. code-block:: bash

   cmake -S . -B build \
     -DMINIHUB_MODULE_SDK_PATH=/path/to/module_sdk \
     -DCMAKE_C_COMPILER=riscv32-esp-elf-gcc \
     -DCMAKE_SYSTEM_NAME=Generic \
     -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
   cmake --build build

``build/lib/my_native.so`` is the raw ELF; ``build/my_native.so`` is the MHMD image.
Neither the CMake ``pack`` target nor ``build_plugin_standalone.py --pack`` produces a native
``.mhub``. For a real plugin, supply your own adapter implementation and the manifest shown below.

In-tree with the Host
^^^^^^^^^^^^^^^^^^^^^

The in-repo scaffold registers as an ESP-IDF component via ``idf_component_register``. List only public libraries you actually use in ``REQUIRES``.
With ``CONFIG_MINIHUB_DYNAMIC_MODULES`` enabled, the scaffold builds with ``-fPIC``.
Set ``MINIHUB_PLUGIN_DIRS`` before CMake, including when using repository examples:

.. code-block:: bash

   python3 tools/new_store_module.py --tier l3 --id my_native
   export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins"
   ./tools/build_firmware.py -app minihub module my_native

``module my_native`` produces the raw ELF ``application/minihub/build/modules/libadapter_my_native.so``
and the MHMD-wrapped ``application/minihub/build/my_native.so``. ``modules`` builds all native plugins;
a normal firmware ``build`` does not compile those targets.

``python3 tools/pack_store_module.py mhmd in.so out.so`` adds an MHMD header to a raw ELF only;
it does not compile sources. Do not wrap an image that already has an MHMD header.

Common ELF helper scripts
^^^^^^^^^^^^^^^^^^^^^^^^^

* ``tools/generate_devices_property_from_json.py`` — generate ``device_desc.gen.h`` from ``devices.json``.
* ``tools/build_plugin_standalone.py ID`` — build a plugin that already supports standalone CMake.
* ``tools/check_plugin_sdk.py`` — check SDK declarations, partial ABI types and layout, and the symbol allowlist.

Scaffold layout (``my_native``)
-------------------------------

.. code-block:: text

   examples/plugins/my_native/
     module.json
     module_entry.c       # exports minihub_module_entry (optional minihub_module_rpc)
     hello_adapter.c      # minihub_adapter_t implementation
     CMakeLists.txt

Add ``meta.json`` or ``devices.json`` yourself when you need UI or device descriptions.

``module.json`` (ELF)
---------------------

.. code-block:: JSON

   {
     "id": "my_native",
     "name": "Example native adapter",
     "version": "0.1.0",
     "enabled": true,
     "runtime": "native",
     "adapter": "my_native",
     "binary": "my_native.so",
     "requires": [],
     "abi_version": 1,
     "core_api_min": 1,
     "core_api_max": 1
   }

``adapter`` must match ``minihub_adapter_t.name`` returned from the entry point. ``binary`` is the file name inside the on-device unpack directory.
The sample pins Core API to version 1; omit ``core_api_max`` or set it to 0 for no upper bound.
``requires`` lists Host capabilities; values are in :doc:`/plugins_and_api/store_plugins/plugin_overview`.

``module_entry.c`` pattern
--------------------------

.. code-block:: c

   #include "minihub_plugin_sdk.h"

   extern const minihub_adapter_t my_native_adapter;

   /* The vtable is owned by the Host and is valid only while the module is loaded:
      store it in file-level static and call through it from init / start / poll. */
   static const minihub_module_host_api_t *s_host;

   esp_err_t minihub_module_entry(
       const minihub_module_host_api_t *host,
       const cJSON *config,
       const minihub_adapter_t **out_adapter)
   {
       if (!out_adapter) {
           return ESP_ERR_INVALID_ARG;
       }
       s_host = host;
       (void)config;
       *out_adapter = &my_native_adapter;
       return ESP_OK;
   }

Optional RPC (``POST /api/modules/ID/rpc``):

.. code-block:: c

   esp_err_t minihub_module_rpc(const char *method, const cJSON *params, cJSON **out);

Host vtable (``minihub_module_host_api_t``)
-------------------------------------------

Call Core services through the vtable passed to ``minihub_module_entry``. Before using fields appended in later versions,
check that ``host->struct_size`` covers the field and that the function pointer is non-null. The vtable provides:

* ``point_register`` / ``point_unregister`` / ``point_get`` / ``point_set`` — manage points.
* ``point_merge_params`` — replace all of ``props.params`` while keeping other top-level fields.
  ``point_merge_props`` — merge top-level ``props`` keys.
* ``command_register_adapter``
* ``event_publish`` / ``event_subscribe`` — when extending existing devices, subscribe to ``point.registered``
  and ``point.updated`` and keep the Host ``point_id``.
* ``config_get_adapters`` / ``config_save_adapters``
* ``hub_reload`` / ``adapter_soft_reload``
* ``module_read_file`` — read files under the module install directory.

Headers: ``#include "minihub_plugin_sdk.h"`` — :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`.
Vtable types live in that SDK header (also :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`).

Symbol allowlist
----------------

Do not link the Host ELF. External symbols referenced from ``.so`` are resolved by the Host at load time and must appear in
``docs/module_sdk/host_export_allowlist.json``. Radio stack APIs and httpd URI registration are not on the allowlist.
Standalone projects use declarations from ``minihub_plugin_sdk.h``; do not hand-write Host function prototypes.
Full list: :ref:`l3-host-export-allowlist`.

After Host export changes:

.. code-block:: bash

   python3 tools/gen_host_export_symbols.py \
     --modules-dir application/minihub/build/modules \
     --out components/minihub_module/host_elf_symbols_generated.c

Run from the repository root; input is adapters built for the target product. The command rewrites
``docs/module_sdk/host_export_allowlist.json`` by default; add ``--skip-allowlist`` to emit only the C file.
Verify native plugins on firmware for the actual product.

Manual publication
------------------

1. Place ``.so`` where ``binary`` in the source tree expects it. IDE MCP ``pack_plugin`` can add an MHMD header to a raw ELF
   or use an already wrapped image. It produces a local ``.mhub`` only; it does not compile sources or generate store catalog entries.
2. Use a separate deploy root for a local store. For ESP32-S31, place ``my_native.mhub`` and a hand-maintained
   ``catalog.json`` under ``Stores/esp32s31/my_native/``. Do not run ``sync_store_catalog.py`` on that root;
   scanning existing packages deletes native plugin directories.
3. Set the directory entry ``type`` to ``module``, ``runtime`` to ``native``, and match ``id``, ``adapter``, ``version``, ``targets``, and ``requires``.
   Set ``url`` to ``/files/Stores/esp32s31/my_native/my_native.mhub`` and ``size`` to the package byte length.
   When the Hub also reports ABI version and aggregate hash, supply a matching ``abi`` object with ``abi_version``
   and per-symbol hashes in ``symbols``.

Install and debug
-----------------

After manual publication, start a separate store server per :doc:`/plugins_and_api/store_plugins/pack_and_deploy`, refresh the catalog in **MiniHub Store** on the Web console, and install.
Or deploy ``module.json`` and the MHMD-wrapped ``my_native.so`` under ``/store/modules/my_native/`` and send ``POST /api/hub/reload``.
``PUT /api/dev/fs/`` cannot write ``/store``.

Reference product CMake does not copy native build artifacts into ``modstore`` automatically.
``store_preinstall`` alone does not preinstall native plugins. Before flashing a custom product, check the manifest and image in the image staging directory.

Check serial ``module 'my_native' load ok`` and ``GET /api/modules`` for ``loaded``,
``load_blocked``, ``binary_stale``, and ``abi_version``. If the module is missing, check for a missing ``module.json`` first.

The Host sets ``/store/modules/my_native/.load_guard`` to ``loading`` while loading.
If loading crashes and the marker remains, the next boot skips the module. Clear the marker after fixing the module and retry.

Establish a session per :ref:`plugin-store-rest-session`, then in the same terminal run:

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/modules" \
     -H 'Content-Type: application/json' \
     -d '{"id":"my_native","clear_load_guard":true,"reload":true}'

Common errors:

* ``abi_version`` mismatch — align ``MINIHUB_MODULE_ABI_VERSION``
* Relocation / undefined symbol — check the allowlist; do not call ``esp_wifi_*`` etc. from the module
* ``binary_stale`` is ``true`` when on-disk image size does not match ``binary_size`` in the manifest; confirm image and manifest match.

Device types and controls: :doc:`/how_the_hub_works/device_types_and_widgets`; point identity and adapter configuration: :doc:`/how_the_hub_works/points_and_adapter_configuration`.

Header reference: :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`, :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`,
:ref:`host-c-core`, :ref:`host-c-adapter`.
