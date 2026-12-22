Plugin SDK — MiniHub
====================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

Native ELF modules include ``minihub_plugin_sdk.h`` and use declarations in
``minihub_plugin_sdk/minihub.h``. Prefer the Host vtable in :doc:`module_abi` for Core
services. Direct external symbols must be in :ref:`l3-host-export-allowlist`.

HTTP worker
-----------

.. include-build-file:: inc/minihub_http_worker.inc

BLE GATT client
---------------

Interfaces below are for BLE GATT client use, not BLE Mesh radio control.

.. include-build-file:: inc/minihub_ble_gatt.inc

Related
-------

* Points, commands, and events: :ref:`host-c-core`
* Adapter vtable and lifecycle: :ref:`host-c-adapter`
* ``minihub_net_has_ip`` and ``minihub_net_dns_probe``: :ref:`host-c-net`
* Standalone build and ABI check: :doc:`plugin_host`
