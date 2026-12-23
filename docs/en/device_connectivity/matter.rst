Matter
======

:link_to_translation:`zh_CN:[中文]`

MiniHub uses the `Espressif Matter SDK <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/index.html>`_.
Pick one role at build time; runtime cannot switch roles:

* :ref:`matter-role-commissioner` (default) — Hub commissions Matter devices on Wi-Fi,
  Ethernet, or Thread and controls them through points.
* :ref:`matter-role-bridge` — Hub maps supported points to Matter endpoints for Google
  Home, Apple Home, and other platforms. The bridge itself joins over Wi-Fi or Ethernet.

.. _matter-build:

Configure role and build firmware
---------------------------------

With `ESP-IDF <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/index.html>`_ and
`ESP-Matter <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/developing.html>`_
ready, set ``ESP_MATTER_PATH`` at the MiniHub repo root and open ``menuconfig``:

.. code-block:: bash

   export ESP_MATTER_PATH=/path/to/esp-matter
   ./tools/build_firmware.py --app minihub menuconfig

1. Under **MiniHub → Builtin Adapters → Matter**, enable **Enable Matter stack**
   (``CONFIG_MINIHUB_MATTER_ADAPTER``).
2. Under **Matter role**, choose **Commissioner**
   (``CONFIG_MINIHUB_MATTER_ROLE_COMMISSIONER``) or **Bridge**
   (``CONFIG_MINIHUB_MATTER_ROLE_BRIDGE``).
3. Enable other stacks as needed; see :ref:`matter-over-thread` or
   :ref:`matter-bridge-build`.

Save, exit, and build:

.. code-block:: bash

   ./tools/build_firmware.py --app minihub build

The script picks the role from ``sdkconfig``. Check ``MINIHUB_MATTER_ROLE`` in the
build log: ``commissioner`` for controller, ``bridge`` for bridge. Explicit ``matter``
or ``matter_bridge`` on the command line overrides the role but cannot enable Matter
disabled in ``sdkconfig``. Stack selection rules are in :doc:`/products_and_field/kconfig_options`.

After flash per :doc:`/quick_start/getting_started`, enable Matter in the Web console under
**Config** → **Adapters** (``adapters.matter.enabled: true``).

.. _matter-role-commissioner:

Commissioner
------------

The commissioner builds on the `Matter Controller <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/controller.html>`_.
The build loads ``matter.defaults``, ``matter_memory.defaults``, and
``matter_ble.defaults``. Ethernet products also load ``matter_over_eth.defaults``,
enabling ``CONFIG_ENABLE_ETHERNET_TELEMETRY`` and disabling
``CONFIG_ETHERNET_NETWORK_COMMISSIONING_DRIVER`` so CHIP does not init the Ethernet PHY
twice. Without Thread compiled in, ``CONFIG_MINIHUB_NET_WIFI_STA`` selects CHIP's
``CONFIG_ENABLE_WIFI_STATION``.

.. _matter-over-thread:

Matter over Thread devices
^^^^^^^^^^^^^^^^^^^^^^^^^^

To deliver the Thread operational dataset over BLE to new devices, enable the
:doc:`Thread Border Router </device_connectivity/thread>` in ``menuconfig`` and choose a radio mode. Back
under **MiniHub → Builtin Adapters → Matter**, enable **Commission new Thread devices
over BLE** (``CONFIG_MINIHUB_MATTER_THREAD_VIA_BLE_COMMISSION``). External RCP wiring
and probe options are in :ref:`thread-rcp`.

``thread.defaults`` disables CHIP ``CONFIG_ENABLE_WIFI_STATION`` and
``CONFIG_ENABLE_ROUTE_HOOK``. MiniHub manages Wi-Fi; the OpenThread Border Router
supplies the lwIP route hook.

After flash, enable Matter and Thread under **Config** → **Adapters**. Before
commissioning, confirm ``ready`` and ``dataset_set`` are both ``true`` on the
:ref:`Border Router status API <rest-thread-status>`, and that the Hub uses the target
Thread network dataset. When the device is on-network and discoverable via DNS-SD, use
``network`` discovery instead of BLE dataset delivery.

Runtime configuration
^^^^^^^^^^^^^^^^^^^^^

When you add a device in the Web console, the Hub writes ``adapters.matter.devices[]``
automatically; prefill is not required. Manual registration of already-commissioned
endpoints uses this shape:

