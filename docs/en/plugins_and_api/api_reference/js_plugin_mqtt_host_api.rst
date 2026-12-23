JS plugin MQTT Host API
=======================

:link_to_translation:`zh_CN:[中文]`

``host.mqtt`` connects only to the Hub's built-in MQTT broker, not an external broker.
All JS plugins share the loopback connection the Host opens on ``127.0.0.1``.
``host.mqtt.client(id)`` isolates subscriptions, message queues, and callbacks by ID;
it does not open another network connection.

* Enable ``CONFIG_MINIHUB_JS_MQTT`` at build time. It depends on
  ``CONFIG_MINIHUB_MQTT_ADAPTER``, which depends on ``CONFIG_MINIHUB_MQTT_BROKER``. When
  disabled, only ``subscribe`` and ``client`` exist; either call throws.
* At runtime set ``adapters.mqtt_broker.enabled`` to ``true`` to start the broker and
  loopback client. Port and authentication: :doc:`/device_connectivity/mqtt`.

To discover devices dynamically, subscribe to discovery topics and call
``host.point.register()`` per device in ``client.onMessage()``. Filters support MQTT
wildcards ``+`` (one level) and ``#`` (rest of path). Subscriptions are restored after
reconnect.

host.mqtt.client(id)
--------------------

Returns a logical client object. ``id`` is an internal Hub label, not the MQTT Client ID
used with the broker. Must be a non-empty string; keep within 31 UTF-8 bytes (longer
values are truncated). Repeated calls with the same ID return different objects that
share filters, queue, and callback. Use distinct IDs across plugins.

The default client ``"*default*"`` uses one of eight slots for top-level
``host.mqtt.subscribe``, ``unsubscribe``, and ``onMessage``. Up to seven named clients;
exceeding the limit throws.

The object provides ``subscribe``, ``unsubscribe``, ``onMessage``, and ``publish`` like the
top-level methods below. The Host owns the connection; there is no ``close()``. Unloading
the JS runtime releases all client filters and queues.

host.mqtt.subscribe(filter, opts?)
----------------------------------

``filter`` is a non-empty string, at most 95 UTF-8 bytes. ``opts.qos`` is 0–2 (default 0).
``true`` means the Host registered the filter, not that the broker acknowledged. Thirty-two
filter entries are shared; over limit throws. The same client subscribing the same filter
twice uses one entry; different client IDs on the same filter each use an entry while the
Host subscribes to the broker once.

host.mqtt.unsubscribe(filter)
-----------------------------

Returns ``true`` when this client held the filter. The Host unsubscribes from the broker
only after the last client drops that filter.

host.mqtt.onMessage(handler)
----------------------------

Registers ``handler(topic, payload)`` for this client; returns ``true`` on success.
Matching messages dispatch on the JS worker without polling. One callback per client;
re-register replaces it. Register before subscribe to catch retained messages. Messages
before registration queue until the next dispatch.

Each client ID has a 24-slot ring buffer holding up to 23 messages. When full, the oldest
is dropped. Topics over 127 bytes, payloads over 2047 bytes, or allocation failure drop the
new message. ``stats()`` does not expose per-client backlog or drop counts.

.. code-block:: javascript

   const client = host.mqtt.client("device_discovery");
   client.onMessage(function (topic, payload) {
     host.log.info(topic + ": " + payload);
   });
   client.subscribe("tasmota/discovery/#");
   client.subscribe("tele/+/LWT");

host.mqtt.publish(topic, payload, opts?)
----------------------------------------

Publishes text ``payload`` to ``topic``. ``opts.qos`` is 0–2; ``opts.retain`` is 0 or 1;
both default to 0. Returns ``false`` when not connected to the local broker or publish fails.
``true`` means the low-level client accepted the publish, not that a device acted on it.

host.mqtt.isConnected()
-----------------------

Returns ``true`` when the Host is connected to the local broker, else ``false``.

host.mqtt.stats()
-----------------

Returns ``{ connected, filters, capacity, owners }``: shared connection state, filter
entry count, ring slot count, and logical client slot limit.
