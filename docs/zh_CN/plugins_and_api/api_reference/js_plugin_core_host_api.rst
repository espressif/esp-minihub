JS 插件核心 Host API
====================

:link_to_translation:`en:[English]`

.. contents:: 命名空间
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

写入 ESP-IDF 日志，标签为 ``minihub_js``。

参数
^^^^

``msg`` （string）
    日志消息。

返回
^^^^

``undefined``。

host.point
----------

host.point.register(obj)
~~~~~~~~~~~~~~~~~~~~~~~~

注册新点位并发布 ``point.registered``。若 ``point_id`` 已存在，替换整条记录，
不再发布注册事件。仅更新状态时请用 ``set``、``mergeParams`` 或 ``mergeProps``。

参数
^^^^

``obj.point_id`` （string，必填）
    Hub 内唯一的非空 ID，格式为 ``协议.设备``。注册时最多保留 63 个 UTF-8 字节。

``obj.type`` （string，可选）
    默认 ``sensor``。要显示标准控件，请指定 :doc:`/how_the_hub_works/device_types_and_widgets` 中的 ``device_id``。

``obj.adapter`` （string，可选）
    默认 ``js``，最多保留 15 个 UTF-8 字节。可控点位应与 ``host.command.on`` 注册的适配器名一致。

``obj.value`` （string，可选）
    初始摘要值，默认空字符串。

``obj.online`` （boolean，可选）
    默认 ``false``。

``obj.props`` （object，可选）
    完整的属性对象，Core 会复制。实例参数写在 ``props.params`` 中，例如
    ``{ params: { power: { value: false, access: "RW" } } }``。
    厂商和品类使用顶层字段 ``manufacturer``、``category``，见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

``obj.params`` （object，可选）
    ``obj.props.params`` 的简写。若同时传入 ``obj.props`` 对象，Host 忽略 ``obj.params``。

返回
^^^^

``undefined``；失败时抛出异常。

host.point.get(point_id)
~~~~~~~~~~~~~~~~~~~~~~~~

读取点位快照。

返回
^^^^

对象，字段含 ``point_id``、``type``、``value``、``adapter``、``online``、``props``；
点位不存在时返回 ``null``。``props`` 为 JSON 对象或 ``null``。

