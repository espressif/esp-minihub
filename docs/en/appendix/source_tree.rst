Source Tree
===========

:link_to_translation:`zh_CN:[中文]`

.. contents::
   :local:
   :depth: 2

Top level
---------

.. list-table::
   :header-rows: 1
   :widths: 24 76

   * - Path
     - Contents and purpose
   * - ``application/``
     - Per-product board settings, partition table, build options, and factory configuration.
       Select ``application/APP/`` with ``--app APP``; see :doc:`/products_and_field/host_products/index`.
   * - ``components/``
     - Shared Core, services, and adapters linked per product.
   * - ``configs/``
     - Shared configuration in ``minihub_manifest.yml`` (``_host_base``), build defaults under
       ``sdkconfig/``, and factory seeds such as ``adapters.json``, ``rules.json``, and
       ``scenes.json``. Product-specific files live in ``application/APP/configs/``; see
       :doc:`/products_and_field/host_customization`.
   * - ``cmake/``
     - ``minihub_bundle/`` imports components and registers Kconfig;
       ``minihub_product_assets.cmake`` picks product config and preinstalled plugins.
   * - ``tools/``
     - Build, pack, and publish scripts on the development machine; CLI details in :doc:`/products_and_field/pc_tools`.
   * - ``examples/plugins/``
     - Sample JSON config pack ``ble_mesh_pack`` and JavaScript modules ``color_bulb_js`` and
       ``meter_plug_js``. External plugin trees are listed in ``MINIHUB_PLUGIN_DIRS``.
   * - ``docs/``
     - Programming guide under ``en/`` and ``zh_CN/``, plugin SDK and templates under
       ``module_sdk/``, plus build extensions and static assets under ``_extensions/`` and
       ``_static/``.

``components/`` by role
-----------------------

.. image:: ../../_static/source_tree/component_map.svg
   :align: center
   :alt: MiniHub components grouped by role: core and services, device model and UI, Store and modules, radios, optional hardware

Core and services
    ``minihub_core/`` manages points, commands, and events. ``minihub_net/`` handles
    connectivity, ``minihub_hub/`` coordinates reload, and ``minihub_update/`` handles
    firmware and asset updates. ``minihub_agent/`` runs the on-device agent.
    ``minihub_claw/`` holds the C modules that MCP, the agent, and HTTP reuse compile.

Device model and UI
    ``minihub_device_widget/model/`` holds device type and parameter source tables;
    ``minihub_web/web/`` holds Web console sources. The rule engine and on-device MCP live
    in ``minihub_rules/`` and ``minihub_mcp_server/``.

Store and modules
    ``minihub_store/`` manages the plugin catalog and installation; ``minihub_module/``
    validates and loads modules; ``minihub_js/`` hosts QuickJS.

Radios
    ``minihub_adapter/`` registers adapters and arbitrates radios. Built-in protocol adapters
    are under ``minihub_protocol_adapters/``; see :doc:`/device_connectivity/radios_and_access_overview`.

Optional hardware
    Compiled only when needed: local UI on screened devices, RTSP pull and record, USB
    mass-storage mount.

.. only:: not hide_l3

   Native modules link against Host-exported symbol tables; ABI details are in
   :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

``tools/`` by task
------------------

Build and flash
    ``build_firmware.py`` calls ``sync_host_manifest.py`` to sync the product manifest, then
    invokes ESP-IDF with configuration composed by ``compose_sdkconfig.py``.
    ``gen_flash_binaries.py`` builds factory flash kits; ``publish_firmware.py`` publishes
    firmware.

Store modules
    ``new_store_module.py`` scaffolds a plugin. ``pack_store_module.py`` builds ``.mhub`` and
    calls ``sync_store_catalog.py`` to write each plugin's ``catalog.json``.
    ``build_store_modules.py`` can process plugins in batch. ``store_server.py`` starts the
    local deploy server so the Hub can query catalogs and download files.

.. only:: not hide_l3

   Out-of-tree cross-compile and validation: ``tools/build_plugin_standalone.py``,
   ``tools/check_plugin_sdk.py``, and ``tools/check_module_so_layout.py``.

Generated files
---------------

Edit sources, then run the matching script. Hand-edited generated files are overwritten on
the next run.

.. list-table::
   :header-rows: 1
   :widths: 52 48

   * - Path
     - Generator
   * - ``application/APP/main/idf_component.yml``,
       ``application/APP/main/adapters_setup.generated.c``,
       ``cmake/generated/minihub_components.cmake``
     - ``tools/sync_host_manifest.py``
   * - ``cmake/generated/sdkconfig_stacks.gen``
     - ``tools/build_firmware.py``
   * - ``ui_controls.json`` in the build tree; ``minihub_device_widget_gen.c``
       only when ``CONFIG_MINIHUB_DW_EMBEDDED_CSV=y``
     - ``components/minihub_device_widget/tools/gen_device_widget.py``
   * - ``components/minihub_module/include/minihub_abi_symbols.gen.h``
     - ``tools/gen_abi_contract.py``
   * - ``docs/_static/architecture/``
     - ``docs/_extensions/stage_architecture.py``

Paths on the device
-------------------

The ``storage`` image includes ``/data/config/devices.csv`` and
``/data/config/parameters.csv``. The Host merges them in memory at load time and does not
replace the on-disk sources with an embedded catalog. Other on-device paths and partitions
are in :doc:`/how_the_hub_works/on_device_persistent_storage`.
