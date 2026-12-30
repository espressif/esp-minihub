Rules engine
============

:link_to_translation:`zh_CN:[中文]`

The Hub runs rules locally. When device state changes or a scheduled time is reached,
the Hub checks extra conditions, then runs actions in order. To run a set of commands
on demand without triggers, use :doc:`/local_automation/scenes`.

In the Web console, open **Rules**, choose **Add rule**, then set trigger, extra
conditions, and actions. Rules are stored in ``/data/config/rules.json``. The local
rules engine works offline; actions that depend on external services still need a
network.

.. image:: ../../_static/rules/rules_flow.svg
   :align: center
   :alt: MiniHub rules engine flow: point update → extra conditions → trigger → action execution

Example rule
------------

The example below uses points from :src:`examples/plugins/color_bulb_js`. When kitchen
lamp brightness changes and the new value is greater than 50, if the bedroom lamp is
on, turn on the desk lamp, wait 5 seconds, then turn it off. Replace point ids with
values from :ref:`rest-points`.

.. code-block:: json

   {
     "rules": [
       {
         "id": "desk_light",
         "name": "Briefly turn on desk lamp",
         "enabled": true,
         "when": {
           "type": "point",
           "point_id": "sim.js_kitchen",
           "parameter": "brightness",
           "op": "gt",
           "value": "50"
         },
         "if": [
           { "point_id": "sim.js_bedroom", "parameter": "power", "op": "eq", "value": "on" }
         ],
         "then": [
           {
             "actions": [
               { "type": "command", "point_id": "sim.js_desk", "cmd": "turn_on" }
             ],
             "delay_after": 5
           },
           {
             "actions": [
               { "type": "command", "point_id": "sim.js_desk", "cmd": "turn_off" }
             ]
           }
         ]
       }
     ]
   }

Trigger ``when``
----------------

When ``enabled`` is boolean ``false``, the rule is disabled. Enabled rules pick one
trigger from ``when.type``.

Point change
~~~~~~~~~~~~

A ``point`` rule checks the named point after ``point.updated``. With ``parameter``
set, the engine reads that parameter's value from the current point snapshot; when
omitted, it uses the point summary from the event. Debouncing may fold intermediate
changes; see :ref:`point-events`.

When rules load, the engine tries to establish a comparison baseline from current
values. Without a baseline, the first observed value only establishes the baseline.
After that, extra conditions are checked only when the string representation of the
value changes and the new value satisfies the condition. For example, ``gt 50`` does
not require crossing from below the threshold: 49 → 60 and 60 → 70 both match;
70 → 70 does not.

Scheduled trigger
~~~~~~~~~~~~~~~~~

* ``time``: check once per day at the given minute; ``at`` format is ``HH:MM``.
* ``once``: check once at the given date and minute; ``at`` format is
  ``YYYY-MM-DD HH:MM``.

Both are stored in UTC; the console converts using the :doc:`Hub time zone </local_automation/system_time>`.
The engine checks about once per second. A missed target minute is not made up.
After a time matches, the rule is not checked again in the same minute even when
extra conditions fail. Reloading rules resets trigger records.

Extra conditions ``if`` and comparison ops
------------------------------------------

``if`` is an optional array with at most 4 items; all must match. Each item uses
``point_id``, optional ``parameter``, ``op``, and ``value``. Extra conditions are
checked only when the rule triggers; they cannot trigger a rule alone.

When writing JSON by hand, use strings for comparison values in ``when`` and ``if``,
for example ``"50"`` or ``"on"``. When ``value`` is not a string, the loader reads
the legacy field ``equals`` instead. This restriction does not apply to ``params``
on commands.

.. list-table::
   :header-rows: 1
   :widths: 16 28 56

   * - Canonical
     - Aliases
     - Meaning
   * - ``eq``
     - ``=`` ``==``
     - Equal (default)
   * - ``ne``
     - ``!=`` ``<>``
     - Not equal
   * - ``lt``
     - ``<``
     - Less than
   * - ``le``
     - ``<=`` ``≦``
     - Less than or equal
   * - ``gt``
     - ``>``
     - Greater than
   * - ``ge``
     - ``>=`` ``≧``
     - Greater than or equal

When ``op`` is omitted or unrecognized, ``eq`` is used. For ``eq`` and ``ne``,
``on``, ``ON``, ``true``, and ``1`` are one group; ``off``, ``OFF``, ``false``,
and ``0`` are another. When both sides parse as numbers, numeric comparison is
used; otherwise ordering uses lexicographic string order.

Execution steps ``then``
------------------------

``then`` is an ordered array of steps. The engine waits ``when.delay_sec`` seconds,
then runs each step in order:

1. Process the ``actions`` array in order; actions do not run in parallel.
2. Wait ``delay_after`` seconds before the next step. On the last step, the wait
   only delays rule completion; it does not repeat actions.

Both delays default to 0. **Delay after this step (seconds)** in the Web editor
sits at the end of each step; at most one per step. A legacy flat ``actions`` array
with ``delay`` is converted to step intervals; when ``delay`` is written directly in
``actions``, the engine pauses for ``delay_sec`` before the next action.

Action types
~~~~~~~~~~~~

* ``command``: set ``point_id``, ``cmd``, and optional ``params``; see :ref:`rest-command`.
* ``command_by_type``: filter by comma-separated ``types``, default ``light,switch``.
  Also filters simulated adapters and motion-class devices. Firmware supports this
  action; the editor does not offer it for new rules.
* ``notify``: pass ``message`` to the product's instant-message callback. When no
  callback is linked, only a warning is logged. With ``CONFIG_MINIHUB_AGENT`` and
  ``CONFIG_MINIHUB_AGENT_IM`` enabled, the callback sends the text to every enabled
  Telegram or Feishu channel that has a ``default_chat_id``. QQ and WeChat receive
  the text at the most recent inbound chat for that channel. A QQ or WeChat channel
  with no saved inbound session is skipped. If several channels qualify, each
  receives the same notification. After the WeChat token expires, the user must
  send another message. After a reboot, QQ sends a proactive message to that chat.
  If the user has turned off proactive messages, that notification fails.
* ``agent``: submit ``prompt`` to the on-device Agent. When ``prompt`` is empty,
  ``message`` is used. Optional fields are ``session_id``, ``target_channel``, and
  ``target_chat_id``. The same rule is skipped if it fires again within 30 seconds,
  or if the Agent is already handling another request. ``CONFIG_MINIHUB_AGENT``
  must be enabled.

Import and execution limits
---------------------------

Import a rules document or provide a download URL through :ref:`REST <rest-rules>`,
or use :ref:`MCP <mcp-rules-list>` ``rules.list`` and ``rules.put``. Import
replaces the whole document. To append rules, read the current document, edit, and
submit the full content again. Reloading rules drops delay tasks that had not run yet.

At most 16 rules load per document, 5 steps per rule, and 4 actions per step. Entries
beyond the limits do not take effect. Other capacity is in :doc:`/appendix/capacity_limits_and_defaults`, especially:

* Point-trigger indexes are bucketed by point id. When a bucket is full, rules that
  could not be indexed do not trigger on point changes.
* When delay timers are exhausted, the engine logs a warning, skips the wait, and
  submits later actions.
* When the execution queue is full, new tasks may be lost.
