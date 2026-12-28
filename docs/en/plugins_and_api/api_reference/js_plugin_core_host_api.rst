JS plugin core Host API
=======================

:link_to_translation:`zh_CN:[中文]`

.. contents:: Namespaces
   :local:
   :depth: 1

host.log
--------

host.log.info / warn / error
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: javascript

   host.log.info(msg)
   host.log.warn(msg)
   host.log.error(msg)

Writes to ESP-IDF logs with tag ``minihub_js``.

Parameters
^^^^^^^^^^

``msg`` (string)
    Log message.

Returns
^^^^^^^

``undefined``.

host.point
----------

host.point.register(obj)
~~~~~~~~~~~~~~~~~~~~~~~~

Registers a new point and publishes ``point.registered``. If ``point_id`` already
exists, the full record is replaced and no registration event is published. To
update state only, use ``set``, ``mergeParams``, or ``mergeProps``.

Parameters
^^^^^^^^^^

``obj.point_id`` (string, required)
    Non-empty unique Hub ID in the form ``protocol.device``. At most 63 UTF-8 bytes
    are kept at registration.

``obj.type`` (string, optional)
    Defaults to ``sensor``. For standard widgets, use a ``device_id`` from
    :doc:`/how_the_hub_works/device_types_and_widgets`.

``obj.adapter`` (string, optional)
    Defaults to ``js``; at most 15 UTF-8 bytes. Controllable points should match the
    adapter name registered with ``host.command.on``.

``obj.value`` (string, optional)
    Initial summary value; default empty string.

``obj.online`` (boolean, optional)
    Default ``false``.

``obj.props`` (object, optional)
    Full properties object; Core copies it. Instance parameters go in
    ``props.params``, for example
    ``{ params: { power: { value: false, access: "RW" } } }``. Use top-level
    ``manufacturer`` and ``category`` for vendor and product class; see
    :doc:`/how_the_hub_works/points_and_adapter_configuration`.

``obj.params`` (object, optional)
    Shorthand for ``obj.props.params``. If ``obj.props`` is passed as an object, the
    Host ignores ``obj.params``.

Returns
^^^^^^^

``undefined``; throws on failure.

host.point.get(point_id)
~~~~~~~~~~~~~~~~~~~~~~~~

Reads a point snapshot.

Returns
^^^^^^^

An object with ``point_id``, ``type``, ``value``, ``adapter``, ``online``, and
``props``; ``null`` if the point does not exist. ``props`` is a JSON object or
``null``.

