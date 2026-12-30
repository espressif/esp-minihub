Host products
=============

:link_to_translation:`zh_CN:[中文]`

Each Host product is a separate ESP-IDF project under ``application/``. The
reference products ship a Web console:

* :doc:`/products_and_field/host_products/minihub` (ESP32-S31-Function-Coreboard-1): Ethernet and Wi-Fi, no display.
  When using on-chip Zigbee or Thread, connect the Hub to the LAN over Ethernet.
* :doc:`/products_and_field/host_products/minihub_lcd` (ESP32-S31-Korvo-1 and ZX7D00CE30S-102460): Wi-Fi,
  with optional on-screen device management; switch boards with the in-product ``variants/`` recipes.

.. toctree::
   :hidden:
   :maxdepth: 1

   /products_and_field/host_products/minihub
   /products_and_field/host_products/minihub_lcd

On the first build, if no radio stack is requested and there is no local config
override, the products compile Zigbee and BLE Mesh, but factory ``adapters.json``
enables only Wi-Fi and the MQTT Broker. Before enabling other adapters, check
:doc:`radio combinations </device_connectivity/radios_and_access_overview>`.

When building with ``tools/build_firmware.py``, use ``-app APP`` for the product
folder name. This flag overrides ``MINIHUB_APP``. If neither is set, the default
product is ``minihub``. Build steps are in :doc:`/quick_start/getting_started`.

Product files
-------------

Paths below are relative to ``application/APP/``:

* ``manifest.yml``: ``board`` selects the board; ``features`` lists
  config fragments and their load order. Precedence is in :doc:`/products_and_field/kconfig_options`.
* ``manifest.yml``: component dependencies, adapters to register, and the
  preinstall plugin list (``store_preinstall``). Edit the product manifest, not
  generated build files.
* ``configs/adapters.json``: factory adapter enable flags and parameters; see
  :ref:`adapters-JSON`.
* ``configs/rules.json`` and ``configs/scenes.json``: factory rules and scenes.
  The reference products use the matching files under repo ``configs/``.
* ``partitions.csv``: default partition table. When changing layouts, update the
  table and OTA settings together; see :doc:`/products_and_field/deployment_and_production`.

If a product folder omits any of these JSON files, the build script reads the
matching file from repo ``configs/``.

To create a product, add product code, or customize the UI, see
:doc:`/products_and_field/host_customization`.
