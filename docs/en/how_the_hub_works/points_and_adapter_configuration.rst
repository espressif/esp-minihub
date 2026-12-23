Points and adapter configuration
================================

:link_to_translation:`zh_CN:[中文]`

**One logical device is one point.** For example, power and brightness for a kitchen
lamp are two parameters on the same point. One physical unit can expose several
logical devices: a Matter controller can register a point per endpoint; the Modbus
adapter registers one point per map entry even when a map spans several registers.

.. contents:: Point fields and protocol configuration
   :local:
   :depth: 2

Points, parameters, and summary
-------------------------------

Core represents different device types with the same ``minihub_point_t`` structure.
Below is an example point returned by :ref:`GET /api/points <rest-points>` (some
fields omitted):

.. code-block:: JSON

   {
     "point_id": "sim.js_kitchen",
     "type": "light",
     "adapter": "color_bulb_js",
     "value": "on",
     "online": true,
     "props": {
       "manufacturer": "Espressif",
       "category": "Color Bulb",
       "model": "Bulb-42",
       "sw_version": "1.2.0",
       "hw_version": "3",
       "ota": { "available": false },
       "params": {
         "power": { "value": true, "access": "RW" },
         "brightness": { "value": 80, "access": "RW", "max": 80 }
       }
     }
   }

* ``point_id`` is the unique point id in the Hub, usually written as ``protocol.device``.
  Rules and scenes reference devices by the full id. After migration, if ids change,
  update those references.
* ``type`` is the device type; it decides which default widgets the
  :doc:`type catalog </how_the_hub_works/device_types_and_widgets>` supplies. ``adapter`` is the adapter name
  that handles commands; it need not match the id prefix.
* ``online`` is connectivity. ``value`` is a string summary such as ``"on"``; it does
  not hold every parameter.
* ``props.params`` holds instance parameters. In the example, ``brightness.value`` is
  the current brightness, ``brightness.max`` sets this lamp's upper bound to 80, and
  ``access: "RW"`` means read/write. Do not create a separate
  ``sim.js_kitchen.brightness`` point for brightness. Field meanings are in
  Instance parameters below.

Point ids are at most 63 bytes; type and summary strings 31 bytes each; adapter
name 15 bytes; none include the terminating null. API declarations are in
:ref:`host-c-core`.

.. figure:: ../../_static/data_model/point_lifecycle.en.svg
   :alt: State flows from the device through the adapter into props.params; the user reads it on the Overview page, in rules and scenes; commands return to the device the same way
   :width: 100%

Instance parameters
-------------------

``props.params`` is an object keyed by parameter name. Each value must be an object;
it cannot be a bare boolean or number. The Web console also accepts an array with
``name``; newly registered points should use the object form.
Core does not validate these keys. The UI reads them to decide what to show and
which controls are writable.

Catalog ``parameters.csv`` supplies type-level style defaults. A matching key on
the instance overrides the default; omitted keys keep the catalog value.
``visible`` is decided only on the instance.