host.point.set(point_id, value, props?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Updates ``value`` and optional ``props``. If neither changes, ``point.updated`` is not
published. With debouncing enabled, rapid updates may merge into one notification.

Parameters
^^^^^^^^^^

``point_id`` (string, required)
    Target point.

``value`` (string, required)
    Summary value (for example ``on`` / ``off``).

``props`` (object, optional)
    Omit to keep existing props; pass an object to replace all of ``props``,
    including top-level fields such as ``ota`` and ``ieee``.

Returns
^^^^^^^

``undefined``; throws if the point is missing or the update fails.

host.point.setOnline(point_id, online)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Sets the online flag and refreshes ``updated_ms``, keeping ``value`` and ``props``.
Does not publish ``point.updated``. For example, mark a device offline after an MQTT
Last Will. Returns ``true`` on success; ``false`` if the point is not registered yet
(no exception).

host.point.unregister(point_id)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Removes one point and publishes ``point.unregistered``. No error if the point is missing.

Parameters
^^^^^^^^^^

``point_id`` (string, required)
    Target point.

Returns
^^^^^^^

``undefined``.

host.point.mergeProps(point_id, props_patch, value?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Merges ``props_patch`` by top-level key without deep merge. For example, passing only
``ota`` replaces all of ``props.ota`` and leaves other top-level keys such as
``props.params`` unchanged.

Parameters
^^^^^^^^^^

``point_id`` (string, required)
    Target point.

``props_patch`` (object, required)
    Top-level keys to merge (for example
    ``{ manufacturer: "Espressif", category: "Color Bulb", ota: { available: true } }``).

``value`` (string, optional)
    New summary; omit to keep the current summary.

Returns
^^^^^^^

``undefined``; throws on failure.

host.point.mergeParams(point_id, params, value?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Replaces all of ``props.params`` with ``params``, keeping other top-level keys.
Omitting ``value`` keeps the current summary. To change one parameter, read the full
set, update the field, then write back so access flags and other parameters are not
lost:

.. code-block:: javascript

   const point = host.point.get("my_js.lamp");
   if (point?.props?.params?.power) {
     point.props.params.power.value = true;
     host.point.mergeParams(point.point_id, point.props.params, "on");
   }

Returns
^^^^^^^

``undefined``; throws on failure.

host.event
----------

host.event.subscribe(event_type, handler)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Subscribes to Core events. All JS plugins share eight subscription slots. Event
names match the WebSocket API in :doc:`/plugins_and_api/api_reference/rest_api` (``GET /ws/events``), but payload
shape differs.

Parameters
^^^^^^^^^^

``event_type`` (string, required)
    Event name, or ``*`` for all.

``handler`` (function, required)
    Called as ``handler(evt)``. Each event has ``event_type`` and ``timestamp_ms``.
    For ``point.updated``, ``old_value`` and ``new_value`` reflect the change at event
    time. If the point can still be resolved at dispatch, ``point_id``, ``value``,
    and available ``props`` are also on the top level. For ``point.registered`` and
    ``point.unregistered``, read ``point_id`` from ``evt.data``.

Returns
^^^^^^^

``undefined``.

.. code-block:: javascript

   host.event.subscribe("point.updated", function (evt) {
     host.log.info(evt.point_id + ": " + evt.old_value + " -> " + evt.new_value);
   });

host.time
---------

The timezone chosen on the system page is a fixed offset (``UTC``, ``UTC+8``,
``UTC+5:30``, and so on), stored in NVS; default UTC+8. ``offsetMin`` is the
minute offset of local time from UTC, positive east of UTC and negative west of
UTC (range ``UTC-12`` to ``UTC+14``), without daylight saving. For example,
``UTC+8`` returns 480, ``UTC-5`` returns -300, and ``UTC+5:30`` returns 330.

host.time.offsetMin() / host.time.id()
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: javascript

   var minutes = host.time.offsetMin();
   var id = host.time.id();

Returns
^^^^^^^

``offsetMin`` returns an integer. ``id`` returns a string such as ``UTC+8``.

host.timer
----------

The four functions under ``host.timer`` can also be called as globals. Callbacks share
the JS worker thread with ``host.adapter.poll``, so they may run later than scheduled.

host.timer.setTimeout(fn, ms) / host.timer.setInterval(fn, ms)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: javascript

   const poll = host.timer.setInterval(function () { /* read sensor */ }, 5000);
   const stop = host.timer.setTimeout(function () {
     host.timer.clearInterval(poll);
   }, 60000);
   // To cancel auto-stop, call host.timer.clearTimeout(stop).

Parameters
^^^^^^^^^^

``fn`` (function, required)
    Callback with no arguments; runs on the JS worker thread.

``ms`` (number, optional)
    Delay or interval in milliseconds. Omitted or not positive is treated as 1 ms.
    Argument order may be ``(fn, ms)`` or ``(ms, fn)``.

Returns
^^^^^^^

Integer ID starting at 1. Sixteen timer slots are shared across the runtime; creating
another when full throws.

Notes
^^^^^

* ``setTimeout`` fires once. ``setInterval`` reschedules after each callback returns;
  it does not wait for a returned Promise.
* Cancel with ``clearTimeout(id)`` or ``clearInterval(id)``. A full Hub reload clears
  all plugin timers.

host.adapter
------------

host.adapter.poll(fn)
~~~~~~~~~~~~~~~~~~~~~

Runs ``fn`` on the Host adapter poll period, about every five seconds. The poll task
only wakes the JS worker. If the previous callback has not returned, this round is
skipped (not queued). For a custom period, use ``host.timer.setInterval``.

Parameters
^^^^^^^^^^

``fn`` (function, required)
    Callback with no arguments. Non-functions throw ``TypeError``.

Returns
^^^^^^^

``undefined``. At most eight poll callbacks per runtime; the ninth throws. On throw,
the Host logs and keeps the callback registered.

host.adapter.clearPoll()
~~~~~~~~~~~~~~~~~~~~~~~~

Clears poll callbacks for all JS plugins; returns ``undefined``. You cannot cancel one
callback alone; use a flag in your callback to no-op when paused.

host.command
------------

host.command.on(adapter, handler)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Core routes commands to ``handler`` by the target point's ``adapter``. At most eight
distinct adapter handlers across all JS plugins. Re-registering the same adapter
replaces the handler.

Parameters
^^^^^^^^^^

``adapter`` (string, required)
    Adapter name.

``handler`` (function, required)
    Called as ``handler({ point_id, cmd, params })``. ``params`` is an object or
    ``null``. Synchronous ``false`` or an exception yields ``ESP_FAIL`` in Core. The
    Host does not await a Promise.

Returns
^^^^^^^

``undefined``.

host.command.invoke({ point_id, cmd, params? })
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Routes through ``minihub_command_invoke``, same path as ``POST /api/command`` in
:doc:`/plugins_and_api/api_reference/rest_api`.

Parameters
^^^^^^^^^^

``point_id`` (string, required)
    Target point.

``cmd`` (string, required)
    Command name.

``params`` (object, optional)
    JSON parameters (device control often uses ``{ parameter, value }``).

Returns
^^^^^^^

``undefined``; throws if the command fails.

See also
^^^^^^^^

Three controllable lamps demo: :src:`examples/plugins/color_bulb_js`.

host.http
---------

host.http.request(opts)
~~~~~~~~~~~~~~~~~~~~~~~

Sends HTTP or HTTPS synchronously via ``esp_http_client``. While waiting, other JS
callbacks cannot run.

Parameters
^^^^^^^^^^

``opts.url`` (string, required)
    Full URL; ``https://`` uses TLS.

``opts.method`` (string, optional)
    ``GET`` (default), ``POST``, ``PUT``, or ``DELETE``.

``opts.body`` (string, optional)
    Request body for POST or PUT.

``opts.headers`` (object, optional)
    Request headers, for example ``{ "Content-Type": "application/json" }``.

``opts.timeout_ms`` (number, optional)
    Timeout; default 15000 ms.

``opts.response_b64`` (boolean, optional)
    Set ``true`` to return the body as a Base64 string for binary data. Default ``false``.

Returns
^^^^^^^

``{ status, body, headers }``. ``status`` is the HTTP status code; ``body`` is a string.
``headers`` includes only ``location``, ``set-cookie``, and ``extension-pragma`` when
present.

Notes
^^^^^

Redirects are not followed. Only the first 65536 bytes of the body are kept, then
encoding applies if requested. Throws on transport failure with no status code. For 4xx
or 5xx, still check ``status``.

host.http.requestAsync(opts)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Same parameters and response shape as ``host.http.request``. Network I/O runs in a
separate task and does not block the JS worker.

Returns
^^^^^^^

A Promise resolving to ``{ status, body, headers }``. Rejects on transport failure
with no status code.

Notes
^^^^^

At most four async requests at once across all JS plugins. Over limit rejects
immediately (no queue). Use ``try`` / ``catch`` with ``await``. Wrapping the sync API
in a Promise still blocks the worker.

host.config
-----------

host.config.get()
~~~~~~~~~~~~~~~~~

Returns a copy of the in-memory full adapter configuration, possibly merged from
config packs. Changing the copy does not save.

Returns
^^^^^^^

A JavaScript object, or ``null``.

host.config.save(adaptersRoot)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Replaces in-memory adapter configuration and writes ``adapters.json``. This is not a
per-key patch and does not reload adapters automatically.

Parameters
^^^^^^^^^^

``adaptersRoot`` (object, required)
    Full root object including ``adapters``. Fetch latest config first and change only
    fields owned by this plugin.

Returns
^^^^^^^

``undefined``; throws on failure.

host.module
-----------

host.module.rpc(moduleId, method, params?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Calls RPC on a loaded module synchronously.

Parameters
^^^^^^^^^^

``moduleId`` (string, required)
    Target module ID.

``method`` (string, required)
    RPC method name.

``params`` (object, optional)
    JSON parameters.

Returns
^^^^^^^

Parsed JSON value, or ``null`` when there is no return data. Throws on failure.

host.module.registerRpc(method, handler)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Registers RPC for this module during synchronous ``setup``. Web console or
``POST /api/modules/ID/rpc`` call ``handler(method, params)``. At most four JS
modules expose RPC, sharing 48 method slots. Re-registering the same method replaces
the handler.

.. only:: not hide_l3

   On a **hybrid** module, the JS handler is primary; methods not registered in JS fall
   through to native ``minihub_module_rpc``.

Parameters
^^^^^^^^^^

``method`` (string, required)
    Method name (for example ``login``, ``sync``).

``handler`` (function, required)
    ``params`` is ``null`` when omitted. Return a serializable object or array
    synchronously. A string return is wrapped as ``{ result: string }``. ``false`` or
    an exception means failure. The Host does not await a Promise.

Returns
^^^^^^^

``undefined``.

See :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`.
