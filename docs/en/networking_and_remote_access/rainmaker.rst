RainMaker
=========

:link_to_translation:`zh_CN:[中文]`

The `ESP RainMaker <https://rainmaker.espressif.com/>`_ bridge registers the Hub as a
``Gateway`` node. The node includes Hub status and RainMaker devices mapped from
points. Cloud control goes through the MiniHub command path to the right adapter.
RainMaker uses its own cloud MQTT connection; it does not use the Hub :doc:`/device_connectivity/mqtt` broker.

Build and startup
-----------------

``CONFIG_MINIHUB_RAINMAKER`` defaults to ``n``. The RainMaker bridge is off by
default and only a stub is compiled when it is disabled. The ``rainmaker``
feature in the product profile only declares ``rainmaker.defaults`` (self-claim
and On-Network account mapping); it does not enable the bridge. To enable
RainMaker, use either of the following:

1. Enable ``CONFIG_MINIHUB_RAINMAKER=y`` in the product ``sdkconfig`` (for example,
   through ``menuconfig``).
2. Set ``MINIHUB_BUILD_RAINMAKER=1`` at build time. The build script writes
   ``CONFIG_MINIHUB_RAINMAKER=y`` into the saved ``sdkconfig``, then appends
   ``rainmaker`` and loads ``rainmaker.defaults``.

Once enabled, build and flash:

.. code-block:: bash

   MINIHUB_BUILD_RAINMAKER=1 ./tools/build_firmware.py -app minihub build

To disable RainMaker, turn off ``CONFIG_MINIHUB_RAINMAKER`` in the saved product
``sdkconfig``. You can also set ``MINIHUB_BUILD_RAINMAKER=0`` at build time to keep
``rainmaker`` and ``rainmaker.defaults`` from being auto-appended.

RainMaker starts asynchronously after local Web, adapters, and point registration.
``MiniHub ready`` means local services only; the bridge receives point events and
reports to the cloud after ``MQTT connected`` in the log.

Account binding (self-test only)
--------------------------------

.. warning::
   The On-Network binding flow below is for self-test and evaluation only. For
   production RainMaker products, contact sales@espressif.com for node flashing,
   certificates, and manufacturing flow. Do not rely on self-claim or unverified
   Proof-of-Possession (PoP) On-Network mapping in production.

These steps require ``CONFIG_ESP_RMAKER_ON_NETWORK_CHAL_RESP_ENABLE`` (enabled by
default when RainMaker is enabled):

.. container:: rainmaker-flow-row

   .. container:: flow-steps

      1. Build and flash the Host, then connect a network with Internet access per
         :doc:`/networking_and_remote_access/networking_and_routing`.
      2. On first boot, wait for self-claim. Confirm node ID from ``RainMaker Node ID:``
         and cloud link from ``MQTT connected``.
      3. Wait for ``On-Network user mapping READY``. The Hub exposes mapping on mDNS
         ``_esp_rmaker_chal_resp._tcp`` port ``8081``. Port ``80`` stays the MiniHub Web
         console.
      4. Join the LAN where the phone can discover the Hub over mDNS. In the ESP
         RainMaker app, add the device with **On-Network**.
      5. After mapping, the Hub and bridged points appear in the app account; the
         On-Network service then closes.

      Do not expose port ``8081`` on untrusted networks.

   .. only:: html

      .. raw:: html

         <div class="flow-embed">
         <iframe src="../_static/rainmaker/index.html" title="RainMaker app add-device flow"
                 style="display:block;width:100%;height:462px;border:0"></iframe>
         <p style="text-align:center"><a href="../_static/rainmaker/index.html" target="_blank">Open full screen</a></p>
         </div>

Device and parameter mapping
----------------------------

Each Hub point becomes one RainMaker device named from ``point_id``. Point type sets
the mapping:

