minihub
=======

:link_to_translation:`zh_CN:[中文]`

``application/minihub/`` is the default Host product for ESP32-S31-Function-Coreboard-1
(``esp32_s31_function_coreboard_1``), without an LCD. For the display product, see
:doc:`/products_and_field/host_products/minihub_lcd`.

.. _minihub-default-features:

Enabled by default
------------------

* **Networking:** Ethernet and Wi-Fi STA can run together; the default IPv4 route
  prefers Ethernet. With no Wi-Fi credentials configured, the Hub starts the
  :doc:`provisioning SoftAP </networking_and_remote_access/networking_and_routing>`.
* **Devices and automation:** On the :doc:`Web console </quick_start/web_console>`, view device
  state, control devices, and configure local :doc:`rules </local_automation/rules_engine>` and
  :doc:`scenes </local_automation/scenes>`.
* **Messaging:** Built-in :doc:`MQTT Broker </device_connectivity/mqtt>` listens on TCP port 1883 by
  default and allows anonymous clients. A plugin must parse MQTT traffic and
  register points before MQTT devices appear in the console.
* **Plugins:** Install JSON config packs and JavaScript plugins from the
  :doc:`Store </plugins_and_api/store_plugins/plugin_overview>`. No plugins are preinstalled at the factory.
* **Open interfaces:** :doc:`REST API </plugins_and_api/api_reference/rest_api>`, WebSocket events, and the
  :doc:`on-device MCP server </plugins_and_api/api_reference/mcp_api>`.
* **Storage and upgrade:** USB mass storage can be mounted. For :doc:`firmware upgrades </products_and_field/hub_firmware_upgrade>`,
  the Hub stages the image on external media by default; after reboot, Vibe Mode writes
  the application slot. For internal dual-slot OTA, switch the partition table and OTA
  settings together.
* **Factory reset:** From **System** on the Web console, or long-press BOOT (GPIO61)
  for 5 s. What is cleared is in :ref:`minihub-factory-reset`.

Compiled in but disabled at the factory
---------------------------------------

Enable the adapter on the Web console under **Config** → **Adapters**, then save:

* :doc:`BLE Mesh </device_connectivity/ble_mesh>`: the Hub acts as a provisioner and can run with Wi-Fi STA.
* :doc:`Zigbee </device_connectivity/zigbee>`: the Hub acts as a coordinator with on-chip radio by default.
  Reach the console over Ethernet first, turn off Wi-Fi and BLE Mesh, enable Zigbee, and
  reload the Hub. To run with Wi-Fi or BLE Mesh, switch to an
  :ref:`external UART RCP <radios-rcp>` and rebuild.

Optional features that need a rebuild
-------------------------------------

Enable the options in ``menuconfig``, rebuild, and flash. Entry points are in
:doc:`/products_and_field/kconfig_options`.

* **Device connectivity:** :doc:`Thread border router </device_connectivity/thread>`,
  :doc:`Matter controller or bridge </device_connectivity/matter>`, :ref:`Modbus <modbus-config>`.
  Enable the matching adapter after flashing.
* **Recording:** With ``CONFIG_MINIHUB_RTSP_CAM``, RTSP streams can be recorded to a USB drive.
* **Remote access:** Join a :doc:`Tailscale </networking_and_remote_access/tailscale>` tailnet, or enable the
  default-off :doc:`ESP RainMaker </networking_and_remote_access/rainmaker>` bridge
  (``CONFIG_MINIHUB_RAINMAKER=y``) to control devices remotely after account binding.

Build
-----

From the repository root:

.. code-block:: bash

   ./tools/build_firmware.py -app minihub build

Product files are in :doc:`/products_and_field/host_products/index`; creating a new product is in :doc:`/products_and_field/host_customization`.
