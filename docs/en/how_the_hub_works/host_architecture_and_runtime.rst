Host architecture and runtime
=============================

:link_to_translation:`zh_CN:[中文]`

Host firmware consists of shared Core, built-in adapters, and services selected for
the product. Core manages points, routes commands, and dispatches events; it does
not call device protocols directly. The product decides which protocol stacks and
services are linked in; runtime configuration decides which adapters are enabled.

How the layers work together
----------------------------

.. image:: ../../_static/architecture/layered.svg
   :align: center
   :alt: User entry points send commands through Core to adapters; device state returns to the UI and rules engine via points and the event bus

Take controlling a Zigbee light as an example:

1. The Web console shows a switch from the lamp's :doc:`point </how_the_hub_works/points_and_adapter_configuration>` and
   :doc:`type catalog </how_the_hub_works/device_types_and_widgets>`. External apps can control the same lamp
   via :doc:`/plugins_and_api/api_reference/rest_api` or :doc:`/plugins_and_api/api_reference/mcp_api`.
2. Core looks up the command handler from the point's ``adapter`` field. The Zigbee
   adapter turns the command into a device operation; the Zigbee stack handles
   communication.
3. The adapter writes device state back to the point. The UI, rules engine, and
   plugins that subscribe to events update the display or run actions. Command
   delivery and confirming device state are two steps; see :doc:`/how_the_hub_works/commands_and_state_updates`.

Not every adapter registers device points. For example, a Thread border router
provides network connectivity; Matter-over-Thread devices are managed by the Matter
controller. The built-in MQTT broker forwards messages; a :doc:`JS plugin </plugins_and_api/api_reference/js_plugin_mqtt_host_api>`
parses messages and registers devices.

Startup sequence
----------------

The reference product boot flow is in :src:`application/minihub/main/main.c`:

1. Mount the :doc:`file system </how_the_hub_works/on_device_persistent_storage>`, initialize Core, read
   configuration, and register built-in adapters.
2. Load modules and merge JSON configuration packs into in-memory adapter
   configuration. The registry picks adapters to initialize from switches and
   :doc:`radio limits </device_connectivity/radios_and_access_overview>`.
3. Initialize networking and time sync, load rules and scenes, start the Web
   service and the enabled MQTT broker.
4. Start adapters, load JS scripts, then start adapter poll tasks.

The Web service starts before adapters. When the console opens, the device may
still be joining a network or syncing state.

Configuration changes and soft reload
-------------------------------------

After adapter configuration changes or a plugin install, the Hub can reload
configuration without rebooting the device. A full reload re-reads configuration,
merges configuration packs, reloads modules and adapters, then loads JS scripts,
rules, and scenes. Some radio adapters can keep running. Adapters that support
in-place sync can also refresh points alone; see :ref:`host-c-adapter`.

* :ref:`POST /api/hub/reload <rest-hub-reload>` waits until the reload finishes.
* :ref:`Save adapter configuration <rest-adapter-config>` requests a reload
  asynchronously by default. :ref:`MCP hub.reload <mcp-hub-reload>` only submits
  the request.

After a successful full reload, the Hub publishes ``hub.reloaded``. Clients should
re-fetch the point list when they receive the event; after reconnecting they
should query actively and must not assume pre-reload points still exist.

Choosing how to extend
----------------------

* To add configuration to an existing adapter, use a :doc:`JSON configuration pack </plugins_and_api/store_plugins/json_plugins_configuration_packs>`.
  To handle messages or call external services, write a :doc:`JS plugin </plugins_and_api/store_plugins/js_javascript_plugins>`.
* To add a low-level protocol stack, driver, or built-in service, :doc:`customize the Host </products_and_field/host_customization>`.
  Component paths are in :doc:`/appendix/source_tree`.
* To map devices to a cloud, enable :doc:`/networking_and_remote_access/rainmaker`. For remote access to existing
  services only, :doc:`/networking_and_remote_access/tailscale` provides an IP tunnel without translating the device model.

.. only:: not hide_l3

   Native modules reach services through :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins` and symbols exported by the Host; see :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.
