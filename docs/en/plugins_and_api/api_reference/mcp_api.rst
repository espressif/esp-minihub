MCP API
=======

:link_to_translation:`zh_CN:[中文]`

The on-device MCP server lets LAN clients read and write points, invoke commands, and
manage rules and Store settings. It is separate from the plugin-author IDE tool in
:doc:`/plugins_and_api/developing_minihub_with_ai_assistants`. Tools return JSON text; on failure check the ``error`` field, see
:ref:`mcp-tool-errors`.

.. warning::

   The on-device MCP server has no read-only mode and cannot trim tools per client.
   A client can replace rules, remove points, uninstall plugins, start OTA, reload the
   Hub, or reboot the device. Enable only on trusted networks; access control:
   :doc:`/products_and_field/security_model`.

.. contents:: API sections
   :local:
   :depth: 1

Connection and calls
--------------------

``CONFIG_MINIHUB_MCP_SERVER`` is on by default. Before build run
``git submodule update --init components/esp-claw``. After flash, when Wi-Fi STA, Ethernet,
or provisioning SoftAP has an IPv4 address, the Hub listens.

* STA / Ethernet: ``http://HUB_IP:18791/mcp`` (replace ``HUB_IP`` with device IPv4).
* SoftAP (SSID ``PROV_MiniHub``): ``http://192.168.4.1:18791/mcp``
* mDNS: ``http://esp-minihub.local:18791/mcp``, service type ``_mcp._tcp``, instance ``ESP-MiniHub``.

Example MCP client config with Streamable HTTP:

.. code-block:: json

   {
     "mcpServers": {
       "minihub": {
         "type": "streamable-http",
         "url": "http://HUB_IP:18791/mcp"
       }
     }
   }

Use ``points.list`` to find points, then ``command.invoke`` for device commands. Before
``hub.api``, call ``hub.routes`` for this firmware's allowlist. Parameters below are
required strings. Example ``name`` and ``arguments`` map to MCP ``tools/call`` ``params``.

MCP tools
---------

:ref:`Gateway <mcp-hub-api>` · :ref:`Points and commands <mcp-points-list>` · :ref:`Rules <mcp-rules-list>` ·
:ref:`Adapters <mcp-adapters-get>` · :ref:`Reload <mcp-hub-reload>` · :ref:`Store config <mcp-store-config>`

.. _mcp-hub-api:

hub.api
~~~~~~~

.. container:: mh-api-block mh-api-command

   ``hub.api``

Invokes an operation from :ref:`mcp-allowlist` by method and path. The gateway runs
in-process and does not send HTTP to the web server.

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``method``
       ``GET``, ``POST``, or ``PUT``.

   ``path``
       Allowlisted path such as ``/api/points`` or ``/api/system``.
       ``/api/status``, ``/api/version``, and ``/api/info`` are not allowlisted.

   ``query``
       Query string without ``?``. Use ``""`` when unused.

   ``body``
       JSON string for POST or PUT. Use ``""`` for GET or when no body is needed.

.. container:: mh-api-block mh-api-returns

   **Returns**

   JSON text. Unsupported ``method`` returns ``INVALID_ARG``; method/path pair or module RPC
   not on the allowlist returns ``DENIED``; allowlisted but not implemented returns
   ``NOT_IMPLEMENTED``.

List all points:

.. code-block:: json

   {"name":"hub.api","arguments":{"method":"GET","path":"/api/points","query":"","body":""}}

hub.routes
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``hub.routes``

No parameters. Returns method and path allowlist fixed at build time. Allowlisted does
not mean the gateway implements the route.

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true,"note":…,"routes":[{"method":"GET","path":"/api/system"},…]}``.

.. _mcp-points-list:

points.list
~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.list``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``type``
       Filter by point type; empty string for no filter.

   ``adapter``
       Filter by adapter ID; empty string for no filter.

.. code-block:: json

   {"name":"points.list","arguments":{"type":"","adapter":""}}

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true,"points":[…]}``. Each summary has ``name`` (display name, falling back to
   ``point_id`` when unnamed), ``point_id``, ``type``, ``value``, ``adapter``, and ``online``.
   For ``props.params`` or ``updated_ms``, use :ref:`mcp-hub-api` with ``GET /api/points``.

points.get
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.get``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``point_id``
       Target point ID.

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true,"point":{…}}`` with the same fields as ``points.list``. Empty ``point_id``
   returns ``INVALID_ARG``; missing point returns ``NOT_FOUND``.

.. _mcp-points-history:

