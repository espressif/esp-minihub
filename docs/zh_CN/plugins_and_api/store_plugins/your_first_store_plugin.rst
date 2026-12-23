第一个商店插件
===================

:link_to_translation:`en:[English]`

创建一个 JS 插件 ``my_js``，在 Hub 上模拟一盏灯。安装后可在 Web 控制台开灯、关灯，
并通过本地商店升级插件，无需重新烧录固件。

开始前
------

确认 Host 已启用商店、``CONFIG_MINIHUB_DYNAMIC_MODULES`` 和 ``CONFIG_MINIHUB_JS_PLUGINS``，
且 Hub 能访问开发机的 8080 端口。以下命令均在 MiniHub 仓库根目录运行。

1. 生成骨架
-----------

.. code-block:: bash

   python3 tools/new_store_module.py --tier l2 --id my_js
   # -> examples/plugins/my_js/{module.json,main.js,meta.json}

脚手架已在 ``module.json`` 中设置 ``"runtime": "js"`` 和 ``"adapter": "my_js"``。
模拟灯不依赖射频或 MQTT，保留 ``"requires": []``。本例无需修改 ``meta.json``。

2. 逻辑实现
-----------

将 ``examples/plugins/my_js/main.js`` 的内容替换为：

.. code-block:: javascript

   function setup(host) {
     const id = "my_js.lamp";
     const params = { power: { value: false, access: "RW" } };
     host.point.register({
       point_id: id, type: "light", adapter: "my_js",
       online: true, value: "off", params
     });
     host.command.on("my_js", function ({ point_id, cmd, params: args }) {
       if (point_id !== id) return false;
       if (cmd === "turn_on" || cmd === "turn_off") {
         params.power.value = cmd === "turn_on";
       } else if (cmd === "toggle" && args?.parameter === "power" &&
                  typeof args.value === "boolean") {
         params.power.value = args.value;
       } else {
         return false;
       }
       host.point.mergeParams(id, params, params.power.value ? "on" : "off");
       return true;
     });
     host.log.info("my_js ready");
   }

Host 调用 ``setup(host)`` 注册点位，并按 ``adapter`` 将命令交给同名处理函数。
``turn_on`` 和 ``turn_off`` 直接指定开关状态；设备控件发送的 ``toggle`` 携带目标布尔值，
不需要再反转当前状态。``mergeParams`` 同时更新整组参数和点位摘要。

3. 打包并启动商店服务
---------------------

.. code-block:: bash

   python3 tools/pack_store_module.py pack my_js
   python3 tools/store_server.py --port 8080

默认情况下，第一条命令在 ``~/workspace/minihub_store/Stores/Common/my_js/`` 下生成
``my_js.mhub`` 和 ``catalog.json``。保持第二条命令运行。如需更改部署目录，见 :doc:`/plugins_and_api/store_plugins/pack_and_deploy`。

4. 装到 Hub 上
--------------

打开 Hub 的 Web 控制台，在 **商店** 中把自定义商店 URL 设为开发机的局域网地址和 8080
端口（例如 ``http://192.168.1.20:8080``），保存后刷新目录并安装 ``my_js``。

5. 确认插件已运行
-----------------

打开 **概览**，用标准灯卡片开灯、关灯。串口日志会显示 ``my_js ready`` 。

可选：按 :ref:`plugin-store-rest-session` 建立会话，再用 REST 检查点位并发送命令：

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/points" | grep -F my_js.lamp
   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/command" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"my_js.lamp","cmd":"turn_on"}'

6. 更新插件
-----------

将日志消息改为 ``my_js v0.1.1 ready``，把 ``module.json`` 中的版本号改为 ``0.1.1``。
在另一终端重新运行第 3 步的打包命令。在 **商店** 中刷新目录并升级 ``my_js``，
确认串口输出新日志。重载后，模拟灯会回到 ``setup`` 设置的初始关闭状态。
自动化升级和卸载见 :doc:`/plugins_and_api/store_plugins/pack_and_deploy`。

未出现预期结果时
----------------

.. list-table::
   :header-rows: 1
   :widths: 34 66

   * - 现象
     - 查什么
   * - 商店中没有 ``my_js``
     - 检查打包和服务是否使用同一部署目录，确认 ``GET /api/catalog`` 的 ``plugins`` 数组中有 ``my_js``。
   * - 浏览器控制台记 ``type not in catalog``
     - 检查 ``type`` 是否已在类型目录中定义（:doc:`/how_the_hub_works/device_types_and_widgets`）
   * - 灯卡片无法控制
     - 确认点位在线，且 ``point.register`` 和 ``command.on`` 使用相同的适配器名。

JS 运行环境与排障见 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`。只需配置已有适配器时，见 :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`。
