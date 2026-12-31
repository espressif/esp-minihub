REST API
========

:link_to_translation:`zh_CN:[中文]`

Clients reach the Hub on port ``80`` via :ref:`rest-host` and :ref:`rest-store`. For example,
``GET /api/store/catalog`` reads the plugin catalog on the Hub. When refreshing, the Hub calls
``GET /api/catalog`` on the deployment server; see :ref:`rest-deploy-index`.

.. contents:: API sections
   :local:
   :depth: 1

.. _rest-host:

Host REST API
-------------

:ref:`rest-login` · :ref:`Points and devices <rest-points>` · :ref:`Adapters <rest-adapters>` · :ref:`Reload <rest-hub-reload>` ·
:ref:`System <rest-system>` · :ref:`Network <rest-net-config>` · :ref:`Rules <rest-rules>` · :ref:`Scenes <rest-scenes>` ·
:ref:`Updates and OTA <rest-updates>` · :ref:`Radio stacks <rest-radios>` · :ref:`Thread <rest-thread-status>` ·
:ref:`Development <rest-dev-web>` ·
:ref:`Event log and subscription <rest-event-log>`

General conventions
~~~~~~~~~~~~~~~~~~~

* In examples, ``HUB`` is the Hub base URL including scheme and host, with no trailing ``/``.
  The same rules apply to :ref:`rest-store`.
* ``CONFIG_MINIHUB_WEB_LOGIN_AUTH`` is on by default. For protected routes, send the ``mh_sess``
  cookie from :ref:`rest-login` or configured ``Authorization: Bearer TOKEN``. Public routes and
  token setup: :doc:`/products_and_field/security_model`.
* Requests and responses are usually JSON. Successful writes often return ``{"result":"ok"}``.
  Check HTTP status and body; see :ref:`rest-http-errors`.
* :doc:`/plugins_and_api/api_reference/mcp_api` ``hub.api`` runs in-process, supports only :ref:`mcp-allowlist` operations, and
  response shape may differ.

.. _rest-login:

Login and session
~~~~~~~~~~~~~~~~~

* ``GET /api/`` needs no auth; returns firmware ``version``, Core ``api_version``,
  ``auth_required``, and related fields.
* ``GET /api/auth/status`` returns ``username``, ``login_auth``, ``password_set``, and ``logged_in``.
* ``POST /api/auth/setup`` sets the initial password and logs in. Body: ``username`` (fixed
  ``admin``) and ``password`` (6–64 bytes). **409** if a password already exists.
* ``POST /api/auth/login`` uses the same fields. Both ``setup`` and ``login`` set ``mh_sess``.
* ``POST /api/auth/change`` requires auth. Body: ``username`` (``admin``), ``old_password``,
  ``new_password`` (6–64 bytes).
* ``POST /api/auth/logout`` clears the session and cookie; plain text ``ok``.

Examples use ``-c`` to save cookies and ``-b`` to send them. Protect ``cookies.txt`` and delete
when done. With a Bearer token configured, use ``-H "Authorization: Bearer TOKEN"`` instead of
``-b cookies.txt``.

.. code-block:: bash

   HUB=http://192.0.2.20    # Replace with your Hub address.
   curl -fsS -c cookies.txt -X POST "$HUB/api/auth/login" \
     -H 'Content-Type: application/json' \
     -d '{"username":"admin","password":"CURRENT_PASSWORD"}'
   curl -fsS -b cookies.txt "$HUB/api/points"

.. _rest-points:

GET /api/points
~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/points``

Returns a snapshot of the point registry.

.. container:: mh-api-block mh-api-parameters

   **Parameters (query string)**

   ``point_id`` (optional, string)
       When set, returns only that point; **404** if not registered.

.. container:: mh-api-block mh-api-returns

   **Returns**

   **HTTP 200** — Without ``point_id``, a JSON array of objects with ``point_id``, ``type``,
   ``value``, ``adapter``, ``online``, ``updated_ms``, and optional ``props``. With ``point_id``,
   one object.

.. container:: mh-api-block mh-api-attention

   **Note**

   One point per device; instance parameters live in ``props.params``. Field limits: :ref:`host-c-core`.
   Parameter-object fields: :doc:`/how_the_hub_works/points_and_adapter_configuration`.
   To command a device, use the returned ``point_id`` with :ref:`rest-command`.

.. _rest-widgets:

GET /api/device_widgets
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/device_widgets``

Returns the device-type and widget catalog, not live instances. Use ``?lang=zh`` or ``?lang=en``
for labels; otherwise ``Accept-Language`` selects the language.

.. container:: mh-api-block mh-api-returns

   **Returns**

   **HTTP 200** — ``{"devices":[…],"parameters":{…}}``.

   * Each ``devices`` entry has ``device`` (type ID such as ``light``), ``image`` (icon URI or
     empty string), and ``params`` array.
   * Each ``params`` entry has ``parameter``, ``label``, ``widget``, ``image`` (empty string), and
     ``style``. When a registered point matches type and parameter, the first match's ``point_id``
     is included.
   * Top-level ``parameters`` merges entries by parameter name (first wins); no ``point_id``.

   Entries may include ``"style":"{\"widget\":\"toggle\"}"``. Parse JSON first; parse ``style``
   when you need widget fields.

.. container:: mh-api-block mh-api-attention

   **Note**

   The type catalog is protocol-agnostic. Instance ``props.params.PARAM.visible`` controls UI
   hiding. Catalog fields and instance overrides: :doc:`/how_the_hub_works/device_types_and_widgets`.

.. _rest-command:

POST /api/command
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/command``

The Hub routes by ``point_id`` to that adapter's ``handle_command()``; no fallback to other devices.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, at most 255 bytes read)**

   ``point_id`` (required, string)
       Registered target point ID; at most 63 bytes.

   ``cmd`` (required, string)
       Command name such as ``turn_on``; at most 31 bytes. Longer ``point_id`` or ``cmd`` are truncated.

   ``params`` (optional, object)
       Interpreted by the adapter. For one instance parameter, set ``parameter`` to its name, e.g.
       ``brightness``.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — Empty body, invalid JSON, or missing/non-string ``point_id`` or ``cmd``
   * **HTTP 404** — Unknown point or handler, or adapter returns ``ESP_ERR_NOT_FOUND``
   * **HTTP 500** — Empty ``point_id`` or ``cmd``, other command errors, or out of memory

Point changes are pushed on :ref:`rest-events`. To write by device type and parameter, see
:ref:`rest-control`.

.. _rest-control:

POST /api/devices/control
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/devices/control``

The device page uses this to write instance parameters. After resolving the point, the Hub calls
the adapter on the same path as :ref:`rest-command`.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, at most 1023 bytes)**

   ``device`` (required, string)
       Data-model type (``light``, ``switch``, etc.).

   ``parameter`` (required, string)
       Instance parameter (``power``, ``brightness``, etc.); at most 63 bytes when sent.

   ``value`` (required, any JSON)
       New value. Booleans map to ``toggle``; other types to ``set``. The adapter reads raw value in
       ``params.value``; ``true`` and ``false`` are preserved.

   ``point_id`` (optional, string)
       Target instance, e.g. ``sim.kitchen_lamp``. Point ``type`` must match ``device``, and
       ``props.params`` must include the parameter. The type catalog need not list the parameter.

   ``seq`` (optional, integer)
       Client sequence; default 0. Copied to response ``payload`` and command ``params.seq``.

.. warning::

   When ``point_id`` is omitted or does not match, the Hub picks the first point with matching
   type and parameter, which may be the wrong device. Use :ref:`rest-command` when the target must
   be explicit.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok","path":…,"parameter":…,"payload":…}``. ``path`` is the point
     actually controlled; ``payload`` is the reported value as a JSON string.
   * **HTTP 400** — Empty body, read failure, over 1023 bytes, invalid JSON, missing fields, or
     serialized ``value`` at or over 256 bytes
   * **HTTP 404** — No matching point, or adapter returns ``ESP_ERR_NOT_FOUND``
   * **HTTP 500** — Out of memory, ``payload`` over 384-byte buffer, or other adapter error

.. _rest-device-ota:

POST /api/devices/ota
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/devices/ota``

Sends an ``ota`` command to the target point's adapter to upgrade an end device. For Hub firmware
use :ref:`rest-ota`.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, at most 511 bytes read)**

   ``point_id`` (required, string)
       Target device point.

   ``path`` / ``file_path`` / ``url`` (optional, string)
       First non-empty string in this order, independent of JSON field order. When none are given,
       ``props.ota.file`` is used as ``path`` if set, else ``props.ota.url``. ``props.ota.version``
       is passed only when falling back to ``props.ota``.

Built-in adapter behavior:

* **Matter** — CSA OTA Provider / Requestor and BDX; requires
  ``CONFIG_ESP_MATTER_OTA_PROVIDER_ENABLED`` and ``CONFIG_CHIP_DEVICE_ENABLE_DYNAMIC_SERVER``. Local
  files need a valid Matter OTA image header. HTTP(S) URLs go to the requestor; the Hub does not
  parse the header.