points.history
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.history``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``point_id``
       Target point ID.

   ``limit``
       Decimal count; ``""`` uses default 20, maximum 50.

.. code-block:: json

   {"name":"points.history","arguments":{"point_id":"sim.js_kitchen","limit":"10"}}

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true,"point_id":…,"items":[…]}``. The Hub merges :ref:`local records <rest-point-history>`
   with adapter ``device_log`` entries, sorts by ``ts_ms`` newest first, then takes the first
   ``limit`` items.

   * Local items have ``ts_ms``, ``old``, ``new``, ``label``, and ``source: "local"``.
   * Cloud items need numeric ``ts_ms``. ``source`` defaults to ``cloud``; ``old`` and ``new``
     may be absent. Skips a cloud row when an existing row has the same ``label`` within two seconds.
   * On cloud fetch failure, local items may still return. See ``cloud_error`` for the reason.

points.set
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.set``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``point_id``
       Target point ID.

   ``value``
       String value to set.

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true}``. If the point has ``props.params.power``, ``on``, ``true``, and ``1`` invoke
   ``turn_on``; ``off``, ``false``, and ``0`` invoke ``turn_off`` (case insensitive). Otherwise
   only the registry updates; no command is sent to the device.

command.invoke
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``command.invoke``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``point_id``
       Target point ID; at most 63 bytes kept.

   ``cmd``
       Adapter command name; at most 31 bytes kept.

   ``params_json``
       JSON object string for adapter parameters; use ``"{}"`` or ``""`` when none.
       Use ``parameter`` for the instance parameter name.

.. code-block:: json

   {"name":"command.invoke","arguments":{"point_id":"sim.js_kitchen","cmd":"turn_on","params_json":"{\"parameter\":\"power\"}"}}

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true}``. Non-empty ``params_json`` that is not a JSON object returns
   ``INVALID_PARAMS``; command failure returns ``INVOKE_FAILED``.

.. _mcp-rules-list:

rules.list
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``rules.list``

No parameters.

.. container:: mh-api-block mh-api-returns

   **Returns**

   Current ``rules.json`` object plus ``"ok":true``.

rules.put
~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``rules.put``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``rules_json``
       Full JSON document string including a ``rules`` array; replaces existing rules. Format:
       :doc:`/local_automation/rules_engine`.

.. container:: mh-api-block mh-api-returns

   **Returns**

   On success ``{"ok":true,"count":N}`` where ``count`` is rule count. On save failure the Hub
   tries to reload the previous config and returns ``SAVE_FAILED``.

.. _mcp-adapters-get:

adapters.get
~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``adapters.get``

No parameters.

.. container:: mh-api-block mh-api-returns

   **Returns**

   Full ``adapters.json`` object plus ``"ok":true``.

.. _mcp-hub-reload:

hub.reload
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``hub.reload``

No parameters. Submits an asynchronous Hub reload request.

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true}`` only means the request was queued. Subscribe to ``hub.reloaded`` via
   :ref:`rest-events`, then refresh state. The MCP tool does not push that event. To wait for
   reload completion, use :ref:`rest-hub-reload`.

.. container:: mh-api-block mh-api-attention

   **Note**

   At most one submit per five seconds; over limit returns ``RATE_LIMITED``. During reload may
   return ``HUB_NOT_READY``.

.. _mcp-store-config:

store.config.get
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``store.config.get``

No parameters.

.. container:: mh-api-block mh-api-returns

   **Returns**

   ``{"ok":true,"custom_url":…,"disable_default":…,"default_url":…}``.

store.config.set
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``store.config.set``

.. container:: mh-api-block mh-api-parameters

   **Parameters**

   ``custom_url``
       HTTP or HTTPS Store root URL; empty string clears custom source.

   ``disable_default``
       ``"true"`` skips built-in source, ``"false"`` enables it, ``""`` keeps current setting.

.. code-block:: json

   {"name":"store.config.set","arguments":{"custom_url":"http://192.0.2.10:8080","disable_default":"false"}}

.. container:: mh-api-block mh-api-returns

   **Returns**

   Same as ``store.config.get``. Disabling the built-in source requires a custom URL.

.. _mcp-allowlist:

hub.api allowlist
-----------------

The gateway builds JSON responses itself; it does not return :ref:`rest-host` HTTP status codes.
Same paths may behave differently:

* ``GET /api/points`` filters by ``type`` and ``adapter``, returns ``{"ok":true,"points":[…]}``.
  REST ``point_id`` single-point query is not supported.
