On-device persistent storage
============================

:link_to_translation:`zh_CN:[中文]`

The point registry, event queue, and point history exist only in RAM. After reboot,
adapters and plugins register points again from device lists, protocol stack
records, or rediscovered devices. Configuration that must survive reboot should be
written to the file system or NVS.

Two file systems
----------------

* ``storage`` mounts at ``/data`` and holds Hub configuration, JSON configuration
  packs, the type catalog, and UI assets.
* ``modstore`` mounts at ``/store`` and holds installed modules, local install
  packages, and product preinstall files.

When building the ``storage`` image, factory JSON under ``application/APP/configs/``
is preferred; missing files are filled from repository ``configs/``. A missing file at
runtime does not restore the factory version. Flashing only the application image
does not replace either file system; reflashing the matching LittleFS image overwrites
the whole partition. What is cleared and what is kept is in :ref:`minihub-factory-reset`.

Configuration and device lists
------------------------------

Paths below are relative to ``/data/config/``. Path constants are in
:src:`components/minihub_config/include/minihub_paths.h`.

.. list-table::
   :header-rows: 1
   :widths: 36 64

   * - Path
     - Contents
   * - ``adapters.json``
     - Adapter switches, device lists, and protocol configuration; see :ref:`adapters-JSON`.
   * - ``rules.json``, ``scenes.json``
     - :doc:`Rules </local_automation/rules_engine>` and :doc:`/local_automation/scenes` definitions; execution progress is not saved.
   * - ``devices.csv``, ``parameters.csv``
     - :doc:`Type catalog </how_the_hub_works/device_types_and_widgets>` source tables, merged into memory by parameter name at runtime.
   * - ``devices_temp.csv``, ``parameters_temp.csv``
     - Uploaded copies of source tables for troubleshooting merge failures.
   * - ``packs/``
     - Installed :doc:`JSON configuration packs </plugins_and_api/store_plugins/json_plugins_configuration_packs>`, merged into adapter configuration at load.
   * - ``product_params/``
     - Product parameters for Zigbee and BLE Mesh and similar. Load
       ``/store/preinstall/product_params/`` first, then this directory.

Plugins may save device lists, sessions, or device identifiers in their adapter
configuration or private storage. Before exporting configuration or sharing
troubleshooting data, remove credentials and personal information per :doc:`/products_and_field/security_model`.

UI assets and modules
---------------------

* ``/data/web/``: Web console. Device SVG icons are under ``/data/images/devices/``.
* ``/data/ui/``: LCD UI and assets on products with a display. Shared fonts and icons
  live under ``/data/ui/shared/``; packed styles live under ``/data/ui/styles/``.
  Device PNG icons are under ``/data/ui/shared/images/devices/``.
* ``/data/tmp/``: temporary files; not suitable for durable state.
* ``/store/modules/ID/``: unpacked modules after install. JS modules contain
  ``module.json``, ``main.js``, and optional ``web/``. Modules preinstalled through
  ``store_preinstall`` also live here.
* ``/store/files/``: local Store install packages. A ``.mhub`` file present does not
  mean the module is installed.
* ``/store/preinstall/``: product preinstall files, retained after factory reset.
  This directory is not the preinstall module manifest.
* ``/store/packs/``: legacy pack directory; current versions install packs under
  ``/data/config/packs/``.

NVS and other partitions
------------------------

The namespaces below live in the default ``nvs`` partition:

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Namespace
     - Contents
   * - ``minihub_wifi``
     - Wi-Fi STA credentials (SSID and password); see :doc:`/networking_and_remote_access/networking_and_routing`.
   * - ``mh_net``
     - DHCP or static IP settings for Wi-Fi / Ethernet; see :doc:`/networking_and_remote_access/networking_and_routing`.
   * - ``minihub_ts``
     - Tailscale (MicroLink) enable flag, hostname, and optional auth key; see
       :doc:`/networking_and_remote_access/tailscale`, :doc:`/products_and_field/security_model`.
   * - ``minihub``
     - Web console password hash, time zone, and Vibe device selection, pending,
       result, SHA, and related state keys.
   * - ``mh_store``
     - Custom Store base URL and flag to disable the default source.
   * - ``zb_map`` / ``bm_map``
     - Zigbee and BLE Mesh device map tables (point id, type, addresses, and similar);
       not protocol stack binding state.

``fctry`` is a separate NVS partition for RainMaker factory data. Application slots,
boot selection, and maintenance partitions are in :doc:`/products_and_field/deployment_and_production`; image staging and
write flow are in :doc:`/products_and_field/hub_firmware_upgrade`.
