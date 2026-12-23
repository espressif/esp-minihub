BLE Mesh
========

:link_to_translation:`zh_CN:[中文]`

MiniHub acts as a BLE Mesh Provisioner: it adds nodes to the mesh, binds models, and
syncs state. Each recognizable node is one point. BLE Mesh provisioning is not the same
as pairing a Matter device over BLE.

Build
-----

Enable ``CONFIG_MINIHUB_BLE_MESH_SDK``. To build with the BLE Mesh stack explicitly:

.. code-block:: bash

   ./tools/build_firmware.py --app minihub ble_mesh build

Coexistence
-----------

BLE Mesh can run with Wi-Fi STA. For Zigbee or Thread as well, configure an external
UART RCP for those stacks; see :doc:`/device_connectivity/radios_and_access_overview`. Zigbee join and BLE Mesh provisioning
windows remain mutually exclusive.

Runtime configuration
---------------------

In the Web console under **Config** → **Adapters**, enable BLE Mesh
(``adapters.ble_mesh.enabled: true``). On the **Overview** page, in the BLE Mesh group,
choose **Allow joining** and put unprovisioned devices in unprovisioned state. Window
state is in :ref:`radios-permit`.

Device filters, model binding, and bound-node configuration are in
:ref:`BLE Mesh adapter configuration <ble-mesh-config>`. A JSON config pack can add
default filter and bind settings; see :src:`examples/plugins/ble_mesh_pack`. Do not add
nodes through a pack's ``devices[]``.

Capability map
--------------

At build time, ``components/minihub_ble_mesh/config/ble_mesh_map.json`` is compiled into
the firmware. It describes mapping with ``models[]``, ``classify[]``, ``params[]``,
``controls[]``, and ``sensors[]``, using standard parameter names from the parameter
catalog. The BLE Mesh adapter uses all five sections for identification, classification,
parameter initialization, control, and status decode.

The adapter reads Composition Data for model IDs, maps them to capabilities, then picks
a device type and builds ``props.params`` from capabilities and Sensor Property IDs.
Control and reports use the same standard parameters in reverse and forward directions.

.. list-table:: BLE Mesh map fields used at runtime
   :header-rows: 1
   :widths: 14 23 41 22

   * - JSON section
     - Fields in effect
     - How they combine
     - Limits or notes
   * - ``models[]``
     - ``id``, ``cap``, ``also``, ``client``, ``get``, ``alias``
     - ``id`` is the model ID from composition; ``cap`` is the capability for that
       model. ``also`` adds co-present capabilities; ``client`` and ``get`` name the
       client model and Get op for bind and read; ``alias`` is a public name for
       ``devices[].models[]``.
     - Models not listed yield no capability and do not enter bind/read flows.
   * - ``classify[]``
     - ``type``, ``priority``, ``any_caps``, ``all_props``, ``any_props``
     - Rules combine capabilities from ``models[]`` with Sensor Property IDs into point
       ``type``. When several rules match, higher ``priority`` wins.
     - If nothing matches, the adapter logs and increments an unclassified count; no
       point is registered.
   * - ``params[]``
     - ``cap``, ``prop``, ``param``, ``access``, ``init``
     - ``cap`` or ``prop`` maps a capability or Sensor Property ID to standard
       ``param``. The parameter must belong to the chosen ``type`` catalog entry to
       enter ``props.params`` with ``init`` and ``access``.
     - The map cannot invent models or sensor properties the node did not expose.
   * - ``controls[]``
     - ``param``, ``kind``, ``model``, ``fallback``, ``field``
     - ``param`` selects the MiniHub parameter; other fields select the write function,
       server model, and protocol field. ``fallback`` is used when ``model`` is
       unavailable, for example Lightness vs Generic Level.
     - Only write functions implemented in the adapter are allowed.
   * - ``sensors[]``
     - ``property``, ``param``, ``size``, ``signed``, ``scale``, ``unknown``,
       ``bool_threshold``, ``min``, ``max``
     - ``property`` is a Sensor Property ID; ``param`` is the target standard
       parameter. Other fields define raw length, sign, scale, unknown value, boolean
       threshold, and range; decode results go to ``props.params``.
     - Byte length and special values must match the Bluetooth SIG Sensor Property
       definition.
   * - ``report``
     - ``group``, ``period_s``, ``retransmit_count``, ``retransmit_ms``, ``ttl``
     - Configures node Publication and Hub client subscriptions for active status
       reports.
     - Publication and group subscribe are configured only after a valid ``report`` is
       loaded.

The map decides models to bind, client models that need AppKey binding, parameter
initial values, and control commands. For models the adapter already reads and writes,
you can add device types in JSON without firmware changes. ``provision.bind_models`` is
for extra bindings; packs append vendor models and do not replace built-in binds.

OEM can override without rebuild: place the same structure at
``/store/preinstall/ble_mesh_map.json`` (modstore image) or
``/data/config/ble_mesh_map.json`` (storage partition). Later files in that order override
only listed entries. A valid ``report`` replaces prior report settings; omitting it or
an invalid block keeps the previous settings.

``tools/test_ble_mesh_map.py`` checks the map against the widget catalog, control fields
the adapter uses, public model names, and SIG characteristic lengths; mismatches fail
the script. ``tools/test_capability_map.py`` checks JSON shape and standard parameter
names; it does not replace BLE Mesh-specific runtime consistency checks.