.. list-table::
   :header-rows: 1
   :widths: 18 82

   * - Field
     - Meaning
   * - ``value``
     - Live value of this parameter. It is not the same field as the point
       summary ``value``. When the widget is ``ui.toggle``, ``value`` is a
       boolean; when it is ``ui.slider``, ``value`` is a number; when it is
       ``ui.dropdown``, ``value`` is the currently selected item; when it is
       ``ui.text``, ``value`` is a string or a number. When the widget is
       ``ui.button``, a click sends one command. A toggle shows on or off from
       ``value``; a button does not become pressed or released from ``value``.
   * - ``access``
     - ``RW`` is read/write; ``R`` is read-only. When read-only, the UI shows
       the value and offers no control. When omitted, the UI uses
       ``style.access`` mapped from catalog ``properties``.
   * - ``visible``
     - When ``false``, the parameter stays on the point and the UI does not
       draw its row. Omitted or ``true`` shows it. This differs from setting
       the catalog widget to ``ui.hidden``: this field applies to this device
       only.
   * - ``ui_element``
     - Widget id. The six ``ui.*`` ids are listed in :doc:`/how_the_hub_works/device_types_and_widgets`.
       When the instance has this key, it wins over the catalog. For an unknown
       id, the Web falls back to a text input and the LCD falls back to a plain
       form row.
   * - ``min``, ``max``, ``step``
     - Numeric lower bound, upper bound, and step for a slider. When no widget
       name is present, the LCD draws a slider only if the instance supplies
       numeric ``min`` and ``max``.
   * - ``unit``
     - Unit shown beside the value, such as ``%``, ``K``, or ``ppm``.
   * - ``options``
     - Dropdown item array. Each item has ``value`` and ``labels``
       (``zh`` / ``en``). Overrides the catalog option list.
   * - ``requires``
     - Precondition for a writable control. A single parameter name, or an
       ``all`` / ``any`` / ``not`` object. See :doc:`/how_the_hub_works/device_types_and_widgets`.
   * - ``icon``
     - Small icon on that parameter row. Path rules match the device icon.
   * - ``css``
     - CSS class name added to the Web parameter row, not a stylesheet path.
       The LCD does not read this key.

One point can carry several parameters of different types. The air conditioner
below carries three: ``power`` is a boolean switch, ``target_temp`` is a slider
setpoint, and ``fan_level`` is a dropdown fan speed. A real product fills in
the parameter types it actually uses.

.. code-block:: JSON

   {
     "point_id": "sim.js_living_ac",
     "type": "air-conditioner",
     "props": {
       "params": {
         "power": { "value": true, "access": "RW" },
         "target_temp": {
           "value": 26,
           "access": "RW",
           "visible": true,
           "ui_element": "ui.slider",
           "min": 18,
           "max": 28,
           "step": 0.5,
           "unit": "°C",
           "requires": "power",
           "icon": "./images/devices/air-conditioner.svg",
           "css": "dw-target-temp"
         },
         "fan_level": {
           "value": "low",
           "access": "RW",
           "ui_element": "ui.dropdown",
           "options": [
             {"value": "auto", "labels": {"zh": "自动", "en": "Auto"}},
             {"value": "low", "labels": {"zh": "低", "en": "Low"}},
             {"value": "medium", "labels": {"zh": "中", "en": "Medium"}},
             {"value": "high", "labels": {"zh": "高", "en": "High"}}
           ],
           "requires": "power"
         }
       }
     }
   }

* ``target_temp.value: 26`` is the current setpoint. ``fan_level.value: "low"``
  is the currently selected item.
* ``access: "RW"`` allows adjustment. If written as ``R``, the UI only shows
  the value and offers no slider or dropdown.
* ``visible: true`` shows the parameter row. After it is changed to ``false``,
  rules and REST can still read the parameter, and the detail page no longer
  draws it.
* ``ui_element: "ui.slider"`` selects a slider; ``ui_element: "ui.dropdown"``
  selects a dropdown. The widget name on the instance wins over the catalog.
* ``min: 18``, ``max: 28``, and ``step: 0.5`` limit this air conditioner's
  setpoint to 18–28 °C in steps of 0.5. The range is narrower than the catalog
  default of 16–32.
* ``unit: "°C"`` shows degrees Celsius beside the value.
* ``options`` overrides the catalog fan-speed options. The UI shows the text
  in ``labels`` for the current language.
* ``requires: "power"`` means this writable control is disabled while power
  is off.
* ``icon`` sets the parameter-row icon.
* ``css: "dw-target-temp"`` adds that class name to the Web parameter row.

Widget ids are listed in :ref:`device-widgets-available`. Keys omitted on the
instance are filled in from the catalog. ``access``, ``visible``, and
``requires`` apply to writable controls. How the control is chosen and how
preconditions are judged is in :doc:`/how_the_hub_works/device_types_and_widgets`.

Device properties
-----------------

Adapters and plugins can add device information under ``props``. These fields sit
alongside ``params``.

* ``manufacturer``, ``model``, ``sw_version``, ``hw_version``: vendor, model,
  software version, and hardware version. For example, Zigbee reads device info from
  the Basic cluster, BLE Mesh uses CID, PID, and VID from Composition Data, and
  Matter reads from the Basic Information cluster.
