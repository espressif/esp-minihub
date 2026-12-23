Device types and widgets
========================

:link_to_translation:`zh_CN:[中文]`

The type catalog defines parameters and default widgets for a device class;
:doc:`points </how_the_hub_works/points_and_adapter_configuration>` describe which parameters a specific device actually
exposes. For example, the catalog lists brightness and color temperature for lights,
but a lamp that only reports brightness does not gain a color-temperature control.

* **Device of an existing type**: register a point with ``type`` and ``props.params``;
  no catalog edit is required.
* **One-device tuning**: set overrides such as ``visible``, ``access``, or range on
  instance parameters.
* **New type or shared style change**: edit the device-type and parameter source
  tables. A new type needs no new C struct in Core.

How widgets are chosen
----------------------

The Web console reads :ref:`the point list <rest-points>` and :ref:`the type catalog <rest-widgets>`,
then builds the detail page from device type and parameter name:

1. Show only parameters the instance provides and that are not ``visible: false``.
   ``ui.hidden`` does not create a control row. Hidden parameters remain on the point.
2. Prefer instance ``ui_element``, ``options``, access, range, step, and unit; use
   catalog defaults when missing. ``access: "R"`` shows the value only; writable
   controls also honor ``requires``.
3. When a type is unknown or a parameter is not listed for that type, the console
   still looks up generic styles by parameter name. If none match, the parameter
   name becomes the label and the best available control is used.

The power switch on overview cards is decided separately. Read-only or explicitly
hidden instance ``power`` does not show a switch. When the instance omits ``power``,
known types follow the catalog; unknown types check whether the summary is ``on``,
``off``, ``true``, or ``false``. Implementation:
:src:`dwHasPowerControl <components/minihub_web/web/js/device_widgets.js>`.

.. figure:: ../../_static/data_model/widget_styles.svg
   :alt: Shapes of parameter widgets: toggle, slider, dropdown, text, button, and hidden

Instance-level overrides
~~~~~~~~~~~~~~~~~~~~~~~~

Even when a parameter is not listed in ``parameters.csv``, declaring ``ui_element``
on the instance renders the matching control: Web and LCD read the control
description from the live point first and fall back to the catalog. The full
field list and complete example of ``props.params.NAME`` are in Instance
parameters in :doc:`/how_the_hub_works/points_and_adapter_configuration`. Rules that decide the widget:

* ``ui_element``: one of the six widget ids in ``ui_elements.csv``. Web maps it to
  the widget; LCD uses it for toggle, dropdown, and hidden, and derives a slider
  from ``min`` and ``max``.
* ``options``: ``{"value": ..., "labels": {"zh": ..., "en": ...}}`` items for
  ``ui.dropdown``; overrides the catalog list.
* ``min``, ``max``, ``step``, ``unit``: bounds for ``ui.slider`` (LCD needs both
  ``min`` and ``max`` to draw a slider).
* ``access``, ``visible``: ``R`` shows a read-only value; ``visible: false`` hides
  this instance only.

Unlike plugin ``devices.json`` (validated at build time), instance entries are live
data: an id outside the closed set is not rejected. Web falls back to a text input
and LCD to a plain form row. Keep catalog rows as type-level defaults rather than
adding one for a single product:

.. code-block:: json

   {
     "point_id": "zigbee.00124b0023456789",
     "type": "switch",
     "adapter": "zigbee",
     "props": {
       "params": {
         "state_l1": {
           "value": true,
           "access": "RW",
           "ui_element": "ui.toggle"
         },
         "power_on_behavior": {
           "value": "previous",
           "access": "RW",
           "ui_element": "ui.dropdown",
           "options": [
             {"value": "off", "labels": {"zh": "关闭", "en": "Off"}},
             {"value": "on", "labels": {"zh": "开启", "en": "On"}},
             {"value": "previous", "labels": {"zh": "上次状态", "en": "Previous"}}
           ]
         }
       }
     }
   }

The same override works for BLE Mesh vendor models and Matter private clusters.

Widget prerequisites
~~~~~~~~~~~~~~~~~~~~

``requires`` controls when writable widgets are disabled; it does not change
read-only parameters. A valid instance condition overrides the catalog default.
An empty value means no condition. A single parameter name ``power`` is equivalent
to ``{"all": ["power"]}``.

* ``all``: disable when any listed parameter is explicitly off.
* ``any``: disable when every listed parameter is explicitly off.
* ``not``: disable when any listed parameter is explicitly on. Use alone or with
  ``all`` or ``any``, for example ``{"all": ["power"], "not": ["child_lock"]}``.

``true``, ``1``, and ``on`` mean on; ``false``, ``0``, and ``off`` mean off. Values
that are missing or cannot be judged are neither on nor off. For example, with
``{"any": ["power", "indicator"]}``, if power is off but indicator state is unknown,
the control can still be used. Do not use ``all`` and ``any`` in the same condition,
and do not require and forbid the same parameter.

Icons
~~~~~

Set ``props.icon`` for a device icon. The Web console maps ``./images/x.svg`` to
``/img/x.svg``. Without it, use the type catalog icon; on load failure, fall back to
built-in glyphs. Small icons on parameter rows come from instance ``icon``. Web and
LCD icon paths are in :doc:`/how_the_hub_works/on_device_persistent_storage`.

Source tables
-------------

Source files live in ``components/minihub_device_widget/model/``:

* :download:`devices.csv <../../_static/catalog/model/devices.csv>`: types and their parameter lists; see :doc:`/appendix/built_in_device_types`.
* :download:`parameters.csv <../../_static/catalog/model/parameters.csv>`: default labels, widgets, and ranges; see :doc:`/appendix/built_in_parameters`.
* :download:`ui_elements.csv <../../_static/catalog/model/ui_elements.csv>`: widget identifiers validated at build time.
* :download:`services.csv <../../_static/catalog/model/services.csv>`: RainMaker system services reference.

