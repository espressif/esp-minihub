场景
====

:link_to_translation:`en:[English]`

场景将一组设备命令保存为可重复调用的步骤。与 :doc:`规则 </local_automation/rules_engine>` 不同，场景不检查点位或时间条件，
由用户或应用主动调用。规则的延时以秒为单位，场景 JSON 的延时以毫秒为单位。

在 Web 控制台选择 **场景** → **添加场景**，填写名称，按执行顺序添加动作并保存。
先用单个设备验证命令，再把多个设备的命令组合到同一场景中。

场景示例
--------

以下“晚安”场景先关闭厨房灯，将台灯亮度设为 40，等待 10 秒后关闭台灯。
示例点位来自 :src:`examples/plugins/color_bulb_js`。请根据实际设备替换 ID 和命令参数。

.. code-block:: json

   {
     "scenes": [
       {
         "id": "good_night",
         "name": "晚安",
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

场景标识与步骤
--------------

``/data/config/scenes.json`` 顶层的 ``scenes`` 数组每项代表一个场景。
``id`` 用于精确匹配，``name`` 用于显示。Web 编辑器要求填写名称并自动生成 ID。
手写配置时请使用唯一的非空 ID；ID 重复时只能调用第一项。

``steps`` 中的步骤按数组顺序执行：

* ``actions``：按顺序下发命令。``point_id`` 和 ``cmd`` 必须是字符串，否则跳过该动作。
  ``params`` 是可选对象，字段由适配器决定。调用路径与 :ref:`rest-command` 相同。
  单条命令失败时，Hub 记录警告并继续执行后续动作。
* ``loop``：本步重复次数，省略、非数字或小于 1 时按 1 处理。
* ``delay_after_ms``：每轮结束后等待的毫秒数，默认 0，最后一轮也等待。
  例如，重复 3 次且每轮等待 1000 ms，累计等待 3 秒，不含命令处理时间。
  Web 编辑器以秒输入，每次等待最多 7200 秒。

``max_duration_ms`` 是整个场景的执行时限，省略或非正数表示不限时。
Web 编辑器将每步的重复次数乘以每轮等待时间，再累加得到预计总时长，不计入命令耗时。
在编辑器中设置的执行时限不能超过预计总时长。

导入、调用与取消
----------------

通过 :ref:`REST <rest-scenes>` 导入时，直接提交包含 ``scenes`` 数组的完整文档。
导入会替换已有场景，不支持从 URL 拉取。每份文档最多加载 8 个场景，每个场景最多 5 步，
每步最多 8 个动作。超出部分会被忽略。``id``、``name``、``point_id`` 和 ``cmd``
分别最多保留 31、63、63 和 31 个字节。

调用示例：向 ``POST /api/scenes/invoke`` 发送 ``{"scene_id":"good_night"}``。
HTTP 200 表示请求已受理，不保证动作全部完成。连续调用时，新的请求会取代尚未执行的请求，
并要求当前场景停止。重新加载场景配置也会取消当前执行。

执行任务在每条命令前和每段等待前检查取消请求及执行时限。等待按最多 200 ms 分段，
已进入适配器的命令不会被中断。请按 :doc:`/how_the_hub_works/commands_and_state_updates` 确认设备的实际状态。
