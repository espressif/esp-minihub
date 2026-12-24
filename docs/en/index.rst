MiniHub Programming Guide
=========================

:link_to_translation:`zh_CN:[中文]`

.. image:: ../_static/hero/hero.en.svg
   :align: center
   :alt: MiniHub — Host firmware that unifies multi-protocol devices on one Hub

MiniHub connects devices that use different protocols on a single Hub. Use the Web
console to manage devices, run local automation with rules and scenes, and integrate
other apps through the REST API, WebSocket, or MCP.

If you are new, read :doc:`/quick_start/introduction`, build and flash firmware per
:doc:`/quick_start/getting_started`, then open :doc:`/quick_start/web_console` to finish network setup and verify
devices.

Guide by task
-------------

* **Connect devices:** Confirm :doc:`/networking_and_remote_access/networking_and_routing` and :doc:`/device_connectivity/radios_and_access_overview`, then provision by
  protocol. For MQTT devices, see :doc:`/device_connectivity/mqtt`.
* **Understand device state:** Start with :doc:`/how_the_hub_works/points_and_adapter_configuration` for points, then
  :doc:`/how_the_hub_works/commands_and_state_updates` and :doc:`/how_the_hub_works/device_types_and_widgets`.
* **Configure automation:** Use :doc:`/local_automation/rules_engine` when conditions match, and call
  :doc:`/local_automation/scenes` when you need a grouped action.
* **Develop plugins or external apps:** Start at :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`, or open
  :doc:`/plugins_and_api/api_reference/index` for the API you call.
* **Customize and ship a product:** Pick a :doc:`reference product </products_and_field/host_products/index>`,
  then read :doc:`/products_and_field/host_customization`, :doc:`/products_and_field/deployment_and_production`, and :doc:`/products_and_field/hub_firmware_upgrade`.
* **Troubleshoot:** Use :doc:`/appendix/troubleshooting` by symptom, or check :doc:`/appendix/capacity_limits_and_defaults` and
  :doc:`/how_the_hub_works/on_device_persistent_storage`.

Upstream docs: `ESP-IDF Programming Guide <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/index.html>`_,
`ESP-Matter Programming Guide <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/index.html>`_.

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Quick start

   /quick_start/introduction
   /quick_start/getting_started
   /quick_start/web_console

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: How the Hub works

   /how_the_hub_works/host_architecture_and_runtime
   /how_the_hub_works/points_and_adapter_configuration
   /how_the_hub_works/commands_and_state_updates
   /how_the_hub_works/device_types_and_widgets
   /how_the_hub_works/on_device_persistent_storage

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Device connectivity

   /device_connectivity/radios_and_access_overview
   /device_connectivity/zigbee
   /device_connectivity/ble_mesh
   /device_connectivity/thread
   /device_connectivity/matter
   /device_connectivity/mqtt

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Networking and remote access

   /networking_and_remote_access/networking_and_routing
   /networking_and_remote_access/rainmaker
   /networking_and_remote_access/tailscale

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Local automation

   /local_automation/system_time
   /local_automation/rules_engine
   /local_automation/scenes

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Plugins and API

   /plugins_and_api/store_plugins/index
   /plugins_and_api/developing_minihub_with_ai_assistants
   /plugins_and_api/api_reference/index

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Products and field

   /products_and_field/host_products/index
   /products_and_field/host_customization
   /products_and_field/kconfig_options
   /products_and_field/pc_tools
   /products_and_field/security_model
   /products_and_field/deployment_and_production
   /products_and_field/hub_firmware_upgrade
   /products_and_field/versions
   /products_and_field/release_notes/index

.. toctree::
   :hidden:
   :maxdepth: 1
   :caption: Appendix

   /appendix/glossary
   /appendix/source_tree
   /appendix/built_in_device_types
   /appendix/built_in_parameters
   /appendix/weather_icons
   /appendix/capacity_limits_and_defaults
   /appendix/faqs
   /appendix/troubleshooting
   /appendix/contributing
