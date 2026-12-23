FAQs
====

:link_to_translation:`zh_CN:[中文]`

Which changes require rebuilding the Host?
------------------------------------------

Rebuild the :doc:`Host product </products_and_field/host_customization>` when you change boards, partitions, or add a protocol stack not built into the firmware.
If the firmware already has the required capability, enable adapters or install plugins from the :ref:`console <web-adapters>`.
To replace only the web UI, follow :ref:`web-update`.

Do factory config changes affect deployed devices?
----------------------------------------------------

Not automatically. For example, the build prefers ``application/APP/configs/adapters.json`` when present,
otherwise ``configs/adapters.json``. At runtime the device reads ``/data/config/adapters.json``;
flashing only the application image does not replace that file. Change adapter switches in the console; automation should read the full configuration
and write it back as a whole; see :ref:`rest-adapter-config`.

How do I change parameter ranges for one device only?
-------------------------------------------------------

Override ``min``, ``max``, ``step``, or ``unit`` for the parameter in that device's ``props.params``.
To change defaults for a parameter across device types, edit ``parameters.csv``.
For new types or control changes, see :doc:`/how_the_hub_works/device_types_and_widgets`.

Where should vendor cloud integration go?
-------------------------------------------

Wrap the vendor cloud API as a :doc:`JavaScript plugin </plugins_and_api/store_plugins/js_javascript_plugins>` and pack it as ``.mhub``.
JSON config packs can only inject configuration into an existing adapter; they cannot call cloud APIs directly. Do not put vendor logic in Host Core.

.. _faq-store-install:

Can I install a plugin by uploading a .mhub file directly?
----------------------------------------------------------

You cannot upload a file through ``POST /api/store/install``. The Hub downloads plugins from the ``url`` in the store catalog entry.
For local plugin debugging, start a store server per :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`, then install from the console.
If install fails, see :ref:`Store refresh and install errors <trouble-store>`.

.. _faq-plugin-load:

Plugin is installed — why are there no new devices?
---------------------------------------------------

Installing a plugin is not the same as registering devices. JSON config packs are handled by the target adapter; JavaScript modules may only provide services.
If the plugin should add devices, check :ref:`plugin load logs <trouble-plugin>` first,
then :ref:`points and cards <trouble-cards>`.

.. only:: not hide_l3

   Module fails to load (load_guard)
   ---------------------------------

   Before loading a native module, the Host marks ``/store/modules/ID/.load_guard`` as ``loading``.
   If loading is interrupted and the mark is not cleared, the next boot skips that module. After you confirm and fix the load issue,
   clear the mark and reload with ``POST /api/modules``:

   .. code-block:: JSON

      { "id": "my_native", "clear_load_guard": true, "reload": true }

   Check that ``abi_version`` in ``module.json`` matches the Host and that the declared compatibility range
   includes the current Core API version. See :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Can a merged image be used for OTA?
-----------------------------------

No. Factory programming uses the merged image from ``build merge``;
firmware OTA uses the application image. See :doc:`/products_and_field/deployment_and_production` and :doc:`/products_and_field/hub_firmware_upgrade` respectively.
