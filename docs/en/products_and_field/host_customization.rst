Host customization
====================

:link_to_translation:`zh_CN:[中文]`

Custom products live under ``application/`` and share Core and adapters in
``components/``. Product folders and config files are described in
:doc:`/products_and_field/host_products/index`.

Step by step: create ``myhub``
-------------------------------

1. **Copy product sources**

   From the repository root:

   .. code-block:: bash

      mkdir application/myhub && git archive HEAD:application/minihub | tar -x -C application/myhub

   This example extracts :doc:`/products_and_field/host_products/minihub` from the current commit without
   local config, build output, or uncommitted edits.

   Change ``project(minihub)`` to ``project(myhub)`` in
   ``application/myhub/CMakeLists.txt``. Keep ``minihub_import.cmake`` and
   ``minihub_register_kconfig()``. Keep the project name stable after release.
   With external staging, the Host rejects OTA images whose project name differs.

2. **Choose board and build features**

   Edit ``application/myhub/configs/sdkconfig/app.yml``. ``board`` is passed to
   ``esp_board_manager``. Keep the ``board`` entry under ``features``, and set
   ``CONFIG_MINIHUB_BOARD`` in ``configs/sdkconfig/feature/board.defaults`` to the
   product board ID. The Store and upgrade requests send this ID; when empty, no
   ``board`` query parameter is sent.

   Pick network, partition, and peripheral features for your hardware. Stacks and
   radio modes are in :doc:`/products_and_field/kconfig_options` and :doc:`/device_connectivity/radios_and_access_overview`. After changing partitions,
   check the generated ``sdkconfig`` partition table file and OTA options.

3. **Adjust the product manifest**

   Keep ``extends: _host_base`` in ``application/myhub/manifest.yml`` and adjust
   component dependencies, board metadata, and partition table metadata as needed.
   Changing only ``board`` or ``partition_table`` in the manifest does not switch the
   build recipe. Default ``store_preinstall: []`` installs no plugins; preinstall
   steps are in :doc:`/products_and_field/deployment_and_production`.

4. **Set factory configuration**

   Set each adapter's ``enabled`` flag in ``application/myhub/configs/adapters.json``.
   Compiling a stack does not start its adapter. Add ``rules.json`` and ``scenes.json``
   when you need to override the repo defaults. Device types and widgets are defined in
   the catalog in :doc:`/how_the_hub_works/device_types_and_widgets`.

5. **Add product code (optional)**

   Put sources in ``application/myhub/main/`` and list them in that folder's
   ``CMakeLists.txt``, or add a product-specific component. Points, command routing,
   adapters, and networking are in :doc:`/plugins_and_api/api_reference/host_c_api`.

6. **Build and flash**

   .. code-block:: bash

      ./tools/build_firmware.py -app myhub -p PORT build flash monitor

   Replace ``PORT`` with the board serial port. First-time provisioning, login, and
   app-only flashing are in :doc:`/products_and_field/deployment_and_production`.

Switching build recipes (optional)
----------------------------------

When one product shares code and manifest but ships different boards or peripherals,
save one build recipe per SKU. If you only maintain one SKU, edit ``app.yml`` directly.

Example: product ``myhub`` has three recipes ``app1``, ``app2``, and ``app3``. Copy
``app.yml`` three times into ``variants/`` and adjust ``board`` and ``features`` in each.

.. code-block:: text

   application/myhub/configs/sdkconfig/
   ├── app.yml             # recipe read at build time
   └── variants/
       ├── app1.yml
       ├── app2.yml
       ├── app3.yml
       └── default.yml     # optional, for --restore

.. warning::

   Restore and variant switch overwrite the whole ``app.yml`` with no automatic backup.
   If you edited ``app.yml``, save those edits into the matching file under ``variants/``
   first.

**Full switch and rebuild (recommended)**

