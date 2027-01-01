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

2. **Choose board, features, and components in one manifest**

   Edit ``application/myhub/manifest.yml``. Keep ``extends: _host_base`` and adjust
   ``board``, ``features``, component dependencies, ``partition_table``, and
   ``store_preinstall`` there: this file is the single source of truth for the build
   recipe. ``board`` is passed to ``esp_board_manager``. Keep the ``board`` entry under
   ``features``. The board name is written directly into ``CONFIG_MINIHUB_BOARD`` in
   ``cmake/generated/minihub_board.defaults``; the Store / OTA board ID is that
   ``board`` name itself. The Store and upgrade requests send this ID; when empty,
   no ``board`` query parameter is sent.

   Pick network, partition, and peripheral features for your hardware. Stacks and
   radio modes are in :doc:`/products_and_field/kconfig_options` and :doc:`/device_connectivity/radios_and_access_overview`. After changing partitions,
   check the generated ``sdkconfig`` partition table file and OTA options. Default
   ``store_preinstall: []`` installs no plugins; preinstall steps are in
   :doc:`/products_and_field/deployment_and_production`.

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

When one product shares code and component dependencies but ships different boards or
peripherals, save one board/features overlay per SKU under ``variants/``. If you only
maintain one SKU, edit ``board`` and ``features`` in ``manifest.yml`` directly.
Board-specific capability fragments are named ``<feature>_<board>.defaults``; list only
``<feature>`` in ``features`` and the build auto-loads the fragment for the current
``board``, so a shared feature list needs only the ``board`` value changed.

Example: product ``myhub`` supports three boards ``myhub_board_a``, ``myhub_board_b``,
and ``myhub_board_c``. Name each overlay after its board; each contains only ``board``
and ``features``.

.. code-block:: text

   application/myhub/
   ├── manifest.yml        # board + features + components (single source of truth)
   └── configs/sdkconfig/
       └── variants/
           ├── myhub_board_a.yml   # factory default board
           ├── myhub_board_b.yml
           └── myhub_board_c.yml

.. note::

   Switching or restoring updates only ``board`` and ``features`` in ``manifest.yml``;
   component dependencies, comments, and formatting are preserved. The script also
   removes the saved ``sdkconfig`` so Kconfig cannot inherit the previous board's
   choices.

``configs/sdkconfig/local.overrides`` under the product folder and repo root still apply.
Review both files and comment out overrides you no longer need. Precedence is in
:doc:`/products_and_field/kconfig_options`.

From the repository root:

.. code-block:: bash

   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh myhub_board_b && \
       ./tools/build_firmware.py -app myhub build

``myhub`` is the product folder name; ``myhub_board_b`` is the variant name without
``.yml`` (equal to the ``board`` name under ``boards/``). ``--list`` lists the
variants of every product under ``application/`` with their board and hardware
parameters.

**Restore default recipe (optional)**

You do not need ``--restore`` before switching variants. ``--restore`` applies the
product's factory default board, which is configured by ``DEFAULT_VARIANT`` in
``tools/apply_sdkconfig_variant.sh`` (add a ``myhub`` entry for a custom product), or
pass the default board name directly:

.. code-block:: bash

   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh --restore

Board configuration
-------------------

Custom boards can live under ``application/myhub/boards/``. The build script calls
``esp_board_manager`` from ``board`` in ``manifest.yml`` and generates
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

**LCD UI:** With ``CONFIG_MINIHUB_LCD_UI``, the build writes styles from
``components/minihub_lcd/ui_styles/`` into the ``storage`` image according to
``MINIHUB_LCD_UI_PACK_*``. Packed styles land under ``/data/ui/styles/`` beside
``/data/ui/shared/``.
``/data/ui/active.json`` names the style from ``MINIHUB_LCD_UI_DEFAULT_*``. At boot the
device reads ``active.json``, then loads ``root.json`` from the selected style directory:

* ``assets`` lists theme, icons, templates, screens, and ``flows/main.json`` in load order.
  When you add a screen, add its file to ``assets`` and wire navigation in the flow.
* ``variants`` select copy per UI language. Chinese also needs
  ``/data/ui/shared/fonts/minihub_sc.otf``.