* ``GET /api/points/history`` puts local rows in ``items``; optional cloud rows in
  ``cloud_items``. For merge and dedup use :ref:`mcp-points-history`.
* ``GET /api/adapters`` and ``GET /api/config/adapters`` return full configuration with
  ``"ok":true``, not the :ref:`REST adapter summary <rest-adapters>`.
* ``POST /api/rules/import`` accepts only a document with a ``rules`` array; no URL import.
* ``GET /api/store/config`` omits ``default_url``. In ``POST /api/store/config`` ``body``,
  ``disable_default`` must be a JSON boolean; omitted is treated as ``false``. To keep the
  current switch, use ``store.config.set`` with ``disable_default`` ``""``.
* ``POST /api/store/refresh`` refreshes catalog synchronously; ``POST /api/hub/reload`` submits
  reload asynchronously.
* ``GET /api/system`` returns ``ok``, ``name``, ``version``, ``idf_version``, ``commit``,
  ``uptime_s``, ``chip``, ``local_ip``, and ``web_base`` without memory, storage, or full
  network config.
* ``GET /api/update/notes`` matches REST for firmware, Web, and LCD UI versions and notes.
* ``GET /api/ota`` returns ``ok``, ``busy``, ``state``, ``error``, ``progress``,
  ``bytes_written``, and ``source``. External staging and format state: :ref:`rest-ota`.

**GET — available**

* ``/api/system``, ``/api/update/notes``, ``/api/points``, ``/api/points/history``,
  ``/api/ota``
* ``/api/rules``, ``/api/scenes``, ``/api/adapters``, ``/api/config/adapters``,
  ``/api/modules``
* ``/api/store/catalog``, ``/api/store/config``, ``/api/radio/provision``
* ``/api/matter/status`` (Matter builds)
* ``/api/zigbee`` (Zigbee builds) — Zigbee summary assembled by the gateway; no matching Host
  HTTP route

**POST — available**

* ``/api/command``, ``/api/rules/import``, ``/api/scenes/import``,
  ``/api/scenes/invoke``, ``/api/hub/reload``, ``/api/system/reboot``
  (body ``{"confirm":true}``), ``/api/points/remove``, ``/api/ota``
* ``/api/store/config``, ``/api/store/install``, ``/api/store/upgrade``,
  ``/api/store/uninstall``, ``/api/store/refresh``
* ``/api/matter/commission``, ``/api/matter/devices`` (Matter controller). Commissioning
  window and fabric reset use Web console or REST, not ``hub.api``. See :doc:`/device_connectivity/matter`.
* ``/api/zigbee/permit_join`` (Zigbee builds)
* ``/api/ble_mesh/permit_provision`` (BLE Mesh builds)
* ``/api/modules/*/rpc`` — only when RPC ``method`` is in :ref:`mcp-rpc-allowlist`

**PUT — available**

* ``/api/config/adapters``

**Allowlisted, no local handler**

These return ``NOT_IMPLEMENTED``. Use :doc:`/plugins_and_api/api_reference/rest_api` instead.

* GET: ``/api/``, ``/api/location``, ``/api/packs``, ``/api/events``,
  ``/api/modules/*/preview``
* GET: ``/api/thread/status``, ``/api/thread/dataset`` (Thread builds)
* POST: ``/api/thread/start``, ``/api/thread/stop``, ``/api/thread/dataset`` (Thread builds)

.. _mcp-rpc-allowlist:

Module RPC allowlist
~~~~~~~~~~~~~~~~~~~~

``status``, ``homes``, ``devices``, ``device_log``, ``prop_get``, ``prop_probe``,
``camera_preview``, ``sync``, ``logout``, ``login``, ``session``, ``verify``,
``verify_send``, ``login_retry``

Module RPC over HTTP: :ref:`rest-module-rpc`.

.. _mcp-tool-errors:

MCP error codes
---------------

A successful JSON-RPC call does not mean the tool succeeded. Parse the tool JSON text; when
``ok`` is ``false``, read ``error``, for example ``{"ok":false,"error":"HUB_NOT_READY"}``.
Retry after Hub start or reload. Not every success includes ``ok``; for example ``hub.api``
module list and catalog queries may return arrays directly.

``hub.api`` may also return ``detail`` for failure stage or reason. When a path is denied,
``hint`` and ``try`` may suggest allowed paths. The gateway may return runtime ESP-IDF error
names such as ``ESP_ERR_NOT_FOUND`` or ``ESP_FAIL``.

.. minihub-errors:: mcp