host.point.set(point_id, value, props?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

更新 ``value`` 和可选的 ``props``。两者都未变化时不发布 ``point.updated``。
启用防抖后，短时间内的多次更新可能合并为一次通知。

参数
^^^^

``point_id`` （string，必填）
    目标点位。

``value`` （string，必填）
    摘要值（如 ``on`` / ``off``）。

``props`` （object，可选）
    省略则保留原属性，传入对象则替换整个 ``props``，包括 ``ota``、``ieee`` 等顶层字段。

返回
^^^^

``undefined``；点位不存在或更新失败时抛出异常。

host.point.setOnline(point_id, online)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

设置在线标志并刷新 ``updated_ms``，保留 ``value`` 和 ``props``，不发布 ``point.updated``。
例如，收到 MQTT 遗嘱消息后可将设备标为离线。成功时返回 ``true``；点位尚未注册时
返回 ``false``，不抛出异常。

host.point.unregister(point_id)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

删除一个点位并发布 ``point.unregistered``。点位不存在时不报错。

参数
^^^^

``point_id`` （string，必填）
    目标点位。

返回
^^^^

``undefined``。

host.point.mergeProps(point_id, props_patch, value?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

按顶层键合并 ``props_patch``，不递归合并。例如，只传入 ``ota`` 会替换整个
``props.ota``，保留 ``props.params`` 等其他顶层字段。

参数
^^^^

``point_id`` （string，必填）
    目标点位。

``props_patch`` （object，必填）
    要合并的顶层键（如 ``{ manufacturer: "Espressif", category: "Color Bulb", ota: { available: true } }``）。

``value`` （string，可选）
    新摘要值；省略则保持原摘要。

返回
^^^^

``undefined``；失败时抛出异常。

host.point.mergeParams(point_id, params, value?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

用 ``params`` 对象替换整个 ``props.params``，保留其他顶层键。省略 ``value`` 时保留原摘要。
若只修改一个参数，先读取完整参数集，再更新目标字段，以免丢失其他参数和访问权限：

.. code-block:: javascript

   const point = host.point.get("my_js.lamp");
   if (point?.props?.params?.power) {
     point.props.params.power.value = true;
     host.point.mergeParams(point.point_id, point.props.params, "on");
   }

返回
^^^^

``undefined``；失败时抛出异常。

host.event
-------------------

host.event.subscribe(event_type, handler)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

订阅 Core 事件。所有 JS 插件共享 8 个订阅槽位。事件名与 :doc:`/plugins_and_api/api_reference/rest_api` 中的
WebSocket 接口（``GET /ws/events``）相同，但载荷格式不同。

参数
^^^^

``event_type`` （string，必填）
    事件名，或 ``*`` 表示全部。

``handler`` （function，必填）
    调用形式为 ``handler(evt)``。每个事件包含 ``event_type`` 和 ``timestamp_ms``。
    ``point.updated`` 的 ``old_value`` 和 ``new_value`` 记录事件发生时的变化。
    派发时若仍能查到点位，还会在顶层提供当前的 ``point_id``、``value`` 和可用的 ``props``。
    对于 ``point.registered`` 和 ``point.unregistered``，从 ``evt.data`` 读取 ``point_id``。

返回
^^^^

``undefined``。

.. code-block:: javascript

   host.event.subscribe("point.updated", function (evt) {
     host.log.info(evt.point_id + ": " + evt.old_value + " -> " + evt.new_value);
   });

host.time
----------------

系统页选择的时区是固定偏移（``UTC``、``UTC+8``、``UTC+5:30`` 等），保存在 NVS，
默认 UTC+8。``offsetMin`` 是本地时间相对 UTC 的分钟偏移，东区为正、西区为负，
范围为 ``UTC-12`` 到 ``UTC+14`` 且不含夏令时。例如 ``UTC+8`` 返回 480，
``UTC-5`` 返回 -300，``UTC+5:30`` 返回 330。

host.time.offsetMin() / host.time.id()
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: javascript

   var minutes = host.time.offsetMin();
   var id = host.time.id();

返回
^^^^

``offsetMin`` 返回整数。``id`` 返回字符串，例如 ``UTC+8``。

host.timer
-------------------

``host.timer`` 下的四个函数也可作为全局函数调用。回调与 ``host.adapter.poll`` 共用
JS 工作线程，执行时间可能晚于设定时间。

host.timer.setTimeout(fn, ms) / host.timer.setInterval(fn, ms)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: javascript

   const poll = host.timer.setInterval(function () { /* 读传感器 */ }, 5000);
   const stop = host.timer.setTimeout(function () {
     host.timer.clearInterval(poll);
   }, 60000);
   // 如需取消自动停止，调用 host.timer.clearTimeout(stop)。

参数
^^^^

``fn`` （function，必填）
    无参回调，运行在 JS 工作线程上。

``ms`` （number，可选）
    延时或间隔，单位为毫秒。省略或不大于 0 时按 1 ms 处理。
    参数顺序可以是 ``(fn, ms)`` 或 ``(ms, fn)``。

返回
^^^^

整数 ID（从 1 起）。同一运行时的所有模块共享 16 个定时器槽位，用完后再次创建会抛异常。

说明
^^^^

* ``setTimeout`` 只触发一次。``setInterval`` 在每次回调返回后重新计时，不等待返回的 Promise。
* 用 ``clearTimeout(id)`` 或 ``clearInterval(id)`` 取消定时器。整机重载清除所有插件的定时器。

host.adapter
-------------------

host.adapter.poll(fn)
~~~~~~~~~~~~~~~~~~~~~

按 Host 适配器的轮询周期运行 ``fn``，约每 5 秒一次。轮询任务只负责唤醒 JS 工作线程。
上一轮回调尚未返回时，跳过本轮，不排队。需要自定义周期时使用 ``host.timer.setInterval``。

参数
^^^^

``fn`` （function，必填）
    无参回调。传入其他类型时抛出 ``TypeError``。

返回
^^^^

``undefined``。整个运行时最多注册 8 个轮询回调，第 9 个会抛出异常。
回调抛出异常时，Host 记录异常，不移除该回调。

host.adapter.clearPoll()
~~~~~~~~~~~~~~~~~~~~~~~~

清除所有 JS 插件的轮询回调，返回 ``undefined``。不支持单独取消某个回调；
若只需暂停本插件的轮询，可设置标志位，使自己的回调提前返回。

host.command
-------------------

host.command.on(adapter, handler)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Core 按目标点位的 ``adapter`` 将命令路由到 ``handler``。所有 JS 插件最多为 8 个
不同的适配器注册处理函数。再次注册同名适配器会替换原处理函数。

参数
^^^^

``adapter`` （string，必填）
    适配器名。

``handler`` （function，必填）
    调用形式 ``handler({ point_id, cmd, params })``。``params`` 为对象或
    ``null``。同步返回 ``false`` 或抛出异常时，Core 收到 ``ESP_FAIL``。Host 不等待 Promise。

返回
^^^^

``undefined``。

host.command.invoke({ point_id, cmd, params? })
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

经 ``minihub_command_invoke`` 路由，同 :doc:`/plugins_and_api/api_reference/rest_api` 的 ``POST /api/command``。

参数
^^^^

``point_id`` （string，必填）
    目标点位。

``cmd`` （string，必填）
    命令名。

``params`` （object，可选）
    JSON 参数（设备控制常用 ``{ parameter, value }``）。

返回
^^^^

``undefined``；命令执行失败时抛出异常。

另见
^^^^^^^^

三盏可控灯演示：:src:`examples/plugins/color_bulb_js`。

host.http
----------------

host.http.request(opts)
~~~~~~~~~~~~~~~~~~~~~~~

通过 ``esp_http_client`` 同步发送 HTTP 或 HTTPS 请求。等待响应期间，其他 JS 回调无法执行。

参数
^^^^

``opts.url`` （string，必填）
    完整 URL；``https://`` 走 TLS。

``opts.method`` （string，可选）
    ``GET`` （默认）、``POST``、``PUT`` 或 ``DELETE``。

``opts.body`` （string，可选）
    POST 或 PUT 请求体。

``opts.headers`` （object，可选）
    请求头，例如 ``{ "Content-Type": "application/json" }``。

``opts.timeout_ms`` （number，可选）
    超时时间，默认 15000 ms。

``opts.response_b64`` （boolean，可选）
    设为 ``true`` 时将响应体编码为 Base64 字符串，适用于二进制数据。默认 ``false``。

返回
^^^^

返回 ``{ status, body, headers }``。``status`` 是 HTTP 状态码，``body`` 是字符串。
``headers`` 仅包含实际获取的 ``location``、``set-cookie`` 和 ``extension-pragma`` 字段。

注意
^^^^^^^^^

不自动跟随重定向。响应体只保留前 65536 字节，再按需编码。传输失败且未收到状态码时，
同步调用抛出异常。收到 4xx 或 5xx 响应时，仍须检查 ``status``。

host.http.requestAsync(opts)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

参数和响应格式与 ``host.http.request`` 相同。网络收发在独立任务中执行，不阻塞 JS 工作线程。

返回
^^^^

返回 Promise，成功时得到 ``{ status, body, headers }``。传输失败且未收到状态码时，Promise 被拒绝。

注意
^^^^^^^^^

所有 JS 插件最多同时发起 4 个异步请求。超出上限时不排队，直接拒绝新的 Promise。
用 ``try`` / ``catch`` 处理 ``await`` 失败。将同步请求包装成 Promise 仍会阻塞工作线程。

host.config
------------------

host.config.get()
~~~~~~~~~~~~~~~~~

读取内存中整份适配器配置的副本，可能包含配置包合并的字段。修改副本不会自动保存。

返回
^^^^

JavaScript 对象，或 ``null``。

host.config.save(adaptersRoot)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

替换内存中的适配器配置并写回 ``adapters.json``。这不是按键更新，也不会自动重载适配器。

参数
^^^^

``adaptersRoot`` （object，必填）
    包含 ``adapters`` 的完整根对象。保存前先获取最新配置，只修改本插件负责的字段。

返回
^^^^

``undefined``；失败时抛出异常。

host.module
------------------

host.module.rpc(moduleId, method, params?)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

同步调用已加载模块的 RPC。

参数
^^^^

``moduleId`` （string，必填）
    目标模块 ID。

``method`` （string，必填）
    RPC 方法名。

``params`` （object，可选）
    JSON 参数。

返回
^^^^

解析后的 JSON 值，无返回数据时为 ``null``。失败时抛出异常。

host.module.registerRpc(method, handler)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

在 ``setup`` 同步执行期间为本模块注册 RPC。Web 控制台或 ``POST /api/modules/ID/rpc``
可调用 ``handler(method, params)``。最多 4 个 JS 模块提供 RPC，共享 48 个方法槽位。
同一模块重复注册同名方法会替换原处理函数。

.. only:: not hide_l3

   在 **hybrid** 模块上，JS 处理器为 RPC 主路径；未在 JS 注册的方法会回落到
   原生 ``minihub_module_rpc``。

参数
^^^^

``method`` （string，必填）
    方法名（如 ``login``、``sync``）。

``handler`` （function，必填）
    省略请求参数时，``params`` 为 ``null``。请同步返回可序列化的对象或数组。
    返回字符串时，Host 将其包装为 ``{ result: 字符串 }``。返回 ``false`` 或抛出异常表示失败。
    Host 不等待 Promise。

返回
^^^^

``undefined``。

见 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`。
