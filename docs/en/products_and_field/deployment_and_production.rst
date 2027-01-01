Deployment and production
=========================

:link_to_translation:`zh_CN:[中文]`

Use a full flash on a blank board, when switching products, or when the partition
layout changes. Generic firmware is available from
`MiniHub <https://minihub.espressif.com/>`_. To update only the application in the
field while keeping user config and installed plugins, use :doc:`/products_and_field/hub_firmware_upgrade`.

Release configuration
---------------------

``./tools/build_firmware.py -app minihub --release build`` loads
``configs/sdkconfig/feature/release.defaults`` and rewrites the saved ``sdkconfig``,
setting the app default log level, maximum log level, and bootloader log level to
Warning. You can also add ``release`` to ``features`` in the product ``manifest.yml``. This
does not enable secure boot or encryption.

Before production, review ``local.overrides`` in the product and repo, and the final
``sdkconfig``, and check Wi-Fi credentials, Bearer token, and factory adapter config per
:doc:`/products_and_field/security_model`.

Partition layout
----------------

Both ``minihub`` and ``minihub_lcd`` target 16 MB flash:

* **External staging (default):** Each product's ``partitions.csv`` gives the Host one
  ``ota_0`` slot (9.375 MiB). Vibe Mode copies the image from external media.
* **Internal dual-slot:** ``application/minihub/partitions_int.csv`` allocates 6 MiB each
  to ``ota_0`` and ``ota_1``, shrinks ``storage`` and ``modstore``, and keeps the
  ``vibe_mode`` factory partition. To use it, replace ``partitions_16m`` with
  ``partitions_16m_int`` in ``minihub`` ``manifest.yml`` and disable
  ``CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE``. ``partitions_16m_int`` only switches the partition
  table. If the product already has ``sdkconfig``, after rebuild confirm the partition file
  is ``partitions_int.csv`` and external staging is off. The new layout applies after a
  full flash. The upgrade flow is in :doc:`/products_and_field/hub_firmware_upgrade`.

Before release, check application and both LittleFS image sizes against the chosen table.
Partition roles:

* ``nvs``: network credentials, login and Store settings, Zigbee network data, and Vibe
  Mode handoff state.
* ``otadata``: boot slot selection.
* ``phy_init``: RF calibration data.
* ``vibe_mode``: factory recovery image. Reference products flash the Host app to ``ota_0``,
  not the factory slot.
* ``fctry``: RainMaker factory NVS.
* ``storage``: mounted as ``/data``; config, device assets, Web console, and optional LCD UI.
* ``modstore``: mounted as ``/store``; modules and local Store files.
  Installed JSON config packs live under ``/data/config/packs/``; see :doc:`/how_the_hub_works/on_device_persistent_storage`.

.. _factory-preinstall:

Factory-preinstalled plugins
----------------------------

List module IDs in ``store_preinstall`` in the product ``manifest.yml``. Both reference
products default to empty. Example preinstall of the in-repo JavaScript demo:

.. code-block:: yaml

   store_preinstall:
     - color_bulb_js

Point the build at plugin sources and rebuild from the repository root:

.. code-block:: bash

   export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins"
   ./tools/build_firmware.py -app minihub --release build

Preinstall ignores ``preinstall`` in the module manifest. After the build, confirm
``build/modstore_image/modules/color_bulb_js/`` contains ``module.json`` and ``main.js``,
then run a full flash or ``modstore-flash``. Seeing only a ``.mhub`` under
``build/modstore_image/files/`` does not mean the module was preinstalled.

.. only:: not hide_l3

   A normal ``build`` auto-pack skips native and hybrid modules. Native build and load
   requirements are in :doc:`/plugins_and_api/store_plugins/elf_native_plugins` and :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.

Pre-release checks
------------------

After a build, generate a software bill of materials (SBOM) and scan dependencies with
`esp-idf-sbom <https://github.com/espressif/esp-idf-sbom>`_:

.. code-block:: bash

   pip install esp-idf-sbom
   esp-idf-sbom create -o minihub.spdx application/minihub/build/project_description.json
   esp-idf-sbom check minihub.spdx

