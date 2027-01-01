Versions
========

:link_to_translation:`zh_CN:[中文]`

Firmware, Web console, and LCD UI can ship independently. Firmware OTA does not change
installed Web or LCD UI versions.

View current versions
---------------------

On the Web console **System** page, see Host firmware and Web versions; on the LCD
**System** page, see firmware and LCD UI versions. For automation:

* ``GET /api/system``: ``version`` is the firmware product version; ``commit`` comes from
  the ESP-IDF application descriptor ``version`` field and is not necessarily a Git commit.
* ``GET /api/update/notes``: ``firmware_version`` is the running firmware;
  ``web_version`` comes from ``/data/web/version.txt``. ``ui_version`` comes from
  ``/data/ui/active.json`` ``version``, otherwise from
  ``/data/ui/styles/<style>/version.txt``, otherwise from ``/data/ui/version.txt``.
  Missing files return empty strings. Release note sources are in :doc:`/products_and_field/release_notes/index`.
* ``GET /api/update/hints``: cached available updates and notes; does not trigger a check.
  Refresh from **System** with **Check for updates**, or start a check per
  :ref:`Updates and OTA <rest-updates>`.

Set release versions
--------------------

LCD Brookesia UI styles use three Kconfig knobs
(:file:`components/minihub_lcd/Kconfig.minihub`):

* ``MINIHUB_LCD_UI_PACK_*`` (multi) — styles minified into ``/data/ui/styles/<id>/``
* ``MINIHUB_LCD_UI_DEFAULT_*`` (single, ⊆ PACK) — first-boot ``active.json`` and
  factory shell/theme headers
* ``MINIHUB_LCD_UI_CONTRACT_*`` (multi, not PACKed) — merged into the union
  ``ui_contract.gen.h`` for OTA/Store prep without preinstalling the pack

Shipped style ids: ``aurora``, ``cobalt`` (classic), ``halo``, ``obsidian``.
Packed styles land under ``/data/ui/styles/<style>/`` beside ``/data/ui/shared/``,
with ``/data/ui/active.json`` naming the DEFAULT style on a fresh image.
Each style carries its own version in ``ui_styles/<style>/manifest.json``;
``MINIHUB_LCD_UI_VERSION`` overrides it when set explicitly. The Host build stamps
``/data/ui/styles/<style>/version.txt``; ``tools/deploy.sh`` publishes
``LCD_UI/<style>/v<ver>/`` beside ``LCD_UI/_shared/v<ver>/``, served as
``GET /api/ui``. ``POST /api/update/apply`` with ``"type":"ui"`` writes
``/data/ui``; reboot after apply.
Before the upgrade the Hub checks that the bytes already used by ``/data/ui`` plus free
``storage`` space can hold the new pack. When free space cannot hold the new UI assets
and an SD card or USB drive with LittleFS is mounted, the Hub downloads the files onto
that medium; after reboot, and before the panel loads the UI, it deletes ``/data/ui``
and copies the new UI assets to ``/data/ui``. An interrupted copy runs again on the next
boot.

Use dotted numeric versions without a leading ``v`` in product config. ``tools/deploy.sh``
looks for ``build/sdkconfig`` under the product first, then ``sdkconfig``. Example version
``0.1.0`` and chip ``esp32s31``:

``aurora``, ``halo`` and ``obsidian`` opt into an idle standby clock through
``standby.enabled`` and ``standby.idle_seconds`` in their manifests. After 30 s without
touch input the panel shows an ambient clock with date, room readings and device status;
a tap wakes it. ``cobalt`` keeps ``standby.enabled`` false.

A Hub can report firmware, Web, and LCD UI versions at once. Check each when comparing
a device to this guide:

* ``CONFIG_MINIHUB_VERSION``: firmware version; reference products set it in repo
  ``configs/sdkconfig/common.defaults``. Deploy path ``Firmwares/esp32s31/0.1.0/``.
* ``CONFIG_MINIHUB_WEB_VERSION``: Web version; defaults to firmware version. Deploy path
  ``Webs/v0.1.0/``. Written to ``/data/web/version.txt`` and ``window.mhWebVersion`` at build.
