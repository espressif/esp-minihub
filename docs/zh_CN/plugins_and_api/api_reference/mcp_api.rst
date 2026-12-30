MCP API
=======

:link_to_translation:`en:[English]`

设备端 MCP 服务允许局域网客户端读写点位、调用命令、管理规则和商店配置。
它与开发机上的 :doc:`插件开发工具 </plugins_and_api/developing_minihub_with_ai_assistants>` 用途不同。
工具返回 JSON 文本，失败时检查 ``error`` 字段，见 :ref:`mcp-tool-errors`。

.. warning::

   设备端 MCP 服务没有只读模式，也不能按客户端裁剪工具权限。
   客户端可替换规则、删除点位、卸载插件、发起 OTA、重载 Hub 或重启设备。
   仅在可信网络中启用，访问控制见 :doc:`/products_and_field/security_model`。

.. contents:: 接口分类
   :local:
   :depth: 1

连接与调用
----------

``CONFIG_MINIHUB_MCP_SERVER`` 默认开启。编译前运行
``git submodule update --init components/esp-claw``。烧录后，Wi-Fi STA、以太网或
配网 SoftAP 任一接口获得 IPv4 地址，Hub 即开始监听。

* STA / 以太网：``http://HUB_IP:18791/mcp``，将 ``HUB_IP`` 替换为设备 IPv4 地址。
* SoftAP（SSID ``PROV_MiniHub``）：``http://192.168.4.1:18791/mcp``
* mDNS：``http://esp-minihub.local:18791/mcp``，服务类型 ``_mcp._tcp``，实例名 ``ESP-MiniHub``。

支持 Streamable HTTP 的 MCP 客户端配置示例：

.. code-block:: json

   {
     "mcpServers": {
       "minihub": {
         "type": "streamable-http",
         "url": "http://HUB_IP:18791/mcp"
       }
     }
   }

先用 ``points.list`` 查找点位，再用 ``command.invoke`` 执行设备命令。
使用 ``hub.api`` 前，先调用 ``hub.routes`` 查询当前固件的白名单。
以下工具的参数均为必填字符串。示例中的 ``name`` 和 ``arguments`` 对应 MCP
``tools/call`` 的 ``params``。

MCP 工具
--------

:ref:`网关 <mcp-hub-api>` · :ref:`点位与命令 <mcp-points-list>` · :ref:`规则 <mcp-rules-list>` ·
:ref:`适配器 <mcp-adapters-get>` · :ref:`重载 <mcp-hub-reload>` · :ref:`商店配置 <mcp-store-config>`

.. _mcp-hub-api:

hub.api
~~~~~~~

.. container:: mh-api-block mh-api-command

   ``hub.api``

按方法和路径调用 :ref:`mcp-allowlist` 中的操作。网关在 Hub 进程内执行调用，
不向 Web 服务器发送 HTTP 请求。

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``method``
       ``GET``、``POST`` 或 ``PUT``。

   ``path``
       白名单路径，如 ``/api/points`` 或 ``/api/system``。
       ``/api/status``、``/api/version``、``/api/info`` 不在白名单。

   ``query``
       不含 ``?`` 的查询串。不用时传 ``""``。

   ``body``
       POST 或 PUT 请求的 JSON 字符串。GET 或无需请求体时传 ``""``。

.. container:: mh-api-block mh-api-returns

   **返回**

   JSON 文本。不支持的 ``method`` 返回 ``INVALID_ARG``；方法与路径的组合或模块 RPC
   不在白名单内时返回 ``DENIED``；白名单内尚未实现的操作返回 ``NOT_IMPLEMENTED``。

查询完整点位列表：

.. code-block:: json

   {"name":"hub.api","arguments":{"method":"GET","path":"/api/points","query":"","body":""}}

hub.routes
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``hub.routes``

无参数。返回当前固件编译时确定的方法和路径白名单。列入白名单不代表网关已实现该操作。

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true,"note":…,"routes":[{"method":"GET","path":"/api/system"},…]}``。

.. _mcp-points-list:

points.list
~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.list``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``type``
       按点位类型过滤；空字符串表示不按类型过滤。

   ``adapter``
       按适配器 ID 过滤；空字符串表示不按适配器过滤。

.. code-block:: json

   {"name":"points.list","arguments":{"type":"","adapter":""}}

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true,"points":[…]}``。每个点位摘要含 ``name``（显示名称，未命名时回退为
   ``point_id``）、``point_id``、``type``、``value``、``adapter`` 和 ``online``。
   需要 ``props.params`` 或 ``updated_ms`` 时，用 :ref:`mcp-hub-api` 调用 ``GET /api/points``。

points.get
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.get``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``point_id``
       目标点位 ID。

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true,"point":{…}}``，字段同 ``points.list``。点位 ID 为空时返回
   ``INVALID_ARG``，找不到点位时返回 ``NOT_FOUND``。

