开发 JS（JavaScript）插件
=========================

:link_to_translation:`en:[English]`

JS 插件（L2）在 Hub 上运行 ``main.js``。Host 在适配器启动后加载脚本，整机重载时
重新创建共享的 JS 运行时。完整的模拟灯示例见 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`。

运行环境
--------

启用 ``CONFIG_MINIHUB_DYNAMIC_MODULES`` 后，``CONFIG_MINIHUB_JS_PLUGINS`` 默认开启。
Host 使用 `espressif/quickjs-ng <https://components.espressif.com/components/espressif/quickjs-ng>`_
0.14.0，支持 ``async`` / ``await`` 和可选链。工作线程的栈大小和 QuickJS 的 C 栈预算见 :doc:`/appendix/capacity_limits_and_defaults`。

与浏览器或 Node.js 不同，插件只执行一个脚本，不提供 ``import``、``require`` 或文件系统接口。
请将依赖打包到 ``main.js``，文件大小不超过 1 MiB。用 ``host.log`` 记录日志，用 ``host.http``
发送 HTTP 请求。``host.config`` 读写的是整份适配器配置，不是插件私有存储。

所有插件的定时器、轮询、命令和事件回调都在同一个 JS 工作线程上执行。
``setTimeout`` 和 ``host.adapter.poll`` 只能安排执行时间，不能把耗时操作转移到其他线程。
发送 HTTP 请求时优先用 ``host.http.requestAsync``，见 :doc:`/plugins_and_api/api_reference/js_plugin_core_host_api`。

目录结构
--------

.. code-block:: text

   examples/plugins/ID/
     module.json
     main.js              # 定义 setup(host)
     meta.json            # 可选：ui 和 capabilities
     web/                 # 可选静态资源

``module.json`` 示例
--------------------

.. code-block:: JSON

   {
     "id": "demo_js",
     "name": "Demo JS 模块",
     "version": "0.1.0",
     "enabled": true,
     "type": "module",
     "runtime": "js",
     "adapter": "demo_js",
     "targets": ["any"],
     "requires": []
   }

``runtime`` 使用小写 ``js``。``adapter`` 指定 ``adapters.json`` 中的配置键，
请使用独立的非空名称。依赖内置 MQTT Broker 时，在 ``requires`` 中写入 ``MQTT_Broker``；
仅扫描 BLE 广播时写入 ``BLE``。能力名称与过滤规则见 :doc:`/plugins_and_api/store_plugins/plugin_overview`。

``main.js`` 约定
----------------

在 ``setup(host)`` 中注册点位、命令处理函数和事件订阅。以下示例注册一个只读点位：

.. code-block:: javascript

   function setup(host) {
     host.point.register({
       point_id: "demo_js.door",
       adapter: "demo_js",
       type: "sensor_contact",
       online: true,
       value: "closed",
       params: { contact: { value: false, access: "R" } }
     });
   }

* **创建点位**：每台设备注册一个点位，``point_id`` 在整个 Hub 内唯一。
  ``type`` 使用 :doc:`/how_the_hub_works/device_types_and_widgets` 中的 ``device_id``。默认值 ``sensor`` 不在内置目录中，
  点位仍可用于规则和 REST，但控制台只能使用回退样式。
* **处理控制命令**：在 ``host.command.on`` 中使用与点位一致的适配器名。
  用 ``host.point.mergeParams`` 提交完整参数集，示例见 :src:`examples/plugins/color_bulb_js`。
* **扩展已有点位**：沿用 Host 注册的 ``point_id``，用 ``host.point.mergeProps`` 在
  ``props`` 顶层写入 ``manufacturer``、``category``、``ota`` 或 ``owner``。
  不要重新注册点位，否则会覆盖原适配器和参数。

如需提供插件专用操作，用 ``host.module.registerRpc`` 在 ``setup`` 同步返回前注册。
接口签名与返回值见 :doc:`/plugins_and_api/api_reference/js_plugin_host_api`。

接入 ``adapters.json``
----------------------

商店首次安装时会创建或启用目录条目中 ``adapter`` 指定的配置项。升级保留已有配置。
产品也可预置此配置，``devices`` 可以为空：

.. code-block:: JSON

   {
     "adapters": {
       "demo_js": { "enabled": true, "devices": [] }
     }
   }

打包与验证
----------

.. code-block:: bash

   python3 tools/pack_store_module.py pack demo_js

按 :doc:`/plugins_and_api/store_plugins/pack_and_deploy` 安装 ``demo_js``。确认串口输出 ``JS module 'demo_js' setup ok``，
并在 **概览** 中检查 ``demo_js.door``。``GET /api/modules`` 的 ``loaded: true``
只表示加载器已找到脚本，不能证明 ``setup`` 成功。

故障排查
--------

* **已安装但没有运行**：检查 JS 构建选项、插件启用状态、``requires`` 和 ``main.js``。
  ``no setup(host) function`` 表示缺少入口函数。脚本经过函数包装，异常日志中的行号比源码大 1。
* **初始化成功但没有卡片**：检查点位是否已注册，适配器是否启用，以及 ``type`` 和
  ``props.params`` 是否匹配类型目录。
* **多个 JS 插件同时无响应**：检查是否有长时间运行的回调。回调不返回时，重载也可能被阻塞。
  如果控制台仍有响应，先停用故障插件再重启；否则通过设备维护通道停用或移除插件。

.. only:: not hide_l3

   ELF RPC 见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。
