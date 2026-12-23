命令下发与状态更新
==================

:link_to_translation:`en:[English]`

命令返回成功表示适配器接受了请求，不一定表示设备已执行。适配器可能先写入预期状态，
也可能等设备上报后才更新点位。要确认实际状态，请检查设备上报或通过协议读回。

.. image:: ../../_static/data_flow/data_flow.svg
   :align: center
   :alt: MiniHub 端到端数据流：控制 → 设备 → 点位更新 → 事件总线 → 屏幕/规则；商店模块并列订阅事件，也能发起命令

从控件到设备
------------

以将厨房灯亮度调到 60 为例。设备页向 :ref:`rest-control` 发送以下请求体：

.. code-block:: json

   {
     "device": "light",
     "point_id": "sim.js_kitchen",
     "parameter": "brightness",
     "value": 60
   }

1. Hub 检查指定点位的类型和参数。``device`` 是类型，``point_id`` 才是实例标识。
   若未指定点位或点位不匹配，Hub 会查找第一个匹配类型和参数的点位。
   如果不允许控制其他设备，请使用按 ID 寻址的 :ref:`rest-command`。
2. 命令路由根据点位的 ``adapter`` 查找处理函数。找到后，先发布 ``command.invoked``，
   再调用处理函数。找不到点位或处理函数时，不发布该事件。
3. 适配器通过协议栈或外部服务下发命令。规则、场景、JS 插件和 MCP 发起的设备命令
   也使用同一条命令路由。

从设备到点位
------------

适配器将亮度写入 ``props.params.brightness.value``。灯仍然开启时，点位摘要
``value`` 可以保持 ``"on"``。设备主动上报也能更新点位，无需先收到控制命令。

``minihub_point_set()`` 比较摘要和属性。两者都未变化时直接返回；任一变化时，
先更新注册表，再按防抖策略发布 ``point.updated``。仅调用 ``minihub_point_set_online()``
改变在线状态不会发布此事件。字段说明见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

.. _zh-point-events:

事件、当前状态与历史
--------------------

亮度变化可以触发规则，但不一定产生历史记录。

* **当前状态**：:ref:`rest-points` 直接读取注册表。防抖窗口内的变化也会立即写入。
* **事件**：默认防抖窗口为 1 秒，由 ``CONFIG_MINIHUB_POINT_DEBOUNCE_MS`` 配置。
  首次变化立即发布。同一点位在上次发布后的窗口内再次变化时，Hub 延后通知。
  若没有新的即时发布，最后一次变化经过一个窗口后，定时任务补发当前摘要，
  此时 ``old_value`` 和 ``new_value`` 相同。将窗口设为 0 可禁用防抖。
* **历史**：:ref:`rest-point-history` 只记录未被防抖合并的摘要变化。
  仅属性变化或补发事件都不增加记录。所有点位共用内存中的环形缓冲区，重启后清空。

界面、规则和插件如何使用事件
----------------------------

* Web 控制台通过 :ref:`WebSocket <rest-events>` 接收事件。收到 ``point.updated``
  或 ``hub.reloaded`` 后，重新获取点位列表。
* :doc:`/local_automation/rules_engine` 收到点位更新事件后，检查指定参数或摘要是否变化并满足触发条件。
* JS 插件通过 :doc:`host.event.subscribe() </plugins_and_api/api_reference/js_plugin_core_host_api>` 订阅事件。

事件队列满时，新事件会被丢弃，已经写入的状态不会回滚。客户端在重连后应主动读取当前状态。
队列和历史容量见 :doc:`/appendix/capacity_limits_and_defaults`。
