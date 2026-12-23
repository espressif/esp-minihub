JS 插件 mDNS Host API
=====================

:link_to_translation:`en:[English]`

``host.mdns`` 用于发现局域网服务。需启用 ``CONFIG_MINIHUB_JS_MDNS``；
未启用时，调用该方法会抛出 ``host.mdns disabled``。

host.mdns.resolve(opts?)
------------------------

同步执行一次 mDNS PTR 查询。省略 ``opts`` 时使用以下默认值：

.. code-block:: javascript

   const services = host.mdns.resolve({
     service: "_http", proto: "_tcp", timeout_ms: 2000, max_results: 8
   });

``timeout_ms`` 限制在 100–10000 ms，``max_results`` 限制在 1–16。
查询期间会阻塞所有 JS 插件，即使在定时器回调中调用也一样。建议按需触发查询，
避免每个轮询周期都执行。

首次调用时初始化 mDNS，已有的响应器可复用。初始化失败时抛出异常；查询失败或无应答时
返回空数组。每个结果包含 ``port`` 和 ``txt``，其余字段仅在有对应数据时返回。例如：

.. code-block:: javascript

   [{ instance: "Sensor", service: "_http", hostname: "sensor",
      port: 80, ip: "192.168.1.23", txt: { path: "/" } }]