Device types
------------

Built-in ``classify[]`` matches nodes by priority:

* **Sensors** — by Sensor Property ID to ``sensor_temp_humidity``, ``sensor_air_quality``,
  ``sensor_illuminance``, ``sensor_occupancy``, or ``sensor_motion``. A temp/humidity
  sensor needs humidity (``0x0076``) and temperature (``0x004F`` or ``0x0075``).
* **Light** (``light``) — Lightness, CTL, HSL, or Level capability.
* **Switch** (``switch``) — OnOff capability when no higher-priority rule matched.

Not supported by the current BLE Mesh adapter:

* ``intensity`` — the ``light`` type catalog includes it, but Mesh lighting models have
  no matching command. The adapter does not initialize it; writes return
  ``ESP_ERR_NOT_SUPPORTED``.
* ``sensor_contact``, ``sensor_smoke``, ``sensor_tamper``, ``sensor_water``, ``pm25``,
  and ``speaker`` — no built-in map rules.
* ``battery`` — Generic Battery is not in the map yet.

Status sync
-----------

The Hub does not poll BLE Mesh nodes on a timer. Until a response or active report
arrives, the UI may show ``init`` values from the map; that is not live device state.

* **After first bind** — The Hub sends Get to bound models per ``client`` and ``get`` in
  the map. For Sensor Server it requests the sensor descriptor, then Sensor Get for all
  properties.
* **After Hub reboot** — The Hub re-reads state from model bindings stored in NVS. When
  sensor property IDs were saved, it sends Sensor Get directly without a descriptor read.
* **While running** — Set responses and node-initiated status update points. For
  example, after a wall switch press, OnOff Status updates switch state without another
  Get.

Active reporting
^^^^^^^^^^^^^^^^

Hub client models subscribe to group ``report.group``. After model binding, the Hub
sends Config Model Publication Set so the node publishes status to that group. When
``report`` is first enabled, reprovision joined nodes or resend that message to them. A
Hub reboot alone does not refresh node publication config.

Default ``report`` in ``ble_mesh_map.json``:

.. code-block:: json

   {
     "report": { "group": "0xC001", "period_s": 30, "retransmit_count": 2,
                 "retransmit_ms": 200, "ttl": 3 }
   }

If no layer provides a valid ``report``, the Hub does not configure publication or
subscribe to a status group; sync is from Get/Set responses only.

Field values:

* ``period_s`` — ``0`` disables periodic publish. Non-zero values must be exact in 1–63
  steps of 1 s, 10 s, or 600 s. For example 70 s is valid, 64 s is not.
* ``group`` — must be a group address.
* ``retransmit_count`` — 0–7; when retransmit is on, ``retransmit_ms`` must be a
  positive multiple of 50.
* ``ttl`` — 0–127; 255 uses the node's default.

If a model returns invalid publication parameters, the Hub retries once with period 0.
After success, the model can still publish on state change.

REST (automation)
-----------------

Provisioning window
^^^^^^^^^^^^^^^^^^^

``POST /api/ble_mesh/permit_provision`` exists only when BLE Mesh is compiled in. If the
stack is not running, opening the window tries to start it. ``seconds: 0`` closes the
window and aborts provisioning in progress.

If provisioning is still active when the window expires, the Hub extends the window by
30 seconds once. If provisioning still does not finish after the extension, the Hub
aborts and closes the window. For example with ``seconds`` 60, the window may stay open
about 90 seconds.

Before examples, set ``HUB`` per :ref:`rest-login` and obtain ``cookies.txt``.

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/ble_mesh/permit_provision" \
     -H 'Content-Type: application/json' \
     -d '{"seconds":60}'

Remove device
^^^^^^^^^^^^^

Remove nodes per :ref:`radios-remove`. The Hub tries to clean the local provisioning
database; success does not mean the remote node reset. To join another mesh, reset the
node per device instructions.

Radio / provisioning status
^^^^^^^^^^^^^^^^^^^^^^^^^^^

``GET /api/radio/provision`` works even when BLE Mesh is not compiled in.
``ble_mesh_available`` means the firmware includes BLE Mesh; ``ble_mesh_running`` means
the stack is running. ``ble_mesh_provisioning`` is also ``true`` while the provisioning
window is open; it does not mean a specific node started provisioning.

Control
-------

After binding, control with ``POST /api/command`` and the Hub ``point_id`` (OnOff:
``turn_on`` / ``turn_off`` / ``toggle``). See :doc:`/plugins_and_api/api_reference/rest_api`.

.. _ble-mesh-device-info:

Device info and plugin association
----------------------------------

Each BLE Mesh node is one point. When UUID is known at registration, the adapter writes
``props.uuid`` as 32 hex digits without a ``0x`` prefix.

When Company Identifier (CID) in Composition Data Page 0 is non-zero, the adapter also
sets:

* ``props.manufacturer`` — ``Espressif`` when CID is ``0x02E5``, else ``0xNNNN`` for
  other non-zero values.
* ``props.model`` — Product Identifier (PID) as ``0xNNNN``.
* ``props.sw_version`` — Version Identifier (VID) as ``0xNNNN``.

Plugins can :ref:`associate devices <radios-owner>` by UUID or manufacturer and product
identifiers.