.. list-table::
   :header-rows: 1
   :widths: 24 35 41

   * - Hub point type
     - RainMaker device
     - Parameters and control
   * - ``switch``
     - Standard Switch
     - ``power`` is writable; voltage, current, power, energy, temperature, and fault
       parameters in ``props.params`` are read-only; indicator parameters are writable
       when the instance is not ``access: "R"``.
   * - ``light``, ``light_strip``, ``fan_light``
     - Standard Lightbulb
     - ``power``, ``brightness``, and ``cct``, ``hue``, ``saturation``, ``intensity``
       when present.
   * - ``sensor_temp_humidity``
     - Standard Temperature Sensor
     - Temperature plus humidity and other supported sensor parameters on the point.
   * - ``sensor`` and other ``sensor_*``
     - Generic Sensor
     - Read-only exposure of humidity, CO2, PM2.5, pressure, illuminance, contact,
       motion, occupancy, smoke, tamper, water leak, and battery parameters present on
       the point.
   * - ``camera``
     - Camera
     - Writable ``power``; read-only ``Recording`` status.
   * - ``speaker``
     - Entertainment device
     - Power, volume, mute, play/pause, previous, and next. Volume scales between Hub
       0–100 and RainMaker 0–20.
   * - Other types
     - ``esp.device.*`` (Hub type suffix)
     - One RainMaker parameter per live name in ``props.params``. Widgets and ranges
       prefer the type catalog; cloud writes become generic ``set`` commands on the point.

Generic mapping and per-parameter fields honor instance ``access: "R"``. Standard device
power fields keep their own read/write rules. ``visible: false`` affects UI only, not
cloud mapping. Do not put credentials or other secrets in ``props.params``.

RainMaker device structure is built at point registration. Value changes stream up; if
parameter names are added or removed at runtime, have the adapter unregister and
re-register the point so the cloud structure rebuilds. Bridged device count is capped
by ``CONFIG_MINIHUB_MAX_POINTS``.

Bidirectional control and status sync
-------------------------------------

Standard switch commands map to ``turn_on`` or ``turn_off``; brightness and color
temperature map to ``set_brightness`` and ``set_color_temp``. Generic device parameters
and speaker transport/mute/volume use ``set``. Cloud widgets do not imply the adapter
supports the command.

After a successful command, the bridge often echoes the cloud value first; final state
follows point updates. Speaker transport controls do not echo commands; playback state
comes from the point.

On first MQTT connect or reconnect, the bridge reloads the full point list, removes
stale cloud devices, adds new points, and reports current values. While online,
``point.registered``, ``point.unregistered``, and ``point.updated`` drive adds and
updates. Rapid add/remove bursts merge structure reports about every second; value
reports are not batched.

Hub status and remote operations
--------------------------------

The RainMaker node also exposes a ``MiniHub Gateway`` device. It publishes firmware
version and, every 60 seconds, network interface, IP address, uptime, free heap, free
PSRAM, and bridged device count. ``Reboot`` is a writable trigger that reboots the Hub
immediately. Granting RainMaker account access should include this remote-management
surface in permission review.

Cloud OTA
---------

RainMaker OTA uses ESP RainMaker parameter OTA tied to MiniHub unified OTA state. When
``GET /api/ota`` shows ``source`` ``rainmaker``, the active upgrade is on that channel.
The Hub rejects RainMaker OTA while a local upgrade runs or when only one application
partition exists. Other upgrade paths are in :doc:`/products_and_field/hub_firmware_upgrade`.

Production and storage boundary
-------------------------------

RainMaker node ID, claim data, and MQTT credentials live in the ``fctry`` NVS partition
(``CONFIG_ESP_RMAKER_FACTORY_PARTITION_NAME``); see
:src:`application/minihub/partitions.csv`. Generic firmware uses 40 KiB for that
partition. Manufacturing flash, certificates, account ownership, and recovery need a
single design; partition table changes require a full reflash. See :doc:`/products_and_field/deployment_and_production`.