When changing layout, keep view paths and action names required by the style
``ui_contract.json``. From the repo root, run ``python3 tools/test_lcd_ui_contract.py``.
The suite checks the style named by ``MINIHUB_LCD_UI_STYLE``, or ``halo`` when that
variable is unset. Every view path and action name the firmware reads must exist in
the JSON. ``root.json`` must carry the version the contract expects. The device-slot
count must match the template. If you add actions the firmware does not implement yet,
update the firmware too.

You can refresh the full UI on the LCD without rebuilding the app (:doc:`/products_and_field/versions`).
During development, enable ``CONFIG_MINIHUB_DEV_FS_UPLOAD`` and upload single files with
``PUT /api/dev/fs/ui/`` plus a relative path (2 MiB cap per file). Reboot the Hub after
updates.

LCD style packs and capability checks
-------------------------------------

Style sources live under ``components/minihub_lcd/ui_styles/``: ``_shared/`` holds fonts,
icons, and localized strings, while each style directory holds ``screens/``,
``templates/``, ``flows/``, ``manifest.json``, ``root.json``, ``ui_contract.json``, and
``constants/theme.json``. ``index.json`` lists the style ids in the repository.
``MINIHUB_LCD_UI_PACK_*`` selects which of those styles the ``storage`` image packs.

The firmware draws the screen layout from ``shell.layout`` in ``manifest.json``.
Valid values are ``sidebar``, ``bottom``, and ``grid``.

When changing a style or extending the screen layout:

* Same ``shell.layout``: edit that style's JSON and ``constants/theme.json``.
* Wi-Fi and Ethernet icons: pixel data lives in firmware
  ``components/minihub_lcd/icons/wifi_icons.inc`` and ``eth_icon.inc``. Replace those
  two files to change the artwork.
* A new layout or a new firmware-drawn screen component: edit the firmware,
  ``capabilities.json``, and ``ui_contract.json`` together.

``components/minihub_lcd/ui_styles/capabilities.json`` (schema
``minihub.lcd.capabilities/1``) is the capability contract between the C firmware and the
style packs. ``tools/check_lcd_ui_capabilities.py`` reads that file together with each
style's ``manifest.json``, ``constants/theme.json``, and ``ui_contract.json``, and with
the macros that ``minihub_lcd_app.cpp`` reads:

* ``layouts``: for each ``shell.layout``, lists the firmware-drawn components
  (``c_chrome``, optionally with a ``when`` condition), required and recommended
  ``manifest.json`` fields, and example styles.
* ``theme_required``: color roles that ``constants/theme.json`` must provide as ``#RRGGBB``.
* ``theme_optional``: optional color roles and their ``fallback``. When a role is omitted,
  the named fallback role is used. ``on_accent`` falls back to ``#ffffff``.
* ``pack_required_files``: files every style pack must ship, including ``manifest.json``,
  ``root.json``, ``ui_contract.json``, ``constants/theme.json``, and
  ``screens/standby.json``.
* ``notes``: boundaries between firmware-drawn elements and JSON configuration, for example
  that the standby clock ``screens/standby.json`` is mounted by C as a temporary screen with
  ``GuiLayer::Top``, and its geometry comes from ``standby.panel`` in ``manifest.json``
  and ``placement`` in ``screens/standby.json``.

Check style packs for gaps with:

.. code-block:: bash

   python3 tools/check_lcd_ui_capabilities.py
   python3 tools/check_lcd_ui_capabilities.py --style aurora
   python3 tools/check_lcd_ui_capabilities.py --styles aurora,cobalt
   python3 tools/check_lcd_ui_capabilities.py --all
   python3 tools/check_lcd_ui_capabilities.py --all --json

With no ``--style``, ``--styles``, or ``--all``, the checker uses ``MINIHUB_LCD_UI_STYLE``,
or ``halo`` when that variable is unset. ``--all`` checks every style in ``index.json``.

Exit code ``0`` means no required gaps (missing optional theme keys only print warnings),
``1`` means required gaps exist (missing pack files, required theme colors, an unknown
``shell.layout``, or ``ui_contract.json`` not declaring firmware-read
``LCD_VIEW_*`` / ``LCD_ACTION_*`` / ``LCD_ENUM_*`` / ``LCD_COUNT_*`` / ``LCD_TEMPLATE_*``
macros), and ``2`` means a usage error, an unknown style, or a missing or unreadable
``capabilities.json``. Pass ``--strict-optional`` to treat missing optional theme keys as
required gaps as well. When packing LCD UI assets, CMake runs
``check_lcd_ui_capabilities.py --styles`` on the packed style list before minify.
