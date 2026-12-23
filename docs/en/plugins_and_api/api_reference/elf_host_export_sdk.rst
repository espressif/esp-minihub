ELF Host export SDK
=====================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

The standalone SDK ships headers, templates, symbol allowlist, and build scripts for native
ELF modules. Build with the same cross compiler as Host without installing ESP-IDF or cloning
the MiniHub repo.

Download and unpack :download:`module_sdk.zip <../../../_static/module_sdk.zip>`, add
``-I module_sdk/include`` to compile flags. In-repo builds use ``-I docs/module_sdk/include``.
Module sources include the umbrella header:

.. code-block:: c

   #include "minihub_plugin_sdk.h"

libc comes from toolchain headers; Host APIs from categorized headers under
``minihub_plugin_sdk/``. Every external symbol the module references must be in
:ref:`l3-host-export-allowlist`. Do not mix standalone SDK and ESP-IDF headers in one
compilation unit.

Example building an ELF shared object for ESP32-S31 in the unpacked directory without linking
the Host app. With ``-fvisibility=hidden``, export ``minihub_module_entry`` with
``__attribute__((visibility("default")))``.

.. code-block:: bash

   riscv32-esp-elf-gcc -std=gnu17 -fPIC -shared -nostdlib -nostartfiles \
     -fdata-sections -ffunction-sections -fvisibility=hidden \
     -Wl,-z,max-page-size=4 -Wl,-z,common-page-size=4 \
     -Wl,--gc-sections -Wl,--allow-shlib-undefined \
     -I module_sdk/include \
     -o my_native.so module_entry.c my_native_adapter.c

This produces ELF only, not an MHMD-wrapped loadable module. See :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

Header layout
-------------

.. code-block:: text

   module_sdk/include/
     minihub_plugin_sdk.h          # umbrella
     minihub_plugin_sdk/
       esp_idf.h                   # err, log, HTTP, NVS, heap, timer
       lwip.h
       cjson.h
       mbedtls.h
       psa.h
       freertos.h
       minihub.h                   # points, ABI, worker, net, BLE GATT

API by category:

* :doc:`/plugins_and_api/api_reference/plugin_sdk_minihub`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_esp_idf`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_cjson`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_mbed_tls`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_psa_crypto`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_lwip`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_freertos`

Host ABI check
--------------

With ``CONFIG_MINIHUB_DYNAMIC_MODULES``, the Host build runs ``tools/check_plugin_sdk.py``
and compiles generated check sources to verify:

1. **Declaration coverage:** Allowlisted symbols (except toolchain libc/libgcc) are declared in SDK headers.
2. **Struct sizes:** Key ``sizeof`` values match Host with the same cross compiler.
3. **Prototypes:** SDK declarations are compatible in units that include Host headers.

From repo root you can check coverage or emit check files alone. ``emit-check`` output still
must compile in the Host build.

.. code-block:: bash

   python3 tools/check_plugin_sdk.py coverage
   python3 tools/check_plugin_sdk.py emit-check \
     --cc riscv32-esp-elf-gcc \
     --sizes-out /tmp/plugin_sdk_sizes.h \
     --check-out /tmp/plugin_sdk_abi_check.c