* ``CONFIG_MINIHUB_LCD_UI_VERSION``: LCD UI version override; when unset, each style uses
  the version in its ``manifest.json``. Deploy paths are ``LCD_UI/STYLE/v0.1.0/`` and
  ``LCD_UI/_shared/v0.1.0/``. The baseline tree uses the style's design panel (800x480);
  extra panels are published under ``LCD_UI/STYLE/v0.1.0/<W>x<H>/`` (``tools/deploy.sh``
  publishes 800x480 and 1024x600 by default, override with ``MINIHUB_LCD_UI_PANELS``) and
  selected by the Hub through ``GET /api/ui?style=<id>&panel=<W>x<H>``. The Host build writes
  ``/data/ui/styles/STYLE/version.txt``.

Publish LCD UI without rebuilding firmware
------------------------------------------

The LCD UI OTA content is the deploy tree listed by ``GET /api/ui``; it needs no firmware
build. Publish one style, its panel variants, and the shared assets with:

.. code-block:: bash

   python3 tools/minify_lcd_ui_assets.py \
     --src components/minihub_lcd/ui_styles/halo \
     --shared components/minihub_lcd/ui_styles/_shared \
     --deploy-root "$HOME/workspace/minihub_store" \
     --style halo --ui-version v1.0.0 \
     --panels 800x480,1024x600 \
     --notes components/minihub_lcd/ui_styles/halo/release_notes.txt

The baseline tree uses the style's design panel at ``LCD_UI/halo/v1.0.0/``; other panels go
under ``LCD_UI/halo/v1.0.0/<W>x<H>/`` and shared assets under ``LCD_UI/_shared/v1.0.0/``.
Omit ``--panels`` to publish only the baseline. ``tools/deploy.sh`` runs this step for the
selected style with ``MINIHUB_LCD_UI_PANELS``. For portal-ready ZIP artifacts, run
``python3 tools/pack_store_resources.py --out-dir ci_deploy --ui-style halo`` (or
``--all-ui-styles``): it writes ``minihub-ui-<style>-<ver>.zip`` with the baseline and panel
trees, alongside the Web and Assets ZIPs. See :doc:`/products_and_field/pc_tools` and
``tools/README.md`` for all flags.

For a custom console, point Web sources elsewhere; see :doc:`/quick_start/web_console`. ``--fw-version``
on the deploy script only names the publish folder; it does not change the compiled firmware
version.

.. important::

   ``tools/store_server.py`` filters firmware version folders by board ID; every application
   image in the folder shares one ``boards.txt``. Do not mix incompatible products for one
   chip in the same version folder.

   Both reference products send a ``board`` parameter. Each version folder needs
   ``boards.txt`` with one ``CONFIG_MINIHUB_BOARD`` per line; ``minihub`` uses
   ``esp32_s31_function_coreboard_1``. Use ``*`` only when the image applies to every board
   on that chip. ``tools/deploy.sh`` does not create this file; add it manually or publish
   with ``--board`` on ``tools/publish_firmware.py``. Requests without ``board`` skip board
   filtering.

Update and reinstall
--------------------

* **Firmware:** Among images matching chip and board, the Hub picks the highest numeric
  version (``0.1.10`` beats ``0.1.9``). An active OTA record for the current version can
  also trigger an update hint when server image size or SHA-256 changes.
* **Web and LCD UI:** The Hub compares the highest server version to the local version,
  ignoring a leading ``v`` or ``V``. Web uses ``/data/web/version.txt``. LCD UI uses
  ``active.json``, ``styles/<style>/version.txt``, or ``/data/ui/version.txt``. A mismatch
  can prompt an update even when the server version is lower.
* **Reinstall:** Prefer downloading the current version. If that version is gone on the
  server, pick the highest matching version.

On the Web console you can update firmware, Web, and device assets; on the LCD, firmware
and LCD UI. Reboot after an LCD UI update. Automation uses ``POST /api/update/apply`` with
``type`` ``firmware``, ``web``, ``asset``, or ``ui``. For reinstall, add ``"force":true``.
Firmware upgrade flow is in :doc:`/products_and_field/hub_firmware_upgrade`.

Store plugins use separate versioning; see :ref:`rest-store`.

.. only:: not hide_l3

   Native module compatibility with the Host depends on ABI and exported symbols;
   see :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`.