.. code-block:: JSON

   {
     "adapters": {
       "matter": {
         "enabled": true,
         "devices": [
           {
             "node_id": "2",
             "point_id": "wifi.matter_n2_ep1",
             "endpoint_id": 1,
             "transport": "wifi"
           }
         ]
       }
     }
   }

``node_id`` in config must be a string. Node 1 is reserved for the controller; device
node IDs start at 2. ``transport`` records how the end device connects, not the Hub
uplink. Matter over Thread endpoints also live in ``adapters.matter.devices[]`` with
``transport`` ``thread``. Do not add devices to ``adapters.thread.devices[]`` through a
pack. Fields are in :ref:`adapters-JSON`.

Commissioning in the Web console
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

1. On the **Overview** page, in the Matter group, choose **Add**, enter the pairing
   code, and leave node ID blank for auto assignment. Set endpoints per device docs;
   default is 1.
2. For new Wi-Fi devices, turn on the Wi-Fi option and enter target SSID and password.
   For new Thread devices, finish :ref:`matter-over-thread` setup first, then turn Wi-Fi
   off. If the dialog says only on-network devices are supported, you cannot commission
   a new Thread device there.
3. Choose **Add**. Cards show **Waiting to join** first, then device state after
   success. To abort, choose **Cancel joining** on the device card or group header.

REST (automation)
^^^^^^^^^^^^^^^^^

Set ``HUB`` per :ref:`rest-login` and obtain ``cookies.txt``. Pick one flow when adding
devices; do not call both endpoints in sequence:

* ``POST /api/matter/devices`` — :ref:`matter-commission-persist`, same as console
  **Add**.
* ``POST /api/matter/commission`` — pair only; does not write ``adapters.json`` or
  auto-register points.

Discovery
~~~~~~~~~

``discovery`` selects how to find and commission; ``transport`` records how the end
device connects. Both REST routes default to ``network``; all BLE modes require
``pairing_code``.

* ``network`` — DNS-SD only for devices already on the network; multi-admin commissioning.
* ``ble_wifi`` (alias ``first_time``) — Wi-Fi credentials over BLE. Empty SSID or password
  makes the Hub try its own Wi-Fi fields. If the end device uses another network, supply
  that network's credentials.
* ``ble_thread`` — Thread dataset over BLE; prerequisites in :ref:`matter-over-thread`.
* ``ble_ethernet`` — BLE discovery without Wi-Fi credentials or Thread dataset.

The Web dialog uses ``ble_wifi`` when the Wi-Fi option is on. When off, if
``GET /api/matter/status`` returns ``ble_thread: true``, it uses ``ble_thread``; else
``network``. The flag is compile-time support, not Border Router readiness.

Commission (pair only)
~~~~~~~~~~~~~~~~~~~~~~

``POST /api/matter/commission`` without ``node_id`` fixes node ID to 2 and does not
auto-assign. Pick a free node ID. Only ``network`` mode may use ``setup_pin`` instead of
``pairing_code``:

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/matter/commission" \
     -H 'Content-Type: application/json' \
     -d '{"node_id":2,"setup_pin":20202021,"discovery":"network"}'

For BLE Wi-Fi commissioning:

.. code-block:: JSON

   {
     "node_id": 2,
     "pairing_code": "MT:...",
     "discovery": "ble_wifi",
     "wifi_ssid": "YOUR_DEVICE_NETWORK",
     "wifi_password": "YOUR_DEVICE_WIFI_PASSWORD"
   }

**Response**

.. code-block:: JSON

   { "status": "started" }

``started`` means the job began, not the outcome. Cancel with ``cancel: true`` and
``node_id``; cancel all with ``{"cancel": true, "all": true}``. Success returns
``status: "cancelled"``.

.. _matter-commission-persist:

Commission and save device
~~~~~~~~~~~~~~~~~~~~~~~~~~

POST pairing code and endpoint list to ``POST /api/matter/devices``. To register an
already-commissioned device only, omit ``pairing_code`` and set existing ``node_id``;
response ``commission: "skipped"``.

.. code-block:: JSON

   {
     "pairing_code": "MT:...",
     "node_id": 2,
     "endpoints": [1],
     "discovery": "ble_thread",
     "transport": "thread",
     "merge": true,
     "reload": true
   }

* ``node_id`` — omit or below 2 for auto assign. Number or string in request; stored as
  string.
