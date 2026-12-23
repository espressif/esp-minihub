Host C API
==========

:link_to_translation:`zh_CN:[中文]`

The C interfaces below are for code linked into Host firmware. LAN clients use
:doc:`/plugins_and_api/api_reference/rest_api` or :doc:`/plugins_and_api/api_reference/mcp_api`; JavaScript plugins use :doc:`/plugins_and_api/api_reference/js_plugin_host_api`.

.. contents:: API sections
   :local:
   :depth: 1

.. _host-c-core:

MiniHub Core API
----------------

MiniHub Core provides the point registry, state store, event bus, and command
router. Each logical device maps to one ``minihub_point_t``; ``point_id`` is
``protocol.device``, and parameters live in ``props.params``.
``minihub_point_set()`` publishes ``point.updated`` only when ``value`` or
``props`` changes. Writes inside the debounce window update state immediately but
do not publish events or write history yet. See :ref:`point-events` for trailing
event delivery.

.. only:: not hide_l3

   Native ELF modules should call Core services through the Host vtable in
   :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Configuration persistence
~~~~~~~~~~~~~~~~~~~~~~~~~

``minihub_paths_data_root()`` returns the data root ``/data``. In ``minihub_config.h``,
``minihub_config_save_adapters()`` writes the full configuration to
``/data/config/adapters.json``. For HTTP read/write, see :ref:`rest-adapter-config`.

Points, events, and commands
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

When reading points, choose an API by ownership of the return value:

* ``minihub_point_get()`` returns an internal registry pointer. The pointer may
  become invalid after the point is removed or the Hub reloads.
* ``minihub_point_get_snapshot()`` copies one point. Call ``cJSON_Delete(snapshot.props)``
  when done.
* ``minihub_point_list()`` and list-by-type or list-by-adapter APIs copy ``props``
  for each entry. Call ``minihub_point_list_free(list, count)`` when done; do not
  free only the array.

.. include-build-file:: inc/minihub_core.inc

.. _host-c-adapter:

MiniHub Adapter API
-------------------

Adapters implement ``minihub_adapter_t``. Static adapters use ``REGISTER_ADAPTER(symbol)``
to place a pointer in a linker section. Reference products call
``minihub_adapter_register()`` from ``main/adapters_setup.generated.c`` according to
the manifest and build options; declaring the macro alone does not register the adapter.

``minihub_adapter_load_all()`` checks configuration and radio restrictions in
:doc:`/device_connectivity/radios_and_access_overview` before initialization. On first load, the registry passes only
eligible adapters their configuration subtree in ``init(config)``.
``minihub_adapter_start_all()`` checks radio conflicts again, then calls ``start()``
on eligible adapters.

While an adapter runs, the Host may call:

* ``poll()`` (optional): runs periodically.
* ``handle_command(cmd)``: handles commands routed to this adapter, including
  :ref:`rest-command`. ``parameter`` in ``cmd->params`` can name the instance
  parameter to update without registering one point per parameter.
* ``resync(config)`` (optional): republishes this adapter's points in place from
  new configuration without restarting the adapter.

When stopping and releasing an adapter, the Host calls ``stop()`` then ``deinit()`` if
implemented. On reload, ``minihub_adapter_stop_all()`` may keep Zigbee and BLE Mesh
adapters running. After configuration reload, the registry stops an adapter that is
disabled or no longer allowed by radio rules; adapters that keep running do not get
a second ``start()``.

The Host calls ``resync(config)`` via ``minihub_adapter_resync()``. HTTP and RPC handlers
should use ``minihub_hub_resync_adapter_async()`` so they do not wait on the lifecycle
lock held by ``poll()``.

When the async worker gets ``ESP_ERR_NOT_SUPPORTED`` or ``ESP_ERR_NOT_FOUND``, it falls
back to a full reload; other errors are logged only. A full reload unregisters points
for stopped adapters until they register again. The Matter adapter can use in-place
resync to keep commissioning cards visible.

Adapter registration and lifecycle
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. include-build-file:: inc/minihub_adapter.inc

.. _host-c-net:

Network C API
-------------

``minihub_net`` wraps Host uplink (Ethernet / Wi-Fi STA) initialization, IPv4
queries, and DNS diagnostics. Boot order and Kconfig: :doc:`/networking_and_remote_access/networking_and_routing`.

Persistent network configuration is in ``minihub_net_cfg.h``. HTTP changes use
:ref:`POST /api/net/config <rest-net-config>`.

.. only:: not hide_l3

   The native plugin ELF allowlist exports ``minihub_net_dns_probe`` and
   ``minihub_net_has_ip``. The other Host declarations below and ``esp_wifi_*`` are
   not exported to native plugins. See :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Network connectivity and diagnostics
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. include-build-file:: inc/minihub_net.inc

Network configuration persistence
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. include-build-file:: inc/minihub_net_cfg.inc
