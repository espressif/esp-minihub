Commands and state updates
==========================

:link_to_translation:`zh_CN:[中文]`

A successful command return means the adapter accepted the request, not that the
device has executed it. An adapter may write an optimistic state first, or update
the point only after the device reports. To confirm actual state, check the device
report or read back over the protocol.

.. image:: ../../_static/data_flow/data_flow.svg
   :align: center
   :alt: MiniHub end-to-end data flow: control → device → point update → event bus → UI/rules; Store modules subscribe to events and can also issue commands

From control to device
----------------------

To set kitchen light brightness to 60, the device page sends this body to
:ref:`rest-control`:

.. code-block:: json

   {
     "device": "light",
     "point_id": "sim.js_kitchen",
     "parameter": "brightness",
     "value": 60
   }

1. The Hub checks the point type and parameter. ``device`` is the type;
   ``point_id`` is the instance id. If the point is omitted or does not match, the
   Hub finds the first point that matches type and parameter. To avoid controlling
   another device, use :ref:`rest-command`, which is addressed by id.
2. The command router finds the handler from the point's ``adapter``. When found,
   it publishes ``command.invoked`` before calling the handler. If the point or
   handler is missing, it does not publish that event.
3. The adapter sends the command through a protocol stack or external service.
   Rules, scenes, JS plugins, and MCP use the same command router.

From device to point
--------------------

The adapter writes brightness into ``props.params.brightness.value``. While the
lamp stays on, the point summary ``value`` can remain ``"on"``. A device report
can also update the point without a prior control command.

``minihub_point_set()`` compares summary and props. When neither changed, it
returns; when either changed, it updates the registry first, then publishes
``point.updated`` according to the debounce policy. Changing online state with
``minihub_point_set_online()`` alone does not publish this event. Field details
are in :doc:`/how_the_hub_works/points_and_adapter_configuration`.

.. _point-events:

Events, live state, and history
-------------------------------

A brightness change can trigger rules but may not create a history entry.

* **Live state**: :ref:`rest-points` reads the registry directly. Changes inside
  the debounce window are still written immediately.
* **Events**: The default debounce window is 1 s, set by
  ``CONFIG_MINIHUB_POINT_DEBOUNCE_MS``. The first change publishes at once. When
  the same point changes again inside the window after the last publish, the Hub
  defers notification. If there is no new immediate publish, a timer task emits the
  current summary after one window; then ``old_value`` and ``new_value`` match. Set
  the window to 0 to disable debouncing.
* **History**: :ref:`rest-point-history` records only summary changes that were
  not folded by debouncing. Props-only changes and catch-up events add no record.
  All points share one in-memory ring buffer; it is cleared on reboot.

How the UI, rules, and plugins use events
-----------------------------------------

* The Web console receives events over :ref:`WebSocket <rest-events>`. After
  ``point.updated`` or ``hub.reloaded``, re-fetch the point list.
* :doc:`/local_automation/rules_engine` receives point updates, checks whether the named parameter or
  summary changed, and evaluates trigger conditions.
* JS plugins subscribe through :doc:`host.event.subscribe() </plugins_and_api/api_reference/js_plugin_core_host_api>`.

When the event queue is full, new events are dropped; state already written is not
rolled back. Clients should read live state actively after reconnecting. Queue and
history capacity are in :doc:`/appendix/capacity_limits_and_defaults`.