Only the first two source tables are written into the ``storage`` image under
``/data/config/``. At runtime, tables merge by parameter name. Each table allows at
most 128 KiB, 24 columns, and 256 data rows. Headers are case-insensitive; parameter
names are case-sensitive. Quote fields that contain commas; double an embedded quote.

.. _device-widgets-available:

Available widgets
~~~~~~~~~~~~~~~~~

.. minihub-catalog:: ui_elements

``devices.csv`` — one row per device type
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The header must include ``device_id`` and ``parameters``; ``primary_param`` and
``image`` are optional and empty when missing. Column order is free:

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - Column
     - Meaning
   * - ``device_id``
     - Type id, such as ``light``. Plugin ``devices.json`` (if any) uses this as ``type``.
   * - ``parameters``
     - Comma-separated parameter names for the type, such as ``"power, brightness, cct"``;
       each name must exist in ``parameters.csv``.
   * - ``primary_param``
     - Parameter that summarizes the device; adapters may use it for a compact point
       ``value``. Empty means none; when set, it must be one of ``parameters`` or the
       generator and firmware reject the row.
   * - ``image``
     - Device icon file name relative to ``images/devices/``, such as ``light.svg``;
       empty uses the type default icon.

``parameters.csv`` — one row per parameter
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Parameter names are globally unique; there is no per-device override of the same
name. Only ``parameter`` and ``label_zh`` are hard requirements for the generator
and firmware; ``label_en`` supplies the English label and build checks both languages.
Other columns are found by name; missing or empty columns are treated as empty. Column
order is free:

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - Column
     - Meaning
   * - ``parameter``
     - Parameter name, such as ``brightness``; case-sensitive; used in ``devices.csv``
       and point ``props.params``.
   * - ``label_zh`` / ``label_en``
     - Chinese and English display names; the console picks one by language; see
       "Display language" below.
   * - ``data_type``
     - Value type (``Int``, ``Bool``, ``String``, ``Enum``, and so on) for control
       generation.
   * - ``properties``
     - Read or read/write (``Read`` or ``Read/Write``); sets read-only vs editable
       (maps to ``style.access``).
   * - ``min`` / ``max`` / ``step``
     - Numeric range and step for sliders; leave empty for non-numeric parameters.
   * - ``unit``
     - Unit such as ``%``, ``K``, or ``ppm``; shown beside the value.
   * - ``ui_element``
     - Widget shape; value must be in the ``ui_elements.csv`` set, such as
       ``ui.slider`` or ``ui.toggle``. The Web console draws CSS controls and LCD
       draws LVGL from this column.
   * - ``options``
     - JSON array for dropdown items; each item uses ``labels`` for per-language
       text; empty for non-dropdown parameters.
   * - ``description``
     - Help text; not shown on the card itself.
   * - ``css``
     - Extra CSS class name, not a stylesheet path. LCD ignores this column.
   * - ``requires``
     - Prerequisite for writable controls; see "Widget prerequisites" above.

Display language
~~~~~~~~~~~~~~~~

``GET /api/device_widgets`` returns the selected language in ``label`` and keeps
multilingual text in ``style.labels``. Non-empty query parameter ``lang`` wins;
``en`` (case-insensitive) selects English; any other value selects Chinese. When
omitted, ``Accept-Language`` containing ``zh`` selects Chinese; otherwise English.
When the chosen label is missing, fall back to Chinese, then to the parameter name.

To add a language, update CSV label columns, the generator's ``LABEL_COLS``,
firmware catalog parsing, Web ``dw_request_lang()``, and console language options
and strings.

Registering devices and updating the catalog
--------------------------------------------

Register a device of an existing type
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

JS plugins can call :doc:`host.point.register() </plugins_and_api/api_reference/js_plugin_core_host_api>` directly. When a
plugin uses ``devices.json`` for static devices, list only the parameters this device
needs:

.. code-block:: json

   {
     "device": "js_kitchen",
     "type": "light",
     "params": [
       { "name": "power", "init": true, "access": "RW" },
       { "name": "brightness", "init": 60, "max": 80, "requires": "power" },
       { "name": "cct", "init": 4000, "visible": false }
     ]
   }

``devices.json`` is the plugin descriptor; Core does not load it automatically. On
register, the plugin turns ``init`` into instance ``value`` and keeps overrides.
Describe several devices with an object array; examples are in
:src:`examples/plugins/color_bulb_js` and :src:`examples/plugins/meter_plug_js`.

.. only:: not hide_l3

   After native plugins change the descriptor, regenerate ``device_desc.gen.h``; do
   not edit the generated header by hand. See :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

Add or change a device type
~~~~~~~~~~~~~~~~~~~~~~~~~~~

1. Define new parameters in ``parameters.csv``, then add them to the target type in
   ``devices.csv``. Reuse existing parameters without redefining them. For new icons,
   add SVG files under ``components/minihub_device_widget/images/devices/``.
2. From the repository root, run
   ``python3 components/minihub_device_widget/tools/gen_device_widget.py --check``.
3. Flash the updated ``storage`` image at the factory. On deployed devices, update
   source tables incrementally through :ref:`rest-dev-catalog`, then verify with
   :ref:`rest-widgets`. Uploading CSV does not upload icons.

Catalog updates do not register points automatically and do not change protocol
parsing. When adding device capability, also check protocol mapping in
:doc:`/device_connectivity/zigbee`, :doc:`/device_connectivity/ble_mesh`, or :doc:`/device_connectivity/matter`.
