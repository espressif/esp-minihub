minihub_lcd
===========

:link_to_translation:`zh_CN:[中文]`

``application/minihub_lcd/`` is the display Host product. It carries multiple
board definitions and switches the build target with the recipes under
``configs/sdkconfig/variants/``:

* Default recipe (``variants/esp32_s31_korvo1.yml``): ESP32-S31-Korvo-1
  (``esp32_s31_korvo1``), with an 800 × 480 RGB panel, a GT1151 touch controller,
  and the ``halo`` UI style by default.
* ``zx7`` recipe (``variants/zx7d00ce30s_102460.yml``): ZX7D00CE30S-102460
  (``zx7d00ce30s_102460``), with a 1024 × 600 RGB888 panel, a GT911 touch
  controller, and LEDC backlight. Every UI style (``aurora`` / ``cobalt`` /
  ``halo`` / ``obsidian``) is authored at its 800 × 480 design resolution and
  the build expands it to the target panel.

Both board definitions live under :file:`application/minihub_lcd/boards/`. The
build script runs ``esp_board_manager`` for the ``board`` named in the active
``manifest.yml`` and generates ``components/gen_bmgr_codes/``. Delete the old
``sdkconfig`` automatically when switching recipes so the previous board's
config is not reused; ``--list`` shows the board and hardware parameters of
each recipe. To select a board for a single build without editing
``manifest.yml``, set ``MINIHUB_BOARD=<board>``; the build also removes a saved
``sdkconfig`` that belongs to another board.

Enabled by default
------------------

* **Networking:** Wi-Fi STA only. Configure Wi-Fi on the touchscreen or use the
  :doc:`provisioning SoftAP </networking_and_remote_access/networking_and_routing>`. Ethernet shares pins with the RGB panel
  and cannot run at the same time.
* **Touch UI:** The Brookesia shell shows device state, controls, rules, and scenes.
  The default style follows the board recipe (``halo`` on Korvo-1,
  ``obsidian`` on ZX7). Under **System** → **Adapters**, view versions and
  toggle adapters that expose switches.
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

The build recipe (``board`` and ``features``) is in
:file:`application/minihub_lcd/manifest.yml`. The manifest only lists the shared
``- lcd``; the build auto-selects ``feature/lcd_<board>.defaults`` from ``board:``
(``feature/lcd_esp32_s31_korvo1.defaults`` for Korvo-1 and
``feature/lcd_zx7d00ce30s_102460.defaults`` for ZX7) for panel size, colour
depth, backlight and default UI style. The
``configs/sdkconfig/variants/esp32_s31_korvo1.yml`` and
``configs/sdkconfig/variants/zx7d00ce30s_102460.yml`` files provide the
per-board ``board``/``features`` overlays. Do not share ``sdkconfig`` with
``minihub``.

From the repository root, replace ``/dev/ttyUSB0`` with the board serial port, then
build and flash a blank board.

Korvo-1 (default recipe):

.. code-block:: bash

   ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor

ZX7 (switch to the ``zx7`` recipe — the script clears the old ``sdkconfig``
automatically — then build; restore the default recipe afterwards):

.. code-block:: bash

   MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --list
   MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh zx7d00ce30s_102460
   ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor
   MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --restore

Or select ZX7 for one build with ``MINIHUB_BOARD`` without editing
``manifest.yml``:

.. code-block:: bash

   MINIHUB_BOARD=zx7d00ce30s_102460 ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor

Connect the Hub to Wi-Fi per :doc:`/networking_and_remote_access/networking_and_routing`, then open the Web console at the IP
printed in the serial log.
