Radios and access overview
==========================

:link_to_translation:`zh_CN:[中文]`

The bundled adapters map radio and IP traffic onto Core points. Developer logic —
associating a device, pulling a cloud catalog, marking the OTA-ready state — belongs in a
Store plugin on the **same** ``point_id``. One physical device is one point; a
second point looks to Core like a second device.

The Thread adapter runs an OpenThread Border Router. MQTT and Modbus are
configuration-only; see :doc:`data_model`.

The scarce resource is the Host SoC 2.4 GHz radio. Wi-Fi and BLE Mesh coexist on
it. On-chip Zigbee and on-chip Thread use that radio (IEEE 802.15.4). They are
not started while Wi-Fi or BLE Mesh is enabled, and they are not started
together. Zigbee or Thread on an **external UART Spinel RCP** (ESP32-C6 / H2,
etc.) does not use the Host radio, so it can run with Wi-Fi and BLE Mesh. When
both Zigbee and Thread use UART RCP, they coexist on different UART ports and do
not coexist on the same port (Zigbee starts and Thread does not). See
:doc:`zigbee` and :doc:`thread`.

* Wi-Fi or BLE Mesh together with on-chip Zigbee or on-chip Thread → the on-chip
  stack is not started; Wi-Fi and BLE Mesh stay
* UART RCP Zigbee and UART RCP Thread are outside that rule and can start with
  Wi-Fi and BLE Mesh
* On-chip Zigbee and on-chip Thread both ``enabled`` (no Wi-Fi, no BLE Mesh) →
  Zigbee starts and Thread does not
* Both Zigbee and Thread on UART RCP with the same UART port → Zigbee starts and
  Thread does not; different UART ports can start together
* An adapter that is not started is not initialized, publishes no points, is never
  polled, and a ``radio mutex`` warning is logged; ``adapters.json`` is not rewritten

Zigbee and Thread may both be linked. Which one runs is its ``enabled`` flag in
``adapters.json``. Neither Kconfig option has a ``depends on`` / ``select`` tie
to the other.

Wi-Fi STA is a Host adapter (``adapters.wifi``). Ethernet is started by
``minihub_net_init()``, is not an adapter, and never competes for the radio.

.. list-table::
   :header-rows: 1
   :widths: 50 50

   * - Enabled radio combination
     - Result
   * - Wi-Fi + BLE Mesh
     - OK
   * - Wi-Fi + Zigbee (native)
     - **Zigbee is not started**
   * - Wi-Fi + Zigbee (UART RCP)
     - OK (Zigbee is on the external chip)
   * - Wi-Fi + Thread (native)
     - **Thread is not started**
   * - Wi-Fi + Thread (UART RCP)
     - OK (Thread is on the external chip)
   * - BLE Mesh + on-chip Zigbee, or BLE Mesh + Thread (native)
     - **On-chip Zigbee or on-chip Thread is not started**
   * - BLE Mesh + Zigbee / Thread (UART RCP)
     - OK
   * - Zigbee (native) + Thread (native)
     - **Zigbee starts; on-chip Thread does not**
   * - On-chip Zigbee + Thread (UART RCP), or Zigbee (UART RCP) + on-chip Thread
     - OK (separate radios)
   * - Zigbee (UART RCP) + Thread (UART RCP)
     - OK on different UART ports; on the same port **Zigbee starts; Thread does not**
   * - Wi-Fi + BLE Mesh + on-chip Zigbee or Thread
     - **On-chip Zigbee / Thread are not started**; Wi-Fi + BLE Mesh stay

Identity, associate, OTA
------------------------

Overview cards skip identity fields (``manufacturer`` / ``uuid`` /
``node_id``, …). The detail page shows vendor / model / version. After associate,
if that plugin slot is ``enabled``, the card moves from the radio group to
``props.owner``; commands still use ``point.adapter`` (the radio Host).

.. list-table::
   :header-rows: 1
   :widths: 14 28 30 28

   * - Adapter
     - Hub point
     - Identity (Host)
     - OTA
   * - wifi
     - **no** device points (STA uplink)
     - —
     - —
   * - :doc:`zigbee`
     - ``zigbee.zb_XXXX``, one node one point
     - Basic 0x0004 / 0x0005, …
     - Stub (``NOT_SUPPORTED``)
   * - :doc:`ble_mesh`
     - ``ble_mesh.bm_XXXX``, one node one point
     - Composition CID/PID/VID;
       ``uuid``
     - Stub (Firmware Update /
       BLOB)
   * - :doc:`matter`
     - ``{transport}.matter_n{node}_ep{ep}``
       **per endpoint**
     - EP0 Basic Information;
       ``node_id``
     - CSA Provider ``0x0029`` +
       BDX
   * - :doc:`thread`
     - **no** device points
     - —
     - Use the Matter point

No radio has a Store demo in-tree: associate and OTA logic ship as
their own plugin on the same ``point_id``. Thread needs no such demo — its
end-devices are Matter points, so do not ship a ``thread_ota`` plugin.

Associate (``props.owner``) and the OTA readiness block (``props.ota``) are both
**plugin-side conventions** — no Host code writes either, and the Hub never
fetches a vendor catalog on a plugin's behalf. A plugin decides for itself when
a firmware update is ready (its own ``adapters.json`` keys, NVS state, a scheduled
fetch). Plugins pack via
``MINIHUB_PLUGIN_DIRS``; do **not** add them to public Host
``store_preinstall``.

End-device OTA REST: ``POST /api/devices/ota`` (:doc:`api/host_rest`). Hub
**firmware** update is a different path: :doc:`ota`.

Do not JSON-inject ``devices[]`` on ``zigbee`` / ``matter`` / ``ble_mesh``, and
do not invent a Thread device list. See :doc:`plugins/develop_json`.
