Web Console
===========

:link_to_translation:`zh_CN:[中文]`

.. _web-first-login:

First sign-in and network setup
-------------------------------

1. Open ``http://HUB/`` in a browser and replace ``HUB`` with the address from
   :doc:`/quick_start/getting_started`.
2. The reference product enables sign-in by default. On the first visit, set a password
   of 6–64 bytes for ``admin``. After a successful setup you land on **Overview**. If a
   password is already set, sign in. Session rules are in :doc:`/products_and_field/security_model`.
3. To use Wi-Fi, open **Config** → **Network**, choose **Wi-Fi**, enter the SSID and
   password, and click **Save Wi-Fi**. Saving an empty SSID disconnects and disables
   Wi-Fi.
4. If you joined the provisioning hotspot earlier, switch the PC or phone to the target
   network and reopen the console at the new address after ``wifi ip=`` in the serial
   log.
5. Open **System** and verify the firmware and Web versions.

.. _web-adapters:

Enable adapters and view devices
--------------------------------

In **Config** → **Adapters**, tick the adapters you need and click **Save**. The Host
saves configuration and requests a reload. Adapters marked **Not in firmware** are not
compiled in and cannot be enabled directly. Toggles do not change the radio mode chosen
at build time; if you see a conflict, check on-chip radio and external coprocessor
combinations in :doc:`/device_connectivity/radios_and_access_overview`.

When adapters register devices, **Overview** shows device cards per point. Open a card,
use writable controls, and confirm device state updates. The reference product does not
preinstall Store plugins; if no devices are connected yet, install a sample plugin per
:doc:`/plugins_and_api/store_plugins/your_first_store_plugin` and verify light power.

**MiniHub Store** lists plugin packages and versions; it does not list Host RPC entries
marked ``managed: false``. **Adapters** shows adapter versions; when none is reported,
the available module version is shown. Adapters that appear at runtime but are missing
from ``adapters.json`` show status only, with no toggle.

.. _web-update:

Update the Web console alone
----------------------------

Console files live under ``/data/web/`` on the ``storage`` partition. They are not
updated by ``app-flash`` or firmware OTA. On **System**, click **Check for updates**; when
a new version is available, click **Update web**. The Hub refreshes Web files from the
``/api/web`` index on the deploy server. After the update, reload the browser and check
the Web version.

Customize the console
---------------------

Source and on-device paths
~~~~~~~~~~~~~~~~~~~~~~~~~~

``CONFIG_MINIHUB_WEB_UI`` is on by default. At build time, ``tools/minify_web_assets.py``
processes files under ``components/minihub_web/web/`` and writes the version from
``CONFIG_MINIHUB_WEB_VERSION`` into the Web assets.

* ``GET /`` serves ``/data/web/index.html``. When sign-in is enabled, unauthenticated
  requests redirect to ``/login``.
* ``GET /login`` serves ``/data/web/login.html``.
* ``GET /web/`` plus a relative path serves static files under ``/data/web/`` without
  sign-in.

When a file is missing, the Host looks for the same name under ``/store/preinstall/web/``.
If the home page is still missing, the reference product shows a built-in hint page; if
the login page is missing, ``GET /login`` returns 404.

Web files can be stored three ways, all under **MiniHub** → **UI** → **Web UI**:

* ``MINIHUB_WEB_ASSET_GZIP`` (default): compressible files keep only a ``.gz`` copy.
  Clients must send ``Accept-Encoding: gzip`` for those paths or the server returns 406.
* ``MINIHUB_WEB_ASSET_PLAIN``: keep only uncompressed files.
* ``MINIHUB_WEB_ASSET_BOTH``: keep both; clients that support gzip prefer the compressed
  file.

``login.html``, ``version.txt``, ``manifest.json``, and ``release_notes.txt`` are never
compressed.

A custom login page uses ``GET /api/auth/status`` to decide whether password setup or
sign-in is required; see :ref:`rest-login`. Device cards combine the type catalog from
``GET /api/device_widgets`` with instance parameters from ``GET /api/points``, and
submit controls through ``POST /api/devices/control``; see :doc:`/how_the_hub_works/device_types_and_widgets` and
:ref:`rest-control`.

Replace at build time
~~~~~~~~~~~~~~~~~~~~~

1. Set ``CONFIG_MINIHUB_CUSTOM_WEB_SRC`` to a repository-relative path (for example
   ``application/myhub/web``) or an absolute path. Leave it empty to use the default
   directory. The build requires ``index.html``; when sign-in is enabled, ``login.html``
   is required too.
2. Rebuild and flash ``storage``. Example for ``minihub``:

   .. code-block:: bash

      ./tools/build_firmware.py -app minihub build
      ./tools/build_firmware.py -app minihub -p PORT storage-flash

.. warning::

   ``storage-flash`` replaces all of ``/data``, including adapter configuration, rules,
   scenes, and LCD assets. To keep field configuration, use :ref:`web-update` instead.

Publish custom Web assets
~~~~~~~~~~~~~~~~~~~~~~~~~~~

``tools/deploy.sh`` always publishes from ``components/minihub_web/web/`` and does not
read ``CONFIG_MINIHUB_CUSTOM_WEB_SRC``. To publish a custom console, pass the asset
directory and version explicitly, for example:

.. code-block:: bash

   python3 tools/minify_web_assets.py --src application/myhub/web \
     --deploy-root "$HOME/workspace/minihub_store" --web-version v0.1.1 --encoding both

After the deploy server offers the new version, update on the device per :ref:`web-update`.

Debug a single file
~~~~~~~~~~~~~~~~~~~

``PUT /api/dev/web/`` plus a relative path replaces one file, up to 512 KiB per request.
The example below reuses the ``HUB`` environment variable and ``cookies.txt`` from
:ref:`rest-login`:

.. code-block:: bash

   curl -fsS -b cookies.txt -X PUT "$HUB/api/dev/web/index.html" \
     --data-binary @components/minihub_web/web/index.html

Uploading an uncompressed file deletes an older ``.gz`` with the same base name. To keep
both formats, upload the uncompressed file first, then the matching ``.gz``. Update all
related files together so pages and scripts stay in sync.

Language files
~~~~~~~~~~~~~~

The console shares one set of pages; strings live in ``web/i18n/zh_CN.json`` and
``web/i18n/en.json``. The browser prefers ``minihub.lang`` in ``localStorage``; when unset,
languages starting with ``zh`` use Chinese, otherwise English. Changing language reloads
the page.

Module UI
~~~~~~~~~

With ``CONFIG_MINIHUB_MODULE_THIRD_PARTY_UI_WEB`` enabled, a module can serve static
files from ``/store/modules/ID/web/`` under ``/modules/ID/web/``. Modules manage their
own UI language; see :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`.
