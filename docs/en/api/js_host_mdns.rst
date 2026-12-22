JS plugin mDNS Host API
=======================

:link_to_translation:`zh_CN:[中文]`

``host.mdns`` discovers LAN services. Requires ``CONFIG_MINIHUB_JS_MDNS``; when off,
the call throws ``host.mdns disabled``.

host.mdns.resolve(opts?)
------------------------

Runs one synchronous mDNS PTR query. Defaults when ``opts`` is omitted:

.. code-block:: javascript

   const services = host.mdns.resolve({
     service: "_http", proto: "_tcp", timeout_ms: 2000, max_results: 8
   });

``timeout_ms`` is clamped to 100–10000 ms; ``max_results`` to 1–16. The query blocks
all JS plugins, including from timer callbacks. Run on demand, not every poll cycle.

First call initializes mDNS and can reuse an existing responder. Init failure throws;
query failure or no answers returns an empty array. Each result has ``port`` and ``txt``;
other fields appear only when data exists. For example:

.. code-block:: javascript

   [{ instance: "Sensor", service: "_http", hostname: "sensor",
      port: 80, ip: "192.168.1.23", txt: { path: "/" } }]
