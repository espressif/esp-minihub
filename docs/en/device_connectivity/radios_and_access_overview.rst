Radios and access overview
==========================

:link_to_translation:`zh_CN:[中文]`

The Zigbee and BLE Mesh adapters register one point per node; the Matter controller
registers one point per endpoint. Each point is one logical device; see
:doc:`/how_the_hub_works/points_and_adapter_configuration`. When choosing how devices attach, separate device protocols from
network services:

* :doc:`/networking_and_remote_access/networking_and_routing` — Wi-Fi STA is started by the ``wifi`` adapter. Ethernet does
  not use the Host radio.
* :doc:`/device_connectivity/thread` — The Border Router forwards IPv6 between the Thread network and the
  LAN. :ref:`Matter over Thread devices <matter-over-thread>` are managed by the
  Matter controller.
* :doc:`/device_connectivity/mqtt` — The built-in broker and loopback client move messages only; device
  points come from plugins.

Radio combinations
------------------

On-chip Zigbee and on-chip Thread share the Host IEEE 802.15.4 radio. They cannot
run together, and neither can run with Wi-Fi STA or BLE Mesh. Protocol stacks that
use an external UART Spinel radio co-processor (RCP) do not use the Host radio. The
adapter registry arbitrates adapters built into the firmware and enabled as follows:

.. list-table::
   :header-rows: 1
   :widths: 50 50

   * - Enabled adapters
     - Registry decision
   * - Wi-Fi STA + BLE Mesh
     - Start both.
   * - Wi-Fi STA or BLE Mesh (either or both) + on-chip Zigbee or on-chip Thread
     - Keep enabled Wi-Fi STA and BLE Mesh; skip on-chip 802.15.4 adapters.
   * - Wi-Fi STA or BLE Mesh (either or both) + UART RCP Zigbee or UART RCP Thread
     - Allow concurrent startup.
   * - On-chip Zigbee + on-chip Thread, with neither Wi-Fi STA nor BLE Mesh enabled
     - Keep the first-registered adapter (Zigbee on bundled products).
   * - On-chip Zigbee + UART RCP Thread, or UART RCP Zigbee + on-chip Thread
     - Both may start when Wi-Fi STA and BLE Mesh are off; otherwise skip the
       on-chip adapter.
   * - UART RCP Zigbee + UART RCP Thread
     - Both may start when each uses a different UART port and its own RCP. With the
       same UART port, keep the first-registered adapter (Zigbee on bundled products).

When the registry skips an adapter, it logs a ``radio mutex`` warning and does not
rewrite ``adapters.json``. Set ``enabled`` for a supported combination instead of
relying on arbitration to fix conflicts; plan radio use in the product design.
Bundled products initialize the Thread Border Router from ``adapters.thread.enabled``
before the registry starts adapters.

Build options and runtime switches
------------------------------------

* **Build time** — Wi-Fi STA, BLE Mesh, Zigbee, and Thread can all be compiled into
  the firmware (balance flash size against the stacks you need). Zigbee and Thread
  each choose on-chip radio (default) or UART RCP. Changing radio mode or UART port
  requires rebuild and reflash; see :doc:`/products_and_field/kconfig_options`.
* **Runtime** — In the Web console under **Config** → **Adapters**, set ``enabled``
  and save. For on-chip Zigbee, enable ``zigbee``, disable ``wifi``, ``ble_mesh``, and
  on-chip ``thread``, and use Ethernet for uplink. To switch from a running Zigbee or
  BLE Mesh setup to a conflicting stack, reboot the Hub after saving. A
  :doc:`/how_the_hub_works/host_architecture_and_runtime` soft reload can stop adapters but does not fully tear down the
  underlying stacks.

.. _radios-rcp:

External UART RCP
-----------------

1. Flash a compatible Spinel RCP firmware on the external chip (for example ESP32-C6
   or ESP32-H2); see ESP-IDF ``examples/openthread/ot_rcp``. Power both boards,
   common ground, Host TX to RCP RX, Host RX to RCP TX.
2. The Host defaults to UART1, 460800 baud, RX GPIO4, TX GPIO5. Match pins to the
   board wiring; baud rates must match on both sides. When Zigbee and Thread each use
   an external RCP, use one RCP, UART, and pin set per stack.
3. At build time, select UART RCP per :doc:`/device_connectivity/zigbee` or :doc:`/device_connectivity/thread`. If an
   ``sdkconfig`` already saved UART RCP options, clearing the environment variable
   alone does not switch back to on-chip radio; explicitly select native mode.

Zigbee and Thread probe for a Spinel response before startup by default. If no RCP is
found, that stack stays off and the Host keeps running. Both retry modes can be on:

* **Timed retry** (default on) — Interval from
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_POLL_INTERVAL_SEC`` or
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC``; default 60 s, range
  5–3600 s.
* **GPIO interrupt retry** (default off) — Enable
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ`` or
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ``, then set a dedicated sense pin with
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ_GPIO`` or
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO``. Default ``-1`` disables the
  interrupt. Do not use UART RX or TX pins.

