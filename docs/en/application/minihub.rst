minihub
=======

:link_to_translation:`zh_CN:[中文]`

``application/minihub/`` is the default Host product for ESP32-S31-Function-Coreboard-1
(``esp32_s31_function_coreboard_1``), without an LCD. For the display product, see
:doc:`minihub_lcd`.

.. _minihub-default-features:

Enabled by default
------------------

* **Networking:** Ethernet and Wi-Fi STA can run together; the default IPv4 route
  prefers Ethernet. With no Wi-Fi credentials configured, the Hub starts the
  :doc:`provisioning SoftAP <../networking>`.
* **Devices and automation:** On the :doc:`Web console <../web_console>`, view device
  state, control devices, and configure local :doc:`rules <../rules>` and
  :doc:`scenes <../scenes>`.
* **Messaging:** Built-in :doc:`MQTT Broker <../mqtt>` listens on TCP port 1883 by
  default and allows anonymous clients. A plugin must parse MQTT traffic and
  register points before MQTT devices appear in the console.
* **Plugins:** Install JSON config packs and JavaScript plugins from the
  :doc:`Store <../plugins/overview>`. No plugins are preinstalled at the factory.
* **Open interfaces:** :doc:`REST API <../api/rest_api>`, WebSocket events, and the
  :doc:`on-device MCP server <../api/mcp>`.
* **Remote control:** Link :doc:`ESP RainMaker <../rainmaker>` and control devices
  remotely after account binding.
* **Storage and upgrade:** USB mass storage can be mounted. For :doc:`firmware upgrades <../ota>`,
  the Hub stages the image on external media by default; after reboot, Vibe Mode writes
  the application slot. For internal dual-slot OTA, switch the partition table and OTA
  settings together.
* **Factory reset:** From **System** on the Web console, or long-press BOOT (GPIO61)
  for 5 s. What is cleared is in :ref:`minihub-factory-reset`.

Compiled in but disabled at the factory
---------------------------------------

Enable the adapter on the Web console under **Config** → **Adapters**, then save:

* :doc:`BLE Mesh <../ble_mesh>`: the Hub acts as a provisioner and can run with Wi-Fi STA.
* :doc:`Zigbee <../zigbee>`: the Hub acts as a coordinator with on-chip radio by default.
  Reach the console over Ethernet first, turn off Wi-Fi and BLE Mesh, enable Zigbee, and
  reload the Hub. To run with Wi-Fi or BLE Mesh, switch to an
  :ref:`external UART RCP <radios-rcp>` and rebuild.

Optional features that need a rebuild
-------------------------------------

Enable the options in ``menuconfig``, rebuild, and flash. Entry points are in
:doc:`../kconfig`.

* **Device connectivity:** :doc:`Thread border router <../thread>`,
  :doc:`Matter controller or bridge <../matter>`, :ref:`Modbus <modbus-config>`.
  Enable the matching adapter after flashing.
* **Recording:** With ``CONFIG_MINIHUB_RTSP_CAM``, RTSP streams can be recorded to a USB drive.
* **Remote access:** Join a :doc:`Tailscale <../tailscale>` tailnet.

Build
-----

From the repository root:

.. code-block:: bash

   ./tools/build_firmware.py -app minihub build

Product files are in :doc:`index`; creating a new product is in :doc:`../host_customization`.
