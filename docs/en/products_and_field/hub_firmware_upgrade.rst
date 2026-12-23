Hub firmware upgrade
====================

:link_to_translation:`zh_CN:[中文]`

Hub OTA updates only the application image. Use the application ``.bin`` for the matching
product, not a whole-device merged image. Web console and LCD UI are updated separately;
see :doc:`/products_and_field/versions`. End-device upgrades are in :doc:`/plugins_and_api/api_reference/rest_api`.

Upgrade paths
-------------

The active layout is fixed at build time. Partition table, layout changes, and full flash
are in :doc:`/products_and_field/deployment_and_production`.

* **External staging (default):** The Hub stages the image on a LittleFS volume on SD card
  or USB drive, checks the project name, records the medium and image SHA-256 in NVS, and
  reboots into Vibe Mode. Vibe Mode verifies the digest before writing ``ota_0`` and
  reboots again. If ``ota_0`` has a valid app descriptor and a non-empty project name,
  Vibe Mode rejects images with a different project name; it skips copy when the
  application ELF digest matches.
* **Internal dual-slot A/B:** The Hub writes the image to the inactive slot, validates it,
  switches the boot slot, and reboots once.

.. note::

   Current firmware rejects ESP RainMaker cloud OTA jobs on both layouts. Use the deploy
   server, a custom URL, or local upload.

Upgrade from the Web console
----------------------------

Open ``http://HUB/``, sign in, and go to **System**.

1. With external staging, under **Upgrade writes to**, select **SD card**, **USB drive**,
   or both, and attach the media. When both are selected, the Hub tries SD card first. The
   medium must use LittleFS; **otherwise the Hub asks to format it, which erases all data
   on the medium.** Back up before attaching. In production, keep
   ``CONFIG_MINIHUB_VIBE_FORMAT_ON_FAIL`` off so a mount failure does not auto-format.
2. Pick one upgrade method:

   * **Deploy server:** Click **Check for updates**. When a newer version appears, open
     the release notes from the version badge, then click **Update firmware**. The Hub uses
     the server URL from Store settings and queries ``/api/firmware``, not the plugin
     catalog ``/api/catalog``. If no firmware is listed, check board ID and ``boards.txt``
     in :doc:`/products_and_field/versions`.
   * **Custom URL:** In **Custom firmware update**, enter an application image URL and click
     **Update from URL**. Use a trusted HTTPS URL.
   * **Local upload:** Choose an application ``.bin`` file and click **Upload and update**.
     The browser sends the file directly to the Hub.

3. Watch progress. With external staging, keep the medium connected until the Hub finishes
   rebooting. After signing in again, confirm the running firmware version on **System**.

Automated upgrade
-----------------

The examples below reuse ``HUB`` and ``cookies.txt`` from :ref:`login and sessions <rest-login>`.

To update from the deploy server, POST ``{"type":"firmware"}`` to ``POST /api/update/apply``.
The Hub picks the highest version matching chip and board and starts URL OTA only when an
update is needed. Success does not guarantee download has started; poll ``GET /api/ota``.
Index ``sha256`` detects when a build artifact changed. Vibe Mode checks the digest computed
after the Hub staged the image.

**URL OTA:** ``POST /api/ota`` accepts at most 255 bytes of JSON per request, including keys
and quotes. The Hub appends ``chip`` to the download URL and ``mac``, ``board``, and
``cur_version`` when available. If a presigned URL cannot take query parameters, use upload
instead.

.. code-block:: bash

   curl -fsS -b cookies.txt "$HUB/api/ota" \
     -H 'Content-Type: application/json' \
     -d '{"url":"https://updates.example/minihub.bin"}'

**Upload OTA:** ``POST /api/ota/upload`` expects a raw image body with non-zero
``Content-Length``. Do not use multipart form upload.

.. code-block:: bash

   curl -fsS -b cookies.txt "$HUB/api/ota/upload" \
     -H 'Content-Type: application/octet-stream' \
     --data-binary @application/minihub/build/minihub.bin

URL OTA returns ``{"result":"started"}`` when the job starts; upload returns
``{"result":"ok"}`` when the image is ready. Both return HTTP 409 when a job is already
running. After a download failure, start again; resume is not supported.

Status and medium handling
--------------------------

Poll ``GET /api/ota``. ``progress`` is 0–100, or ``-1`` when unknown; ``bytes_written`` is
bytes written. By ``state``:

* ``0``: idle.
* ``1``: downloading or writing.
* ``2``: image ready; the new firmware may not be running yet. After reboot, check
  ``version`` on ``GET /api/system``.
* ``3``: upgrade failed; see ``error``.
* ``4``: external medium needs formatting; ``needs_format`` is ``sdmmc`` or ``usb``.
  Check for this state even when an upload request failed.

Set external staging media with ``POST /api/ota/targets``, for example
``{"targets":["sdmmc","usb"]}``. ``GET /api/ota`` field ``ota_targets`` returns the saved
choice.

When state is ``4``, ``POST /api/ota/abort`` cancels the job and keeps medium data. After
you accept erasure, POST ``POST /api/ota/format`` with a target matching ``needs_format``,
for example ``{"target":"usb"}``. After a successful format, the Hub retries a pending URL
download. Upload jobs need the file sent again; the Web console resends automatically if the
file is still selected.

Boot and recovery
-----------------

With bootloader rollback enabled, a new image must be confirmed on first boot. Default
firmware confirms automatically before the application starts. With internal dual-slot,
if the new image fails to boot before confirmation, the device rolls back to the previous
slot. After confirmation, recovery requires a known-good application image or a reflash.

External staging has no second runnable slot. Vibe Mode still tries to boot ``ota_0`` when
medium or image is missing. If ``ota_0`` cannot be selected, the device stays in Vibe Mode.
A failed copy can trigger reboot; another copy still needs a pending flag or force-recovery
GPIO. After three failed copy attempts, automatic reboot stops.

Check the serial log and ``vibe_result`` in NVS namespace ``minihub``, then pick recovery:

* **Host still boots:** Upgrade again with a known-good image for the same product.
* **Device stuck in Vibe Mode:** With force-recovery GPIO configured, place ``firmware.bin``
  and ``firmware.bin.sha256`` under ``/Firmware/`` on the LittleFS medium. The latter holds
  the image SHA-256 as 64 hex digits. Reboot and hold that GPIO during Vibe Mode start. Without
  force-recovery GPIO, use a full serial flash.