When moving from ``app1`` to ``app2``, back up or move the old ``sdkconfig`` so the
next build does not inherit stale options. ``configs/sdkconfig/local.overrides`` under the
product folder and repo root still apply. Review both files and comment out overrides
you no longer need. Precedence is in :doc:`/products_and_field/kconfig_options`.

From the repository root:

.. code-block:: bash

   # skip on first build
   if [ -f application/myhub/sdkconfig ]; then
       mv application/myhub/sdkconfig "application/myhub/sdkconfig.$(date +%Y%m%d_%H%M%S).bak"
   fi &&
   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh app2 && \
       ./tools/build_firmware.py -app myhub build

``myhub`` is the product folder name; ``app2`` is the variant name without ``.yml``.
The script copies ``variants/app2.yml`` over ``app.yml``. Use ``app1`` or ``app3``
instead of ``app2`` for other variants.

**Restore default recipe (optional)**

You do not need ``--restore`` before switching variants. To rebuild from the default
recipe, replace ``app2`` with ``--restore`` in the command above. To restore only
``app.yml``:

.. code-block:: bash

   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh --restore

- ``tools/test_lcd_ui_contract.py`` checks ``ui/**/*.json`` against
  ``components/minihub_lcd/ui_styles/<style>/ui_contract.json``. Every view path and action name the
  firmware reads must exist in the JSON. ``root.json`` must carry the version the
  contract expects. The device-slot count must match the template. A rename that
  the firmware does not know about fails ``idf.py`` configure, not the panel.
- ``CONFIG_MINIHUB_STORAGE_MIN_FREE_BYTES`` (checked in the Store install path)
  refuses a package that would eat the headroom the UI and device state need.

``--restore`` copies ``variants/default.yml`` to ``app.yml``. It does not reset
``sdkconfig`` or remember the last variant in use.

Board configuration
-------------------

Custom boards can live under ``application/myhub/boards/``. The build script calls
``esp_board_manager`` from ``board`` in ``app.yml`` and generates
``components/gen_bmgr_codes/``. Do not edit generated files. To generate manually from
the product folder:

.. code-block:: bash

   idf.py bmgr -c ./boards -b BOARD_NAME

Ethernet and the reference RGB LCD share pins. Turn off ``CONFIG_MINIHUB_NET_ETH``
before enabling ``CONFIG_MINIHUB_LCD_UI``. Display products need extra display and
touch components; copy :doc:`/products_and_field/host_products/minihub_lcd` as a separate product. Switching
only the ``minihub`` build recipe does not pull those dependencies in.

Custom Web and LCD UI
---------------------

**Web console:** Set ``CONFIG_MINIHUB_CUSTOM_WEB_SRC`` to a custom directory, for example
``application/myhub/web``. It replaces the default asset tree; files are not merged with
defaults. Details are in :doc:`/quick_start/web_console`.

**LCD UI:** With ``CONFIG_MINIHUB_LCD_UI``, the build script writes resources from
``components/minihub_lcd/ui/`` into the ``storage`` image. At boot the device loads from
``/data/ui/root.json``:

* ``assets`` lists theme, icons, templates, screens, and ``flows/main.json`` in load order.
  When you add a screen, add its file to ``assets`` and wire navigation in the flow.
* ``variants`` select copy per UI language. Chinese also needs
  ``/data/ui/fonts/minihub_sc.otf``.

When changing layout, keep view paths and action names required by
``components/minihub_lcd/ui_contract.json``. From the repo root, run
``python3 tools/test_lcd_ui_contract.py``. If you add actions the firmware does not
implement yet, update the firmware too.

You can refresh the full UI on the LCD without rebuilding the app (:doc:`/products_and_field/versions`).
During development, enable ``CONFIG_MINIHUB_DEV_FS_UPLOAD`` and upload single files with
``PUT /api/dev/fs/ui/`` plus a relative path (2 MiB cap per file). Reboot the Hub after
updates.