.. _mcp-points-history:

points.history
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.history``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``point_id``
       目标点位 ID。

   ``limit``
       十进制条数；``""`` 使用默认值 20，最大 50。

.. code-block:: json

   {"name":"points.history","arguments":{"point_id":"sim.js_kitchen","limit":"10"}}

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true,"point_id":…,"items":[…]}``。Hub 将 :ref:`本地记录 <rest-point-history>` 与
   适配器 ``device_log`` 返回的记录合并，按 ``ts_ms`` 从新到旧排序后取前 ``limit`` 条。

   * 本地记录含 ``ts_ms``、``old``、``new``、``label`` 和 ``source: "local"``。
   * 云端记录须含数值型 ``ts_ms``。``source`` 默认为 ``cloud``，``old`` 和 ``new``
     不一定存在。若已有记录的 ``label`` 相同且时间差小于 2 秒，则跳过该云端记录。
   * 云端日志获取失败时，仍可返回本地记录。错误原因见 ``cloud_error``。

points.set
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``points.set``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``point_id``
       目标点位 ID。

   ``value``
       要设置的字符串值。

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true}``。若点位含 ``props.params.power``，``on``、``true``、``1`` 会触发
   ``turn_on``，``off``、``false``、``0`` 会触发 ``turn_off``，不区分大小写。
   其他情况仅更新点位注册表，不向设备发送命令。

command.invoke
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``command.invoke``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``point_id``
       目标点位 ID，最多保留 63 字节。

   ``cmd``
       适配器命令名，最多保留 31 字节。

   ``params_json``
       适配器参数的 JSON 对象字符串；没有参数时用 ``"{}"`` 或 ``""``。
       指定实例参数时，用 ``parameter`` 传入参数名。

.. code-block:: json

   {"name":"command.invoke","arguments":{"point_id":"sim.js_kitchen","cmd":"turn_on","params_json":"{\"parameter\":\"power\"}"}}

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true}``。非空 ``params_json`` 无法解析为对象时返回 ``INVALID_PARAMS``，
   命令调用失败时返回 ``INVOKE_FAILED``。

.. _mcp-rules-list:

rules.list
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``rules.list``

无参数。

.. container:: mh-api-block mh-api-returns

   **返回**

   当前 ``rules.json`` 对象，另加 ``"ok":true``。

rules.put
~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``rules.put``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``rules_json``
       包含 ``rules`` 数组的完整 JSON 文档字符串，会替换现有规则。格式见 :doc:`/local_automation/rules_engine`。

.. container:: mh-api-block mh-api-returns

   **返回**

   保存成功时返回 ``{"ok":true,"count":N}``，``count`` 为规则条数。
   若保存失败，Hub 尝试重新加载原配置，返回 ``SAVE_FAILED``。

.. _mcp-adapters-get:

adapters.get
~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``adapters.get``

无参数。

.. container:: mh-api-block mh-api-returns

   **返回**

   完整的 ``adapters.json`` 对象，另加 ``"ok":true``。

.. _mcp-hub-reload:

hub.reload
~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``hub.reload``

无参数。异步提交 Hub 重载请求。

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true}`` 仅表示请求已提交。可通过 :ref:`rest-events` 订阅 ``hub.reloaded``
   事件，收到后再刷新状态。MCP 工具本身不推送该事件。
   需要等待重载结果时，使用 :ref:`rest-hub-reload`。

.. container:: mh-api-block mh-api-attention

   **注意**

   每 5 秒最多提交一次，超过限制返回 ``RATE_LIMITED``。重载期间可能返回 ``HUB_NOT_READY``。

.. _mcp-store-config:

store.config.get
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``store.config.get``

无参数。

.. container:: mh-api-block mh-api-returns

   **返回**

   ``{"ok":true,"custom_url":…,"disable_default":…,"default_url":…}``。

store.config.set
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``store.config.set``

.. container:: mh-api-block mh-api-parameters

   **参数**

   ``custom_url``
       HTTP 或 HTTPS 商店根 URL；空字符串清除自定义源。

   ``disable_default``
       ``"true"`` 跳过内置源，``"false"`` 启用内置源，``""`` 保留当前设置。

.. code-block:: json

   {"name":"store.config.set","arguments":{"custom_url":"http://192.0.2.10:8080","disable_default":"false"}}

.. container:: mh-api-block mh-api-returns

   **返回**

   与 ``store.config.get`` 相同。禁用内置源时必须提供自定义 URL。

.. _mcp-allowlist:

hub.api 白名单
--------------

网关独立生成 JSON 响应，不返回 :ref:`rest-host` 的 HTTP 状态码。同名路径也可能有不同的行为：

* ``GET /api/points`` 按 ``type`` 和 ``adapter`` 过滤，返回 ``{"ok":true,"points":[…]}``。
  不支持 REST 的 ``point_id`` 单点查询。
