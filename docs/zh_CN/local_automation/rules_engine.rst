规则引擎
========

:link_to_translation:`en:[English]`

规则由 Hub 在本地执行。设备状态变化或到达指定时间时，Hub 检查附加条件，
再按顺序执行动作。若只想按需执行一组命令，无需设置触发条件，请使用 :doc:`/local_automation/scenes`。

在 Web 控制台选择 **规则** → **添加规则**，依次设置触发条件、附加条件和动作。
规则保存在 ``/data/config/rules.json``。断网不影响本地规则引擎，但依赖外部服务的动作仍需联网。

.. image:: ../../_static/rules/rules_flow.svg
   :align: center
   :alt: MiniHub 规则引擎执行流程：点位更新 → 附加条件 → 触发 → 动作执行

规则示例
--------

以下示例使用 :src:`examples/plugins/color_bulb_js` 中的点位。厨房灯亮度变化且新值大于 50 时，
若卧室灯已开启，则打开台灯，等待 5 秒后关闭台灯。请按 :ref:`rest-points` 的返回值替换点位 ID。

.. code-block:: json

   {
     "rules": [
       {
         "id": "desk_light",
         "name": "短暂打开台灯",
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

触发条件 ``when``
-----------------

``enabled`` 为布尔值 ``false`` 时，规则停用。启用的规则按 ``when.type`` 选择一种触发方式。

点位变化
~~~~~~~~

``point`` 规则在收到 ``point.updated`` 后检查指定点位。填写 ``parameter`` 时，
引擎从当前点位快照读取该参数的值；省略时，使用事件中的点位摘要。
防抖可能合并中间变化，见 :ref:`zh-point-events`。

加载规则时，引擎尝试用当前值建立比较基准。若没有基准，首次观测到的值只用于建立基准。
此后，只有值的字符串表示发生变化且新值满足条件，才会检查附加条件。
例如，``gt 50`` 不要求从阈值以下跨到阈值以上：49 → 60 和 60 → 70 都满足，70 → 70 不满足。

定时触发
~~~~~~~~

* ``time``：每天在指定分钟检查一次，``at`` 格式为 ``HH:MM``。
* ``once``：在指定日期和分钟检查一次，``at`` 格式为 ``YYYY-MM-DD HH:MM``。

两种时间均以 UTC 保存，控制台按 :doc:`Hub 时区 </local_automation/system_time>` 换算。引擎约每秒检查一次，
错过目标分钟不会补执行。命中时间后，即使附加条件不满足，也不会在同一分钟内反复检查该规则。
重新加载规则会重置触发记录。

附加条件 ``if`` 与比较运算
--------------------------

``if`` 是可选数组，最多 4 项，须全部满足。每项使用 ``point_id``、可选的 ``parameter``、
``op`` 和 ``value``。附加条件只在触发时检查，不能单独触发规则。

手写 JSON 时，请将 ``when`` 和 ``if`` 中的比较值写成字符串，例如 ``"50"`` 或 ``"on"``。
当 ``value`` 不是字符串时，加载器会改读旧字段 ``equals``。这项限制不适用于命令的 ``params``。

.. list-table::
   :header-rows: 1
   :widths: 16 28 56

   * - 规范名
     - 别名
     - 含义
   * - ``eq``
     - ``=`` ``==``
     - 等于（默认）
   * - ``ne``
     - ``!=`` ``<>``
     - 不等于
   * - ``lt``
     - ``<``
     - 小于
   * - ``le``
     - ``<=`` ``≦``
     - 小于等于
   * - ``gt``
     - ``>``
     - 大于
   * - ``ge``
     - ``>=`` ``≧``
     - 大于等于

省略或无法识别 ``op`` 时按 ``eq`` 处理。``eq`` 和 ``ne`` 将 ``on``、``ON``、
``true``、``1`` 视为同一组，将 ``off``、``OFF``、``false``、``0`` 视为另一组。
两边都能解析为数字时按数值比较；否则，大小关系按字符串字典序比较。

执行步骤 ``then``
-----------------

``then`` 是有序步骤数组。引擎先等待 ``when.delay_sec`` 秒，再依次执行各步：

1. 按 ``actions`` 数组的顺序处理动作，不并行执行。
2. 等待 ``delay_after`` 秒，再执行下一步。末步的等待仅推迟规则结束，不会重复动作。

两种延时均默认为 0。Web 编辑器中的 **延迟** 位于步骤末尾，每步最多一个。
旧式扁平动作数组中的 ``delay`` 会转换成步骤间隔；在 ``actions`` 中直接写
``delay`` 时，引擎按 ``delay_sec`` 暂停后再处理下一个动作。

动作类型
~~~~~~~~

* ``command``：指定 ``point_id``、``cmd`` 和可选的 ``params`` 对象，见 :ref:`rest-command`。
* ``command_by_type``：按 ``types`` 中逗号分隔的类型筛选，默认 ``light,switch``。
  还会过滤模拟适配器及人体感应类设备。固件兼容此动作，编辑器不提供新增选项。
* ``notify``：将 ``message`` 交给产品的即时消息回调。未链接回调时只记录警告。
  启用 ``CONFIG_MINIHUB_AGENT`` 与 ``CONFIG_MINIHUB_AGENT_IM`` 后，回调向已启用且
  填写了 ``default_chat_id`` 的 Telegram 与飞书各发一条。QQ 和微信发给各自最近一次
  入站会话；尚未收到过入站时该渠道跳过。多个渠道都可发送时，各发一条相同通知。
  微信令牌过期后，须用户再发一条。QQ 重启后走主动消息，用户若关闭了
  「允许主动发送」，这次通知会失败。
* ``agent``：向设备端 Agent 提交 ``prompt``；``prompt`` 为空时使用 ``message``。
  可选 ``session_id``、``target_channel``、``target_chat_id``。同一规则在 30 秒内
  再次触发，或 Agent 正处理其他请求时，这次提交会被跳过。需要启用
  ``CONFIG_MINIHUB_AGENT`` 进行使能。

导入与执行限制
--------------

通过 :ref:`REST <rest-rules>` 导入规则文档或提供下载 URL，也可使用
:ref:`MCP <mcp-rules-list>` 的 ``rules.list`` 和 ``rules.put``。
导入会整份替换规则。要追加规则，请先读取当前文档，修改后再提交完整内容。
重新加载规则会丢弃旧规则尚未执行的延时任务。

每份文档最多加载 16 条规则，每条最多 5 步，每步最多 4 个动作。
超出数量限制的条目不会生效。其他容量见 :doc:`/appendix/capacity_limits_and_defaults`，尤其注意：

* 点位触发索引按点位 ID 分桶。桶满后，未能加入索引的规则不会由点位变化触发。
* 延时定时器全部占用时，引擎会记录警告并跳过等待，直接提交后续动作。
* 执行队列满时，新任务可能丢失。
