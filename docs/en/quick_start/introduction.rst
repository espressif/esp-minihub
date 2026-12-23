Introduction
============

:link_to_translation:`zh_CN:[中文]`

MiniHub is a multi-protocol IoT hub that runs on ESP32-S31. Developers manage devices
through the Web console and run local automation with :doc:`/local_automation/rules_engine` and :doc:`/local_automation/scenes`.
When the internet is down, local control still works on the LAN as long as device links
are up; operations that depend on cloud services need the WAN back.

How devices connect
-------------------

MiniHub Host firmware is built from shared Core components and built-in adapters.
Adapters talk to devices; Core maintains one :ref:`point <point>` per logical device and
routes control commands to the right adapter. For example, power and brightness for one
light are two parameters on the same point, not two devices.

The console renders controls from the :doc:`device type catalog </how_the_hub_works/device_types_and_widgets>` and the
parameters each point exposes. The console shares :doc:`/plugins_and_api/api_reference/rest_api` and the WebSocket
event stream with external apps. On-device :doc:`MCP </plugins_and_api/api_reference/mcp_api>` can expose the same
operations to AI assistants.

Choosing how to extend
----------------------

* **Extend an existing adapter or attach a cloud service:** Install a
  :doc:`Store plugin </plugins_and_api/store_plugins/plugin_overview>`. JSON config packs inject settings into an
  adapter; JavaScript modules call :doc:`/plugins_and_api/api_reference/js_plugin_host_api`. When the capability is already in
  firmware, installing a plugin does not require rebuilding the Host.
* **Change the board, partitions, or add a protocol stack:** Edit the
  :doc:`product configuration </products_and_field/host_products/index>` and rebuild. Zigbee, BLE Mesh, Matter,
  and Thread can be compiled into firmware; the reference product ships with those
  adapters off by default. When several stacks run together, also check
  :doc:`on-chip radio and external coprocessor limits </device_connectivity/radios_and_access_overview>`.

.. only:: not hide_l3

   Native modules call Host APIs through the :doc:`module ABI </plugins_and_api/api_reference/module_abi_elf_native_plugins>` and are
   not published as Store packages.

For a first run, follow :doc:`/quick_start/getting_started` to build, flash, and find the Hub address,
then open :doc:`/quick_start/web_console`. Reference products use plain HTTP; finish setup on a
trusted LAN, as described in :doc:`/products_and_field/security_model`.