* **Zigbee** and **BLE Mesh** — End-device OTA not supported; returns ``ESP_ERR_NOT_SUPPORTED``.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}`` means the adapter accepted the command, not that the device finished.
   * **HTTP 400** — Invalid body, missing ``point_id``, or ``ESP_ERR_NOT_SUPPORTED``
   * **HTTP 404** — Unknown point or ``ESP_ERR_NOT_FOUND``
   * **HTTP 500** — Other adapter errors, e.g. no image URL (``ESP_ERR_INVALID_ARG``) or Matter
     controller not ready (``ESP_ERR_INVALID_STATE``)

.. container:: mh-api-block mh-api-attention

   **Note**

   The console shows upgrade UI from ``props.ota.available``. REST does not check ``available`` or
   ``status``; it sends the command even without an image URL. Field semantics: :doc:`/how_the_hub_works/points_and_adapter_configuration`.

.. _rest-point-history:

GET /api/points/history
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/points/history``

Returns local ``value`` change history for one point. All points share a 160-entry ring buffer.
``props``-only changes are not recorded. To merge adapter device logs, use :ref:`mcp-points-history`.

.. container:: mh-api-block mh-api-parameters

   **Parameters (query string)**

   ``point_id`` (required, string)
       Target point.

   ``limit`` (optional, integer)
       1–128 accepted; default 48 when omitted or out of range. Core returns at most 64 per call.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"items":[…]}``, each with ``ts_ms``, ``old``, ``new``, ``source`` (``local``),
     newest first. ``old`` and ``new`` at most 31 bytes. ``ts_ms`` time base: :doc:`system time </local_automation/system_time>`
   * **HTTP 400** — Missing ``point_id``
   * **HTTP 404** — Point not registered

Writes merged in the debounce window are not backfilled into history; see :ref:`point-events`.

POST /api/points/remove
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/points/remove``

Removes one point or all points for an adapter and tries to clear related persistent records.

.. warning::

   After persistent records are deleted, restart does not restore them. Adapters or plugins may
   register points again. For Matter controller devices, removal may unpair the whole node and
   affect other endpoints on that node. See :doc:`/device_connectivity/matter`.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, at most 383 bytes read)**

   * Single: set ``point_id``. Default adapter is the point's owner.
   * Bulk: ``"delete_all":true`` and ``adapter``; ``point_id`` ignored.
   * ``reload`` (optional, boolean) default ``true``. After Matter device removal, single delete
     requests async Hub reload; bulk requests in-place Matter adapter resync.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``ok``, ``result``, ``removed`` count, and ``point_id`` or ``point_ids`` on
     success. Bulk partial success still 200.
   * **HTTP 400** — Invalid body or missing required fields
   * **HTTP 404** — Point not found, or bulk removed nothing
   * **HTTP 500** — Out of memory or single-delete failure

POST /api/points/rename
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/points/rename``

Writes display name to ``props.name`` and persists.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, max 512 bytes)**

   ``point_id`` (required, string)
       Registered point.

   ``name`` (required, string)
       Display name; truncated beyond 48 bytes.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — Missing fields, empty or invalid name
   * **HTTP 404** — Point not registered

.. _rest-adapters:

GET /api/adapters
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/adapters``

Adapter overview. For edits, read full config via :ref:`rest-adapter-config`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — JSON object keyed by adapter name. Each entry: ``enabled``, ``supported``,
     ``auth``; when known: ``module_id``, ``module_name``, ``module_version``, ``adapter_version``.
     ``supported`` false means this firmware build has no such stack. Unknown names (Store modules)
     stay ``supported``. When ``thread`` or ``zigbee`` use UART RCP, also ``external_radio: true``
     and integer ``rcp_uart_port``. On-chip radio omits those fields.

.. _rest-adapter-config:

GET /api/config/adapters
~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/config/adapters``

Full current adapter configuration, same as ``/data/config/adapters.json``.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — JSON object (fields: :doc:`/how_the_hub_works/points_and_adapter_configuration`)

PUT /api/config/adapters
~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``PUT /api/config/adapters``

Replaces and persists ``adapters.json``. Read full config, merge edits, then submit.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body)**

   Full ``adapters.json`` object (body limit 512 KiB) with required ``adapters`` object. Optional
   top-level boolean ``reload`` defaults true and is not written to file. Fields: :doc:`/how_the_hub_works/points_and_adapter_configuration`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200**, ``{"result":"ok","reloaded":false}`` — Saved, reload not requested.
   * **HTTP 200**, ``{"result":"ok","reloaded":true}`` — Saved, reload queued.
   * **HTTP 200**, ``{"result":"fail","reloaded":true}`` — Saved, reload could not be queued. Retry
     ``POST /api/hub/reload`` without rewriting the file.
   * **HTTP 400** — Invalid body, over 512 KiB, or missing ``adapters``.
   * **HTTP 500** — Save failed.

   ``reloaded`` means a reload was requested, not completed. Subscribe to ``hub.reloaded`` via
   :ref:`rest-events` before submit, then check :ref:`rest-adapters` and :ref:`rest-points`.

.. container:: mh-api-block mh-api-attention

   **Note**

   Do not put vendor cloud tokens in generic Host factory ``adapters.json``; credentials belong in
   NVS after user login in plugins.

   The Web console checks radio conflicts and, when enabling Thread, may enable Matter in the draft
   if firmware does not report Matter unsupported. PUT does neither. For Matter over Thread, enable
   both explicitly and read :doc:`/device_connectivity/radios_and_access_overview` before save. On radio conflict, an adapter with
   ``enabled`` true may still not start if it loses arbitration.

Save GET response as ``adapters.json``, edit, then save without reload and reload separately.
With cookies from :ref:`rest-login`, verify JSON with ``jq``:

.. code-block:: bash

   body=$(jq '.reload = false' adapters.json) &&
     saved=$(curl -fsS -b cookies.txt -X PUT -H 'Content-Type: application/json' \
       -d "$body" "$HUB/api/config/adapters") &&
     jq -e '.result == "ok" and .reloaded == false' <<< "$saved" &&
     reloaded=$(curl -fsS -b cookies.txt -X POST "$HUB/api/hub/reload") &&
     jq -e '.result == "ok"' <<< "$reloaded"

.. _rest-hub-reload:

POST /api/hub/reload
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/hub/reload``

Synchronous soft reload: reread configuration, reload config packs, Store modules, and adapters;
no full reboot. Some radio adapters may keep running; see :ref:`host-c-adapter` and
:doc:`/how_the_hub_works/host_architecture_and_runtime`.

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   No request body.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200**, ``{"result":"ok"}`` — Synchronous reload succeeded.
   * **HTTP 200**, ``{"result":"fail"}`` — Synchronous call failed; check state and logs before retry.

.. container:: mh-api-block mh-api-attention

   **Note**

   Success does not mean every adapter started. Check points and Hub logs.
   :ref:`MCP hub.reload <mcp-hub-reload>` is asynchronous and limited to one submit per five seconds; REST has no such limit.

.. _rest-system:

GET /api/system
~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/system``

Hub runtime summary for Web UI and ops scripts.

.. container:: mh-api-block mh-api-returns

   **Returns**

   **HTTP 200** — JSON object, main fields:

   * Firmware: ``name``, ``version``, ``idf_version``, ``commit``, ``uptime_s``. ``uptime_s`` is
     seconds since boot, not :doc:`system time </local_automation/system_time>`.
   * Hardware: ``chip``, ``chip_cores``, ``chip_revision``, optional ``flash_size``.
   * Memory and storage: ``ram`` (``internal_free``, ``internal_total``, ``psram_free``,
     ``psram_total``), ``storage``, ``modstore``.
   * Network: ``web_base``, ``net.eth``, ``net.wifi``, optional ``local_ip``. When Wi-Fi credentials
     are readable, ``net.wifi`` also has ``ssid``, ``password``, and ``has_password``.
     ``net.wifi`` also carries ``country``, ``schan``, and ``nchan`` (Wi-Fi country code and the
     starting 2.4 GHz channel plus channel count). **Do not log or share unsanitized responses.**
   * UI: ``timezone`` (``id``, ``offset_min``, ``zones``) and ``display_name`` (shared Web/LCD label;
     empty string uses default text).

POST /api/system/reboot · POST /api/system/reset
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/system/reboot · POST /api/system/reset``

``reboot`` restarts in about half a second; ``reset`` factory-resets. Both require JSON
``{"confirm":true}``.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}`` (reboot responds before restart)
   * **HTTP 400** — No body or ``confirm`` not ``true``

.. warning::

   ``reset`` clears default NVS, adapter config, rules, and scenes. With Store enabled, also config
   packs and all modules under ``/store/modules/``, including factory-preinstalled modules. Set the
   console password again after restart. Full scope: :ref:`minihub-factory-reset`.