* ``endpoints`` — array or comma string ``"1,2"``; default ``[1]``.
* ``transport`` — ``wifi``, ``ethernet``, or ``thread``. Inferred from BLE discovery when
  omitted. With ``network`` and no transport, new point IDs use an ``Unknown`` prefix.
* ``merge`` — default ``true``; updating the same endpoint on an existing node keeps
  ``point_id``. New and merged entries get ``type`` ``light``; device type is not
  auto-detected.
* ``reload`` — default true; async Matter resync. ``reloaded`` in the response reflects
  the request flag, not completion.

With a pairing code, the Hub checks commissioning preconditions first. On failure it
does not write config; see ``commission`` and ``message``. After checks pass it writes
device entries with ``commission_phase: "waiting"`` and starts commissioning. Immediate
success response:

.. code-block:: JSON

   {
     "result": "ok",
     "node_id": 2,
     "synced": 1,
     "reloaded": true,
     "commission": "started"
   }

Track progress on ``GET /api/matter/status`` field ``commission``: ``idle``, ``running``,
``ok``, or ``failed``. On success ``commission_phase`` is cleared; on failure or
timeout it stays ``commission_phase: "failed"`` until removed in the console.
``CONFIG_MINIHUB_MATTER_COMMISSION_WAIT_MS`` sets timeout; default 300 s, range 60–900 s.

The example creates ``thread.matter_n2_ep1`` for node 2 endpoint 1. Confirm actual IDs
with ``GET /api/points`` before control or delete.

.. _matter-control-removal:

Control and removal
^^^^^^^^^^^^^^^^^^^

After CASE is up, control lights from device cards. OnOff cluster supports ``turn_on``,
``turn_off``, and ``toggle``. Example REST to turn on a Thread sample light:

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/command" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"thread.matter_n2_ep1","cmd":"turn_on"}'

For other parameters use ``set_param`` with string ``param`` and numeric ``value``, for
example ``{"param":"brightness","value":50}``. Write and read behavior is in
:ref:`matter-capability-map`.

Per :ref:`radios-remove`, delete removes config for selected endpoints only, but unpair
applies to the whole node. Other endpoints on that node may remain in config yet lose
connectivity. The Hub also tries to cancel commissioning. Success does not mean async
work finished or the remote device reset.

For Matter over Thread, stopping the Border Router or changing the dataset does not
replace unpairing. On delete, when the local Border Router is ready and the SRP server
is available, the Hub tries to clear matching SRP records.

When commissioning by pairing code, the Hub also tries to clear stale records if the
target node ID has no successful commission history. Use a free node ID when
commissioning other devices.

.. _matter-state-reporting:

Status reporting
^^^^^^^^^^^^^^^^

When ``/api/command`` submits OnOff to CHIP, the Hub writes the target value on the
point immediately. After a turn-on command, a card showing on does not prove the light
is on. Live state comes from attribute subscription reports.

The Matter adapter keeps one subscription per commissioned node covering attribute paths
from :ref:`matter-capability-map` (for example OnOff ``0x0006/0x0000``, Level
``0x0008/0x0000``, Color ``0x0300``, sensor clusters) for all endpoints of that node in
``adapters.json``. Subscriptions start at adapter ``start`` and after ``resync`` on new
nodes. After interruption, ``poll`` re-establishes them. OnOff reports set ``value`` to
``on`` or ``off`` on the endpoint. Numeric reports merge into ``props.params`` only when
the cluster has a ``sensors[]`` decode rule, preserving other parameters on the same
point. Built-in mapping decodes sensor clusters but not Level and Color readback yet.
While ``commission_phase`` remains on the device record, values and online state are not
updated.

Boolean reports use ``minihub_matter_set_attr_cb()``; numeric reports use
``minihub_matter_set_attr_typed_cb()``. Each callback slot allows one handler; the
Matter adapter registers at ``init`` and does not unregister.

Checking subscription state and report counts
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   curl -fsS -b cookies.txt "$HUB/api/matter/status"

.. code-block:: JSON

   {
     "ready": true,
     "last_error": "subscribe connect failed: Error CHIP:0x00000032",
     "subscriptions": [
       { "node_id": 2, "endpoints": [1], "live": true, "reports": 3 }
     ]
   }

* ``ready`` — controller ready; not every node online.
* ``live`` — subscription valid for the node; shared across its endpoints.
* ``reports`` — cumulative attribute callbacks for that node, including reads after
  subscribe; not device-initiated report count or point value change count. Not cleared
  on resubscribe; cleared when the subscription record is deleted or reused.
