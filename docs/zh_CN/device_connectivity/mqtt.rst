MQTT
====

:link_to_translation:`en:[English]`

局域网设备可以通过 MQTT 协议连接 Hub 内置的 MQTT Broker。所有 JS 插件的 mqtt client 通过 ``host.mqtt``
共享一条到该 Broker 的本机环回连接，不能用它连接外部 MQTT Broker。
Broker 只转发消息，不自动注册点位。要将 MQTT 设备显示在控制台中，需由插件解析消息并注册点位。

MQTT broker
-----------

MiniHub 使用 `Mosquitto <https://components.espressif.com/components/espressif/mosquitto>`_ 作为 MQTT Broker。

编译与运行时开关
~~~~~~~~~~~~~~~~~

``CONFIG_MINIHUB_MQTT_BROKER`` 控制是否编入 Broker。运行时在 Web 控制台的
**配置** → **适配器配置** 中启用或停用 **MQTT broker**，该开关同时控制环回客户端。
``minihub`` 和 ``minihub_lcd`` 的出厂 :ref:`adapters-JSON` 均启用 Broker，配置如下：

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

* ``enabled`` — 请显式设置为布尔值。``false`` 同时关闭 Broker 和环回客户端。
  若保留 ``mqtt_broker`` 对象却省略 ``enabled``，Broker 不启动，但适配器仍会尝试连接。
* ``port`` — TCP 监听端口，范围 1–65535，默认 1883。
* ``allow_anonymous`` — 默认 ``true``，允许不带用户名的连接。客户端只要提交用户名，
  就必须通过 ``users`` 验证。设为 ``false`` 时拒绝匿名连接。
* ``users`` — 账号对象数组。``name`` 必须为非空字符串，否则跳过该条目。
  ``pass`` 缺失或不是字符串时按空密码处理。Broker 最多读取 4 个有效账号，
  ``name`` 和 ``pass`` 分别截取前 31 个字节。禁用匿名连接前，须确保 ``users[0]`` 有效，
  环回客户端只使用这一项登录。
* ``connect_rate_limit`` — 所有客户端共用的 CONNECT 请求限额，默认每 10 秒 16 次。
  认证失败也计数。该值不限制同时在线的客户端数。

监听与安全
~~~~~~~~~~

Broker 监听 ``0.0.0.0``，以太网、Wi-Fi STA 和配网热点均可访问。
出厂配置允许匿名连接，且不按主题限制发布或订阅。部署前请限制网络访问，禁用匿名连接并配置账号；
若不需要 MQTT，请关闭该服务。密码以明文保存，连接不使用 TLS。见 :doc:`/products_and_field/security_model`。

限制
~~~~

Broker 只支持一个 TCP 监听端口，不支持 WebSocket 或桥接。启用调试选项
``CONFIG_MOSQ_ENABLE_SYS`` 后，已连接的客户端可读取 ``$SYS`` 统计信息。

保留消息和离线会话（含订阅）仅存于内存。Broker 重启后，客户端需重新发布保留消息并重新订阅。
Hub 重载时，若 ``mqtt_broker`` 配置未变且紧凑 JSON 小于 1024 字节，Broker 保持运行；
配置变化或达到 1024 字节时，Broker 会重启。即使 Broker 保持运行，完整重载也会重建环回连接。

排障
~~~~

* **设备无法连接**：检查开关、Hub 地址和端口。``listening on …`` 仅表示已创建任务，
  不保证端口绑定成功。若每隔 5 秒出现 ``mosq_broker_run returned …``，检查端口是否被占用。
* **连接被拒绝**：按日志区分匿名连接被拒、账号不匹配和连接限流。
  达到限额后，本窗口内的后续连接都会被拒绝，包括环回客户端的重连。

MQTT client
-----------

``CONFIG_MINIHUB_MQTT_ADAPTER`` 随 Broker 启用。JS 插件还需启用
``CONFIG_MINIHUB_JS_PLUGINS`` 和 ``CONFIG_MINIHUB_JS_MQTT``。
环回客户端使用 ``127.0.0.1``、Broker 的监听端口和固定的 MQTT Client ID
``minihub_host``。日志 ``mqtt_client: connected to broker`` 表示环回连接已建立。

``host.mqtt.client(id)`` 创建逻辑客户端，``id`` 不是 MQTT Client ID。
不同 ID 使用独立的过滤器、消息队列和回调。同一过滤器只向 Broker 订阅一次，
匹配的消息会分别复制到各逻辑客户端的队列中。环回连接恢复后，Host 自动重新订阅已登记的过滤器。

相关文档
--------

JS 方法、限额和示例见 :doc:`/plugins_and_api/api_reference/js_plugin_mqtt_host_api`。云端 MQTT 连接独立于内置 Broker，
见 :doc:`/networking_and_remote_access/rainmaker`。