GET / POST /api/system/timezone
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET / POST /api/system/timezone``

GET returns ``id``, ``offset_min``, optional ``zones``. POST body ``{"id":"UTC+8"}`` or
``{"id":"UTC+5:30"}``. Saved to NVS and applied immediately. Offset range and rule timing:
:doc:`/local_automation/system_time`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — Same JSON as GET
   * **HTTP 400** — Unknown ``id``

GET / POST /api/system/display_name
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET / POST /api/system/display_name``

GET returns ``{"display_name":"..."}``. POST body ``{"display_name":"Lab Hub"}``: 1–48 printable
bytes, no control characters. Written to ``/data/config/display_name.json`` for Web sidebar and LCD
user line.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"display_name":"..."}``
   * **HTTP 400** — Missing, empty, or invalid ``display_name``

GET /api/system/time
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/system/time``

Returns the Hub wall clock and active fixed-offset timezone.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"ok":true,"epoch_ms":...,"synced":true,"timezone":"UTC+8"}``.

POST /api/system/time
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/system/time``

Sets the Hub wall clock via ``settimeofday()`` and optionally updates the fixed-offset timezone.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, max 256 bytes)**

   * ``epoch_ms`` (optional, number): Unix timestamp in milliseconds (2024-01-01 to 2100-01-01 UTC).
   * ``timezone`` (optional, string): Fixed-offset timezone ID such as ``UTC``, ``UTC+8``,
     ``UTC-5``, or ``UTC+5:30``. At least one of ``epoch_ms`` or ``timezone`` is required.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — Updated ``{"ok":true,"epoch_ms":...,"synced":...,"timezone":"..."}``
   * **HTTP 400** — Missing both fields, out-of-range ``epoch_ms``, or unknown ``timezone``

GET /api/location
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/location``

Returns the cached Hub location. Location sources apply in order:

1. Coordinates saved via ``POST /api/location`` (persisted in ``/data/config/location.json``).
2. Public-IP lookup (enabled by default as a fallback when no coordinates are saved).

When no coordinates are saved, ``?refresh=1`` or a stale cache triggers an
async IP lookup while returning the current cache.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``ok`` is ``false`` until coordinates are stored or IP lookup succeeds. When
     ``ok`` is ``true``: ``source`` (``phone``, ``manual``, or ``ip``), ``lat``, ``lon``, and when
     known ``city``, ``region``, ``country``, ``address``, and ``public_ip``. Includes ``local_ip``
     when the Hub has an IPv4 address.

POST /api/location
~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/location``

Persists coordinates to ``/data/config/location.json``. When ``city`` is omitted, schedules
background reverse geocoding via BigDataCloud to fill in city information.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, max 512 bytes)**

   * ``lat`` (required, number): Latitude in ``[-90, 90]``.
   * ``lon`` (required, number): Longitude in ``[-180, 180]``.
   * ``source`` (optional, string): ``phone`` or ``manual`` (default ``manual``).
   * ``city``, ``region``, ``country`` (optional, string): Pre-resolved place names.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"ok":true,"source":"...","lat":...,"lon":...}``
   * **HTTP 400** — Invalid JSON or out-of-range ``lat``/``lon``

DELETE /api/location
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``DELETE /api/location``

Deletes ``/data/config/location.json`` and clears the manual coordinate, falling back to public-IP geolocation.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"ok":true}``

GET /api/weather
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/weather``

Returns cached weather for the Hub coordinates, fetched asynchronously from Open-Meteo.
Never blocks the HTTP server. Cache TTL is 30 minutes with a 60-second failure backoff; moving
coordinates by more than 0.01 degrees invalidates the cache. Pass ``?refresh=1`` to trigger a
background refresh while returning the current cache.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — When no coordinates are stored:
     ``{"ok":false,"pending":false,"error":"no_location"}``.
   * **HTTP 200** — When coordinates exist: ``ok`` (``true`` once cached), ``pending`` (``true``
     while a fetch is in flight), optional ``stale``, ``location`` (``lat``, ``lon``, optional
     ``city``/``region``/``country``/``source``), ``timezone``, ``current`` (``temperature_c``,
     ``apparent_temperature_c``, ``humidity_pct``, ``wind_speed_kmh``, WMO ``weather_code``,
     ``is_day``), and ``daily`` (up to 3 days of ``date``, ``weather_code``, ``temp_max_c``,
     ``temp_min_c``).

POST /api/weather/refresh
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/weather/refresh``

Triggers an asynchronous Open-Meteo weather refresh for the stored coordinates.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"pending"}`` when scheduled, ``{"result":"busy"}`` when a fetch is
     already in flight, ``{"result":"no_location"}`` when no coordinates are set, or
     ``{"result":"offline"}`` when the Hub has no IP address.

.. _rest-net-config:

POST /api/net/config
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/net/config``

Configure Ethernet or Wi-Fi IPv4 and DNS. Details: :doc:`/networking_and_remote_access/networking_and_routing`.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, max 2 KiB)**

   * ``iface`` (required, string): ``eth`` or ``wifi``.
   * ``dhcp`` (required, boolean): ``true`` for DHCP; ``false`` for static.
   * ``ip``, ``netmask``, ``gw``: static IPv4, mask, gateway.
   * ``dns``: string array; first two entries are primary and backup DNS. Or use ``dns_main`` and
     ``dns_backup`` instead of an array. DNS is independent of ``dhcp``: it is saved and
     applied in both DHCP and static modes, takes precedence over every other source,
     and survives DHCP renewals and reboots. Leave empty (or omit) to clear the override
     and use DHCP-provided DNS, falling back to the gateway IP when DHCP supplies none.
     In DHCP mode, leaving DNS empty also triggers a renew so the latest DNS is installed.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}`` when saved and apply attempted; on failure
     ``{"result":"fail","error":"…"}``
   * **HTTP 400** — Invalid body, missing ``iface`` or ``dhcp``, or invalid values

POST /api/net/wifi
~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/net/wifi``

Sets Wi-Fi STA credentials. When Wi-Fi is up and provisioning manager is idle, Hub saves and tries
to connect. When only SoftAP is on, Hub tries STA plus hotspot. When Wi-Fi is not initialized or
provisioning is busy, credentials apply on next boot.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, max 512 bytes)**

   ``ssid`` (required, string)
       At most 32 bytes at the API. **Empty string clears stored credentials and disables STA.**

   ``password`` (optional, string)
       At most 64 bytes. Omit or empty keeps stored password unless ``open`` is ``true``.

   ``open`` (optional, boolean)
       ``true`` for open network; ignores ``password``.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}`` does not mean an IP was obtained; failure
     ``{"result":"fail","error":"…"}``
   * **HTTP 400** — Invalid body, missing/non-string ``ssid``, or SSID/password too long

   Current STA code copies null-terminated strings; keep SSID within 31 bytes and password within
   63 bytes to avoid truncation.

POST /api/net/country
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/net/country``

Sets the Wi-Fi country code, persists it in NVS, and applies it to the Wi-Fi regulatory domain.
The default is ``CN`` (2.4 GHz channels 1-13); ``CONFIG_MINIHUB_WIFI_COUNTRY_CODE`` changes the
default. 802.11d is disabled, so the configured regulatory domain is not overridden by the AP's
country IE. When Wi-Fi is already running, STA reconnects to use the new channel range immediately.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, max 512 bytes)**

   ``country`` (required, string)
       Case-insensitive ISO country code supported by ESP-IDF (for example ``CN``, ``US``, ``JP``,
       ``DE``), or ``01`` for world safe mode.

.. container:: mh-api-block mh-api-returns

   * **HTTP 200** — ``{"result":"ok"}`` when saved and applied; on failure
     ``{"result":"fail","error":"…"}``
   * **HTTP 400** — Invalid body, missing/non-string ``country``, or unsupported code

.. _rest-rules:

GET /api/rules · POST /api/rules/import
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/rules · POST /api/rules/import``

GET returns full ``rules.json``. POST accepts the rules document directly (max 128 KiB) or JSON with
``url`` for Hub download. URL must be HTTP or HTTPS and under 512 bytes. Point conditions ``when``
and ``if``: :doc:`/local_automation/rules_engine`.

.. _rest-scenes:

GET /api/scenes · POST /api/scenes/import · POST /api/scenes/invoke
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/scenes · POST /api/scenes/import · POST /api/scenes/invoke``

GET returns full ``scenes.json``. ``import`` requires a JSON object with ``scenes`` array (max 128 KiB);
no URL import. ``invoke`` reads at most 127 bytes; body sets ``scene_id`` (also accepts ``id``), e.g.
``{"scene_id":"evening"}``. **HTTP 404** if scene missing. **HTTP 200** and ``{"result":"ok"}`` means
accepted, not that every action finished.

On new invoke or scene reload, Hub requests stop of the current scene. Repeat counts, delays, and cancel
timing: :doc:`/local_automation/scenes`.

