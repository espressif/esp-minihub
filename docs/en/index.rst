MiniHub Programming Guide
=========================

:link_to_translation:`zh_CN:[中文]`

.. image:: ../_static/hero/hero.en.svg
   :align: center
   :alt: MiniHub — Host firmware that unifies multi-protocol devices on one Hub

MiniHub connects devices that use different protocols on a single Hub. Use the Web
console to manage devices, run local automation with rules and scenes, and integrate
other apps through the REST API, WebSocket, or MCP.

If you are new, read :doc:`introduction`, build and flash firmware per
:doc:`getting_started`, then open :doc:`web_console` to finish network setup and verify
devices.

Guide by task
-------------

* **Connect devices:** Confirm :doc:`networking` and :doc:`radios`, then provision by
  protocol. For MQTT devices, see :doc:`mqtt`.
* **Understand device state:** Start with :doc:`data_model` for points, then
  :doc:`data_flow` and :doc:`device_widgets`.
* **Configure automation:** Use :doc:`rules` when conditions match, and call
  :doc:`scenes` when you need a grouped action.
* **Develop plugins or external apps:** Start at :doc:`plugins/first_plugin`, or open
  :doc:`api/index` for the API you call.
* **Customize and ship a product:** Pick a :doc:`reference product <application/index>`,
  then read :doc:`host_customization`, :doc:`production`, and :doc:`ota`.
* **Troubleshoot:** Use :doc:`troubleshooting` by symptom, or check :doc:`limits` and
  :doc:`on_device_storage`.

Upstream docs: `ESP-IDF Programming Guide <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/index.html>`_,
`ESP-Matter Programming Guide <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/index.html>`_.

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Quick start

   introduction
   getting_started
   web_console

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: How the Hub works

   architecture
   data_model
   data_flow
   device_widgets
   on_device_storage

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Device connectivity

   radios
   zigbee
   ble_mesh
   thread
   matter
   mqtt

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Networking and remote access

   networking
   rainmaker
   tailscale

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Local automation

   time
   rules
   scenes

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Plugins and API

   plugins/index
   vibe_coding
   api/index

.. toctree::
   :hidden:
   :maxdepth: 2
   :caption: Products and field

   application/index
   host_customization
   kconfig
   tools
   security
   production
   ota
   versions
   releases/index

.. toctree::
   :hidden:
   :maxdepth: 1
   :caption: Appendix

   glossary
   source_tree
   devices_catalog
   parameters_catalog
   limits
   faq
   troubleshooting
   contributing