* ``last_error`` — latest controller error when non-empty. Not per-node; later actions may
  overwrite or clear it.

When subscribe setup fails, ``poll`` checks retry need about every minute. Minimum
backoff is 30 s but first retry is usually on the next poll. Sustained failure backs
off to about 2, 4, 8 minutes, capped at 10 minutes.

When a node's endpoint list changes, the adapter shuts down the old subscription
(``send_shutdown_subscription``) and subscribes with the new list. Deleting a node from
``adapters.json`` frees its subscription record. Re-commissioned devices may get a new
node ID.

Verifying device status reports
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

1. Confirm target node ``live`` is ``true`` on ``GET /api/matter/status``.
2. After the first attribute read, note point values from ``GET /api/points`` and
   ``reports`` from ``GET /api/matter/status``.
3. Change on/off on the device with a button or another controller. Do not call
   ``/api/command`` or reload the Hub during the test.
4. Query ``reports`` and point values again; counts should rise and values match the
   device.

Minimum and maximum report intervals requested by the controller are 5 s and 30 s; that
is not measured tap-to-card latency.

Limits
^^^^^^

* **Commissioning** — one device at a time.
* **Nodes and endpoints** — ``CONFIG_MINIHUB_MATTER_MAX_NODES`` (default 128, range
  16–1024) caps subscription table nodes and endpoint records the adapter loads. Up to
  16 endpoints per node subscribe; each endpoint is one global point; see :doc:`/appendix/capacity_limits_and_defaults`.
  Over-cap config entries are ignored with a log; a full table returns
  ``ESP_ERR_NO_MEM`` and ``last_error`` ``subscribe: table full``.
* **Attribute read** — after subscribe, the adapter calls ``minihub_matter_read_attrs()``
  for mapped attributes. ``ESP_ERR_NOT_FINISHED`` means results arrive asynchronously via
  attribute callbacks. Normal operation relies on subscriptions, not periodic attribute
  polling.
* **Online** — every 12 poll cycles the adapter sets ``online`` from subscription state;
  device reports also mark online. Before the first update, ``online`` reflects whether
  the controller was ready at registration; the device may show online while ``live`` is
  ``false``, ``reports`` is 0, and values are stale. Check ``subscriptions`` together.
* **Intermittently connected devices (ICD)** — not supported yet.
* **Event subscription** — MiniHub subscribes to attributes only; Matter events are not
  subscribed or forwarded.

.. _matter-capability-map:

Capability map
^^^^^^^^^^^^^^

At build time, ``components/minihub_protocol_adapters/adapter_matter/matter_map.json``
is compiled in. The adapter uses the map in both directions:

* **Device reports** — OnOff goes to point ``value``; numeric attributes match cluster
  and attribute ID, decode through sensors, and write ``props.params``.
* **Parameter control** — MiniHub parameter + value → ``controls[]`` → built-in write
  function selected by ``field`` → Matter command.

The file uses ``models[]``, ``classify[]``, ``params[]``, ``controls[]``, and
``sensors[]`` with standard parameter names. The Matter adapter uses only fields related
to attribute paths, parameter routing, control, and numeric decode.

Matter attributes are identified by cluster ID and attribute ID. LevelControl CurrentLevel
is ``0x0008/0x0000``. MiniHub names like ``power``, ``brightness``, ``temperature`` are
for ``props.params`` and ``set_param``. Point ``type`` is configured in
``adapters.matter.devices[].type``, not inferred from the map.