.. _rest-updates:

GET /api/update/notes
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/update/notes``

Local firmware, Web console, and LCD UI versions and release notes; does not contact deployment server.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``firmware_version``, ``firmware_note``, ``web_version``, ``web_note``,
     ``ui_version``, ``ui_note``, ``ui_update_error``. Missing notes or Web/LCD versions are
     empty strings. ``ui_update_error`` is empty after a successful LCD UI upgrade.

Check and install updates
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/update/hints · POST /api/update/check · GET /api/update/check · POST /api/update/apply``

1. ``POST /api/update/check`` starts background check; returns ``{"result":"pending"}``. New requests
   during check merge into the next round. ``unavailable`` if update subsystem did not start.
2. Poll ``GET /api/update/check``. ``pending`` means queued or running; ``idle`` means no pending task,
   not necessarily success.
3. ``GET /api/update/hints`` reads cache only. ``firmware``, ``web``, ``assets``, ``ui`` are objects or
   ``null``; ``plugins`` is an array.
4. ``POST /api/update/apply`` fetches index from :ref:`rest-deploy-index` and applies updates. Body
   ``type`` may be ``firmware``, ``asset``, ``web``, or ``ui``. Cache field is ``assets``; request
   parameter is ``asset``. Plugin upgrades: :ref:`rest-store-upgrade`.

Optional boolean ``force`` defaults ``false``. When ``true``, firmware, Web, and LCD UI prefer
reinstalling current version, else newest applicable. Firmware update runs in background; progress:
:ref:`rest-ota`. Asset and Web writes finish before response. An LCD UI apply writes
``/data/ui`` in place when free space can hold the largest file; otherwise it stages the
pack on external LittleFS and replaces ``/data/ui`` on the next boot, before the panel loads.

With cookies from :ref:`rest-login`:

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/update/check"
   # If pending, repeat GET until idle.
   curl -fsS -b cookies.txt "$HUB/api/update/check"
   curl -fsS -b cookies.txt "$HUB/api/update/hints"

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``apply`` returns ``{"result":"ok","pending":0}``. Request may succeed with nothing
     to update and no firmware download started. ``pending`` is not OTA progress.
   * **HTTP 400** — Unknown ``type``, empty body, or invalid JSON
   * **HTTP 500** — No deployment URL configured, or download/install failed

.. _rest-ota:

GET /api/ota · POST /api/ota · POST /api/ota/upload
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/ota · POST /api/ota · POST /api/ota/upload``

These routes update Hub firmware. End-device upgrade: :ref:`rest-device-ota`.

* ``GET /api/ota`` returns ``state``, ``error``, ``progress``, ``bytes_written``, ``source``,
  ``ota_target``, ``ota_targets``, ``needs_format``.
* ``POST /api/ota`` reads at most 255 bytes JSON with required ``url`` (HTTP or HTTPS app image).
  Success **HTTP 200** ``{"result":"started"}``; **409** if a task is already running.
* ``POST /api/ota/upload`` uploads raw ``.bin`` with ``Content-Length``. Not in :ref:`mcp-allowlist`.

Built-in A/B layout writes inactive slot; external staging hands image to Vibe Mode.

External staging also supports:

* ``/api/ota/target`` — ``{"target":"sdmmc"}`` or ``{"target":"usb"}``; returns ``result`` and ``target``.
* ``/api/ota/targets`` — ``{"targets":["sdmmc","usb"]}`` with at least one medium; returns ``result`` and
  enabled ``targets``. When both available, SD is tried first.
* ``/api/ota/format`` — When state returns ``state: 4`` and ``needs_format``, confirm erase with this
  ``target``. Success ``result: "ok"`` and ``target``; Hub may resume pending URL OTA. Poll OTA state;
  re-upload if the original was upload.
* ``/api/ota/abort`` — No body; cancel task or close format prompt. ``{"result":"ok"}``; poll for final state.

Ops flow: :doc:`/products_and_field/hub_firmware_upgrade`; factory partitions: :doc:`/products_and_field/deployment_and_production`.

.. _rest-radios:

Radio stacks and provisioning state
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/radio/provision``

Always registered. Boolean fields in the response:

* ``zigbee_available``, ``ble_mesh_available``, ``matter_available``: firmware includes stack support.
* ``ble_mesh_running``: BLE Mesh stack running. ``matter_ready``: Matter controller ready.
* ``zigbee_permit_join``, ``ble_mesh_permit_provision``: join/provision windows open.
* ``ble_mesh_provisioning``: provision window open or provisioning active; alone does not mean a node finished.
* ``busy``: at least one of ``zigbee_permit_join`` and ``ble_mesh_provisioning`` true. Does not reflect Matter commissioning.

.. container:: mh-api-block mh-api-command

   ``POST /api/zigbee/permit_join`` · ``POST /api/ble_mesh/permit_provision``

Windows are mutually exclusive. Body ``seconds`` sets duration; default 60 when omitted. ``{"seconds":0}``
closes the window. Check ``result`` in the body; HTTP 200 does not guarantee success. Limits and
examples: :doc:`/device_connectivity/zigbee`, :doc:`/device_connectivity/ble_mesh`.

Clients may subscribe on :ref:`WebSocket <rest-events>` to ``radio.permit_opened`` and
``radio.permit_closed``, then re-query state.

