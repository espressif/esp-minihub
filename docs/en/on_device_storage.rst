On-device storage
=====================

:link_to_translation:`zh_CN:[中文]`

Where persistent Hub state lives after reboot: LittleFS trees, NVS namespaces,
and what stays in RAM only. Factory seed JSON under
``application/``\ *product*\ ``/configs/`` is copied into ``/data/config/`` on
first boot; later writes go to the device paths below. Partition roles at a
glance are also in :doc:`architecture`.

Two mounts
--------------

.. list-table::
   :header-rows: 1
   :widths: 18 22 60

   * - Mount
     - Partition (generic Host)
     - Holds
   * - ``/data``
     - ``storage`` (LittleFS)
     - Hub config, type catalog, Web console, LCD UI, icons, scratch
   * - ``/store``
     - ``modstore`` (LittleFS)
     - Installed Store modules (``.mhub`` / ``main.js``), optional preinstall

Path macros live in ``components/minihub_config/include/minihub_paths.h``.

``/data/config``
--------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Path
     - Contents
   * - ``adapters.json``
     - Per-adapter slots: ``enabled``, protocol device lists, and (for cloud
       Store modules) session and plugin-local device rows. Shape:
       ``{ "adapters": { "ADAPTER_ID": { … } } }``.
   * - ``rules.json``
     - Automation rules loaded by the rules engine.
   * - ``scenes.json``
     - Scene definitions.
   * - ``devices.csv``
     - Flattened runtime type catalog (labels / widgets / bounds).
   * - ``model/devices.csv``, ``model/parameters.csv``
     - Optional uploaded model CSVs (remote catalog PUT); seed the flattened
       registry above.
   * - ``packs/``
     - Optional JSON pack staging (product-dependent).

Cloud module login and devices (example: MIoT L2)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

A Store module such as ``miot_js`` does **not** keep a separate secrets file.
It writes under its adapter key in ``adapters.json``:

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Field (under ``adapters.ADAPTER_ID``)
     - Contents
   * - ``session``
     - Cloud session after login (``user_id``, ``service_token``, ``ssecurity``,
       ``device_id``, ``region``, …). Plaintext account passwords are not stored;
       login hashes the password to obtain tokens.
   * - ``home_id``
     - Selected cloud home / household.
   * - ``devices``
     - Plugin-synced device rows (ids, tokens, Spec slim fields, last params).
       Re-registered into Core points on load.
   * - ``spec_profiles``
     - Cached per-model Spec slim profiles (when the module persists them).
   * - ``pending_2fa``
     - Transient 2FA / captcha state while login is unfinished.

Other cloud modules follow the same pattern: one slot per ``adapter`` id in
``adapters.json``, via ``host.config`` (L2) or the Host config APIs (L3).

Live points
---------------

Core points (``minihub_point_t``) live in RAM. Persistence of "which devices
exist" is adapter-specific: cloud plugins typically mirror into
``adapters.json`` ``devices``; Matter / Zigbee / BLE Mesh keep commissioning
state in their stack NVS and list entries in ``adapters.json`` as documented in
those radio chapters.

``/data`` assets (not Hub config JSON)
------------------------------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Path
     - Contents
   * - ``/data/web/``
     - Host Web console (HTML / JS / i18n).
   * - ``/data/ui/``
     - LCD Brookesia UI tree (when the product ships LCD UI).
   * - ``/data/images/``
     - Device and parameter icons (SVG).
   * - ``/data/tmp/``
     - Scratch (loader, captcha image files, …). Cleared across some flows;
       not a durable store for product state.

Store mount
---------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Path
     - Contents
   * - ``/store/modules/``\ *id*\ ``/``
     - Installed module package (``module.json``, ``main.js`` or ``.mhub``,
       optional ``meta.json`` / ``web/``).
   * - ``/store/preinstall/``
     - Factory preinstall extras (product-dependent).

NVS and other partitions
----------------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Store
     - Contents
   * - NVS (e.g. ``minihub_wifi``)
     - Wi-Fi STA credentials; see :doc:`networking`.
   * - NVS (``minihub_ts``)
     - Tailscale (MicroLink) enable flag, hostname, and optional auth key; see
       :doc:`tailscale`, :doc:`security`.
   * - NVS (auth / Store URL)
     - Web console password, API token, Store base URL overrides (Host auth /
       update components).
   * - Radio stack NVS (often ``fctry``)
     - Zigbee / Matter / BLE Mesh stack binding — not the full Hub device
       table. See :doc:`zigbee`, :doc:`matter`, :doc:`ble_mesh`.
   * - ``otadata`` / OTA slots
     - Which app image boots; OTA payload. Not ``adapters.json``.

What is not on disk
-----------------------

* In-flight login passwords typed in the console or LCD auth wizard.
* The live point table alone, until an adapter persists its device list.
* Spec HTTP responses that a plugin only keeps in a process miss cache.

Related
-----------

* :doc:`architecture` — boot order and short storage sketch
* :doc:`source_tree` — repository layout versus on-device paths
* :doc:`rules` — rule semantics (file: ``rules.json``)
* :doc:`host_customization` — factory ``configs/`` seeds
* :doc:`security` — credentials and console auth
