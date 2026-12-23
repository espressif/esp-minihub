JS 插件 MQTT Host API
=====================

:link_to_translation:`en:[English]`

``host.mqtt`` 只连接 Hub 内置的 MQTT Broker，不支持连接外部 Broker。
所有 JS 插件共享 Host 通过 ``127.0.0.1`` 建立的环回连接。``host.mqtt.client(id)``
按 ID 隔离订阅、消息队列和回调，不会新建网络连接。

* 编译时启用 ``CONFIG_MINIHUB_JS_MQTT``。该选项依赖 ``CONFIG_MINIHUB_MQTT_ADAPTER``，
  后者依赖 ``CONFIG_MINIHUB_MQTT_BROKER``。未启用时，仅保留 ``subscribe`` 和 ``client``，
  调用任一方法都会抛出异常。
* 运行时将 ``adapters.mqtt_broker.enabled`` 设为 ``true``，同时启动 Broker 和环回客户端。
  端口和认证配置见 :doc:`/device_connectivity/mqtt`。

要动态发现设备，可订阅设备发现主题，在 ``client.onMessage()`` 回调中为每台设备调用
``host.point.register()``。过滤器支持 MQTT 通配符 ``+`` （单层）和 ``#`` （剩余多层），
连接恢复后自动重新订阅。

host.mqtt.client(id)
--------------------

返回逻辑客户端对象。``id`` 是 Hub 内部标识，不是连接 Broker 时使用的 MQTT Client ID。
``id`` 必须为非空字符串。请将长度限制在 31 个 UTF-8 字节以内，超出部分会被截断。
用相同 ID 多次调用会返回不同对象，但这些对象共用过滤器、队列和回调。
不同插件应使用不同的 ID。

默认客户端 ``"*default*"`` 占用 8 个槽位中的 1 个，供顶层 ``host.mqtt.subscribe``、
``unsubscribe`` 和 ``onMessage`` 使用。最多还可创建 7 个命名客户端，超出上限会抛出异常。

返回对象提供 ``subscribe``、``unsubscribe``、``onMessage`` 和 ``publish``，用法与下文的
同名方法一致。Host 管理底层连接，客户端不提供 ``close()``。Host 在卸载 JS 运行时的同时
释放所有客户端的过滤器和队列。

host.mqtt.subscribe(filter, opts?)
----------------------------------

``filter`` 为非空字符串，最长 95 个 UTF-8 字节。``opts.qos`` 为 0–2（默认 0）。
返回 ``true`` 表示 Host 已登记过滤器，不表示 Broker 已确认订阅。
所有客户端共享 32 个过滤器条目，超出上限时抛出异常。相同 ID 重复订阅同一过滤器
不额外占用条目；不同 ID 订阅同一过滤器时，各占一个条目，Host 只向 Broker 订阅一次。

host.mqtt.unsubscribe(filter)
-----------------------------

当前客户端持有该过滤器时返回 ``true``。最后一个客户端取消订阅后，Host 才向
Broker 取消订阅。

host.mqtt.onMessage(handler)
----------------------------

为本客户端注册 ``handler(topic, payload)``，成功时返回 ``true``。匹配的消息由 JS 工作线程
派发，无需轮询。每个客户端只保留一个回调，再次注册会替换原回调。建议先注册回调再订阅，
以便及时处理保留消息。注册前到达的消息会暂存在队列中，等待下次派发。

每个客户端 ID 有独立的 24 槽环形缓冲区，最多暂存 23 条消息。队列满时丢弃最早的消息。
主题超过 127 字节、载荷超过 2047 字节或内存分配失败时，丢弃新消息。
``stats()`` 不提供每个客户端的积压或丢弃计数。

.. code-block:: javascript

   const client = host.mqtt.client("device_discovery");
   client.onMessage(function (topic, payload) {
     host.log.info(topic + ": " + payload);
   });
   client.subscribe("tasmota/discovery/#");
   client.subscribe("tele/+/LWT");

host.mqtt.publish(topic, payload, opts?)
----------------------------------------

向 ``topic`` 发布文本载荷 ``payload``。``opts.qos`` 为 0–2，``opts.retain`` 为 0 或 1，
均默认为 0。未连接到本机 Broker 或发布失败时返回 ``false``。返回 ``true`` 表示底层客户端
已接受发布请求，不表示设备已执行命令。

host.mqtt.isConnected()
-----------------------

Host 已连接本机 Broker 时返回 ``true``，否则返回 ``false``。

host.mqtt.stats()
-----------------

返回 ``{ connected, filters, capacity, owners }``。依次为共享客户端的连接状态、
共享过滤器条目数、环形缓冲槽数和逻辑客户端槽位上限。