* ``ieee``, ``uuid``, ``node_id``: identify Zigbee, BLE Mesh, and Matter devices
  respectively. These protocol ids do not replace ``point_id`` in commands.
* ``category``: display category name; ``product`` or ``product_name`` also work.
  It does not change device type or widgets.
* ``owner``: associated plugin. When that plugin's adapter is enabled, the console
  groups by it; commands are still handled by the original ``adapter``.
* ``ota``: upgrade information for end devices. ``available`` controls the upgrade
  entry; ``file``, ``url``, ``version``, and ``status`` describe image source and
  state; see :ref:`rest-device-ota`.

When updating properties, distinguish replace from merge:

* ``minihub_point_set()`` with a non-null props pointer replaces all of ``props``;
  with ``NULL`` it keeps existing props.
* ``minihub_point_merge_params()`` replaces all of ``props.params`` and keeps other
  top-level fields.
* ``minihub_point_merge_props()`` replaces only top-level keys present in the patch;
  it does not merge recursively. If the patch includes ``params``, supply every
  parameter you want to keep.

JS plugin APIs are in :doc:`/plugins_and_api/api_reference/js_plugin_core_host_api`. When clients are notified of state
changes is in :doc:`/how_the_hub_works/commands_and_state_updates`.

.. _adapters-JSON:

``adapters.json``
-----------------

``/data/config/adapters.json`` stores adapter configuration, not the live point list.
Keys under ``adapters`` match built-in adapter names or the ``adapter`` field in a
plugin manifest. The fragment below shows structure only; it is not the
:doc:`factory default </products_and_field/host_products/index>`:

.. code-block:: json

   {
     "adapters": {
       "wifi": { "enabled": true },
       "zigbee": { "enabled": false, "devices": [] },
       "mqtt_broker": { "enabled": true, "port": 1883 }
     }
   }

Set ``enabled`` explicitly to a boolean. The registry skips adapters with no entry
or with ``enabled`` set to ``false``. Omitting the field or using the string
``"false"`` does not reliably disable an adapter. Some services (such as the MQTT
broker) also require ``true``. Even when configuration enables an adapter, build
options and :doc:`radio limits </device_connectivity/radios_and_access_overview>` must still be satisfied.

