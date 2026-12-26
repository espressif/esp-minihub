minihub_lcd
===========

:link_to_translation:`zh_CN:[中文]`

``application/minihub_lcd/`` is the display Host product for ESP32-S31-Korvo-1
(``esp32_s31_korvo1``), with an 800 × 480 RGB panel and a GT1151 touch controller.

Enabled by default
------------------

* **Networking:** Wi-Fi STA only. Configure Wi-Fi on the touchscreen or use the
  :doc:`provisioning SoftAP </networking_and_remote_access/networking_and_routing>`. Ethernet shares pins with the RGB panel
  and cannot run at the same time.
* **Touch UI:** The Brookesia shell shows device state, controls, rules, and scenes.
  Under **System** → **Adapters**, view versions and toggle adapters that expose switches.
* **Plugins:** Install JSON config packs and JavaScript plugins from the touchscreen or
  from **MiniHub Store** on the :doc:`Web console </quick_start/web_console>`. No plugins are
  preinstalled at the factory.
* **Messaging and external access:** Same as :ref:`minihub <minihub-default-features>`:
  :doc:`MQTT Broker </device_connectivity/mqtt>` (TCP 1883, anonymous allowed), :doc:`REST API </plugins_and_api/api_reference/rest_api>`,
  WebSocket events, and the :doc:`on-device MCP server </plugins_and_api/api_reference/mcp_api>`.
* **Firmware and UI upgrades:** :doc:`Firmware images </products_and_field/hub_firmware_upgrade>` stage on external media by
  default. Under **System** → **LCD UI update**, update resources under ``/data/ui/``
  separately (:doc:`UI bundle </products_and_field/versions>`); changes apply after reboot.
* **Factory reset:** :ref:`Factory reset <minihub-factory-reset>` on **System** in the Web
  console. GPIO61 factory-reset button is off by default.

Compiled in but disabled at the factory
---------------------------------------

* :doc:`BLE Mesh </device_connectivity/ble_mesh>`: can run with Wi-Fi STA. Enable on the touchscreen under
  **System** → **Adapters**, or on the Web console under **Config** → **Adapters**.
* :doc:`Zigbee </device_connectivity/zigbee>`: on-chip radio by default. When Wi-Fi STA or BLE Mesh is on,
  the Hub skips on-chip Zigbee. To keep Wi-Fi uplink, attach an
  :ref:`external UART RCP <radios-rcp>`, select Zigbee UART Spinel RCP in ``menuconfig``,
  and rebuild.

Optional features that need a rebuild
-------------------------------------

Enable the options in ``menuconfig``, rebuild, and flash. Entry points are in
:doc:`/products_and_field/kconfig_options`.

* **Device connectivity:** :doc:`Matter controller or bridge </device_connectivity/matter>`,
  :ref:`Modbus <modbus-config>`. Enable the matching adapter after flashing.
* **Recording:** RTSP recording (``CONFIG_MINIHUB_RTSP_CAM``) requires
  ``CONFIG_MINIHUB_USB_MSC``. Confirm the board supports USB host mode and attach a USB drive.
* **Remote access:** Join a :doc:`Tailscale </networking_and_remote_access/tailscale>` tailnet, or enable the
  default-off :doc:`ESP RainMaker </networking_and_remote_access/rainmaker>` bridge
  (``CONFIG_MINIHUB_RAINMAKER=y``) to control devices remotely after account binding.

The LCD product's ``lcd.defaults`` turns off Ethernet and Thread.
``CONFIG_MINIHUB_LCD_UI`` requires ``CONFIG_MINIHUB_NET_ETH`` off. For a Thread border
router, use :doc:`/products_and_field/host_products/minihub`.

Build and flash
---------------

The build recipe is in :file:`application/minihub_lcd/configs/sdkconfig/app.yml`.
Do not share ``sdkconfig`` with ``minihub``.

From the repository root, replace ``/dev/ttyUSB0`` with the board serial port, then
build and flash a blank board:

.. code-block:: bash

   ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor

Connect the Hub to Wi-Fi per :doc:`/networking_and_remote_access/networking_and_routing`, then open the Web console at the IP
printed in the serial log.
