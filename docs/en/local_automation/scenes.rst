Scenes
======

:link_to_translation:`zh_CN:[中文]`

A scene stores a set of device commands as steps that can be invoked repeatedly.
Unlike :doc:`rules </local_automation/rules_engine>`, scenes do not check point or time conditions; the user
or an app invokes them. Rule delays are in seconds; scene JSON delays are in
milliseconds.

In the Web console, open **Scenes**, choose **Add scene**, enter a name, add actions
in execution order, and save. Verify commands on one device first, then combine
several devices in one scene.

Example scene
-------------

The "Good night" scene below turns off the kitchen lamp, sets desk lamp brightness
to 40, waits 10 seconds, then turns off the desk lamp. Example points are from
:src:`examples/plugins/color_bulb_js`. Replace ids and command parameters for your
devices.

.. code-block:: json

   {
     "scenes": [
       {
         "id": "good_night",
         "name": "Good night",
         "steps": [
           {
             "actions": [
               { "point_id": "sim.js_kitchen", "cmd": "turn_off" },
               { "point_id": "sim.js_desk", "cmd": "set_brightness",
                 "params": { "brightness": 40 } }
             ],
             "delay_after_ms": 10000
           },
           {
             "actions": [ { "point_id": "sim.js_desk", "cmd": "turn_off" } ]
           }
         ]
       }
     ]
   }

Scene ids and steps
-------------------

Each item in the top-level ``scenes`` array in ``/data/config/scenes.json`` is one
scene. ``id`` is used for exact matching; ``name`` is for display. The Web editor
requires a name and generates an id automatically. When editing JSON by hand, use a
unique non-empty id; duplicate ids mean only the first can be invoked.

Steps in ``steps`` run in array order:

* ``actions``: send commands in order. ``point_id`` and ``cmd`` must be strings or
  the action is skipped. ``params`` is an optional object; fields depend on the
  adapter. The invoke path matches :ref:`rest-command`. When one command fails, the
  Hub logs a warning and continues.
* ``loop``: repetitions for this step; omitted, non-numeric, or less than 1 counts as 1.
* ``delay_after_ms``: milliseconds to wait after each round, default 0; the last round
  waits too. For example, 3 repetitions with 1000 ms wait adds 3 seconds total,
  excluding command handling time. The Web editor accepts seconds input; each wait
  is at most 7200 seconds.

``max_duration_ms`` is a wall-clock limit for the whole scene; omitted or
non-positive means no limit. The Web editor estimates total time as the sum of each
step's repetitions times wait per round, without command time, and refuses a limit
above that estimate.

Import, invoke, and cancel
--------------------------

Import through :ref:`REST <rest-scenes>` by submitting the full document with a
``scenes`` array. Import replaces existing scenes; URL fetch is not supported. At
most 8 scenes load per document, 5 steps per scene, and 8 actions per step; extra
entries are ignored. ``id``, ``name``, ``point_id``, and ``cmd`` are truncated to 31,
63, 63, and 31 bytes respectively.

To invoke, send ``{"scene_id":"good_night"}`` to ``POST /api/scenes/invoke``. HTTP
200 means the request was accepted, not that every action finished. A new invoke
replaces a pending run and asks the current scene to stop. Reloading scene
configuration also cancels the current run.

The worker checks cancel requests and the time limit before each command and before
each wait segment. Waits are sliced to at most 200 ms; a command already in the
adapter is not interrupted. Confirm device state using :doc:`/how_the_hub_works/commands_and_state_updates`.
