MQTT
====

:link_to_translation:`zh_CN:[中文]`

LAN devices can connect to the Hub's built-in MQTT broker. Every JS plugin's MQTT
client shares one loopback connection to that broker through ``host.mqtt``; it
cannot connect to an external broker. The broker only forwards messages and does
not register points automatically. To show MQTT devices in the console, a plugin
must parse messages and register points.

MQTT broker
-------------

MiniHub uses `Mosquitto <https://components.espressif.com/components/espressif/mosquitto>`_ as the MQTT broker.

Build and runtime switches
~~~~~~~~~~~~~~~~~~~~~~~~~~

``CONFIG_MINIHUB_MQTT_BROKER`` controls whether the broker is linked in. At runtime,
enable or disable **MQTT broker** under **Config** → **Adapters** on the Web console;
the same switch controls the loopback client. Factory :ref:`adapters-JSON` for both
``minihub`` and ``minihub_lcd`` enable the broker with:

.. code-block:: JSON

   {
     "adapters": {
       "mqtt_broker": {
         "enabled": true,
         "port": 1883,
         "allow_anonymous": true,
         "users": [],
         "connect_rate_limit": 16
       }
     }
   }

* ``enabled`` — set explicitly to a boolean. ``false`` disables both the broker and
  the loopback client. If the ``mqtt_broker`` object remains but ``enabled`` is
  omitted, the broker does not start while the adapter still tries to connect.
* ``port`` — TCP listen port, range 1–65535, default 1883.
* ``allow_anonymous`` — default ``true``, allowing connections without a username.
  Any client that sends a username must pass ``users`` validation. When ``false``,
  anonymous connections are refused.
* ``users`` — array of account objects. Skip an entry when ``name`` is not a
  non-empty string. When ``pass`` is missing or not a string, treat it as an empty
  password. The broker reads at most 4 valid accounts; ``name`` and ``pass`` are
  truncated to 31 bytes each. Before disabling anonymous access, ensure ``users[0]`` is
  valid; the loopback client logs in with only that entry.
* ``connect_rate_limit`` — CONNECT quota shared by all clients, default 16 per
  10 seconds. Failed auth counts too. This value does not cap simultaneous clients.

Listener and security
~~~~~~~~~~~~~~~~~~~~~

The broker listens on ``0.0.0.0``; Ethernet, Wi-Fi STA, and the provisioning AP can
reach it. Factory settings allow anonymous access and do not restrict publish or
subscribe by topic. Before deployment, restrict network access, disable anonymous
access, and configure accounts; turn the service off if MQTT is not needed.
Passwords are stored in plain text; connections do not use TLS. See :doc:`/products_and_field/security_model`.

Limits
~~~~~~

The broker supports only one TCP listen port; WebSocket and bridging are not
supported. With debug option ``CONFIG_MOSQ_ENABLE_SYS`` enabled, connected clients
can read ``$SYS`` statistics.

Retained messages and offline sessions (including subscriptions) live in memory only.
After a broker restart, clients must republish retained messages and resubscribe. On
Hub reload, when ``mqtt_broker`` configuration is unchanged and compact JSON is under
1024 bytes, the broker keeps running; when configuration changes or JSON reaches
1024 bytes, the broker restarts. Even if the broker keeps running, a full reload
rebuilds the loopback connection.

Troubleshooting
~~~~~~~~~~~~~~~

* **Device cannot connect**: check the switch, Hub address, and port. ``listening on …``
  only means the task was created, not that the port bound successfully. If
  ``mosq_broker_run returned …`` appears every 5 seconds, check whether the port is
  in use.
* **Connection refused**: use logs to distinguish refused anonymous access, account
  mismatch, and rate limiting. After the limit is hit, further connections in that
  window are refused, including loopback client reconnects.

MQTT client
-----------

``CONFIG_MINIHUB_MQTT_ADAPTER`` is enabled with the broker. JS plugins also need
``CONFIG_MINIHUB_JS_PLUGINS`` and ``CONFIG_MINIHUB_JS_MQTT``. The loopback client
uses ``127.0.0.1``, the broker listen port, and fixed MQTT client id
``minihub_host``. Log line ``mqtt_client: connected to broker`` means the loopback
connection is up.

``host.mqtt.client(id)`` creates a logical client; ``id`` is not the MQTT client id.
Different ids have separate filters, message queues, and callbacks. The same filter
is subscribed to the broker only once; matching messages are copied into each logical
client queue. After the loopback connection recovers, the Host resubscribes registered
filters automatically.

Related
-------

JS methods, limits, and examples are in :doc:`/plugins_and_api/api_reference/js_plugin_mqtt_host_api`. Cloud MQTT is
separate from the built-in broker; see :doc:`/networking_and_remote_access/rainmaker`.