* ``GET /api/points/history`` 将本地记录放入 ``items``，可选的云端记录另放入
  ``cloud_items``。要合并、去重请使用 :ref:`mcp-points-history`。
* ``GET /api/adapters`` 和 ``GET /api/config/adapters`` 均返回完整配置和 ``"ok":true``，
  不返回 :ref:`REST 适配器概览 <rest-adapters>`。
* ``POST /api/rules/import`` 只接受含 ``rules`` 数组的文档，不支持 URL 导入。
* ``GET /api/store/config`` 不返回 ``default_url``。``POST /api/store/config`` 的
  ``body`` 中，``disable_default`` 必须用 JSON 布尔值，省略时按 ``false`` 处理。
  要保留当前开关值，可改用 ``store.config.set`` 并将 ``disable_default`` 设为 ``""``。
* ``POST /api/store/refresh`` 同步刷新目录，``POST /api/hub/reload`` 异步提交重载请求。
* ``GET /api/system`` 返回 ``ok``、``name``、``version``、``idf_version``、``commit``、
  ``uptime_s``、``chip``、``local_ip`` 和 ``web_base``，不含内存、存储和网络配置详情。
* ``GET /api/update/notes`` 与 REST 一样，返回固件、Web 和 LCD UI 的版本及发布说明。
* ``GET /api/ota`` 返回 ``ok``、``busy``、``state``、``error``、``progress``、
  ``bytes_written`` 和 ``source``。外置暂存介质和格式化状态见 :ref:`rest-ota`。

**GET — 可用**

* ``/api/system``、``/api/update/notes``、``/api/points``、``/api/points/history``、
  ``/api/ota``
* ``/api/rules``、``/api/scenes``、``/api/adapters``、``/api/config/adapters``、
  ``/api/modules``
* ``/api/store/catalog``、``/api/store/config``、``/api/radio/provision``
* ``/api/matter/status`` （Matter 构建）
* ``/api/zigbee`` （Zigbee 构建）—— 由网关直接组装的 Zigbee 摘要；Host HTTP
  服务没有对应路由

**POST — 可用**

* ``/api/command``、``/api/rules/import``、``/api/scenes/import``、
  ``/api/scenes/invoke``、``/api/hub/reload``、``/api/system/reboot``
  （body ``{"confirm":true}``）、``/api/points/remove``、``/api/ota``
* ``/api/store/config``、``/api/store/install``、``/api/store/upgrade``、
  ``/api/store/uninstall``、``/api/store/refresh``
* ``/api/matter/commission``、``/api/matter/devices`` （Matter 控制器）。
  配网窗口和 fabric 重置通过 Web 控制台或 REST 操作，不经 ``hub.api``。见 :doc:`/device_connectivity/matter`。
* ``/api/zigbee/permit_join`` （Zigbee 构建）
* ``/api/ble_mesh/permit_provision`` （BLE Mesh 构建）
* ``/api/modules/*/rpc`` —— 仅当 RPC ``method`` 在 :ref:`mcp-rpc-allowlist` 内

**PUT — 可用**

* ``/api/config/adapters``

**在白名单内、无本地处理**

这些操作返回 ``NOT_IMPLEMENTED``。可改用 :doc:`/plugins_and_api/api_reference/rest_api`。

* GET：``/api/``、``/api/location``、``/api/packs``、``/api/events``、
  ``/api/modules/*/preview``
* GET：``/api/thread/status``、``/api/thread/dataset`` （Thread 构建）
* POST：``/api/thread/start``、``/api/thread/stop``、``/api/thread/dataset``
  （Thread 构建）

.. _mcp-rpc-allowlist:

模块 RPC 白名单
~~~~~~~~~~~~~~~

``status``、``homes``、``devices``、``device_log``、``prop_get``、``prop_probe``、
``camera_preview``、``sync``、``logout``、``login``、``session``、``verify``、
``verify_send``、``login_retry``

通过 HTTP 调用模块 RPC，见 :ref:`rest-module-rpc`。

.. _mcp-tool-errors:

MCP 错误码
----------

JSON-RPC 调用成功不代表工具执行成功。解析工具返回的 JSON 文本，若 ``ok`` 为
``false``，从 ``error`` 读取错误码，例如 ``{"ok":false,"error":"HUB_NOT_READY"}``。
Hub 启动或重载期间收到此错误时，稍后重试。并非所有成功响应都包含 ``ok``，
例如 ``hub.api`` 查询模块列表和插件目录时直接返回数组。

``hub.api`` 还可能返回 ``detail``，说明失败原因或阶段。路径被拒绝时，可根据
``hint`` 和 ``try`` 选择允许的路径。网关也可能返回运行时生成的 ESP-IDF 错误名，
例如 ``ESP_ERR_NOT_FOUND`` 或 ``ESP_FAIL``。

.. minihub-errors:: mcp
