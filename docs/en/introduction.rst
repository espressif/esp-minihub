Introduction
============

:link_to_translation:`zh_CN:[中文]`

MiniHub is a multi-protocol IoT hub that runs on ESP32-S31. Developers manage devices
through the Web console and run local automation with :doc:`rules` and :doc:`scenes`.
When the internet is down, local control still works on the LAN as long as device links
are up; operations that depend on cloud services need the WAN back.

How devices connect
-------------------

MiniHub Host firmware is built from shared Core components and built-in adapters.
Adapters talk to devices; Core maintains one :ref:`point <point>` per logical device and
routes control commands to the right adapter. For example, power and brightness for one
light are two parameters on the same point, not two devices.

The console renders controls from the :doc:`device type catalog <device_widgets>` and the
parameters each point exposes. The console shares :doc:`api/rest_api` and the WebSocket
event stream with external apps. On-device :doc:`MCP <api/mcp>` can expose the same
operations to AI assistants.

Choosing how to extend
----------------------

* **Extend an existing adapter or attach a cloud service:** Install a
  :doc:`Store plugin <plugins/overview>`. JSON config packs inject settings into an
  adapter; JavaScript modules call :doc:`api/js_host`. When the capability is already in
  firmware, installing a plugin does not require rebuilding the Host.
* **Change the board, partitions, or add a protocol stack:** Edit the
  :doc:`product configuration <application/index>` and rebuild. Zigbee, BLE Mesh, Matter,
  and Thread can be compiled into firmware; the reference product ships with those
  adapters off by default. When several stacks run together, also check
  :doc:`on-chip radio and external coprocessor limits <radios>`.

.. only:: not hide_l3

   Native modules call Host APIs through the :doc:`module ABI <api/module_abi>` and are
   not published as Store packages.

For a first run, follow :doc:`getting_started` to build, flash, and find the Hub address,
then open :doc:`web_console`. Reference products use plain HTTP; finish setup on a
trusted LAN, as described in :doc:`security`.
