Kconfig options
===============

:link_to_translation:`zh_CN:[中文]`

The **MiniHub** menu in ``menuconfig`` comes from
``cmake/minihub_bundle/Kconfig.projbuild`` and Kconfig pulled in by components.
The option tables list Kconfig defaults; the built product is authoritative.

Config sources and precedence
-----------------------------

``tools/build_firmware.py`` assembles ``SDKCONFIG_DEFAULTS`` in this order. When the
same symbol appears in multiple fragments, later defaults win.

1. Expand ``features`` from ``application/APP/configs/sdkconfig/app.yml``. For each
   fragment name, load the repo file under ``configs/sdkconfig/`` first, then the
   product copy if present.
2. Append stack, radio mode, memory, and release fragments as needed, then load
   ``cmake/generated/sdkconfig_stacks.gen``.
3. Load ``configs/sdkconfig/local.overrides`` in the product folder, then
   ``configs/sdkconfig/local.overrides`` at the repo root. Both files are optional and
   must not be committed.

``board_manager.defaults`` is injected separately by ``esp_board_manager``. The build
script prints ``SDKCONFIG_DEFAULTS``, but a saved ``sdkconfig`` usually overrides
defaults. After changing fragments, confirm final values in
``build/config/sdkconfig.h`` under the product folder.

.. minihub-features:: minihub

Stacks and radio modes
----------------------

Pass stack names before ESP-IDF arguments such as ``build`` or ``-p PORT``, for example
``./tools/build_firmware.py -app minihub zigbee thread build``. If none are given, the
script starts from ``zigbee`` and ``ble_mesh``.

If the product already has ``sdkconfig``, the script drops stacks explicitly disabled
there even when named on the command line, then adds Matter, Thread, and Zigbee that are
already enabled in the file. Check ``stacks=`` in the build log. If the log shows
``dropping stack``, enable the option in ``menuconfig`` and rebuild.

The script also rewrites stack, Matter role, RainMaker, and release symbols in the saved
``sdkconfig``. When Thread is not in the final list, it turns off
``CONFIG_MINIHUB_THREAD_ADAPTER`` and ``CONFIG_OPENTHREAD_ENABLED``.

Thread and Zigbee can both be compiled in. Radio mode is chosen at build time; adapters
are enabled at runtime from ``adapters.json``. For UART RCP builds, set
``MINIHUB_ZIGBEE_UART_RCP=1`` or ``MINIHUB_THREAD_UART_RCP=1``. With the stack selected,
the build applies ``zigbee_uart_rcp.defaults`` or ``thread_uart_rcp.defaults`` and updates
radio options in an existing ``sdkconfig``. Clearing the env var does not reset a saved
choice; switch back to on-chip mode with Native in ``menuconfig``. Combinations and
setup are in :doc:`/device_connectivity/radios_and_access_overview`.

Core and memory
---------------

.. minihub-kconfig:: Core

Device catalog
--------------

Configure the optional in-firmware catalog fallback under **Device catalog**.
The default build stages the source tables into ``storage`` and joins them at load.

.. minihub-kconfig:: Device catalog

Networking and provisioning
---------------------------

.. minihub-kconfig:: Networking

.. minihub-kconfig:: Provisioning

Plugins
-------

Configure the Store, native module loading, and QuickJS under **Plugins**.

.. minihub-kconfig:: Store

.. minihub-kconfig:: Modules

.. minihub-kconfig:: JS plugins

Built-in adapters
-----------------

Choose which adapters are compiled in under **Builtin Adapters**. Enabling the MQTT
Broker also enables the local MQTT client (``MINIHUB_MQTT_ADAPTER``); no separate
switch is required. Wi-Fi and Ethernet uplink are under **Networking**.

.. minihub-kconfig:: BLE Mesh

.. minihub-kconfig:: Matter

With Matter enabled, pick one role: ``matter`` for a controller, ``matter_bridge`` for a
bridge. When the role changes, the build script writes that role's defaults into the saved
``sdkconfig``. See :doc:`/device_connectivity/matter`.

.. minihub-kconfig:: MQTT broker

.. minihub-kconfig:: Modbus

.. minihub-kconfig:: RTSP camera

.. minihub-kconfig:: Thread

.. minihub-kconfig:: Zigbee

UI
--

Configure LCD and Web console under **UI**.

.. minihub-kconfig:: LCD UI

.. minihub-kconfig:: Web UI

Login and Bearer auth are under **UI** → **Web UI** → **Auth**.

.. minihub-kconfig:: Auth

On-device MCP
-------------

.. minihub-kconfig:: MCP

Cloud
-----

The **Cloud** menu covers RainMaker and :doc:`/networking_and_remote_access/tailscale`.

.. minihub-kconfig:: RainMaker

.. minihub-kconfig:: Tailscale

Firmware update
---------------

Configure OTA and Vibe Mode under **Firmware update**. Partition layout is in
:doc:`/products_and_field/deployment_and_production`.

.. minihub-kconfig:: OTA

.. minihub-kconfig:: Vibe Mode

Peripherals
-----------

Configure USB mass storage under **Peripherals**.

.. minihub-kconfig:: USB MSC

Product configuration notes
---------------------------

* **Version and board ID:** Firmware, Web, and LCD UI versions are in :doc:`/products_and_field/versions`.
  ``MINIHUB_BOARD`` is the board ID in Store and upgrade requests, not the ``board``
  key in the hardware recipe.
* **Network and radio:** ``MINIHUB_LCD_UI`` requires ``MINIHUB_NET_ETH`` off. On-chip
  Zigbee or Thread limits with Wi-Fi are in :doc:`/device_connectivity/radios_and_access_overview`. ``MINIHUB_LOCAL_MAP`` is off
  by default; when on, it contacts third-party location and map services.
* **Provisioning and login:** Keep the default ``YOUR_SSID`` for ``MINIHUB_WIFI_SSID``
  so Wi-Fi credentials are not compiled into the application image. ``MINIHUB_WEB_LOGIN_AUTH_TOKEN``
  defaults to non-empty; configure auth before shipment per :doc:`/products_and_field/security_model`.
* **Factory reset:** ``MINIHUB_FACTORY_RESET_BUTTON`` is off by default; the ``minihub``
  recipe enables it on GPIO61. What is cleared is in :ref:`minihub-factory-reset`.
* **Deploy URL:** ``MINIHUB_STORE_URL`` defaults to ``https://minihub.espressif.com``.
  When setting a custom URL in **MiniHub Store**, use the server root, not ``/api/catalog``.
  Plugin directory merge is in :ref:`rest-store`; upgrade indexes are in :ref:`rest-deploy-index`.
