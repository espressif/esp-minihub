Zigbee
======

:link_to_translation:`zh_CN:[中文]`

The MiniHub Zigbee adapter runs as a coordinator: it forms and manages the Zigbee
network. After join, it registers one point per node. Entries in
``adapters.zigbee.devices[]`` do not replace joining devices to the network.

Build
-----

Open ``menuconfig`` from the repository root:

.. code-block:: bash

   ./tools/build_firmware.py --app minihub menuconfig

Under **MiniHub → Builtin Adapters → Zigbee**, enable **Enable Zigbee adapter**
(``CONFIG_MINIHUB_ZIGBEE_SDK``) to compile Zigbee into the firmware. Disable it when
Zigbee is not needed.

With Zigbee enabled, choose the radio under **Zigbee IEEE 802.15.4 radio**:

* **Native** (``CONFIG_MINIHUB_ZIGBEE_RADIO_NATIVE``, default) — on-chip radio. Use
  Ethernet uplink. With Wi-Fi STA or BLE Mesh enabled, the Host skips on-chip Zigbee.
* **UART Spinel RCP** (``CONFIG_MINIHUB_ZIGBEE_RADIO_UART_RCP``) — external
  co-processor; can run with Wi-Fi STA and BLE Mesh. Configure port and pins under
  **UART Spinel RCP** to match wiring.

Save, exit, and rebuild:

.. code-block:: bash

   ./tools/build_firmware.py --app minihub build

You can also build the UART RCP variant directly:

.. code-block:: bash

   MINIHUB_ZIGBEE_UART_RCP=1 ./tools/build_firmware.py --app minihub zigbee build

If ``sdkconfig`` explicitly disabled Zigbee, re-enable it in ``menuconfig`` first.
``MINIHUB_ZIGBEE_UART_RCP=1`` overrides a saved radio choice. To return to on-chip
radio, clear that variable and select **Native** in ``menuconfig``.

Build options take effect after reflash; see :doc:`/quick_start/getting_started` for flashing.

UART RCP wiring and probe
-------------------------

Wiring, default pins, and dual-RCP rules are in :ref:`radios-rcp`. Zigbee uses these
options to match the board:

``CONFIG_MINIHUB_ZIGBEE_RCP_UART_PORT``,
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_BAUD``,
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_RX_GPIO``, and
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_TX_GPIO``.

``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_WORKAROUND`` is on by default. The two retry
modes are independent:

* ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_POLL`` (default on) — retry every
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_POLL_INTERVAL_SEC`` seconds (default 60).
* ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ`` (default off) — use a dedicated sense
  pin, not UART RX or TX. Set the pin with
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ_GPIO`` (``-1`` disables interrupt).
  Default is active low; active high is also supported.

Runtime configuration
---------------------

1. In the Web console under **Config** → **Adapters**, enable Zigbee
   (``adapters.zigbee.enabled: true``). With on-chip radio, connect Ethernet first,
   then disable Wi-Fi, BLE Mesh, and on-chip Thread. Coexistence rules are in
   :doc:`/device_connectivity/radios_and_access_overview`.
2. Wait for the coordinator to form or restore the network. If devices use an install
   code, write install codes through the API below first.
3. On the **Overview** page, in the Zigbee group, choose **Allow joining** and follow
   the device instructions to join. Window state and mutex rules are in
   :ref:`radios-permit`.

REST (automation)
-----------------

Routes under ``/api/zigbee/`` exist only when ``CONFIG_MINIHUB_ZIGBEE_SDK`` is enabled.
Before examples, set ``HUB`` per :ref:`rest-login` and obtain ``cookies.txt``.

Install code
^^^^^^^^^^^^

``POST /api/zigbee/install_code`` takes two hex strings:

* ``ieee`` — 64-bit IEEE address; optional ``0x`` prefix; must not be zero.
* ``install_code`` — install code with checksum; decoded length must be 8, 10, 14, or
  18 bytes.

Join window
^^^^^^^^^^^

``POST /api/zigbee/permit_join`` opens a window for ``seconds``; values above 254 are
treated as 254. If a window is already open, another open request is rejected and
does not extend the timer.

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/zigbee/permit_join" \
     -H 'Content-Type: application/json' \
     -d '{"seconds":60}'

Remove device
^^^^^^^^^^^^^

Remove devices per :ref:`radios-remove`. If the device is offline or ignored the leave
request, reset it or use the device's own leave procedure before joining another
coordinator.

Control
-------

Control lights from device cards on the **Overview** page. Automation can send
``turn_on``, ``turn_off``, or ``toggle``, or control by parameter. Both requests below
turn a light on; use either style:

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/command" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"zigbee.zb_0a1b","cmd":"turn_on"}'

   curl -fsS -b cookies.txt -X POST "$HUB/api/devices/control" \
     -H 'Content-Type: application/json' \
     -d '{"device":"light","parameter":"power","value":true,"point_id":"zigbee.zb_0a1b"}'

.. _zigbee-device-info:

Device info and plugin association
----------------------------------

Each Zigbee node is one point. On registration, the adapter writes the node IEEE
address to ``props.ieee`` as ``0x`` followed by 16 hex digits.

After join, the coordinator reads the Basic cluster (``0x0000``) and writes fields on
the point:

* ``props.manufacturer`` — manufacturer name (``0x0004``).
* ``props.model`` — model identifier (``0x0005``).
* ``props.sw_version`` and ``props.hw_version`` — application and hardware version as
  decimal strings.

Read failures do not block join. Plugins that :ref:`associate devices <radios-owner>` by
manufacturer and model should wait until both fields are present.

Zigbee cluster to parameter mapping
-----------------------------------

The adapter picks a device type from the map, maps ZCL attributes into
``props.params``, and turns parameter writes into control commands. Parameter names and
widgets come from :doc:`/how_the_hub_works/device_types_and_widgets`.

Default file (in firmware)::

   components/minihub_zigbee/config/zigbee_cluster_map.json

Custom maps load in this order; later files override duplicate keys:

* ``/store/preinstall/zigbee_cluster_map.json`` — Store / factory preinstall
* ``/data/config/zigbee_cluster_map.json`` — on-device override

To add a device type that already has control commands and decoding in the adapter,
without editing ``zigbee_adapter.c``:

1. Add the type and parameters in ``devices.csv`` / ``parameters.csv``
2. Extend ``zigbee_cluster_map.json`` (or your override):

   * ``classify`` — map HA device ID, cluster capability (CAP), or both to the MiniHub
     ``type``
   * ``attrs`` — ``cluster`` + ``attr`` → parameter name, ``access``, ``report``
   * ``controls`` — parameter → ``on_off`` / ``move_to_level`` / ``write_attr``

The map can only select ZCL operations implemented in C. On/off control and attribute
write are supported today. The map allows Level Control ``move_to_level``, but the
stack returns ``NOT_SUPPORTED``. New ``report`` decode types need matching decode logic
in the stack or adapter.