.. list-table:: Matter map fields used at runtime
   :header-rows: 1
   :widths: 14 22 42 22

   * - JSON section
     - Fields in effect
     - How they combine
     - Current limits
   * - ``models[]``
     - ``id``, ``cap``
     - ``id`` is Matter cluster ID; ``cap`` is the capability name for that cluster.
       ``params[]`` uses ``cap`` to resolve cluster ID. Example ``id: 0x0008``, ``cap:
       level`` maps ``level`` to LevelControl.
     - ``also``, ``client``, ``alias`` are not used at runtime.
   * - ``classify[]``
     - Not read
     - Point ``type`` comes from ``adapters.matter.devices[]``.
     - Defaults to ``light`` when ``type`` omitted.
   * - ``params[]``
     - ``param`` and ``prop`` or ``cap``
     - ``param`` is the MiniHub name. ``prop`` is cluster ID; ``cap`` resolves via
       ``models[]``. Fallback mapping cluster ID → parameter, e.g. ``0x0008`` →
       ``brightness``, when no tighter ``controls[]`` or ``sensors[]`` path matches.
     - Does not create ``props.params``; ``access`` and ``init`` not used at runtime.
   * - ``controls[]``
     - ``param``, ``model``, ``field``, ``attr``
     - ``model`` holds cluster ID; ``attr`` is attribute ID. Together they form
       subscribe/read paths and map to ``param``. ``set_param`` finds the entry by
       ``param`` and uses ``field`` to pick the write function.
     - Writable today: ``power``, ``brightness``, ``cct``. ``hue`` and ``saturation``
       writes not implemented. Level and Color numeric reports need ``sensors[]`` rules
       to update ``props.params``. ``kind`` and ``fallback`` not used at runtime.
   * - ``sensors[]``
     - ``property``, ``param``, ``attr``, ``scale``, ``min``, ``max``,
       ``bool_threshold``
     - ``property`` is cluster ID; ``attr`` attribute ID; ``param`` target in
       ``props.params``. Scaled as raw × ``scale`` clamped to ``min``–``max``; with
       ``bool_threshold``, result is raw greater than threshold.
     - First rule per cluster wins. ``signed`` is parsed but does not affect conversion
       today; sign comes from CHIP TLV. ``size`` is not read.

Built-in ``brightness`` in ``controls[]`` subscribes to ``0x0008/0x0000`` and allows
``set_param`` brightness writes, but built-in ``sensors[]`` has no LevelControl decode,
so CurrentLevel reports do not update ``props.params.brightness`` yet.

A temperature ``sensors[]`` entry maps ``0x0402/0x0000`` to ``temperature`` with
``scale: 0.01``. Raw ``2350`` becomes ``23.5`` in ``props.params.temperature``.

Map edits can add subscribe paths and numeric routing for clusters the adapter already
decodes; they cannot classify devices, prefill point parameters, or add new Matter
commands.

Load order: firmware map, then ``/store/preinstall/matter_map.json`` (modstore), then
``/data/config/matter_map.json`` (storage). Later files may replace ``models[]`` by
``id``, ``controls[]`` by ``param``, and ``params[]`` mappings for the same cluster.
``sensors[]`` only appends; lookup uses the first entry per cluster, so overlays can add
new sensor clusters but cannot replace built-in decode for an existing cluster. Restart
the Hub after overlay changes; soft adapter reload does not reload the map. Missing
optional files are ignored; JSON errors keep prior entries and log a parse warning. If the
built-in map fails to load, the adapter falls back to OnOff reporting only and numeric
parameters are unavailable.

``tools/test_capability_map.py`` checks JSON shape and standard parameter names but not
whether Matter write functions, subscribe paths, and decoders align. There is no
Matter-specific runtime consistency check for those relationships yet.

.. _matter-device-info:

Device info and plugin association
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Each registered Matter endpoint is one point. Endpoints on the same node share
``props.node_id`` — the commissioned or auto-assigned node ID as a decimal string.

After successful commissioning, the controller reads Basic Information (``0x0028``) on
endpoint 0 and writes on all endpoints of that node:

* ``props.manufacturer`` — ``VendorName``.
* ``props.model`` — ``ProductName``.
* ``props.sw_version`` and ``props.hw_version`` — software and hardware version strings,
  or decimal strings from version numbers when strings are missing.

Read failure does not block commissioning. Vendor, product, and version are not copied
into ``adapters.json``. Plugins :ref:`associating devices <radios-owner>` must set
``props.owner`` per target endpoint.

End-device firmware upgrade
^^^^^^^^^^^^^^^^^^^^^^^^^^^

Start upgrade with adapter command ``ota`` or ``start_ota`` and ``path``, ``file_path``,
or ``url``. The Host may also call ``minihub_matter_ota_offer``.

The Hub acts as OTA Provider (cluster ``0x0029``), notifying OTA Requestor (cluster
``0x002A``) on device endpoint 0 with ``AnnounceOTAProvider``. After ``QueryImage`` finds
an image, the device fetches it with BDX.

The image must be a Matter OTA file with header magic ``0x1BEEF11E``. For local files the
Hub serves the image over loopback HTTP to the BDX downloader; for HTTP/HTTPS URLs the
downloader fetches directly. Build must enable ``CONFIG_CHIP_DEVICE_ENABLE_DYNAMIC_SERVER``
and ``CONFIG_ESP_MATTER_OTA_PROVIDER_ENABLED`` (``matter.defaults`` enables them).

