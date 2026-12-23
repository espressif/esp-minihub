Module ABI (ELF native plugins)
================================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

The Host loads ELF modules (``.so``) with an MHMD header per ``module.json``. The module
must export ``minihub_module_entry``. The Host passes ``minihub_module_host_api_t`` and
adapter configuration; the entry returns an adapter vtable pointer in ``out_adapter`` and
``ESP_OK`` on success. The adapter vtable must stay valid until unload.

Native modules are not distributed through the public Store. Build and load:
:doc:`/plugins_and_api/store_plugins/elf_native_plugins`; module RPC: :ref:`rest-module-rpc`. JavaScript plugins use
:doc:`/plugins_and_api/api_reference/js_plugin_host_api`.

Compatibility:

* **Target chip:** Same ESP-IDF target as Host, for example ``esp32s31``.
* **Manifest ABI:** ``abi_version`` in ``module.json`` must equal Host module ABI; when
  omitted, manifest fields default to Host values.
* **Core API range:** Host Core API version must be within ``core_api_min`` through
  ``core_api_max`` inclusive. Lower bound defaults to Host; upper bound defaults to 0 (no
  upper cap).
* **Binary ABI:** MHMD header ABI must exactly match ``MINIHUB_MODULE_ABI_VERSION``. Omitting
  manifest fields does not skip this check or load incompatible binaries.
* **Symbol resolution:** Every undefined symbol must be in :ref:`l3-host-export-allowlist`.
* **Vtable layout:** Append fields only at the end of ``minihub_module_host_api_t``. Before
  calling new slots, check ``host->struct_size`` covers the field and the function pointer is
  non-null. Reordering or signature changes need a higher ABI version.

API reference
-------------

.. include-build-file:: inc/minihub_module_abi.inc

.. _l3-host-export-allowlist:

Symbol allowlist
----------------

Native modules must not link the Host app or hard-code function addresses. The Host registers
exports with ``esp_elf_register_symbol`` and resolves at load. Matching is full symbol names,
not prefixes. Declarations: :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`; do not redeclare in the module.

* **Core services:** Use vtable ``point_unregister`` and ``command_register_adapter``. The
  Host registers the adapter from ``out_adapter``; there is no ``adapter_register`` slot.
* **Logging and tasks:** Use SDK ``ESP_LOGI`` and semaphore macros such as ``xSemaphoreTake``.
  Macro names need not be export symbols. Create tasks with ``xTaskCreatePinnedToCore``.
* **File I/O:** Use exported ``fopen``, ``fread``, ``fwrite``, etc. ``open``, ``read``,
  ``write``, and ``printf`` are not allowlisted.
* **Radio and network:** BLE GATT client is available. Wi-Fi, Zigbee, BLE Mesh, Matter,
  OpenThread radio control and ``httpd`` URI registration are not exported.

To generate a C file from built modules for inspection without changing the SDK allowlist
snapshot, from the repo root (adjust input dir):

.. code-block:: bash

   python3 tools/gen_host_export_symbols.py --modules-dir build/modules \
     --out /tmp/minihub_host_elf_symbols.c --skip-allowlist

Link options: ``cmake/minihub_module_so.cmake``.

Below is a snapshot from ``docs/module_sdk/host_export_allowlist.json``. Runtime symbols
depend on what the target firmware registers.

.. literalinclude:: ../../../module_sdk/host_export_allowlist.json
   :language: JSON