Stack-specific routes register only when that stack is in the build:

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - Prefix
     - Purpose
   * - ``/api/zigbee/*``
     - Permit join, install codes, device management
   * - ``/api/ble_mesh/*``
     - Permit provision, device management
   * - ``/api/matter/*``
     - Controller status, commissioning window, commission, devices, fabric reset; :doc:`/device_connectivity/matter`
   * - ``/api/thread/*``
     - :ref:`Status <rest-thread-status>`, :ref:`start/stop border router <rest-thread-start-stop>`,
       :ref:`read/write dataset <rest-thread-dataset>`

.. _rest-thread-status:

GET /api/thread/status
~~~~~~~~~~~~~~~~~~~~~~

Thread routes below exist only when ``CONFIG_MINIHUB_THREAD_ADAPTER`` is enabled.
``GET /api/thread/status`` returns :doc:`Thread border router </device_connectivity/thread>` state:

* ``enabled_in_firmware`` and ``border_router``: both ``true`` when firmware includes border router.
* ``config_enabled``: ``adapters.thread.enabled``; not the same as finished start.
* ``ready``: border router initialized. ``dataset_set``: active operational dataset present.
* ``role``: Thread role. ``disabled`` not enabled; ``detached`` not attached. After attach:
  ``child``, ``router``, or ``leader``. ``channel`` current channel, or ``null`` if unknown.
* ``rcp_probe_pending``: waiting for external RCP; only when UART RCP probe is compiled in.
* ``last_error``: latest error or ``null``.

.. _rest-thread-start-stop:

POST /api/thread/start · POST /api/thread/stop
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

No request body. On HTTP 200, check ``status``: ``ok`` on success, ESP-IDF error name on failure.
``start`` failure may include ``message``.

* ``start``: Start border router and persist enabled. Does not go through adapter registry
  arbitration; check :doc:`radio combinations </device_connectivity/radios_and_access_overview>` first. May return ``ok`` while waiting for
  RCP; query :ref:`rest-thread-status`.
* ``stop``: Stop border router and RCP probe retries; clear enabled. ``ok`` even if stack already stopped.

.. _rest-thread-dataset:

GET / POST /api/thread/dataset
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Operational dataset contains network key; do not expose request or response.

* **GET** — Active dataset. Success: ``dataset`` (hex TLV string) and ``length`` (decoded bytes).
  Stack not started: ``status: "ESP_ERR_INVALID_STATE"``. No active dataset:
  ``status: "ESP_ERR_NOT_FOUND"``.
* **POST** — JSON with ``dataset`` as hex TLV for target network. If stack not started, Hub tries start
  first. On success, writes active dataset to ``adapters.thread.dataset``; ``{"status":"ok"}``.

.. warning::

   Empty POST body, or missing/empty/non-string ``dataset``, attempts to form a new network instead of
   keeping the previous dataset. Use GET to read current config.

POST fails with HTTP 400 on read failure, JSON parse failure, or hex format error. On HTTP 200 still
check response. Apply/read failures set ``status`` to ESP-IDF error name; may include ``message``. Dataset
passing format check but over OpenThread capacity returns ``ESP_ERR_INVALID_SIZE``.

.. _rest-dev-web:

PUT /api/dev/web/
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``PUT /api/dev/web/`` *relative path*

With ``CONFIG_MINIHUB_WEB_UI``, write console files under ``/data/web/`` (max 512 KiB), e.g.
``PUT /api/dev/web/login.html``. Steps: :doc:`/quick_start/web_console`.

.. _rest-dev-catalog:

GET / PUT / DELETE /api/dev/catalog CSV
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET`` / ``PUT`` / ``DELETE /api/dev/catalog/devices.csv``

   ``GET`` / ``PUT`` / ``DELETE /api/dev/catalog/parameters.csv``

Requires ``CONFIG_MINIHUB_WEB_UI``. ``devices.csv`` defines device types and parameter lists;
``parameters.csv`` defines labels and widgets. Hub joins by parameter name for :ref:`rest-widgets`.

* GET returns the CSV source file.
* PUT uploads source CSV (max 128 KiB), incremental merge by primary key, then reloads catalog.
  ``devices.csv`` key ``device_id``; ``parameters.csv`` key ``parameter``. Rows with empty key skipped;
  untouched existing rows kept.
* DELETE removes source file. With ``CONFIG_MINIHUB_DW_EMBEDDED_CSV``, may fall back to embedded catalog
  without writing embedded data back to source.

Local panel: ``python3 tools/dev_sync.py --open``.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200 GET** — ``text/csv``
   * **HTTP 200 PUT** — JSON ``result``, ``file``, ``bytes``, ``added``, ``updated``, ``skipped``, ``devices``
   * **HTTP 200 DELETE** — JSON ``result``, ``file``, ``removed``, ``reloaded``, ``devices``
   * **HTTP 400** — Wrong filename or invalid table (missing columns, ``primary_param`` not in list, etc.)
   * **HTTP 404 GET** — Source file missing

.. _rest-event-log:

GET /api/events
~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/events``

Returns up to 16 recent Hub events, oldest to newest. Each has ``event_type``, ``timestamp_ms``,
optional ``detail``. For live stream use :ref:`rest-events`.

.. _rest-events:

GET /ws/events
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /ws/events``

WebSocket subscription to the Hub event bus. Each frame has at least ``event_type`` and
``timestamp_ms``. Publisher JSON is in ``data`` when provided. Plugins and OEM firmware may publish
via ``minihub_event_bus_publish()``.

.. only:: not hide_l3

   ELF modules use ``event_publish``.

Host ``event_type`` values:

.. list-table::
   :header-rows: 1
   :widths: 30 34 36

   * - ``event_type``
     - When
     - Extra fields
   * - ``point.updated``
     - Point ``value`` or ``props`` changed. Rules listen here.
     - ``point_index``, ``old_value``, ``new_value``. No ``point_id``. Map index via :ref:`rest-points`
       array. After delete, indices may shift.
   * - ``point.registered``
     - New point. Re-register same ``point_id`` updates in place; no event.
     - ``data``: ``point_id``, ``type``, ``adapter``
   * - ``point.unregistered``
     - Point removed; one frame per point, including bulk cleanup on reload or
       ``minihub_point_unregister_by_adapter``.
     - ``data``: ``point_id``
   * - ``command.invoked``
     - Published before adapter handler; not command outcome. No event if point or handler missing.
     - ``data``: ``point_id``, ``cmd``
   * - ``adapter.loaded``
     - Adapter ``start()`` succeeded. Command registration only when ``handle_command()`` exists.
     - ``data``: ``adapter``
   * - ``radio.permit_opened``
     - Zigbee or BLE Mesh join/provision window opened (LCD or Web).
     - ``data``: ``adapter`` (``zigbee`` / ``ble_mesh``), ``reason`` (e.g. ``60s``)
   * - ``radio.permit_closed``
     - Zigbee or BLE Mesh window closed.
     - ``data``: ``adapter`` (``zigbee`` / ``ble_mesh``), ``reason`` when stack provides (e.g.
       ``manual`` / ``timeout``)
   * - ``hub.reloaded``
     - Hub soft reload returned success. Not published on failure.
     - ``data.ok`` ``true``. Re-fetch points and adapters.
   * - ``store.module.installed``
     - Plugin install, upgrade, or reinstall finished.
     - ``data``: ``id``, ``type``, ``upgrade``
   * - ``device_widgets.updated``
     - Per-type icon fetch succeeded.
     - ``data``: ``device``
   * - ``hub.ready``
     - Host startup complete.
     - None

.. container:: mh-api-block mh-api-attention

   **Note**

   Example WebSocket ``point.updated`` frame; in-process :doc:`JS callbacks </plugins_and_api/api_reference/js_plugin_core_host_api>` use a
   different payload.

   .. code-block:: json

      {"event_type":"point.updated","timestamp_ms":2000,"point_index":0,"old_value":"off","new_value":"on"}

   ``old_value`` and ``new_value`` are point summaries. They may match on props-only change or debounce
   trailing publish. Debounce and history: :ref:`point-events`.

ESP-IDF provisioning emits ``wifi.provisioning``, ``wifi.provision_failed``, ``wifi.provisioned`` on
products that call ``minihub_provision_start()``. Factory builds use open hotspot ``PROV_MiniHub`` for
Wi-Fi; see :doc:`/networking_and_remote_access/networking_and_routing`.

.. _rest-store:

Store plugin REST API
---------------------

:ref:`Store sources <rest-store-config>` · :ref:`Refresh catalog <rest-store-refresh>` · :ref:`Query catalog <rest-store-catalog>` ·
:ref:`Install <rest-store-install>` · :ref:`Upgrade and uninstall <rest-store-upgrade>` · :ref:`Reinstall <rest-store-reinstall>` ·
:ref:`Modules <rest-modules>` · :ref:`Module RPC <rest-module-rpc>` · :ref:`Config packs <rest-packs>`

Install and reload
~~~~~~~~~~~~~~~~~~

These Hub routes use :ref:`rest-login` auth. Catalog refresh, query, install, upgrade, reinstall, and
uninstall need ``CONFIG_MINIHUB_STORE``.

1. Change Store source if needed: :ref:`rest-store-config`.
2. ``POST /api/store/refresh``, poll ``GET /api/store/refresh``. Continue when ``result`` is ``ok``;
   stop on ``aborted`` or ``error``; check source and error text.
3. Read target plugin ``type`` and ``id`` from :ref:`rest-store-catalog`; pass unchanged to
   :ref:`rest-store-install`. Hub downloads from catalog ``url``; direct ``.mhub`` upload is not accepted.
4. After successful reload, check JS modules via :ref:`rest-modules` or packs via :ref:`rest-packs`.

``reload`` defaults ``true`` on install, upgrade, reinstall, and uninstall. On success Hub tries async
soft reload; response does not include reload outcome. Subscribe to :ref:`rest-events` for ``hub.reloaded``
beforehand. Batch jobs may set ``"reload":false`` and call :ref:`rest-hub-reload` once.

.. _rest-store-config:

GET / POST /api/store/config
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET / POST /api/store/config``

GET returns ``custom_url``, ``disable_default``, ``default_url`` (firmware built-in URL). POST writes
NVS; config change aborts in-flight catalog refresh.

.. container:: mh-api-block mh-api-parameters

   **Parameters (POST JSON body, at most 319 bytes read)**

   * ``custom_url`` (string): HTTP or HTTPS Store root; empty or omit clears custom source.
   * ``disable_default`` (boolean): ``true`` disables built-in source; omit keeps current. Built-in
     disabled without custom URL returns **HTTP 400**.

When toggling only ``disable_default``, GET current ``custom_url`` and send both:

.. code-block:: json

   {"custom_url":"http://192.0.2.10:8080","disable_default":true}

POST success: ``result: "ok"`` plus the three GET fields. Refresh catalog after config change.

.. _rest-store-refresh:

POST /api/store/refresh
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/refresh``

Background fetch of :ref:`deploy-catalog` from each source; merged by plugin ID with custom entries
winning on duplicate ID. When ``disable_default`` true, only custom sources. HTTP client timeout 5 s;
Hub saves merge if any source returns a catalog.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"pending"}``; does not queue duplicate refresh
   * **HTTP 500** — Background task could not start

GET /api/store/refresh
~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/store/refresh``

Poll refresh status; does not start a new job.

.. container:: mh-api-block mh-api-returns

   **Returns**

   **HTTP 200** — ``result`` ``idle`` (never refreshed), ``pending``, ``ok``, ``aborted`` (Store config
   changed), or ``error`` (with ``error`` string).

.. _rest-store-catalog:

GET /api/store/catalog
~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/store/catalog``

Prefers Hub-local catalog; falls back to Store sources when local read fails. For freshest data, call
:ref:`rest-store-refresh` first.

.. container:: mh-api-block mh-api-returns

   **Returns**

   **HTTP 200** — JSON array. Besides :ref:`catalog fields <deploy-catalog-fields>`, each entry has
   ``installed`` and ``upgrade_available``. ``installed_version`` when installed version is readable.

``type`` may be ``module`` or ``pack``. Local deploy tools mark both JS modules and config-only packs as
``module``, distinguished by ``config_only``. Only pure config packs may interchange these ``type`` values.

.. _rest-store-install:

POST /api/store/install
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/install``

Fetches and unpacks ``.mhub`` from catalog download URL. JS modules unpack to
``/store/modules/ID.staging/`` then rename to ``/store/modules/ID/``. Config-only packs keep manifest
``/data/config/packs/ID.json`` only; no module directory.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body, at most 255 bytes read)**

   * ``type``, ``id`` (required, strings): from catalog entry.
   * ``reload`` (optional, boolean): request soft reload; default ``true``.
   * ``upgrade`` (optional, boolean): ``true`` runs :ref:`upgrade checks <rest-store-upgrade>`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — Missing ``type``, ``id``, or invalid body
   * **HTTP 404** — No matching catalog entry
   * **HTTP 409** — Already installed without upgrade, or upgrade check failed
   * **HTTP 500** — Required capability disabled, storage, download, unpack, or verify failure

.. container:: mh-api-block mh-api-attention

   **Note**

   When catalog ``size`` is positive, download length must match. Hub does not verify ``sha256`` on
   packages. Max package size ``CONFIG_MINIHUB_HUB_MAX_BYTES`` (default 1 MiB, 64 KiB–4 MiB).
   ZIP at most 64 entries; single entry max 2 MiB. ``id`` length must be under 48 bytes at install.

.. _rest-store-upgrade:

POST /api/store/upgrade · POST /api/store/uninstall
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/upgrade · POST /api/store/uninstall``

Both require string ``type`` and ``id``; optional ``reload`` boolean default ``true``. Success **HTTP 200**
``{"result":"ok"}``. **400** invalid body; **500** operation failed.

* **Upgrade** — Same as install with ``"upgrade":true``. Allowed when catalog version is newer. For
  modules, replace may be allowed when comparable ``binary_size`` or ``adapter_version`` changes.
  **404** no catalog entry; **409** upgrade check failed.
* **Uninstall** — Removes package. Missing package is not an error.

Version compare: dot-separated first three numeric segments; if all equal, lexicographic on full string.
Installed version string kept at most 31 bytes.

.. warning::

   Uninstalling a module removes its ``adapters.json`` entry. Reinstall does not restore prior edits.
   To keep config, use :ref:`rest-store-reinstall`.

.. _rest-store-reinstall:

POST /api/store/reinstall
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/reinstall``

Re-downloads from catalog and overwrites installed copy; skips version compare; keeps module adapter
config and enabled state. Same body as :ref:`rest-store-upgrade`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — Invalid body or missing ``type``, ``id``
   * **HTTP 404** — No catalog entry, or module/pack not installed
   * **HTTP 500** — Download, unpack, or other install step failed

.. _rest-modules:

GET /api/modules
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/modules``

Module list and load state. Config-only packs: :ref:`rest-packs`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   **HTTP 200** — JSON array. Each entry: ``id``, ``name``, ``version``, ``adapter``, ``installed``,
   ``enabled``, ``loaded``, ``firmware_supported``, ``load_blocked``, ``has_rpc``, etc. JS modules
   ``runtime`` ``"js"``; omitted when unknown. ``loaded`` does not mean ``setup()`` succeeded; check
   points or RPC.

.. only:: not hide_l3

   ``runtime`` may be ``native`` (ELF ``.so``) or ``hybrid`` (native plus ``main.js``). Hybrid optional
   ``entry`` ``js`` or ``native``.

POST /api/modules
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/modules``

Set module ``id`` and one operation. When multiple flags are set, only the first matching action below runs.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body)**

   1. ``"delete":true`` — Remove ``/store/modules/ID/`` and ``adapters.json`` entry; keeps module-private NVS keys.
   2. ``enabled`` (boolean) — Enable or disable module.
   3. ``"clear_load_guard":true`` — Remove ``.load_guard``. Stale ``loading`` after interrupted load blocks auto-load; ``ok`` does not.

   Optional ``reload`` boolean default ``true`` requests soft reload after success.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 200** — ``{"result":"ok","id":"…","reloaded":true}``; ``reloaded`` means reload requested
   * **HTTP 400** — Missing ``id``, no operation, or invalid body
   * **HTTP 500** — Module operation failed

.. _rest-module-rpc:

POST /api/modules/ID/rpc
~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/modules/ID/rpc``

Replace ``ID`` in the path with module ID. JS modules register handlers in ``setup()`` with
``host.module.registerRpc``; see :doc:`/plugins_and_api/api_reference/js_plugin_core_host_api`.

.. only:: not hide_l3

   ELF modules may export ``minihub_module_rpc``.

.. container:: mh-api-block mh-api-parameters

   **Parameters (JSON body)**

   ``method`` (required, string)
       Non-empty RPC name. ``cloud_login_ui`` is handled by Host, not forwarded.

   ``params`` (optional, object)
       JSON parameters.

.. container:: mh-api-block mh-api-returns

   **Returns**

   * **HTTP 400** — Invalid RPC path, empty/oversized/malformed body, missing non-empty ``method``, or
     ``params`` not an object
   * **HTTP 401** — Auth failed
   * **HTTP 500** — Cannot dispatch, e.g. worker busy
   * **HTTP 200** — Parse JSON before judging success. On dispatch success, module-defined result; on
     failure e.g. ``{"result":"fail","error":"method_not_found"}``.

   Dispatch errors include ``module_not_ready`` or ESP error names. Client should use ``error``, not
   optional localized ``message``. Modules may define their own failure shapes.

.. code-block:: bash

   # Set HUB and cookies.txt per REST auth above; replace module and method.
   response=$(curl -fsS -b cookies.txt -H 'Content-Type: application/json' \
     -d '{"method":"status","params":{}}' "$HUB/api/modules/my_module/rpc") &&
     jq -e 'if type == "object" then .result != "fail" else true end' <<< "$response"

.. container:: mh-api-block mh-api-attention

   **Note**

   Body limit 16 KiB. With JS plugins, calls usually run outside the HTTP task; may run synchronously if
   async dispatch cannot start. MCP ``hub.api`` allows only :ref:`mcp-rpc-allowlist` methods.

GET /api/modules/ID/preview
~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/modules/ID/preview``

Query ``point_id`` required. Hub calls module ``camera_preview``; success ``image/jpeg``, not cached.
**400** missing point ID; **404** no snapshot; **500** module not ready or preview failed.

.. _rest-packs:

GET /api/packs · POST /api/packs
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/packs · POST /api/packs``

GET lists installed JSON config packs. POST JSON with string ``id`` and boolean ``enabled`` or
``"delete":true``. When both present, delete wins. Optional ``reload`` defaults true.

* Enable: ``{"id":"my_pack","enabled":true}``
* Disable: ``{"id":"my_pack","enabled":false}``
* Delete: ``{"id":"my_pack","delete":true}``

Success HTTP 200 with ``result: "ok"``, ``id``, ``reloaded`` (reload requested, not completed). **400**
invalid or missing action; **500** pack operation failed.

Development and production
~~~~~~~~~~~~~~~~~~~~~~~~~~

* Dev machine pack: :doc:`/plugins_and_api/store_plugins/pack_and_deploy`
* Factory preinstall: :ref:`factory-preinstall`

.. only:: not hide_l3

   * Native module compatibility: :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`

.. _rest-deploy-index:

Deployment index
----------------

The routes below are served by the deployment server, not Hub :ref:`rest-store`. Deploy root
``MINIHUB_PLUGINS_DEPLOY_DIR`` defaults to ``~/workspace/minihub_store`` for plugins, firmware,
assets, Web console, and LCD UI. Run ``python3 tools/store_server.py --deploy ROOT`` locally;
default port ``8080``, change with ``--port``.

Default Store ``https://minihub.espressif.com`` exposes the same routes:
:ref:`deploy-catalog` · :ref:`Firmware <deploy-firmware>` · :ref:`deploy-assets`.

Plugins
~~~~~~~

Each config-only pack or JS plugin uses one ``Stores/Common/ID/`` directory. Native and hybrid modules
are not Store packages. ``python3 tools/pack_store_module.py pack ID`` writes ``catalog.json`` and
``.mhub`` in that directory. After copying ``.mhub`` from elsewhere,
``python3 tools/sync_store_catalog.py --from-store`` rebuilds missing entries.

.. code-block:: text

   ROOT/Stores/Common/ID/ID.mhub
   ROOT/Stores/Common/ID/catalog.json

Use catalog ``url`` for download; do not build paths from ID and version. Local URLs are often
``/files/Stores/Common/ID/ID.mhub``; public Store may return versioned paths such as
``/files/Stores/Common/ID/releases/1.0.0/ID.mhub``.

.. _deploy-catalog-fields:

Plugin catalog fields
~~~~~~~~~~~~~~~~~~~~~

Local pack tools emit one ``catalog.json`` object per plugin; example under ``plugins`` in
:ref:`deploy-catalog`. Example ``sha256`` is format-only, not a real digest.

* ``type`` — always ``"module"``.
* ``id`` — plugin ID; matches directory and ``.mhub`` basename.
* ``name`` — display name; default ``id``.
* ``version`` — from ``module.json``; default ``1.0.0``.
* ``vendor`` — vendor string from ``module.json``; default empty.
* ``description`` — ``description`` or ``comment`` from ``module.json``.
* ``adapter`` — ``adapter``, ``inject.adapter``, or first ``requires`` entry. Catalog field does not
  mean adapter is enabled.
* ``requires`` — capability list: ``WiFi``, ``WiFi_SoftAP``, ``Zigbee``, ``BLE``, ``BLE_mesh``,
  ``Thread_Matter``, ``Matter``, ``MQTT_Broker``, ``Modbus``. ``WiFi`` is STA uplink;
  ``WiFi_SoftAP`` reserved. ``BLE`` and ``BLE_mesh`` both map to ``ble_mesh`` adapter. Empty list: no deps.
* ``url`` — package download path.
* ``targets`` — chip list such as ``["esp32s31"]``. ``any``, ``ALL``, ``*`` match any chip.
* ``runtime`` — ``"pack"`` (config-only) or ``"js"``.
* ``config_only`` — ``true`` for config-only JSON packs.
* ``size`` — ``.mhub`` bytes.
* ``sha256`` — SHA-256 of ``.mhub`` as 64 hex chars.
* ``host_api`` — JS Host API version from ``module.json``; default ``0``.

``ui`` and ``capabilities`` are not catalog fields. After install, module ``ui`` via :ref:`rest-modules`.

Device query parameters
~~~~~~~~~~~~~~~~~~~~~~~

Device requests to ``/api/catalog``, ``/api/firmware``, ``/api/assets``, ``/api/web``, ``/api/ui``, or
``/files/…`` may include:

* ``mac`` — lowercase colon-separated MAC. Server may attach device-specific plugin versions. Optional.
* ``chip`` — lowercase ``CONFIG_IDF_TARGET``. Filters plugins and firmware; omitted: no chip filter.
* ``board`` — product ``CONFIG_MINIHUB_BOARD``, e.g. ``ESP32-S31-Function-Coreboard-1``. When set, only
  firmware versions whose ``boards.txt`` includes this board, ``*``, or ``ALL``. Omitted: all versions
  including those without ``boards.txt``.
* ``cur_version`` — running firmware version on device.
* ``caps`` — catalog only. Comma-separated enabled capabilities. Omitted: no cap filter; ``caps=`` means none enabled.

.. _deploy-catalog:

GET /api/catalog
~~~~~~~~~~~~~~~~

Deployment server aggregates plugin catalogs; filters by ``chip`` and ``caps``. Plugin ``requires`` must
all be satisfied. Hub filters again by ``targets`` and checks capabilities before install. Disabling a
required capability does not uninstall the plugin; load skips it next time.

Unlike Hub :ref:`rest-store-catalog`, returns a JSON object:

* ``plugins`` array of matches; empty with ``status`` ``no_plugin_for_version`` when none.
* ``firmware_upgrade`` summary. ``available`` true when app image matches chip and board; ``version`` and
  ``firmware_url`` for highest applicable. With ``cur_version``, ``newer`` indicates update. Hub firmware
  checks use :ref:`deploy-firmware`, not this summary alone.

Query local server and save for ``jq``:

.. code-block:: bash

   STORE=http://127.0.0.1:8080
   catalog=$(curl -fsS "$STORE/api/catalog?chip=esp32s31&board=ESP32-S31-Function-Coreboard-1&cur_version=0.1.0") &&
     jq . <<< "$catalog"

HTTP 200. Example with matching plugins and highest firmware:

.. code-block:: json

   {
     "status": "ok",
     "plugins": [
       {
         "type": "module",
         "id": "foo",
         "name": "Foo",
         "version": "1.0.0",
         "runtime": "js", "host_api": 0, "requires": [],
         "targets": ["esp32s31"],
         "url": "/files/Stores/Common/foo/foo.mhub",
         "size": 1234,
         "sha256": "0000000000000000000000000000000000000000000000000000000000000000"
       }
     ],
     "firmware_upgrade": {
       "available": true,
       "version": "0.1.0",
       "newer": false,
       "firmware_url": "/files/Firmwares/esp32s31/0.1.0/minihub-esp32s31-0.1.0.bin"
     }
   }

Local server ``url`` values are site-relative. Download example ``foo``:

.. code-block:: bash

   pkg_url=$(jq -er '.plugins[] | select(.id == "foo") | .url' <<< "$catalog") &&
     curl -fsS -o foo.mhub "$STORE$pkg_url"

.. _deploy-firmware:

GET /api/firmware
~~~~~~~~~~~~~~~~~

One directory per chip and version; no JSON inside:

.. code-block:: text

   ROOT/Firmwares/esp32s31/0.1.0/minihub-esp32s31-0.1.0.bin
   ROOT/Firmwares/esp32s31/0.1.0/release_notes.txt
   ROOT/Firmwares/esp32s31/0.1.0/boards.txt
   ROOT/Firmwares/esp32s31/0.1.0/bootloader.bin
   ROOT/Firmwares/esp32s31/0.1.0/partition-table.bin
   ROOT/Firmwares/esp32s31/0.1.0/merged.bin
   ROOT/Firmwares/esp32s31/0.1.0/minihub.elf
   ROOT/Firmwares/esp32s31/0.1.0/flash_command.txt

``python3 tools/publish_firmware.py --board …`` publishes app image, notes, and ``boards.txt`` (one board per
line). ``python3 tools/gen_flash_binaries.py`` adds remaining flash files in the same folder. Chip directory
names are lowercase.

``flash_command.txt`` carries ``--port <PORT>`` before ``write_flash`` and flash options
(``--flash-mode`` / ``--flash-freq`` / ``--flash-size``) after it: esptool v5 treats ``--port``
as a global option (putting it after ``write_flash`` fails with ``No such option``) and rejects
flash options before the subcommand; without ``--port`` esptool scans every serial port. Pass the
board port when generating the folder (``--port /dev/cu.usbmodem1101`` on
``gen_flash_binaries.py``, or ``--flash-port /dev/cu.usbmodem1101`` on ``tools/deploy.sh``),
otherwise replace ``<PORT>`` before running the command.

``GET /api/firmware`` returns JSON array of runnable app images for requested ``chip`` (and ``board``); device
filters again by ``targets`` / ``boards``:

.. code-block:: bash

   curl -fsS "http://127.0.0.1:8080/api/firmware?chip=esp32s31&board=ESP32-S31-Function-Coreboard-1&cur_version=0.1.0"

.. code-block:: json

   [
     {
       "id": "esp32s31-0.1.0",
       "name": "minihub-esp32s31-0.1.0",
       "version": "0.1.0",
       "chip": "esp32s31",
       "targets": ["esp32s31"],
       "boards": ["ESP32-S31-Function-Coreboard-1"],
       "sha256": "0000000000000000000000000000000000000000000000000000000000000000",
       "size": 1234,
       "release_note": "first cut",
       "url": "/files/Firmwares/esp32s31/0.1.0/minihub-esp32s31-0.1.0.bin"
     }
   ]

* ``version`` — version directory name.
* ``chip`` and ``targets`` — chip directory name.
* ``boards`` — applicable boards when ``boards.txt`` exists in version dir.
* ``sha256`` — ``.bin`` SHA-256 as 64 hex chars.
* ``size`` — bytes.
* ``release_note`` — contents of ``release_notes.txt`` in same directory.
* ``url`` — app image download path. Multiple app ``.bin`` in one version dir: ``id`` includes file name.

Normal updates: Hub picks highest applicable version by ``targets`` and ``boards``. Leading ``v`` in version
ignored when comparing. Running version from ``CONFIG_MINIHUB_VERSION`` or app descriptor when unset.

``minihub_update_check()`` checks only; does not download. Newer version triggers hint; matching running
version with size or digest change may also trigger. ``minihub_update_apply()`` calls ``minihub_ota_start_url()``
when update needed; progress via :ref:`GET /api/ota <rest-ota>`. Firmware index ``sha256`` compares metadata;
download does not verify by this field. See :doc:`/products_and_field/hub_firmware_upgrade`.

.. _deploy-assets:

Assets, Web, and LCD UI
~~~~~~~~~~~~~~~~~~~~~~~

``store_server.py`` on ``GET /api/assets``, ``GET /api/web``, or ``GET /api/ui`` scans ``Assets/``,
``Webs/`` version directories, or ``LCD_UI`` style and ``_shared`` version directories and builds
``minihub.deploy.index/1`` manifests dynamically; no static ``index.json``.

``python3 tools/gen_deploy_index.py --deploy ROOT`` from ``model/*.csv`` and icons:

* ``Assets/device_widgets.json`` — by ``device_id`` with device ``icon`` and per-parameter ``meta``.
* ``Assets/parameters.json`` — global parameter registry by name (``meta``).

``--only assets`` rebuilds lookup tables only. ``--sync-source`` copies ``model/`` and ``images/`` from
component to deploy tree first. ``parameters.csv`` ``css`` column holds class names; no per-parameter stylesheet.
Console loads styles via :ref:`rest-widgets` and ``/web/css/device_widgets.css``.

.. code-block:: text

   ROOT/Assets/device_widgets.json
   ROOT/Assets/parameters.json
   ROOT/Assets/model/*.csv
   ROOT/Assets/images/devices/*.svg
   ROOT/Webs/.../   (manifest at GET /api/web; one directory per published version)
   ROOT/LCD_UI/_shared/<version>/...
   ROOT/LCD_UI/<ui style>/<version>/...              (baseline design panel)
   ROOT/LCD_UI/<ui style>/<version>/<W>x<H>/...      (other panel variants; manifest at GET /api/ui)

``GET /api/ui`` selects the LCD UI tree by the optional ``style=<id>`` and ``panel=<W>x<H>``
query parameters. A Hub sends its active UI style (from ``/data/ui/active.json``) and its
display panel size (for example ``?style=halo&panel=1024x600``); ``style`` narrows the index
to that style, and a style without an explicit ``<W>x<H>/`` tree falls back to its baseline.
``_shared`` files are always included. Requests without ``panel`` receive only the baseline tree
at ``<version>/``, which keeps older firmware working. Files under ``<W>x<H>/`` map onto the same
on-device ``/data/ui/styles/<style>/`` paths.

.. code-block:: bash

   STORE=http://127.0.0.1:8080
   curl -fsS "$STORE/api/assets"
   curl -fsS "$STORE/api/assets/device/light"
   curl -fsS "$STORE/api/web"
   curl -fsS "$STORE/api/ui?style=halo&panel=1024x600"

Per-type asset fetch:

* ``GET /api/assets/device/TYPE`` — metadata only. When type not in index but
  ``Assets/images/devices/TYPE.svg`` exists, returns ``icon`` and empty ``parameters``; else **404** if missing.
* ``GET /api/assets/parameter/NAME`` — generic parameter entry by name.
* ``GET /files/...`` — files under deploy root; rejects ``..`` and out-of-root paths.

Hub checks device icons hourly. When ``/data/images/devices/TYPE.svg`` is missing, downloads directly from
``/files/Assets/images/devices/TYPE.svg`` without metadata query. Plugin custom types use same path. Existing
icons are not overwritten. Hub does not download parameter icons.

On bulk update, Hub verifies manifest ``sha256`` before replacing files. Model files go to ``/data/config/model``;
``devices.csv`` and ``parameters.csv`` trigger source merge and catalog reload. Web to ``/data/web``; LCD UI to
``/data/ui``. LCD UI update requires device restart.
When internal free space is too small for an in-place write, the LCD UI can stage on external
LittleFS and replace ``/data/ui`` after reboot. ``GET /api/update/notes`` reports
``ui_update_error`` when the last UI upgrade failed, or an empty string after success.

.. _rest-agent-api:

Agent API
~~~~~~~~~

Available when ``CONFIG_MINIHUB_AGENT`` is enabled (requires ``CONFIG_MINIHUB_MCP_SERVER``).
All routes require session authentication. The Agent uses the esp-claw light core and the
in-process MiniHub MCP tools; no LLM key or IM secret is ever returned in plaintext.

* ``GET /api/v1/agent/status`` — returns ``phase`` (``idle`` / ``thinking`` / ``calling_tool`` /
  ``error``), ``llm_configured``, ``active_request_id``, ``last_tool``, ``last_reply_preview``.
* ``GET /api/v1/agent/config`` — reads ``/data/config/agent.json``. Secret fields are
  masked as ``***`` and include a ``configured`` boolean.
* ``PUT /api/v1/agent/config`` — merges the body into ``agent.json`` (atomic write) and hot-reloads
  LLM, IM and tool visibility. Empty strings or masked placeholders keep the stored secret.
* ``POST /api/v1/agent/chat`` — body ``{"session_id":"web_default","message":"..."}``.
  Returns **202 Accepted** with ``{"request_id": N, "status": "queued"}`` immediately; the
  Agent runs asynchronously so httpd workers never block on the LLM.
* ``GET /api/v1/agent/runs`` and ``GET /api/v1/agent/runs/<id>`` — recent 16 run records
  (``request_id``, ``session_id``, ``status``, ``phase``, ``tool_calls``, ``user_text``, ``reply``, ``error``, ``ts_ms``).
* ``GET /api/v1/agent/skills`` — catalog entries (``id``, ``summary``, ``cap_groups``, ``manage_mode``).
* ``POST /api/v1/agent/skills`` — body ``{"id":"...","content":"---...\\n---..."}``; validates
  ``claw_skill_id_is_valid``, writes ``/data/agent/skills/<id>/SKILL.md`` and publishes it.
* ``DELETE /api/v1/agent/skills/<id>`` — removes a runtime Skill.

``lcd_shortcuts`` holds at most 4 entries. Each entry has ``id``, ``label``, and
``prompt``. An entry with an empty ``id`` or ``prompt`` is dropped. On a display
product with ``CONFIG_MINIHUB_AGENT`` enabled, the System page Agent card uses the
first two ``label`` values as button text and submits the matching ``prompt`` on
tap. The card shows the full last reply, and the reply area scrolls vertically.
``GET /api/v1/agent/status`` ``last_reply_preview`` still returns only the first
159 bytes. When the file is missing or the JSON is invalid, the two defaults are
``晚安检查`` and ``全屋概览``. The Web console **Agent** page can edit this list.

Rule actions may use ``type`` ``agent`` or ``notify``. Fields and limits are in
:doc:`/local_automation/rules_engine`.

When ``CONFIG_MINIHUB_AGENT_IM`` is enabled, the Web console **Agent** page can bind Telegram,
Feishu, QQ and WeChat. Credentials are stored in ``/data/config/agent.json``. After the device
has an IP address, the saved configuration reconnects those channels, so a reboot does not
require re-entering keys or scanning the WeChat QR code again. The WeChat token is written to
that file when the Web console reads the login status after a successful scan.

When a user messages an enabled channel, the Agent reply returns to that same chat and is not
copied to other bound channels. LCD shortcuts, Web chat, and rule runs with no IM target
also send a successful reply to the most recent WeChat inbound chat when one is saved. WeChat ClawBot can reply only after the user sends a message,
because the reply needs the session token from that inbound message. The firmware stores
``chat_id`` and ``context_token`` in ``/data/agent/wechat_im_session.json``, so a reboot
can still reply with that session. After the token expires, the user must send another
message. QQ private chats and group @ messages store the ``c2c:`` or ``group:`` chat id in
``/data/agent/qq_im_session.json`` after the first inbound message.

``notify`` sends to every enabled Telegram or Feishu channel that has a
``default_chat_id``. QQ and WeChat receive the text at the most recent inbound
chat for that channel. A channel with no saved inbound session is skipped. If
several channels qualify, each receives the same notification. After a reboot,
QQ sends a proactive message to that chat. If the user has turned off proactive
messages, that notification fails.

.. _rest-http-errors:

HTTP errors
-----------

Status and bodies below apply to Hub HTTP APIs. Deployment server ``status``: :ref:`deploy-catalog`.
On-device MCP tool errors: :ref:`mcp-tool-errors`.

HTTP status
~~~~~~~~~~~

Hub errors via ``httpd_resp_send_err()`` use ``text/plain`` body. Module RPC, Hub reload, and others may
return ``result: "fail"`` in JSON with HTTP 200; check both status and body.

.. minihub-errors:: http

* Protected routes: **401** ``unauthorized`` clears ``mh_sess``. Wrong login or wrong old password on change
  (**401** ``wrong old password``) does not clear the cookie.
* **500** body may be ``oom`` or ``no mem`` (allocation failure) or ESP-IDF error name from callee.
  ``ESP_ERR_TIMEOUT`` is internal Hub timeout.
* **409** state conflict: OTA running, initial password already set, Store install/upgrade conflict.

The HTTP server may error before MiniHub handlers: unregistered URI **404**, unsupported method **405**, URI too
long **414**, no request after connect **408**, HTTP not 1.0/1.1 **505**, unknown body length **501**. Server
does not accept ``Transfer-Encoding``; streaming uploads such as ``curl -T -`` may fail before body read. Send
known Content-Length.

Error bodies
~~~~~~~~~~~~

Look up endpoints by response body text.

.. minihub-errors:: messages

* ``empty body`` — handler read 0 bytes. ``invalid json`` — not valid JSON or truncated by buffer. Fixed-buffer
  endpoints (e.g. ``/api/store/install`` at 255 bytes) may truncate then fail parse. ``read_http_body()`` endpoints
  reject oversize with ``invalid body`` or ``body too large``.
* ``missing`` plus field name — required field absent. See :ref:`rest-host` or :ref:`rest-store`.
* When the last column is a function name, the error comes from a worker or shared helper and may map to several
  endpoints.
* Runtime ``ESP_*`` from ``esp_err_to_name()`` are not listed individually; infer from HTTP status.