.. _matter-role-bridge:

Bridge
------

The Hub runs as a Matter server. Through an Aggregator endpoint it maps joined lights,
switches, curtains, and similar types (``light``, ``switch``, ``curtain``) to Matter
endpoints. Google Home, Apple Home, and other Matter controllers on the LAN control
them. Type mapping is in ``components/minihub_matter/model/matter_bridge_*.csv``. The
bridge role cannot commission other Matter devices.

.. note::

   MiniHub does not support the bridge joining a Matter fabric over Thread (Matter Bridge
   over Thread). Enabling the Thread Border Router does not change how the bridge joins.
   To commission Thread end devices, use the :ref:`commissioner role <matter-over-thread>`.

.. _matter-bridge-build:

Stacks for bridged devices
^^^^^^^^^^^^^^^^^^^^^^^^^^

After choosing **Bridge**, enable stacks for protocols you bridge under **MiniHub →
Builtin Adapters**. To bridge both :doc:`/device_connectivity/zigbee` and :doc:`/device_connectivity/ble_mesh` devices, set Zigbee
to **UART Spinel RCP**; wiring is in :ref:`radios-rcp`.

The build applies ``matter_bridge.defaults``, ``matter_memory.defaults``, and
``matter_ble.defaults``. Ethernet products use ``matter_over_eth.defaults``; Wi-Fi-only
products (for example ``minihub_lcd``) use ``matter_bridge_wifi.defaults``.

``CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT`` must be at least
``CONFIG_MINIHUB_MAX_POINTS + CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT + 1``. Default
is 64 points, 1 aggregator, 1 root endpoint → 66 endpoints. The build checks this
constraint.

Adding the Hub to a Matter controller platform
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

On the **Overview** page Matter group, choose **Open pairing**. Add the device in Google
Home or Apple Home using the QR code or manual pairing code from the console.

``GET /api/matter/status`` confirms role (``mode: "bridge"``), QR payload (``qr_code``),
manual code (``manual_pairing_code``), fabric count (``fabric_count``), and whether the
commissioning window is open (``commissioning_window_open``).

On LCD (``minihub_lcd``), the Matter area follows build role. Bridge mode shows
commissioning and bridge status; buttons **Open pairing** / **End pairing** (QR remains
on Web). Commissioner mode shows **Add** and directs pairing to the Web console.

After :ref:`rest-login`, automation can use:

* ``POST /api/matter/commissioning_window`` — open the window. Response may include
  ``qr_code`` and ``manual_pairing_code``. If ``result`` is ``pending``, poll status until
  ``commissioning_window_open`` is ``true`` before pairing on the platform.
* ``DELETE /api/matter/commissioning_window`` — close the window.
* ``POST /api/matter/fabric_reset`` — send ``{"confirm":true}`` to clear saved Matter
  commissioning data and reboot. Bridge role also clears saved point-to-endpoint mapping;
  after reboot, add the Hub to the Matter network again.

Failed writes return ``result: "error"`` and an ``error`` field. Reset without valid
confirmation returns HTTP 400.

Preserving bridge endpoints after reboot
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Each supported Hub point maps to one dynamic Matter endpoint. The bridge stores
``point_id`` to endpoint ID in NVS so Google Home and similar platforms keep recognizing
devices after reboot. Freed endpoints can be reassigned. Normal reboot does not clear Hub
Matter commissioning data.

Matter → Hub control
^^^^^^^^^^^^^^^^^^^^

When a Matter controller writes attributes, the bridge enqueues Hub commands executed
asynchronously. CHIP callbacks do not wait for cloud responses. The console updates
from ``point.updated`` on the Hub event bus.

* OnOff cluster maps to Hub ``turn_on`` and ``turn_off``.
* LevelControl ``CurrentLevel`` at minimum (1) does not mean off. When turning on, CHIP
  ``EffectCallback`` may set brightness to ``minLevel`` before ramping to ``OnLevel``.
  ``MoveToLevelWithOnOff`` to minimum still turns off through OnOff.
* While a light is off, the bridge ignores brightness writes and keeps brightness for
  the next on.

The bridge reports Hub point changes to Matter controllers. After a Matter switch
command, until Hub reports match the command target, the bridge does not forward switch
values that oppose the commanded state.