On the Web console, open **Config** and edit **Adapters**. When writing through
:ref:`rest-adapter-config`, read the full document first and keep other adapters'
configuration. How JSON packs merge is in :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`.

.. only:: not hide_l3

   Native modules use their own adapter keys; see :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

Zigbee
~~~~~~

``adapters.zigbee.devices[]`` maps existing devices. The device table holds at most
16 entries. Steps to add devices are in :doc:`/device_connectivity/zigbee`.

* ``point_id`` and ``type`` are required. ``ieee`` is a hex string for the 64-bit
  IEEE address, with optional ``0x`` prefix. ``short_addr`` is the network short
  address; ``endpoint`` is the endpoint number, default 1.
* When ``type`` is ``sensor`` and ``kind`` is ``contact``, the entry is treated as
  an IAS Zone contact sensor. Other ``sensor`` entries use a ``caps`` bitmask;
  temperature and humidity are supported by default. Bits 0–5 mean switch, temperature,
  humidity, IAS Zone, electrical measurement, and energy metering in order.
* Manually configured non-``sensor`` entries are treated as switch capability;
  ``kind`` and ``caps`` are ignored.

.. _ble-mesh-config:

BLE Mesh
~~~~~~~~

``adapters.ble_mesh.provision`` sets provisioning policy. ``uuid_filters`` and
``bind_models`` may also sit at the top level of the adapter block; ``provision``
takes precedence for the same names.

* ``uuid_filters[]`` allows at most 8 entries. ``prefix_hex`` or ``hex`` is a UUID
  prefix; ``offset`` is the start byte (0–15). Offset plus prefix length must not
  exceed 16. When ``uuid_match_disabled`` is ``true`` or there is no valid filter,
  UUID is not restricted.
* ``bind_models[]`` allows at most 12 entries and adds models beyond the built-in
  bind set. ``model_id`` may be an integer or a string such as ``"0x1000"``;
  ``name`` and ``company_id`` are optional; SIG models default company id ``0xFFFF``.

``devices[]`` describes bound nodes; the device table holds at most 16 entries.
Each entry needs ``point_id``. ``uuid`` is 32 hex digits; ``unicast`` is the
unicast address; ``elem_num`` is the element count, default 1. Capability and type
are resolved in this order:

1. When ``models[]`` is present, the model list defines capability. Entries may be
   integers, hex strings, or model aliases listed in :doc:`/device_connectivity/ble_mesh`. When ``type``
   is omitted, the adapter infers type from capability.
2. Without ``models[]``, ``type`` is required; the adapter looks up mapped capability
   from type.
3. When no model is recognized, type cannot be inferred, or there is no mapped
   capability, the entry is skipped.

Thread
~~~~~~

:doc:`/device_connectivity/thread` stores the operational dataset in ``adapters.thread.dataset`` and
registers no device points. Without a valid dataset, confirm whether you should
join an existing network. Matter-over-Thread end devices are configured under
``adapters.matter``.

Matter
~~~~~~

Each item in ``adapters.matter.devices[]`` describes one endpoint. ``point_id`` is
required; ``type`` defaults to ``light``. ``node_id`` should be decimal or hex with
``0x`` prefix; node 1 is reserved for the controller. ``endpoint_id`` is an integer
0–65535, default 1. ``transport`` records how the device connects, such as
``wifi``, ``ethernet``, or ``thread``. Commissioning examples and capacity limits
are in :doc:`/device_connectivity/matter`.

MQTT
~~~~

:doc:`/device_connectivity/mqtt` uses ``adapters.mqtt_broker`` for listen port, authentication, and
connection limits. Device points are registered by plugins that handle MQTT messages.

.. _modbus-config:

Modbus
~~~~~~

Neither reference product enables ``CONFIG_MINIHUB_MODBUS`` by default. After
building Modbus in, set ``adapters.modbus.enabled`` to ``true`` and configure
gateways and maps under ``gateways[]``. ``poll_ms`` is the poll period, default
2000 ms; values below 500 ms use the default. At most 8 gateways and 64 maps
total across all gateways.

Each gateway is configured as follows:

* ``id`` is at most 31 bytes, defaulting to ``gw0``, ``gw1``, and so on.
  ``unit_id`` is the default slave address, default 1. ``timeout_ms`` defaults to 1000.
* When ``transport`` is ``tcp`` (default) or ``rtuovertcp``, ``host`` is required,
  at most 63 bytes; ``port`` defaults to 502. ``rtu_over_tcp`` and ``gateway`` also
  mean RTU over TCP.
* When ``transport`` is ``rtu`` (also ``rs485`` or ``serial``), configure
  ``uart_port``, ``tx_pin``, ``rx_pin``, and ``rts_pin``. ``baudrate`` defaults to
  9600; ``parity`` may be ``none`` (default), ``even``, or ``odd``; ``data_bits`` is
  5–8 (default 8); ``stop_bits`` is 1 or 2 (default 1).

Each ``maps[]`` under a gateway maps registers or coils to a point:

* ``point_id`` is required; ``type`` defaults to ``sensor``. ``unit_id`` overrides
  the gateway default slave address.
* ``fc`` selects the data area: ``coil`` or ``coils``, ``discrete`` or ``di``,
  ``input`` or ``ir``; other values are holding registers. ``address`` is the
  zero-based PDU address; ``count`` defaults to 1.
* ``datatype`` may be ``u16`` (default), ``s16``, ``u32``, ``s32``, or ``f32``.
  ``scale`` and ``offset`` scale read values, defaulting to 1 and 0. ``writable``
  ``true`` allows writes.
* When ``batch_as_props`` is ``true`` and ``count`` is greater than 1, raw batch
  values are also written to ``props`` as ``r0`` through ``r31``, at most 32 items.
