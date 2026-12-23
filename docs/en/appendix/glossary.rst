Glossary
========

:link_to_translation:`zh_CN:[中文]`

Product and firmware
--------------------

Host
    MiniHub firmware made of Core, built-in adapters, and supporting services. The hub
    device that runs it is the Hub.

Core
    Shared components across products. Core owns points, commands, and events without
    tying them to a protocol or device type.

Product
    A standalone build under ``application/``; the directory name is the product name (for
    example ``minihub``). A product defines board settings, the partition table, build
    options, and factory configuration; see :doc:`/products_and_field/host_products/index`.

SKU (stock keeping unit)
    A product variant you can ship on its own. Different SKUs may use separate product
    trees while sharing the same Core.

Firmware and image
    **Firmware** is the software the device runs. An **image** is a binary artifact used
    for flashing or verification, such as the application image in an OTA slot, a LittleFS
    image, or a merged flash image.

``HUB``
    A placeholder in ``http://HUB/``, not a hostname. Replace it with the IPv4 address from
    :doc:`/quick_start/getting_started`. In shell examples, ``$HUB`` is a variable set to the base URL
    including ``http://``.

Device model and automation
---------------------------

Adapter
    A component that connects a protocol or service, registers points, and handles device
    commands. Supplied by the Host or a plugin. Configuration: :ref:`adapters-JSON`.

.. _point:

Point
    Core represents one logical device as one point: ID, type name, summary value,
    parameters, owning adapter, online flag, and related fields. One physical device may
    contain several logical devices. See :doc:`/how_the_hub_works/points_and_adapter_configuration`.

``point_id``
    The unique ID of a point, often ``prefix.device_name`` (for example ``sim.js_kitchen``).
    Core requires a non-empty ID but does not mandate two segments. The prefix is chosen
    by whoever registers the point and need not match the adapter name. Rules, scenes, and
    control commands must use the registered ID.

Type
    A string that selects the device type catalog, such as ``light`` or ``switch``; not a
    transport protocol.

Parameter
    One attribute of a logical device. For example ``props.params.brightness.value`` is
    the brightness value. Instances may set access, visibility, range, step, and unit.
    Field list: :doc:`/how_the_hub_works/points_and_adapter_configuration`.

Device type catalog
    Maps device types to default presentation per parameter. The Host loads
    ``devices.csv`` and ``parameters.csv`` under ``/data/config/`` and merges them in
    memory. See :doc:`/how_the_hub_works/device_types_and_widgets`.

Widget
    A UI control that shows or edits a parameter value. The ``ui_element`` column in
    ``parameters.csv`` names the widget ID.

Associate
    Bind a registered point to a plugin adapter so the plugin handles device-specific
    behavior.

Rule
    When a trigger (``when``) matches and optional extra conditions (``if``) hold, run the
    actions in ``then``. See :doc:`/local_automation/rules_engine`.

Scene
    A named set of commands you can invoke as a unit. See :doc:`/local_automation/scenes`.

Event bus
    Publish-subscribe inside firmware. The Web service forwards events such as point
    updates to ``/ws/events``; WebSocket clients receive ``point.updated`` and similar
    events.

Plugins and deployment
----------------------

Store
    The on-device ``minihub_store`` subsystem and the server that supplies plugins. On the
    device, it refreshes the catalog and installs, upgrades, and removes plugins. See
    :doc:`/plugins_and_api/store_plugins/pack_and_deploy`.

Plugin packaging tier
    L1 is a JSON config pack for an existing adapter; L2 is a JavaScript module. Both can
    ship as ``.mhub`` in the Store. Tiers are not Host architecture layers. See
    :doc:`/plugins_and_api/store_plugins/plugin_overview`.

QuickJS
    The embedded engine that runs JavaScript modules. One QuickJS worker task serves all
    modules; blocking callbacks delay other modules. See :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`.

.. only:: not hide_l3

   L3
       A native module that includes a ``.so`` file; not published as a Store package.

   MHMD
       Header tag for native module images; magic ``0x4D484D44``.

   ABI
       Application Binary Interface: calling conventions and exported symbols between
       native modules and the Host. The module ``abi_version`` must match the Host; see
       :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

   ``core_api_min`` / ``core_api_max``
       Range of Core API versions a native module supports. At load time the Host checks
       ``MINIHUB_CORE_API_VERSION``, not the product firmware version. ``core_api_max`` of
       0 means no upper limit.

Deploy root
    On a development machine, the directory tree MiniHub uses to download published
    artifacts, default ``~/workspace/minihub_store``, with ``Stores/``, ``Firmwares/``,
    ``Assets/``, ``Webs/``, and ``LCD_UI/``, served by ``tools/store_server.py`` mainly for
    debugging.

Per-plugin catalog entry
    A ``catalog.json`` beside a ``.mhub`` file in the local deploy tree, describing one
    plugin. The deploy server aggregates entries on ``GET /api/catalog``; see
    :ref:`rest-deploy-index`.

Runtime and storage
-------------------

``storage`` partition
    LittleFS mounted at ``/data``, holding configuration, rules, scenes, type-catalog
    source tables, JSON config packs, and Web console files.

``modstore`` partition
    LittleFS mounted at ``/store``. Installed JavaScript modules live under
    ``/store/modules/``.

NVS
    Non-volatile storage. MiniHub uses ESP-IDF NVS for Wi-Fi credentials, the login password
    hash, and similar keys; see :doc:`/how_the_hub_works/on_device_persistent_storage`.

Hot reload
    Reload configuration, adapters, and modules without rebooting. Full reload and a single
    adapter soft reload differ in scope; see :doc:`/how_the_hub_works/host_architecture_and_runtime`.

Console (Web console)
    The browser UI MiniHub provides. See :doc:`/quick_start/web_console`.

MCP
    Model Context Protocol. :doc:`On-device MCP </plugins_and_api/api_reference/mcp_api>` exposes tools over HTTP to
    operate a running Hub; :doc:`plugin-author MCP on the dev machine </plugins_and_api/developing_minihub_with_ai_assistants>` exposes
    tools over standard I/O to create, validate, and pack plugins.