Results depend on component metadata and vulnerability databases. No known CVE match does
not mean custom code was reviewed. Use the repo ``.clang-tidy`` config and the build
``compile_commands.json`` for custom code:

.. code-block:: bash

   ./tools/build_firmware.py -app minihub lint
   ./tools/build_firmware.py -app minihub build --lint

Install a chip-matching toolchain with ``idf_tools.py install esp-clang``.

Factory flash
-------------

From the repository root, pick one flow and replace ``PORT`` with the target serial port:

.. code-block:: bash

   # full flash
   ./tools/build_firmware.py -app minihub -p PORT --release build flash

   # merged image for fixture programming
   ./tools/build_firmware.py -app minihub --release build merge

* ``flash`` writes each image from ``build/flasher_args.json``, including ``storage`` and
  ``modstore``; it does not erase the whole chip. To wipe existing NVS, handle that before
  flashing.
* ``merge`` produces ``application/minihub/build/minihub_merged.bin`` from the same args.
  Flashing the merged image from address ``0x0`` overwrites existing NVS. The merged image
  cannot be used for OTA.

When flashing a downloaded deploy folder instead of the local build, ``Firmwares/<chip>/<version>/flash_command.txt``
holds a ready-to-run esptool command: ``--port`` stays before ``write_flash`` (esptool v5 global
option; without it esptool scans every serial port) and ``--flash-mode`` / ``--flash-freq`` /
``--flash-size`` follow ``write_flash``. Pass the board port when generating the folder
(``gen_flash_binaries.py --port``, or ``tools/deploy.sh --flash-port``), otherwise replace ``<PORT>``
before running the command.

During development you can flash partitions separately. Each command stands alone:

.. code-block:: bash

   # write ota_0 only, keep /data and /store
   ./tools/build_firmware.py -app minihub -p PORT app-flash

   # replace all of /data (config, console, optional LCD assets)
   ./tools/build_firmware.py -app minihub -p PORT storage-flash

   # replace all of /store, including installed modules
   ./tools/build_firmware.py -app minihub -p PORT modstore-flash

``app-flash`` does not switch the boot slot. With A/B layout, if the device still boots
from ``ota_1``, updating ``ota_0`` alone does not run the new firmware.

First-time provisioning
-----------------------

After flashing, complete password setup and provisioning per :ref:`web-first-login`, then
:ref:`check adapters and devices <web-adapters>`. With a private deploy server, set a
custom URL in **MiniHub Store**, or configure via :ref:`rest-store-config`. Firmware
publish requirements are in :doc:`/products_and_field/versions`.

.. _minihub-factory-reset:

Factory reset
-------------

Confirm **Factory reset** on **System**, or long-press the product's factory-reset button
(``minihub`` defaults to BOOT for 5 s on GPIO61). Automation can POST
``{"confirm":true}`` to ``POST /api/system/reset``. The Hub clears the data below and
reboots without reformatting LittleFS:

* Default ``nvs``, including runtime Wi-Fi credentials, Store settings, and the admin
  password hash.
* ``adapters.json``, ``rules.json``, and ``scenes.json`` under ``/data/config/``.
* When the Store is enabled, also ``/data/config/packs/``, ``/store/modules/``, and
  ``/store/packs/``, including modules preinstalled to ``/store/modules/`` via
  ``store_preinstall``.

``/data/web/``, ``/data/ui/``, ``/store/preinstall/``, and the ``fctry`` partition are kept.
Tokens and Wi-Fi settings compiled into the application image are unchanged.

Factory JSON is written to ``storage`` on a full flash. After factory reset removes those
files, rules and scenes are empty on the next boot. When Wi-Fi STA is compiled in, Wi-Fi
is on by default and other built-in adapters are off. Reference factory config also enables
the MQTT Broker. Set the password again, provision the network, and check switches under
**Config** → **Adapters**. To restore shipped config or preinstalled modules, reflash
``storage`` or ``modstore`` respectively.