.. _radios-permit:

Opening and closing join windows
--------------------------------

On the **Overview** page, in the Zigbee or BLE Mesh group, choose **Allow joining**.

* **Web console** — The window lasts 120 seconds; choose **Stop joining** to close
  early.
* **LCD** — The window lasts 60 seconds; choose **Stop** to close early.

Even with Zigbee on an external RCP, only one window can be open at a time. Close the
current window before switching protocol. Automation can query join state and open or
close windows through the :ref:`REST API <rest-radios>`.

After join: plugin association and firmware upgrade
-----------------------------------------------------

Joining Zigbee, BLE Mesh, or Matter devices does not require a plugin. After join, a
plugin can recognize supported devices from device info and add plugin association and
firmware-update metadata on existing points.

Viewing device info
~~~~~~~~~~~~~~~~~~~

On the **Overview** page, open a device card and choose **Details** for manufacturer,
model, and version. Adapters write device identity, manufacturer, model, and version to
top-level ``props`` fields; live parameters and controls go in ``props.params``. Point
IDs and node identifiers per protocol:

.. list-table::
   :header-rows: 1
   :widths: 18 46 36

   * - Access path
     - Auto point ID
     - Node identifier
   * - :ref:`Zigbee <zigbee-device-info>`
     - ``zigbee.zb_XXXX`` (``XXXX`` is the short address)
     - ``props.ieee`` — IEEE address
   * - :ref:`BLE Mesh <ble-mesh-device-info>`
     - ``ble_mesh.bm_XXXX`` (``XXXX`` is the unicast address)
     - ``props.uuid`` — device UUID
   * - :ref:`Matter <matter-device-info>`
     - ``{transport}.matter_n{node}_ep{ep}``
     - ``props.node_id`` — node ID shared by endpoints on the same node

None of these adapters set ``props.category``. A plugin can use that field for a
custom **Category** label. The Web console uses the first non-empty value among
``props.category``, ``props.product``, and ``props.product_name``. If all are empty, it
shows the type catalog name; for example ``light`` appears as **Light**.

.. _radios-remove:

Removing joined devices
~~~~~~~~~~~~~~~~~~~~~~~

On the **Overview** page, choose **Delete** on a device card. For automation, set
``HUB`` per :ref:`rest-login`, obtain ``cookies.txt``, resolve the real ``point_id``
from ``GET /api/points``, then call the unified remove API:

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/points/remove" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"zigbee.zb_0a1b"}'

A successful response means the point and its persistent registration on the Host are
gone. Per-protocol cleanup:

* :doc:`/device_connectivity/zigbee` asks the device to leave, then deletes NVS, configuration, and live
  point records on the Hub; it does not wait for leave confirmation on the device.
* :doc:`/device_connectivity/ble_mesh` removes node mapping, configuration, and live points on the Hub and
  tries to drop the node from the local provisioning database; it does not confirm the
  remote node was reset.
* :doc:`/device_connectivity/matter` deletes configuration for the selected endpoints and tries to unpair
  the whole Matter node, so other endpoints on that node that remain in configuration
  may also lose connectivity.

.. _radios-owner:

Associating devices with plugins
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A plugin associates a point by writing its adapter name into ``props.owner`` on an
existing point. For example, after a plugin matches a Zigbee light by manufacturer and
model:

* If that plugin adapter is enabled in ``adapters.json``, the card moves from the
  Zigbee group to the plugin's group.
* ``point_id`` and ``point.adapter`` stay the same; on/off commands still go through
  the Zigbee adapter.

JS plugins can use ``host.point.mergeProps()`` to update ``owner``, ``category``, or
``ota`` while keeping device identity and parameters. Do not re-register points or add
devices to Zigbee, BLE Mesh, or Matter ``devices[]`` through a
:doc:`JSON config pack </plugins_and_api/store_plugins/json_plugins_configuration_packs>`, and do not create a device list for
Thread.

Checking and upgrading end-device firmware
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A plugin decides whether new firmware applies using plugin configuration in
``adapters.json``, state in NVS, or vendor catalogs it fetches on a schedule. The Host
does not query vendor catalogs on the plugin's behalf. The plugin writes results into
``props.ota`` on the point. When ``props.ota.available`` is ``true``, the console shows
an upgrade entry. Showing the entry does not mean the adapter can transfer an image.

* Matter delivers updates through the OTA Provider (``0x0029``) using BDX to transfer
  the image. Build requirements are in :doc:`/device_connectivity/matter`.
* The Zigbee and BLE Mesh adapters do not transfer firmware images yet; upgrade
  requests return ``ESP_ERR_NOT_SUPPORTED``.

To start an upgrade over REST, POST ``point_id`` to ``POST /api/devices/ota``. If the
request omits an image path or URL, the Host prefers ``props.ota.file``, then
``props.ota.url``. Success only means the adapter accepted the request, not that the
device finished upgrading. Parameters are in :doc:`/plugins_and_api/api_reference/rest_api`. To upgrade Hub
firmware, see :doc:`/products_and_field/hub_firmware_upgrade`.
