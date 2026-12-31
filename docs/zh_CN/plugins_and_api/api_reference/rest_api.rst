REST API
========

:link_to_translation:`en:[English]`

客户端通过 :ref:`rest-host` 和 :ref:`rest-store` 访问 Hub（默认端口 ``80``）。
例如，客户端调用 Hub 的 ``GET /api/store/catalog`` 读取插件目录。刷新目录时，
Hub 调用部署服务器的 ``GET /api/catalog``，见 :ref:`rest-deploy-index`。

.. contents:: 接口分类
   :local:
   :depth: 1

.. _rest-host:

Host REST API
-------------

:ref:`rest-login` · :ref:`设备与点位 <rest-points>` · :ref:`适配器 <rest-adapters>` · :ref:`重载 <rest-hub-reload>` ·
:ref:`系统 <rest-system>` · :ref:`网络 <rest-net-config>` · :ref:`规则 <rest-rules>` · :ref:`场景 <rest-scenes>` ·
:ref:`更新与 OTA <rest-updates>` · :ref:`协议栈 <rest-radios>` · :ref:`Thread <rest-thread-status>` ·
:ref:`开发接口 <rest-dev-web>` ·
:ref:`事件记录与订阅 <rest-event-log>`

通用约定
~~~~~~~~

* 示例中的 ``HUB`` 是 Hub 的基础 URL，包含协议和地址，不含末尾的 ``/``。以下约定也适用于 :ref:`rest-store`。
* ``CONFIG_MINIHUB_WEB_LOGIN_AUTH`` 默认开启。访问受保护接口时，携带
  :ref:`登录 <rest-login>` 后取得的 ``mh_sess`` Cookie 或已配置的
  ``Authorization: Bearer TOKEN``。公开接口和令牌配置见 :doc:`/products_and_field/security_model`。
* 请求和响应通常使用 JSON。写操作成功时通常返回 ``{"result":"ok"}``。
  客户端须同时检查 HTTP 状态和响应正文，见 :ref:`rest-http-errors`。
* :doc:`/plugins_and_api/api_reference/mcp_api` 的 ``hub.api`` 在进程内执行，仅支持 :ref:`mcp-allowlist` 中的部分操作，响应格式可能不同。

.. _rest-login:

登录与会话
~~~~~~~~~~

* ``GET /api/`` 无需认证，返回固件版本 ``version``、Core API 版本 ``api_version``、
  是否要求认证 ``auth_required`` 等信息。
* ``GET /api/auth/status`` 返回 ``username``、``login_auth``、``password_set`` 和 ``logged_in``。
* ``POST /api/auth/setup`` 首次设置密码并登录。请求体包含 ``username`` （固定为 ``admin``）
  和 ``password`` （6–64 字节）。已设置密码时返回 **409**。
* ``POST /api/auth/login`` 使用相同字段登录。``setup`` 和 ``login`` 成功后均设置 ``mh_sess`` Cookie。
* ``POST /api/auth/change`` 需要认证。请求体包含 ``username`` （固定为 ``admin``）、
  ``old_password`` 和 ``new_password`` （6–64 字节）。
* ``POST /api/auth/logout`` 注销会话并清除 Cookie，返回纯文本 ``ok``。

以下示例使用 ``-c`` 保存 Cookie，后续请求使用 ``-b`` 发送 Cookie。请保护好
``cookies.txt``，用完后删除。若已配置 Bearer 令牌，可用 ``-H "Authorization: Bearer TOKEN"``
代替 ``-b cookies.txt``。

.. code-block:: bash

   HUB=http://192.0.2.20    # 换为 Hub 地址。
   curl -fsS -c cookies.txt -X POST "$HUB/api/auth/login" \
     -H 'Content-Type: application/json' \
     -d '{"username":"admin","password":"CURRENT_PASSWORD"}'
   curl -fsS -b cookies.txt "$HUB/api/points"

.. _rest-points:

GET /api/points
~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/points``

返回当前点位注册表快照。

.. container:: mh-api-block mh-api-parameters

   **参数（查询字符串）**

   ``point_id`` （可选，字符串）
       指定后仅返回该点位对象；点位未注册时返回 **404**。

.. container:: mh-api-block mh-api-returns

   **返回**

   **HTTP 200** — 不带 ``point_id`` 时返回 JSON 数组，元素含 ``point_id``、
   ``type``、``value``、``adapter``、``online``、``updated_ms`` 和可选的
   ``props``。带 ``point_id`` 时返回单个对象。

.. container:: mh-api-block mh-api-attention

   **注意**

   每台设备对应一个点位，实例参数在 ``props.params`` 中。字段上限见 :ref:`host-c-core`。
   参数对象的字段见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。
   要向指定设备发送命令，请使用返回的 ``point_id`` 调用 :ref:`rest-command`。

.. _rest-widgets:

GET /api/device_widgets
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/device_widgets``

返回设备类型和控件目录，不返回实例状态。可用 ``?lang=zh`` 或 ``?lang=en`` 指定
标签语言，未指定时根据 ``Accept-Language`` 选择。

.. container:: mh-api-block mh-api-returns

   **返回**

   **HTTP 200** — ``{"devices":[…],"parameters":{…}}``。

   * ``devices`` 数组的每个元素含 ``device`` （类型 ID，如 ``light``）、
     ``image`` （设备图标 URI 或空字符串）和 ``params`` 数组。
   * ``params`` 元素含 ``parameter``、``label``、``widget``、``image`` （空字符串）
     和 ``style``。若有已注册的点位匹配该类型和参数，还会返回首个匹配的 ``point_id``。
   * 顶层 ``parameters`` 按参数名汇总 ``devices`` 中的参数，同名时保留第一项，
     不含 ``point_id``。

   参数条目可包含 ``"style":"{\"widget\":\"toggle\"}"``。先解析响应 JSON，
   需要访问样式字段时再解析 ``style`` 字符串。

.. container:: mh-api-block mh-api-attention

   **注意**

   类型目录与协议无关。参数是否隐藏由实例的 ``props.params.参数名.visible`` 决定。
   目录字段与实例覆盖规则见 :doc:`/how_the_hub_works/device_types_and_widgets`。

.. _rest-command:

POST /api/command
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/command``

Hub 根据 ``point_id`` 将命令路由到所属适配器的 ``handle_command()``，不回退到其他设备。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最多读取 255 字节）**

   ``point_id`` （必填，字符串）
       已注册的目标点位 ID，最多 63 字节。

   ``cmd`` （必填，字符串）
       命令名，如 ``turn_on``，最多 31 字节。``point_id`` 和 ``cmd`` 超长时会被截断。

   ``params`` （可选，对象）
       由适配器解释。指定实例参数时，将 ``parameter`` 设为参数名，如 ``brightness``。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — 请求体为空、JSON 无效，或 ``point_id``、``cmd`` 缺失或不是字符串
   * **HTTP 404** — 未找到点位或命令处理函数，或适配器返回 ``ESP_ERR_NOT_FOUND``
   * **HTTP 500** — ``point_id`` 或 ``cmd`` 为空字符串、其他命令执行错误或内存不足

点位变化通过 :ref:`rest-events` 推送。按设备类型和参数写入时，也可使用 :ref:`rest-control`。

.. _rest-control:

POST /api/devices/control
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/devices/control``

设备页通过此接口写入实例参数。Hub 找到点位后，按 :ref:`rest-command` 的命令路径调用适配器。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最多 1023 字节）**

   ``device`` （必填，字符串）
       数据模型类型（``light``、``switch`` 等）。

   ``parameter`` （必填，字符串）
       实例参数名（``power``、``brightness`` 等）。下发时最多保留 63 字节。

   ``value`` （必填，任意 JSON 值）
       新值。布尔值对应命令 ``toggle``，其他类型对应 ``set``。适配器通过
       ``params.value`` 读取原始值，``true`` 和 ``false`` 均会保留。

   ``point_id`` （可选，字符串）
       目标实例，如 ``sim.kitchen_lamp``。点位的 ``type`` 须与 ``device`` 一致，
       且 ``props.params`` 须包含指定参数。类型目录不必列出该参数。

   ``seq`` （可选，整数）
       上报序号，默认为 0。写入响应的 ``payload`` 和命令的 ``params.seq``。

.. warning::

   省略 ``point_id`` 或指定的点位不匹配时，Hub 会选择首个匹配类型和参数的点位，
   可能控制另一台设备。只能操作指定设备时，请使用 :ref:`rest-command`。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok","path":…,"parameter":…,"payload":…}``，
     ``path`` 是实际控制的点位 ID，``payload`` 是上报内容的 JSON 字符串
   * **HTTP 400** — 请求体为空、读取失败、超过 1023 字节、JSON 无效、缺少字段，或序列化后的
     ``value`` 达到或超过 256 字节
   * **HTTP 404** — 没有匹配类型和参数的点位，或适配器返回
     ``ESP_ERR_NOT_FOUND``
   * **HTTP 500** — 内存不足、``payload`` 无法写入 384 字节缓冲区，或其他适配器错误

.. _rest-device-ota:

POST /api/devices/ota
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/devices/ota``

向目标点位的适配器发送 ``ota`` 命令，升级终端设备。升级 Hub 固件请使用 :ref:`rest-ota`。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最多读取 511 字节）**

   ``point_id`` （必填，字符串）
       目标设备点位。

   ``path`` / ``file_path`` / ``url`` （可选，字符串）
       按列出的顺序取首个非空字符串，与请求体中的字段顺序无关。均未提供时，
       优先使用 ``props.ota.file`` 作为 ``path``，其次使用 ``props.ota.url``。
       仅在回退到 ``props.ota`` 时，才会传递其中的 ``version`` 字符串。

内置适配器的支持情况：

* **Matter** —— 使用 CSA OTA Provider / Requestor 和 BDX，需同时启用
  ``CONFIG_ESP_MATTER_OTA_PROVIDER_ENABLED`` 与
  ``CONFIG_CHIP_DEVICE_ENABLE_DYNAMIC_SERVER``。本地文件须包含有效的 Matter OTA
  镜像头。HTTP 或 HTTPS URL 直接交给请求端，Hub 不解析镜像头。
* **Zigbee** 与 **BLE Mesh** —— 尚不支持终端设备 OTA，返回 ``ESP_ERR_NOT_SUPPORTED``。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}``，表示适配器已接受命令，不代表设备已完成升级
   * **HTTP 400** — 请求体无效、缺少 ``point_id``，或适配器返回 ``ESP_ERR_NOT_SUPPORTED``
   * **HTTP 404** — 未知点位，或适配器返回 ``ESP_ERR_NOT_FOUND``
   * **HTTP 500** — 其他适配器错误，例如未提供镜像地址时适配器返回
     ``ESP_ERR_INVALID_ARG``，或 Matter 控制器未就绪时返回 ``ESP_ERR_INVALID_STATE``

.. container:: mh-api-block mh-api-attention

   **注意**

   控制台按 ``props.ota.available`` 显示升级入口。REST 接口不检查 ``available`` 或
   ``status``，没有镜像地址也会下发命令。字段说明见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

.. _rest-point-history:

GET /api/points/history
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/points/history``

返回单个点位的本地 ``value`` 变更记录。所有点位共用可容纳 160 条记录的环形缓冲区。
仅 ``props`` 变化时不记录。要合并适配器提供的设备日志，请使用 :ref:`mcp-points-history`。

.. container:: mh-api-block mh-api-parameters

   **参数（查询字符串）**

   ``point_id`` （必填，字符串）
       目标点位。

   ``limit`` （可选，整数）
       接受 1–128，省略或超出范围时取 48。Core 单次最多返回 64 条。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"items":[…]}``，每条含 ``ts_ms``、``old``、``new``、
     ``source`` （``local``），按从新到旧排列。``old`` 和 ``new`` 各最多 31 字节。
     ``ts_ms`` 的时间基准取决于 :doc:`系统时间 </local_automation/system_time>`
   * **HTTP 400** — 缺少 ``point_id``
   * **HTTP 404** — 点位未注册

防抖窗口内被合并的写入不会补记到历史中，见 :ref:`zh-point-events`。

POST /api/points/remove
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/points/remove``

移除单个点位或指定适配器的全部点位，并尝试清除相应的持久化记录。

.. warning::

   删除持久化记录后，重启不会恢复该记录。适配器或插件仍可重新注册点位。
   对于 Matter 控制器管理的设备，删除操作还会尝试解除整个节点的配对，可能影响该节点的
   其他端点。见 :doc:`/device_connectivity/matter`。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最多读取 383 字节）**

   * 单个删除：指定 ``point_id``。默认使用该点位所属的适配器。
   * 批量删除：指定 ``"delete_all":true`` 和 ``adapter``，此时忽略 ``point_id``。
   * ``reload`` （可选，布尔值）默认为 ``true``。删除 Matter 设备后，单个删除会请求
     异步重载 Hub，批量删除会请求原地同步 Matter 适配器。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — 返回 ``ok``、``result``、成功删除的数量 ``removed``，以及单个
     ``point_id`` 或批量删除成功的 ``point_ids``。批量操作部分成功也返回 200
   * **HTTP 400** — 请求体无效或缺少必填字段
   * **HTTP 404** — 未找到指定点位，或批量操作未删除任何点位
   * **HTTP 500** — 内存不足或单个删除失败

POST /api/points/rename
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/points/rename``

将已注册点位的显示名写入 ``props.name`` 并持久化。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最大 512 字节）**

   ``point_id`` （必填，字符串）
       已登记点位。

   ``name`` （必填，字符串）
       显示名；超过 48 字节会被截断。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — 缺字段、名字为空或无效
   * **HTTP 404** — 点位未注册

.. _rest-adapters:

GET /api/adapters
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/adapters``

返回适配器概览。要修改配置，请先通过 :ref:`rest-adapter-config` 读取完整配置。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — 以适配器名为键的 JSON 对象。每项含 ``enabled``、``supported``、
     ``auth``；已知时还有 ``module_id``、``module_name``、``module_version``、
     ``adapter_version``。``supported`` 为 false 表示这份固件没有编进该协议栈。
     Hub 不认识的名字（商店模块）仍为 ``supported``。
     若 ``thread`` 或 ``zigbee`` 使用 UART 射频协处理器（RCP），还会返回
     ``external_radio: true`` 和整数 ``rcp_uart_port``。片上射频不返回这两个字段。

.. _rest-adapter-config:

GET /api/config/adapters
~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/config/adapters``

返回当前的完整适配器配置，对应 ``/data/config/adapters.json``。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — JSON 对象（字段见 :doc:`/how_the_hub_works/points_and_adapter_configuration`）

PUT /api/config/adapters
~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``PUT /api/config/adapters``

整体替换并持久化 ``adapters.json``。先读取完整配置，再合并修改并提交。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体）**

   完整 ``adapters.json`` 对象（请求体上限 512 KiB），必须含 ``adapters`` 对象。
   可选的顶层布尔值 ``reload`` 默认为 true，不写入文件。字段见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200**，``{"result":"ok","reloaded":false}`` —— 已保存，未请求重载。
   * **HTTP 200**，``{"result":"ok","reloaded":true}`` —— 已保存，重载请求已受理。
   * **HTTP 200**，``{"result":"fail","reloaded":true}`` —— 已保存，但无法提交重载。
     可调用 ``POST /api/hub/reload`` 重试，无需重写文件。
   * **HTTP 400** —— 请求体无效、超过 512 KiB 或缺少 ``adapters`` 对象。
   * **HTTP 500** —— 保存失败。

   ``reloaded`` 表示是否请求重载，不代表已完成。提交前通过 :ref:`rest-events` 订阅
   ``hub.reloaded``，收到事件后再用 :ref:`rest-adapters` 和 :ref:`rest-points` 检查运行状态。

.. container:: mh-api-block mh-api-attention

   **注意**

   勿在通用 Host 出厂配置中写入厂商云令牌；凭据由插件在用户登录后写入 NVS。

   Web 控制台会检查射频冲突；启用 Thread 时，若固件未报告不支持 Matter，也会在配置
   草稿中启用 Matter。PUT 不执行这两项操作。配置 Matter over Thread 时应显式启用
   两项，并在保存前查阅 :doc:`/device_connectivity/radios_and_access_overview`。发生射频冲突时，即使 ``enabled`` 已保存为
   true，在仲裁中落败的适配器也不会启动。

将 GET 的完整响应保存为 ``adapters.json`` 并编辑后，可以先保存再单独触发重载。
使用 :ref:`登录 <rest-login>` 后取得的 Cookie，用 ``jq`` 检查 JSON 结果：

.. code-block:: bash

   body=$(jq '.reload = false' adapters.json) &&
     saved=$(curl -fsS -b cookies.txt -X PUT -H 'Content-Type: application/json' \
       -d "$body" "$HUB/api/config/adapters") &&
     jq -e '.result == "ok" and .reloaded == false' <<< "$saved" &&
     reloaded=$(curl -fsS -b cookies.txt -X POST "$HUB/api/hub/reload") &&
     jq -e '.result == "ok"' <<< "$reloaded"

.. _rest-hub-reload:

POST /api/hub/reload
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/hub/reload``

同步软重载 Hub：重新读取配置，重新加载配置包、商店模块和适配器，不重启整机。
部分射频适配器可保持运行，见 :ref:`host-c-adapter` 和 :doc:`/how_the_hub_works/host_architecture_and_runtime`。

.. container:: mh-api-block mh-api-parameters

   **参数**

   无需请求体。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200**，``{"result":"ok"}`` —— 同步重载调用成功。
   * **HTTP 200**，``{"result":"fail"}`` —— 同步调用失败；重试前检查运行状态与 Hub 日志。

.. container:: mh-api-block mh-api-attention

   **注意**

   返回成功不代表所有适配器均已启动。请检查点位和 Hub 日志。
   :ref:`MCP 的 hub.reload <mcp-hub-reload>` 是异步请求，每 5 秒最多提交一次，REST 无此限制。

.. _rest-system:

GET /api/system
~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/system``

返回 Hub 运行摘要，供 Web UI 与运维脚本使用。

.. container:: mh-api-block mh-api-returns

   **返回**

   **HTTP 200** — 返回 JSON 对象，主要字段如下：

   * 固件：``name``、``version``、``idf_version``、``commit`` 和 ``uptime_s``。
     ``uptime_s`` 是启动以来的秒数，不是 :doc:`系统时间 </local_automation/system_time>`。
   * 硬件：``chip``、``chip_cores``、``chip_revision`` 和可选的 ``flash_size``。
   * 内存与存储：``ram`` （``internal_free``、``internal_total``、``psram_free``、
     ``psram_total``）、``storage`` 和 ``modstore``。
   * 网络：``web_base``、``net.eth``、``net.wifi`` 和可选的 ``local_ip``。
     读取到 Wi-Fi 凭据时，``net.wifi`` 还含 ``ssid``、``password`` 和 ``has_password``。
     ``net.wifi`` 另含 ``country``、``schan`` 和 ``nchan`` （Wi-Fi 国家码及 2.4 GHz 起始信道与信道数）。
     **请勿将未脱敏的响应写入日志或公开分享。**
   * 界面：``timezone`` （``id``、``offset_min``、``zones``）和 ``display_name``
     （Web 与 LCD 共用的显示名，空字符串表示使用默认文案）。

POST /api/system/reboot · POST /api/system/reset
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/system/reboot · POST /api/system/reset``

``reboot`` 约半秒后重启，``reset`` 恢复出厂设置。两者均要求 JSON 请求体 ``{"confirm":true}``。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}`` （reboot 先应答再重启）
   * **HTTP 400** — 无请求体，或 ``confirm`` 不为 ``true``

.. warning::

   ``reset`` 清除默认 NVS 分区、适配器配置、规则和场景。启用商店时，还会清除配置包和
   ``/store/modules/`` 下的所有模块，包括工厂预装的模块。重启后须重新设置控制台密码。
   完整的清除范围见 :ref:`minihub-factory-reset`。

GET / POST /api/system/timezone
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET / POST /api/system/timezone``

GET 返回 ``id``、``offset_min`` 和可选的 ``zones`` 列表。POST 请求体为
``{"id":"UTC+8"}`` 或 ``{"id":"UTC+5:30"}``。设置写入 NVS 并立即生效。
偏移范围及其对定时规则的影响见 :doc:`/local_automation/system_time`。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — 与 GET 相同的状态 JSON
   * **HTTP 400** — 未知 ``id``

GET / POST /api/system/display_name
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET / POST /api/system/display_name``

GET 返回 ``{"display_name":"..."}``。POST 请求体为
``{"display_name":"Lab Hub"}``：1 到 48 个可打印字节，不含控制字符。写入
``/data/config/display_name.json``，由 Web 侧栏与 LCD 用户行共用。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"display_name":"..."}``
   * **HTTP 400** — 缺少、为空或非法的 ``display_name``

GET /api/system/time
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/system/time``

返回 Hub 当前系统时间与生效的固定偏移时区。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"ok":true,"epoch_ms":...,"synced":true,"timezone":"UTC+8"}``。

POST /api/system/time
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/system/time``

通过 ``settimeofday()`` 校准 Hub 系统时间，并可选更新固定偏移时区。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最大 256 字节）**

   * ``epoch_ms`` （可选，数字）：毫秒级 Unix 时间戳（2024-01-01 至 2100-01-01 UTC）。
   * ``timezone`` （可选，字符串）：固定偏移时区 ID，如 ``UTC``、``UTC+8``、``UTC-5`` 或
     ``UTC+5:30``。``epoch_ms`` 与 ``timezone`` 至少提供一个。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — 更新后的 ``{"ok":true,"epoch_ms":...,"synced":...,"timezone":"..."}``
   * **HTTP 400** — 两项均缺失、``epoch_ms`` 越界或 ``timezone`` 无效

GET /api/location
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/location``

返回 Hub 当前的位置信息，数据来自缓存。位置来源按以下优先级生效：

1. 通过 ``POST /api/location`` 上报的坐标（保存在 ``/data/config/location.json``，重启保留）。
2. 公网 IP 自动定位（默认作为兜底启用，用于未上报坐标时自动获取城市与天气）。

未上报过坐标时，带 ``?refresh=1`` 或缓存过期会触发一次后台 IP 定位刷新，
本次响应仍立即返回当前缓存。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — 未保存坐标且无 IP 定位结果时 ``ok`` 为 ``false``。``ok`` 为 ``true`` 时包含
     ``source`` （``phone``、``manual`` 或 ``ip``）、``lat``、``lon``，已知时还带 ``city``、
     ``region``、``country``、``address`` 与 ``public_ip``。Hub 有 IPv4 地址时带 ``local_ip``。

POST /api/location
~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/location``

将坐标持久化到 ``/data/config/location.json``。未提供 ``city`` 时在后台异步调用 BigDataCloud
逆地理编码补全城市信息。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最大 512 字节）**

   * ``lat`` （必填，数字）：纬度，范围 ``[-90, 90]``。
   * ``lon`` （必填，数字）：经度，范围 ``[-180, 180]``。
   * ``source`` （可选，字符串）：``phone`` 或 ``manual`` （默认 ``manual``）。
   * ``city``、``region``、``country`` （可选，字符串）：已解析的地名字段。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"ok":true,"source":"...","lat":...,"lon":...}``
   * **HTTP 400** — JSON 无效或 ``lat`` / ``lon`` 越界

DELETE /api/location
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``DELETE /api/location``

删除 ``/data/config/location.json`` 并清除手动坐标，随后恢复公网 IP 定位兜底。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"ok":true}``

GET /api/weather
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/weather``

返回当前坐标对应的缓存天气数据，由后台异步向 Open-Meteo 拉取，不阻塞 HTTP 服务。
缓存有效期 30 分钟，失败退避 60 秒；坐标偏移超过 0.01 度时自动失效。带 ``?refresh=1`` 可触发后台
刷新，同时立即返回当前缓存。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — 无坐标时返回 ``{"ok":false,"pending":false,"error":"no_location"}``。
   * **HTTP 200** — 有坐标时返回 ``ok`` （已有缓存时为 ``true``）、``pending`` （正在拉取时为
     ``true``）、可选 ``stale``、``location`` （``lat``、``lon`` 及可选 ``city`` / ``region`` /
     ``country`` / ``source``）、``timezone``、``current`` （``temperature_c``、
     ``apparent_temperature_c``、``humidity_pct``、``wind_speed_kmh``、WMO ``weather_code``、
     ``is_day``）和 ``daily`` （最多 3 天，含 ``date``、``weather_code``、``temp_max_c``、
     ``temp_min_c``）。

POST /api/weather/refresh
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/weather/refresh``

手动触发一次基于当前坐标的异步 Open-Meteo 天气刷新。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"pending"}`` 表示已发起，``{"result":"busy"}`` 表示已有请求在进行，
     ``{"result":"no_location"}`` 表示尚未设置坐标，``{"result":"offline"}`` 表示 Hub 未联网。

.. _rest-net-config:

POST /api/net/config
~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/net/config``

配置以太网或 Wi-Fi 的 IPv4 地址和 DNS 服务器。详见 :doc:`/networking_and_remote_access/networking_and_routing`。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最大 2 KiB）**

   * ``iface`` （必填，字符串）：``eth`` 或 ``wifi``。
   * ``dhcp`` （必填，布尔值）：``true`` 表示使用 DHCP；``false`` 表示使用静态地址。
   * ``ip``、``netmask``、``gw``：静态 IPv4 地址、子网掩码和网关。
   * ``dns``：字符串数组，前两项分别为主、备用 DNS 服务器地址。
     不使用数组时，可分别指定 ``dns_main`` 和 ``dns_backup``。DNS 与 ``dhcp`` 相互
     独立：无论 DHCP 还是静态模式都会保存并生效，优先于其它来源，且在 DHCP
     续租和重启后保持生效。留空（或省略）会清除自定义 DNS：优先使用 DHCP 下发的 DNS，
     DHCP 未下发时回退到网关 IP。DHCP 模式下留空时还会触发一次续约，以获取最新 DNS。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}`` 表示已保存并尝试应用；失败时返回
     ``{"result":"fail","error":"…"}``
   * **HTTP 400** — 请求体无效、缺少 ``iface`` 或 ``dhcp``，或这两个字段的值无效

POST /api/net/wifi
~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/net/wifi``

设置 Wi-Fi STA 凭据。Wi-Fi 已初始化且配网管理器空闲时，Hub 保存后尝试连接。
若当前仅启用 SoftAP，Hub 会尝试同时启用 STA，保留热点。Wi-Fi 未初始化或配网
管理器忙时，凭据在下次启动生效。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最大 512 字节）**

   ``ssid`` （必填，字符串）
       接口最多接受 32 字节。**空字符串会清除已存凭据并停用 STA。**

   ``password`` （可选，字符串）
       接口最多接受 64 字节。省略或为空时沿用已存密码，除非 ``open`` 为 ``true``。

   ``open`` （可选，布尔值）
       ``true`` 表示使用开放网络，忽略 ``password``。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}`` 不代表已获得 IP 地址；失败时返回
     ``{"result":"fail","error":"…"}``
   * **HTTP 400** — 请求体无效、``ssid`` 缺失或不是字符串、``ssid`` 或 ``password`` 超长

   当前 STA 连接代码按以空字符结尾的字符串复制凭据，建议 SSID 不超过 31 字节，
   密码不超过 63 字节，以免截断。

POST /api/net/country
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/net/country``

设置 Wi-Fi 国家码，持久化到 NVS 并应用到 Wi-Fi 监管域。默认国家码为 ``CN``
（2.4 GHz 信道 1~13），可通过 ``CONFIG_MINIHUB_WIFI_COUNTRY_CODE`` 修改。
802.11d 关闭，因此配置的监管域不会被连接 AP 的国家码覆盖。Wi-Fi 已启动时，
STA 会重连以立即使用新信道范围。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最大 512 字节）**

   ``country`` （必填，字符串）
       ISO 国家码，大小写不敏感，须为 ESP-IDF 支持的两位代码（如 ``CN``、``US``、``JP``、
       ``DE``）或 ``01`` （全球安全模式）。

.. container:: mh-api-block mh-api-returns

   * **HTTP 200** — ``{"result":"ok"}`` 表示已保存并应用；失败时返回
     ``{"result":"fail","error":"…"}``
   * **HTTP 400** — 请求体无效、``country`` 缺失、不是字符串或不受支持

.. _rest-rules:

GET /api/rules · POST /api/rules/import
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/rules · POST /api/rules/import``

GET 返回完整的 ``rules.json``。POST 可直接提交规则文档（最大 128 KiB），
也可提交含 ``url`` 的 JSON 对象，由 Hub 下载规则。URL 必须使用 HTTP 或 HTTPS，
且短于 512 字节。点位条件 ``when`` 和 ``if`` 的写法见 :doc:`/local_automation/rules_engine`。

.. _rest-scenes:

GET /api/scenes · POST /api/scenes/import · POST /api/scenes/invoke
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/scenes · POST /api/scenes/import · POST /api/scenes/invoke``

GET 返回完整的 ``scenes.json``。``import`` 要求直接提交含 ``scenes`` 数组的 JSON 对象
（最大 128 KiB），不支持通过 URL 导入。``invoke`` 最多读取 127 字节，请求体指定
``scene_id`` （也接受 ``id``），例如 ``{"scene_id":"evening"}``。场景不存在时返回
**HTTP 404**。**HTTP 200** 和 ``{"result":"ok"}`` 表示请求已受理，不代表所有动作已完成。

新调用或重新加载场景配置时，Hub 会请求停止当前场景。重复次数、延时和取消时机见 :doc:`/local_automation/scenes`。

.. _rest-updates:

GET /api/update/notes
~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/update/notes``

读取本机固件、Web 控制台和 LCD UI 的版本及发布说明，不访问部署服务器。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** —— ``firmware_version``、``firmware_note``、``web_version``、
     ``web_note``、``ui_version``、``ui_note`` 和 ``ui_update_error``。缺失的发布说明、
     Web 或 LCD UI 版本以空字符串表示。界面升级成功后 ``ui_update_error`` 为空。

检查与安装更新
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/update/hints · POST /api/update/check · GET /api/update/check · POST /api/update/apply``

1. ``POST /api/update/check`` 启动后台检查，返回 ``{"result":"pending"}``。
   检查期间收到的新请求会合并到下一轮。``unavailable`` 表示更新子系统未启动。
2. 轮询 ``GET /api/update/check``。``result`` 为 ``pending`` 表示正在排队或执行；
   ``idle`` 表示已无待处理任务，不代表检查成功。
3. ``GET /api/update/hints`` 读取缓存，不访问部署服务器。``firmware``、``web``、
   ``assets``、``ui`` 为对象或 ``null``，``plugins`` 为数组。
4. ``POST /api/update/apply`` 从 :ref:`rest-deploy-index` 获取索引并应用更新。
   请求体的 ``type`` 可为 ``firmware``、``asset``、``web`` 或 ``ui``。注意缓存字段为
   ``assets``，请求参数为 ``asset``。插件升级使用 :ref:`rest-store-upgrade`。

``apply`` 的可选布尔值 ``force`` 默认为 ``false``。设为 ``true`` 时，固件、Web 和 LCD UI
优先重装当前版本，找不到时选择最新的适用版本。固件更新在后台执行，进度见 :ref:`rest-ota`。
资源和 Web 更新在应答前写完文件。LCD UI 在剩余空间够放下最大单文件时原地写入；
否则先下载到外部 LittleFS，下次启动、加载界面之前再覆盖 ``/data/ui``。

使用 :ref:`登录 <rest-login>` 后取得的 Cookie：

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/update/check"
   # 如果返回 pending，重复下列 GET，直到返回 idle。
   curl -fsS -b cookies.txt "$HUB/api/update/check"
   curl -fsS -b cookies.txt "$HUB/api/update/hints"

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``apply`` 返回 ``{"result":"ok","pending":0}``。没有适用版本或无需更新时，
     请求也可成功返回，此时不会启动固件下载。``pending`` 不表示 OTA 进度
   * **HTTP 400** — 未知 ``type``、空请求体或 JSON 无效
   * **HTTP 500** — 未配置部署 URL，或下载/安装失败

.. _rest-ota:

GET /api/ota · POST /api/ota · POST /api/ota/upload
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/ota · POST /api/ota · POST /api/ota/upload``

以下接口用于更新 Hub 固件。终端设备升级见 :ref:`rest-device-ota`。

* ``GET /api/ota`` 返回 ``state``、``error``、``progress``、``bytes_written``、``source``、
  ``ota_target``、``ota_targets`` 和 ``needs_format``。
* ``POST /api/ota`` 最多读取 255 字节的 JSON 请求体，须包含 ``url`` （应用镜像的 HTTP 或 HTTPS 地址）。
  成功返回 **HTTP 200** 和 ``{"result":"started"}``，任务进行中再次请求返回 **409**。
* ``POST /api/ota/upload`` 上传原始 ``.bin`` 数据，须提供 ``Content-Length``。
  此接口不在 :ref:`mcp-allowlist` 中。

内置 A/B 布局写入非活动槽；外置暂存布局将镜像交给 Vibe Mode。

外置暂存时，除 ``GET /api/ota`` 外还可使用下列 POST 路由：

* ``/api/ota/target`` —— ``{"target":"sdmmc"}`` 或 ``{"target":"usb"}``
  选择一项介质；返回 ``result`` 与 ``target``。
* ``/api/ota/targets`` —— ``{"targets":["sdmmc","usb"]}`` 选择至少一项介质；
  返回 ``result`` 与已启用的 ``targets``。两项均可用时先尝试 SD。
* ``/api/ota/format`` —— 状态返回 ``state: 4`` 和 ``needs_format`` 时，确认擦除
  后将该介质作为 ``target`` 发送。格式化成功返回 ``result: "ok"`` 与 ``target``；
  Hub 会尝试恢复待处理的 URL OTA。轮询 OTA 状态可确认进度；若原先是上传，请重新发送镜像。
* ``/api/ota/abort`` —— 无请求体；取消任务或关闭格式化提示。返回
  ``{"result":"ok"}``；轮询状态确认最终结果。

运维流程见 :doc:`/products_and_field/hub_firmware_upgrade`；工厂分区见 :doc:`/products_and_field/deployment_and_production`。

.. _rest-radios:

协议栈与配网状态
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/radio/provision``

此接口始终注册。响应中的以下字段均为布尔值：

* ``zigbee_available``、``ble_mesh_available``、``matter_available``：固件是否编入对应协议支持。
* ``ble_mesh_running``：BLE Mesh 协议栈是否运行。``matter_ready``：Matter 控制器是否就绪。
* ``zigbee_permit_join``、``ble_mesh_permit_provision``：Zigbee 入网窗口、BLE Mesh 配网窗口是否打开。
* ``ble_mesh_provisioning``：BLE Mesh 配网窗口已打开或正在配网。仅凭此字段不能判断是否已有节点开始配网。
* ``busy``：``zigbee_permit_join`` 和 ``ble_mesh_provisioning`` 中至少一项为 ``true``。
  此字段不反映 Matter 配网状态。

.. container:: mh-api-block mh-api-command

   ``POST /api/zigbee/permit_join`` · ``POST /api/ble_mesh/permit_provision``

两个窗口互斥。请求体中的 ``seconds`` 指定开放秒数，省略请求体或该字段时默认为 60 秒。
提交 ``{"seconds":0}`` 关闭对应窗口。请检查响应中的 ``result``，HTTP 200 不代表操作成功。
时长限制和示例见 :doc:`/device_connectivity/zigbee` 和 :doc:`/device_connectivity/ble_mesh`。

客户端可通过 :ref:`WebSocket <rest-events>` 订阅 ``radio.permit_opened`` 和
``radio.permit_closed`` 事件，收到通知后重新查询状态。

各协议的专用接口仅在编入相应协议栈时注册：

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 前缀
     - 用途
   * - ``/api/zigbee/*``
     - 允许入网、设置安装码、管理设备
   * - ``/api/ble_mesh/*``
     - 允许配网、管理设备
   * - ``/api/matter/*``
     - 查询控制器状态、管理配网窗口、配网、管理设备、重置 Fabric，见 :doc:`/device_connectivity/matter`
   * - ``/api/thread/*``
     - :ref:`查询状态 <rest-thread-status>`、:ref:`启停边界路由器 <rest-thread-start-stop>`、
       :ref:`读写运行数据集 <rest-thread-dataset>`

.. _rest-thread-status:

GET /api/thread/status
~~~~~~~~~~~~~~~~~~~~~~

仅在启用 ``CONFIG_MINIHUB_THREAD_ADAPTER`` 构建固件时提供以下 Thread 接口。
``GET /api/thread/status`` 返回 :doc:`Thread 边界路由器 </device_connectivity/thread>` 的当前状态：

* ``enabled_in_firmware`` 和 ``border_router``：均为 ``true``，表示固件包含边界路由器。
* ``config_enabled``：``adapters.thread.enabled`` 是否开启，不表示启动完成。
* ``ready``：边界路由器是否初始化完成。``dataset_set``：是否有活动的运行数据集。
* ``role``：Thread 节点角色。``disabled`` 表示未启用，``detached`` 表示尚未接入网络。
  接入后可为 ``child``、``router`` 或 ``leader``。``channel`` 为当前信道，不可用时为 ``null``。
* ``rcp_probe_pending``：是否正在等待外接 RCP。仅在编入 UART RCP 启动探测时返回。
* ``last_error``：最近的错误信息，无错误时为 ``null``。

.. _rest-thread-start-stop:

POST /api/thread/start · POST /api/thread/stop
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

两个接口均无需请求体。HTTP 200 时，检查响应中的 ``status``：成功为 ``ok``，
失败为 ESP-IDF 错误名。``start`` 失败时还可能返回 ``message``。

* ``start``：启动边界路由器并保存启用状态。此接口不经过适配器注册表仲裁，请先核对
  :doc:`射频组合 </device_connectivity/radios_and_access_overview>`。等待 RCP 时也可能返回 ``ok``，请再查询 :ref:`rest-thread-status`。
* ``stop``：停止边界路由器和 RCP 探测重试，清除启用状态。协议栈已停止时也返回 ``ok``。

.. _rest-thread-dataset:

GET / POST /api/thread/dataset
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

运行数据集包含网络密钥，请勿公开请求体或响应内容。

* **GET**：读取活动数据集。成功时返回 ``dataset`` （十六进制 TLV 字符串）和
  ``length`` （解码后的字节数）。协议栈未启动时返回 ``status: "ESP_ERR_INVALID_STATE"``，
  没有活动数据集时返回 ``status: "ESP_ERR_NOT_FOUND"``。
* **POST**：提交 JSON 对象，将 ``dataset`` 设为目标网络的十六进制 TLV 字符串。
  若协议栈尚未启动，Hub 会先尝试启动。应用成功后，Hub 将活动数据集写入
  ``adapters.thread.dataset``，返回 ``{"status":"ok"}``。

.. warning::

   POST 请求体为空，或 ``dataset`` 缺失、不是字符串或为空字符串时，Hub 会尝试创建新网络，
   不会沿用原数据集。要查询当前配置，请使用 GET。

POST 请求体接收失败、JSON 解析失败或检测到十六进制格式错误时返回 HTTP 400。
HTTP 200 时仍需检查响应。读取或应用数据集失败时，``status`` 为 ESP-IDF 错误名，
还可能包含 ``message``。例如，通过格式检查但超过 OpenThread 容量的数据集会返回 ``ESP_ERR_INVALID_SIZE``。

.. _rest-dev-web:

PUT /api/dev/web/
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``PUT /api/dev/web/`` *相对路径*

启用 ``CONFIG_MINIHUB_WEB_UI`` 后，可将控制台文件写入 ``/data/web/`` （最大 512 KiB），
例如 ``PUT /api/dev/web/login.html``。操作步骤见 :doc:`/quick_start/web_console`。

.. _rest-dev-catalog:

GET / PUT / DELETE /api/dev/catalog CSV
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET`` / ``PUT`` / ``DELETE /api/dev/catalog/devices.csv``

   ``GET`` / ``PUT`` / ``DELETE /api/dev/catalog/parameters.csv``

需启用 ``CONFIG_MINIHUB_WEB_UI``。``devices.csv`` 定义设备类型及其参数列表，
``parameters.csv`` 定义参数文案和控件。Hub 按参数名关联两表，生成 :ref:`rest-widgets` 返回的目录。

* GET 返回指定的 CSV 源文件。
* PUT 上传源格式 CSV（最大 128 KiB），按主键增量合并后重新加载目录。
  ``devices.csv`` 的主键是 ``device_id``，``parameters.csv`` 的主键是 ``parameter``。
  主键为空的行会被跳过，未上传的已有行保留。
* DELETE 删除指定源文件。若启用 ``CONFIG_MINIHUB_DW_EMBEDDED_CSV``，可回退到固件内置目录，
  不会将内置数据写回源文件。

本机面板：``python3 tools/dev_sync.py --open``。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200 GET** — ``text/csv``
   * **HTTP 200 PUT** — JSON ``result``、``file``、``bytes``、``added``、``updated``、``skipped``、``devices``
   * **HTTP 200 DELETE** — JSON ``result``、``file``、``removed``、``reloaded``、``devices``
   * **HTTP 400** — 文件名不对或源表无效（缺必需列、``primary_param`` 不在参数列表等）
   * **HTTP 404 GET** — 源文件缺失

.. _rest-event-log:

GET /api/events
~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/events``

返回最近最多 16 条 Hub 事件，按从旧到新排列。数组元素含 ``event_type``、
``timestamp_ms`` 和可选的 ``detail``。持续订阅事件请使用 :ref:`rest-events`。

.. _rest-events:

GET /ws/events
~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /ws/events``

通过 WebSocket 长连接订阅 Hub 事件总线。每帧至少含 ``event_type`` 和 ``timestamp_ms``。
发布者提供的 JSON 位于 ``data`` 中，未提供时省略该字段。
插件和 OEM 固件可通过 ``minihub_event_bus_publish()`` 发布自定义事件。

.. only:: not hide_l3

   ELF 模块用 ``event_publish`` 发布。

Host 发布的 ``event_type``：

.. list-table::
   :header-rows: 1
   :widths: 30 34 36

   * - ``event_type``
     - 时机
     - 额外字段
   * - ``point.updated``
     - 点位的 ``value`` 或 ``props`` 发生变化。规则引擎监听此事件。
     - ``point_index``、``old_value``、``new_value``。不含 ``point_id``。
       用 :ref:`rest-points` 返回的数组按索引查找点位。删除点位后，后续索引可能前移。
   * - ``point.registered``
     - 新增点位。重复登记已存在的 ``point_id`` 只原地更新，不发事件。
     - ``data``：``point_id``、``type``、``adapter``
   * - ``point.unregistered``
     - 点位被移除，一个点一帧，重载或 ``minihub_point_unregister_by_adapter``
       的批量清理也是如此。
     - ``data``：``point_id``
   * - ``command.invoked``
     - 在调用适配器处理函数之前发布，不表示命令执行结果。点位或处理函数缺失时不发布。
     - ``data``：``point_id``、``cmd``
   * - ``adapter.loaded``
     - 适配器 ``start()`` 成功。只有实现了 ``handle_command()`` 的适配器才会注册命令处理函数。
     - ``data``：``adapter``
   * - ``radio.permit_opened``
     - Zigbee 或 BLE Mesh 入网 / 配网窗口打开（含 LCD 与 Web 触发）。
     - ``data``：``adapter`` （``zigbee`` / ``ble_mesh``）、``reason`` （如
       ``60s``）
   * - ``radio.permit_closed``
     - Zigbee 或 BLE Mesh 入网 / 配网窗口关闭。
     - ``data``：``adapter`` （``zigbee`` / ``ble_mesh``）、``reason`` （协议栈
       给出时，如 ``manual`` / ``timeout``）
   * - ``hub.reloaded``
     - Hub 软重载成功返回。失败时不发布此事件。
     - ``data.ok`` 为 ``true``。应重新查询点位和适配器状态。
   * - ``store.module.installed``
     - 插件安装、升级或重装完成。
     - ``data``：``id``、``type``、``upgrade``
   * - ``device_widgets.updated``
     - 按设备类型请求图标成功。
     - ``data``：``device``
   * - ``hub.ready``
     - Host 启动完成。
     - 无

.. container:: mh-api-block mh-api-attention

   **注意**

   以下是 WebSocket ``point.updated`` 帧的示例；进程内的 :doc:`JS 回调 </plugins_and_api/api_reference/js_plugin_core_host_api>`
   使用不同的载荷。

   .. code-block:: json

      {"event_type":"point.updated","timestamp_ms":2000,"point_index":0,"old_value":"off","new_value":"on"}

   ``old_value`` 和 ``new_value`` 都是点位摘要。仅属性变化或防抖补发时，两者可能相同。
   防抖窗口和历史记录的关系见 :ref:`zh-point-events`。

ESP-IDF 的配网管理器会发 ``wifi.provisioning``、``wifi.provision_failed``、
``wifi.provisioned`` 。这三个事件仅出现在调用 ``minihub_provision_start()``
的产品上。出厂构建通过开放热点 ``PROV_MiniHub`` 配置 Wi-Fi（见 :doc:`/networking_and_remote_access/networking_and_routing` ）。

.. _rest-store:

商店插件 REST API
-----------------

:ref:`商店源 <rest-store-config>` · :ref:`刷新目录 <rest-store-refresh>` · :ref:`查询目录 <rest-store-catalog>` ·
:ref:`安装 <rest-store-install>` · :ref:`升级与卸载 <rest-store-upgrade>` · :ref:`重装 <rest-store-reinstall>` ·
:ref:`模块 <rest-modules>` · :ref:`模块 RPC <rest-module-rpc>` · :ref:`配置包 <rest-packs>`

安装与重载
~~~~~~~~~~

以下接口由 Hub 提供，沿用 :ref:`rest-login` 的认证方式。目录刷新、目录查询、安装、
升级、重装和卸载接口需启用 ``CONFIG_MINIHUB_STORE``。

1. 如需更换商店源，先调用 :ref:`rest-store-config`。
2. 发送 ``POST /api/store/refresh``，轮询 ``GET /api/store/refresh``。``result`` 为
   ``ok`` 时继续，为 ``aborted`` 或 ``error`` 时停止轮询，检查商店源和错误信息。
3. 从 :ref:`rest-store-catalog` 读取目标插件的 ``type`` 和 ``id``，原样传给
   :ref:`rest-store-install`。Hub 按目录中的 ``url`` 下载插件，不接受直接上传的 ``.mhub`` 文件。
4. 重载成功后，用 :ref:`rest-modules` 检查 JS 模块，或用 :ref:`rest-packs` 检查配置包。

安装、升级、重装和卸载的 ``reload`` 默认为 ``true``。操作成功后 Hub 尝试异步提交
软重载请求，响应不包含重载结果。可提前订阅 :ref:`rest-events`，收到 ``hub.reloaded``
后再查询。批量操作可指定 ``"reload":false``，最后调用一次 :ref:`rest-hub-reload`。

.. _rest-store-config:

GET / POST /api/store/config
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET / POST /api/store/config``

GET 返回 ``custom_url``、``disable_default`` 和 ``default_url`` （固件内置地址）。
POST 将配置写入 NVS，变更配置会取消正在进行的目录刷新。

.. container:: mh-api-block mh-api-parameters

   **参数（POST JSON 请求体，最多读取 319 字节）**

   * ``custom_url`` （字符串）：HTTP 或 HTTPS 商店根 URL，空字符串或省略均会清除自定义源。
   * ``disable_default`` （布尔值）：``true`` 表示禁用内置源，省略时保留当前值。
     未配置自定义源时禁用内置源返回 **HTTP 400**。

仅修改开关时，先用 GET 读取当前的 ``custom_url``，再将它与开关值一并发送：

.. code-block:: json

   {"custom_url":"http://192.0.2.10:8080","disable_default":true}

POST 成功后返回 ``result: "ok"`` 和 GET 的三个配置字段。修改配置后请重新刷新目录。

.. _rest-store-refresh:

POST /api/store/refresh
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/refresh``

Hub 在后台向各商店源请求 :ref:`deploy-catalog`，按插件 ID 合并目录，同 ID 时优先采用
自定义条目。``disable_default`` 为 ``true`` 时只使用自定义源。HTTP 客户端超时设置为
5 秒；多个源中只要有一个成功返回目录，Hub 就会尝试保存合并结果。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"pending"}``，已有刷新任务时不重复排队
   * **HTTP 500** — 后台任务无法启动

GET /api/store/refresh
~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/store/refresh``

查询后台刷新状态，不启动新任务。

.. container:: mh-api-block mh-api-returns

   **返回**

   **HTTP 200** — ``result`` 为 ``idle`` （尚未刷新）、``pending`` （进行中）、
   ``ok`` （已完成）、``aborted`` （商店配置变更）或 ``error`` （失败，另含 ``error`` 字符串）。

.. _rest-store-catalog:

GET /api/store/catalog
~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/store/catalog``

优先读取 Hub 本地目录，无法读取时尝试从商店源获取。需要最新目录时先调用 :ref:`rest-store-refresh`。

.. container:: mh-api-block mh-api-returns

   **返回**

   **HTTP 200** — JSON 数组。除 :ref:`插件目录字段 <deploy-catalog-fields>` 外，
   每项还含 ``installed`` 和 ``upgrade_available``。能读取已安装版本时才含 ``installed_version``。

``type`` 可为 ``module`` 或 ``pack``。本地部署工具将 JS 模块和纯配置包都标为 ``module``，
通过 ``config_only`` 区分。仅纯配置包允许这两种 ``type`` 互换。

.. _rest-store-install:

POST /api/store/install
~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/install``

按目录中的下载地址获取并解包 ``.mhub``。JS 模块先解包到
``/store/modules/ID.staging/``，再重命名为 ``/store/modules/ID/``。
纯配置包只保留清单 ``/data/config/packs/ID.json``，不创建模块目录。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体，最多读取 255 字节）**

   * ``type``、``id`` （必填，字符串）：目录条目中的类型和 ID。
   * ``reload`` （可选，布尔值）：是否请求软重载，默认为 ``true``。
   * ``upgrade`` （可选，布尔值）：``true`` 表示执行 :ref:`升级检查 <rest-store-upgrade>`。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — 缺少 ``type``、``id`` 或请求体无效
   * **HTTP 404** — 找不到匹配的目录条目
   * **HTTP 409** — 已安装且未指定升级，或未通过升级检查
   * **HTTP 500** — 所需能力未启用、存储空间不足、下载、解压或校验失败

.. container:: mh-api-block mh-api-attention

   **注意**

   目录中的 ``size`` 为正数时，下载长度必须与其一致。Hub 不使用 ``sha256`` 校验插件包。
   包大小上限由 ``CONFIG_MINIHUB_HUB_MAX_BYTES`` 指定（默认 1 MiB，可配 64 KiB–4 MiB）。
   ZIP 最多包含 64 个条目，单个条目最大 2 MiB。安装时检查 ``id`` 长度须小于 48 字节。

.. _rest-store-upgrade:

POST /api/store/upgrade · POST /api/store/uninstall
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/upgrade · POST /api/store/uninstall``

两者均要求字符串 ``type`` 和 ``id``，可选布尔值 ``reload`` 默认为 ``true``。
成功返回 **HTTP 200** 和 ``{"result":"ok"}``。请求体无效返回 **400**，操作失败返回 **500**。

* **升级**：等同于安装时指定 ``"upgrade":true``。目录版本较新时允许升级。对于模块，
  可比较的 ``binary_size`` 或 ``adapter_version`` 发生变化时也可能允许替换。
  找不到目录条目返回 **404**，未通过升级检查返回 **409**。
* **卸载**：删除包。包不存在不算错误。

版本号先按点号分隔，依次比较前三段数字；三段均相同时，再按完整字符串的字典序比较。
比较时，已安装版本号最多保留 31 字节。

.. warning::

   卸载模块时会一并删除其 ``adapters.json`` 条目。重新安装不会恢复此前的修改。
   如需保留配置，请使用 :ref:`rest-store-reinstall`。

.. _rest-store-reinstall:

POST /api/store/reinstall
~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/store/reinstall``

按目录重新下载并覆盖已安装的副本，跳过版本比较，保留模块的适配器配置和启用状态。
请求体与 :ref:`rest-store-upgrade` 相同。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok"}``
   * **HTTP 400** — 请求体无效或缺少 ``type``、``id``
   * **HTTP 404** — 找不到目录条目，或模块、配置包未安装
   * **HTTP 500** — 下载、解压或其他安装步骤失败

.. _rest-modules:

GET /api/modules
~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/modules``

返回模块列表及加载状态。纯配置包见 :ref:`rest-packs`。

.. container:: mh-api-block mh-api-returns

   **返回**

   **HTTP 200** — JSON 数组。每项含 ``id``、``name``、``version``、``adapter``、
   ``installed``、``enabled``、``loaded``、``firmware_supported``、``load_blocked`` 和
   ``has_rpc`` 等字段。JS 模块的 ``runtime`` 为 ``"js"``，无法分类时省略 ``runtime``。
   ``loaded`` 不表示 JavaScript 的 ``setup()`` 已成功执行，还需检查点位或 RPC 是否可用。

.. only:: not hide_l3

   ``runtime`` 也可以是 ``native`` （ELF ``.so``）或 ``hybrid`` （同时有原生模块与
   ``main.js``）。混合模块的可选字段 ``entry`` 为 ``js`` 或 ``native``。

POST /api/modules
~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/modules``

指定模块 ``id`` 和一项操作。若同时指定多项，按下列顺序只执行首个符合条件的操作。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体）**

   1. ``"delete":true``：删除模块目录 ``/store/modules/ID/`` 和 ``adapters.json``
      中的对应条目，保留模块私有的 NVS 键。
   2. ``enabled`` （布尔值）：启用或禁用模块。
   3. ``"clear_load_guard":true``：删除 ``.load_guard``。上次加载中断后残留的
      ``loading`` 状态会阻止自动加载，``ok`` 不会。

   可选布尔值 ``reload`` 默认为 ``true``，表示操作成功后请求软重载。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 200** — ``{"result":"ok","id":"…","reloaded":true}``，``reloaded`` 表示是否请求重载
   * **HTTP 400** — 缺少 ``id``、未指定操作或请求体无效
   * **HTTP 500** — 模块操作失败

.. _rest-module-rpc:

POST /api/modules/ID/rpc
~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``POST /api/modules/ID/rpc``

将路径中的 ``ID`` 替换为模块 ID。JS 模块在 ``setup()`` 中用
``host.module.registerRpc`` 注册 RPC 处理函数，见 :doc:`/plugins_and_api/api_reference/js_plugin_core_host_api`。

.. only:: not hide_l3

   ELF 模块可导出 ``minihub_module_rpc`` 处理请求。

.. container:: mh-api-block mh-api-parameters

   **参数（JSON 请求体）**

   ``method`` （必填，字符串）
       非空的 RPC 方法名。``cloud_login_ui`` 由 Host 处理，不会转发给模块。

   ``params`` （可选，对象）
       JSON 参数。

.. container:: mh-api-block mh-api-returns

   **返回**

   * **HTTP 400** — RPC 路径无效、请求体为空、过大或格式错误，缺少非空 ``method``，
     或 ``params`` 不是对象
   * **HTTP 401** — 认证失败
   * **HTTP 500** — 无法分派请求，例如工作线程繁忙
   * **HTTP 200** — 解析 JSON 后再判断是否成功。分派成功时返回模块定义的结果；
     分派失败时，例如返回 ``{"result":"fail","error":"method_not_found"}``。

   分派错误也可能是 ``module_not_ready`` （模块未加载或 RPC 不可用）或 ESP 错误名。
   客户端按 ``error`` 处理，不依赖可选的本地化 ``message``。模块也可定义自己的失败结果。

.. code-block:: bash

   # 按 Host REST 的认证说明设置 HUB 并取得 cookies.txt，再替换模块和方法。
   response=$(curl -fsS -b cookies.txt -H 'Content-Type: application/json' \
     -d '{"method":"status","params":{}}' "$HUB/api/modules/my_module/rpc") &&
     jq -e 'if type == "object" then .result != "fail" else true end' <<< "$response"

.. container:: mh-api-block mh-api-attention

   **注意**

   请求体上限为 16 KiB。启用 JS 插件时，调用通常在 HTTP 任务之外执行；
   无法启动异步处理时可能同步执行。MCP 的 ``hub.api`` 仅允许 :ref:`mcp-rpc-allowlist` 中的方法。

GET /api/modules/ID/preview
~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/modules/ID/preview``

查询参数 ``point_id`` 必填。Hub 调用模块的 ``camera_preview`` 方法，成功时返回
``image/jpeg``，不缓存。缺少点位 ID 返回 **400**，无快照返回 **404**，模块未就绪或
预览失败返回 **500**。

.. _rest-packs:

GET /api/packs · POST /api/packs
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. container:: mh-api-block mh-api-command

   ``GET /api/packs · POST /api/packs``

GET 返回已安装 JSON 配置包列表。POST 接收含字符串 ``id`` 的 JSON 对象，
并指定布尔值 ``enabled`` 或 ``"delete":true``。两者同时存在时优先删除。
可选布尔值 ``reload`` 默认为 true。

* 启用：``{"id":"my_pack","enabled":true}``
* 禁用：``{"id":"my_pack","enabled":false}``
* 删除：``{"id":"my_pack","delete":true}``

操作成功返回 HTTP 200，含 ``result: "ok"``、``id`` 和
``reloaded`` （是否请求重载，不代表已完成）。请求不合法或缺少操作返回 400；
配置包操作失败返回 500。

开发与量产
~~~~~~~~~~

* 开发机打包：:doc:`/plugins_and_api/store_plugins/pack_and_deploy`
* 工厂预装：:ref:`zh-factory-preinstall`

.. only:: not hide_l3

   * 原生模块的兼容性检查：:doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`

.. _rest-deploy-index:

部署索引
--------

以下接口由部署服务器提供，不是 Hub 的 :ref:`rest-store`。部署根目录 ``MINIHUB_PLUGINS_DEPLOY_DIR`` 默认为
``~/workspace/minihub_store``，存放插件、固件、资源、Web 控制台和 LCD UI。
运行 ``python3 tools/store_server.py --deploy ROOT`` 可启动本地服务器，
默认端口为 ``8080``，可用 ``--port`` 修改。

默认商店 ``https://minihub.espressif.com`` 提供同一组接口：
:ref:`deploy-catalog` · :ref:`固件 <deploy-firmware>` · :ref:`deploy-assets`。

插件
~~~~

每个纯配置包或 JS 插件占用一个 ``Stores/Common/ID/`` 目录。原生与混合模块不作为商店包发布。
``python3 tools/pack_store_module.py pack ID`` 在同一目录生成 ``catalog.json`` 与 ``.mhub``。
从别处拷入 ``.mhub`` 后，可用
``python3 tools/sync_store_catalog.py --from-store`` 重建缺失的条目。

.. code-block:: text

   ROOT/Stores/Common/ID/ID.mhub
   ROOT/Stores/Common/ID/catalog.json

下载时使用目录返回的 ``url``，不要根据插件 ID 和版本号拼接路径。本地地址通常为
``/files/Stores/Common/ID/ID.mhub``，公共商店可能返回带版本号的路径，
例如 ``/files/Stores/Common/ID/releases/1.0.0/ID.mhub``。

.. _deploy-catalog-fields:

插件目录字段
~~~~~~~~~~~~~~~~

本地打包工具为每个插件生成一个 ``catalog.json`` 对象，示例见 :ref:`deploy-catalog` 的
``plugins`` 数组。示例中的 ``sha256`` 仅用于说明格式，不是实际文件的校验和。

* ``type`` —— 固定为 ``"module"``。
* ``id`` —— 插件 ID，与目录名和 ``.mhub`` 文件名（去掉扩展名）一致。
* ``name`` —— 显示名；缺省用 ``id``。
* ``version`` —— ``module.json`` 中的版本，默认为 ``1.0.0``。
* ``vendor`` —— ``module.json`` 中的厂商字符串，默认为空。
* ``description`` —— ``module.json`` 中的 ``description``，为空时取 ``comment``。
* ``adapter`` —— 依次取 ``adapter``、``inject.adapter`` 或 ``requires`` 的第一项。
  目录中的这个字段不代表适配器已启用。
* ``requires`` —— 插件依赖的能力列表，可用值为 ``WiFi``、``WiFi_SoftAP``、``Zigbee``、
  ``BLE``、``BLE_mesh``、``Thread_Matter``、``Matter``、``MQTT_Broker`` 和 ``Modbus``。
  ``WiFi`` 对应 STA 上行，``WiFi_SoftAP`` 为预留能力。``BLE`` 和 ``BLE_mesh`` 都对应
  ``ble_mesh`` 适配器。空列表表示无能力依赖。
* ``url`` —— 插件包下载路径。
* ``targets`` —— 支持的芯片列表，如 ``["esp32s31"]``。``any``、``ALL`` 和 ``*`` 均匹配任意芯片。
* ``runtime`` —— ``"pack"`` （纯配置包）或 ``"js"`` （JS 模块）。
* ``config_only`` —— 仅纯配置 JSON 包为 ``true``。
* ``size`` —— ``.mhub`` 的字节数。
* ``sha256`` —— ``.mhub`` 的 SHA-256 摘要，表示为 64 个十六进制字符。
* ``host_api`` —— JS 模块所需的 Host API 版本，取自 ``module.json``，默认为 ``0``。

``ui`` 和 ``capabilities`` 不属于目录字段。安装后可通过 :ref:`rest-modules` 获取模块提供的 ``ui``。

设备查询参数
~~~~~~~~~~~~~~

设备请求 ``/api/catalog``、``/api/firmware``、``/api/assets``、``/api/web``、
``/api/ui`` 或下载 ``/files/…`` 时，可携带以下查询参数：

* ``mac`` —— 小写、冒号分隔的设备 MAC 地址。服务端可按设备追加特定版本的插件。
  省略时仍可查询。
* ``chip`` —— 小写的 ``CONFIG_IDF_TARGET``。服务端据此过滤插件和固件，省略时不按芯片过滤。
* ``board`` —— 产品的 ``CONFIG_MINIHUB_BOARD``，例如 ``ESP32-S31-Function-Coreboard-1``。
  指定时，仅返回 ``boards.txt`` 包含该板型、``*`` 或 ``ALL`` 的固件版本。
  省略时不按板型过滤，也能获取没有 ``boards.txt`` 的版本。
* ``cur_version`` —— 设备当前运行的固件版本。
* ``caps`` —— 仅用于插件目录查询。以逗号分隔当前启用的能力。
  省略此参数时不按能力过滤；``caps=`` 表示未启用任何能力。

.. _deploy-catalog:

GET /api/catalog
~~~~~~~~~~~~~~~~

部署服务器汇总插件目录，按 ``chip`` 和 ``caps`` 筛选。插件的 ``requires`` 必须全部满足。
Hub 会再次按 ``targets`` 筛选，并在安装前检查所需能力。禁用依赖的能力不会卸载插件，
但下次加载时会跳过该插件。

与 Hub 的 :ref:`rest-store-catalog` 不同，此接口返回 JSON 对象：

* ``plugins`` 是匹配的插件数组。无匹配项时为空数组，``status`` 为 ``no_plugin_for_version``。
* ``firmware_upgrade`` 提供固件摘要。``available`` 为 ``true`` 表示找到匹配芯片和板型的
  应用镜像，``version`` 和 ``firmware_url`` 对应可用的最高版本。指定 ``cur_version`` 后，
  ``newer`` 表示是否有更新版本。Hub 检查固件更新使用 :ref:`deploy-firmware`，不依赖此摘要。

向本地服务器查询目录并保存响应，以便用 ``jq`` 提取下载地址：

.. code-block:: bash

   STORE=http://127.0.0.1:8080
   catalog=$(curl -fsS "$STORE/api/catalog?chip=esp32s31&board=ESP32-S31-Function-Coreboard-1&cur_version=0.1.0") &&
     jq . <<< "$catalog"

HTTP 200。匹配的插件与已发布的最高固件版本：

.. code-block:: JSON

   {
     "status": "ok",
     "plugins": [
       {
         "type": "module",
         "id": "foo",
         "name": "Foo",
         "version": "1.0.0",
         "runtime": "js", "host_api": 0, "requires": [],
         "targets": ["esp32s31"],
         "url": "/files/Stores/Common/foo/foo.mhub",
         "size": 1234,
         "sha256": "0000000000000000000000000000000000000000000000000000000000000000"
       }
     ],
     "firmware_upgrade": {
       "available": true,
       "version": "0.1.0",
       "newer": false,
       "firmware_url": "/files/Firmwares/esp32s31/0.1.0/minihub-esp32s31-0.1.0.bin"
     }
   }

本地服务器返回相对于站点根目录的 ``url``。以下命令下载示例中的 ``foo`` 插件：

.. code-block:: bash

   pkg_url=$(jq -er '.plugins[] | select(.id == "foo") | .url' <<< "$catalog") &&
     curl -fsS -o foo.mhub "$STORE$pkg_url"

.. _deploy-firmware:

GET /api/firmware
~~~~~~~~~~~~~~~~~

每个芯片与版本一个目录，目录内无 JSON：

.. code-block:: text

   ROOT/Firmwares/esp32s31/0.1.0/minihub-esp32s31-0.1.0.bin
   ROOT/Firmwares/esp32s31/0.1.0/release_notes.txt
   ROOT/Firmwares/esp32s31/0.1.0/boards.txt
   ROOT/Firmwares/esp32s31/0.1.0/bootloader.bin
   ROOT/Firmwares/esp32s31/0.1.0/partition-table.bin
   ROOT/Firmwares/esp32s31/0.1.0/merged.bin
   ROOT/Firmwares/esp32s31/0.1.0/minihub.elf
   ROOT/Firmwares/esp32s31/0.1.0/flash_command.txt

``python3 tools/publish_firmware.py --board …`` 发布应用镜像、说明和 ``boards.txt``
（每行一个板型）。``python3 tools/gen_flash_binaries.py`` 将其余烧录文件放入同一目录。
芯片目录名为小写。

``flash_command.txt`` 在 ``write_flash`` 之前带 ``--port <PORT>``，烧录选项
（``--flash-mode`` / ``--flash-freq`` / ``--flash-size``）放在 ``write_flash`` 之后：esptool v5 把
``--port`` 当全局选项（写在 ``write_flash`` 之后会报 ``No such option``），且不接受写在子命令前的
烧录选项；不指定 ``--port`` 时 esptool 会扫描所有串口。生成该目录时传入板子串口
（``gen_flash_binaries.py --port /dev/cu.usbmodem1101``，或 ``tools/deploy.sh --flash-port /dev/cu.usbmodem1101``），
否则运行前先把 ``<PORT>`` 换成实际串口。

``GET /api/firmware`` 返回 JSON 数组，逐项列出请求的 ``chip`` （及 ``board``）
可运行的应用镜像（设备会再按 ``targets`` / ``boards`` 过滤一次）：

.. code-block:: bash

   curl -fsS "http://127.0.0.1:8080/api/firmware?chip=esp32s31&board=ESP32-S31-Function-Coreboard-1&cur_version=0.1.0"

.. code-block:: JSON

   [
     {
       "id": "esp32s31-0.1.0",
       "name": "minihub-esp32s31-0.1.0",
       "version": "0.1.0",
       "chip": "esp32s31",
       "targets": ["esp32s31"],
       "boards": ["ESP32-S31-Function-Coreboard-1"],
       "sha256": "0000000000000000000000000000000000000000000000000000000000000000",
       "size": 1234,
       "release_note": "first cut",
       "url": "/files/Firmwares/esp32s31/0.1.0/minihub-esp32s31-0.1.0.bin"
     }
   ]

* ``version`` —— 版本目录名。
* ``chip`` 与 ``targets`` —— 芯片目录名。
* ``boards`` —— 适用板型列表，仅当版本目录含 ``boards.txt`` 时返回。
* ``sha256`` —— ``.bin`` 的 SHA-256 摘要，表示为 64 个十六进制字符。
* ``size`` —— 字节数。
* ``release_note`` —— 同目录 ``release_notes.txt`` 的正文。
* ``url`` —— 应用镜像的下载路径。同一版本目录里有多份应用 ``.bin`` 时，``id`` 还会包含文件名。

常规更新时，Hub 按 ``targets`` 和 ``boards`` 选择适用的最高版本。比较时忽略版本号
开头的 ``v``。运行版本取自 ``CONFIG_MINIHUB_VERSION``，未设置时使用应用描述中的版本。

``minihub_update_check()`` 只检查更新，不下载镜像。较新版本会触发更新提示；
若有与运行版本匹配的下载记录，镜像大小或摘要变化也可能触发提示。
``minihub_update_apply()`` 在需要更新时调用 ``minihub_ota_start_url()`` 启动 OTA 任务，
可通过 :ref:`GET /api/ota <rest-ota>` 查询进度。
固件索引的 ``sha256`` 用于比较元数据，下载时不按此字段校验镜像。详见 :doc:`/products_and_field/hub_firmware_upgrade`。

.. _deploy-assets:

资源、Web 和 LCD UI
~~~~~~~~~~~~~~~~~~~

``store_server.py`` 收到 ``GET /api/assets``、``GET /api/web`` 或 ``GET /api/ui``
时，分别扫描 ``Assets/``、``Webs/版本号/`` 或 ``LCD_UI`` 下各风格与 ``_shared`` 的版本目录，动态生成
``minihub.deploy.index/1`` 清单，无需静态 ``index.json``。

``python3 tools/gen_deploy_index.py --deploy ROOT`` 根据 ``model/*.csv`` 和图标文件生成两份查找表：

* ``Assets/device_widgets.json`` —— 按 ``device_id`` 索引，包含设备 ``icon`` 和每个参数的 ``meta``。
* ``Assets/parameters.json`` —— 按参数名索引的全局参数注册表（``meta``）。

``--only assets`` 仅重建查找表。``--sync-source`` 先把组件中的 ``model/`` 与 ``images/``
复制到部署目录。``parameters.csv`` 的 ``css`` 列存放类名，不生成单独的参数样式表。
控制台通过 :ref:`rest-widgets` 获取样式数据，另行加载 ``/web/css/device_widgets.css``。

.. code-block:: text

   ROOT/Assets/device_widgets.json
   ROOT/Assets/parameters.json
   ROOT/Assets/model/*.csv
   ROOT/Assets/images/devices/*.svg
   ROOT/Webs/<version>/...   （清单由 GET /api/web 提供）
   ROOT/LCD_UI/_shared/<version>/...
   ROOT/LCD_UI/<ui style>/<version>/...              （基准设计面板）
   ROOT/LCD_UI/<ui style>/<version>/<W>x<H>/...      （其它面板变体；清单由 GET /api/ui 提供）

``GET /api/ui`` 通过可选查询参数 ``style=<id>`` 与 ``panel=<W>x<H>`` 选择 LCD 界面树。Hub 会发送
自身当前激活的 UI 风格（取自 ``/data/ui/active.json``）与显示面板尺寸（例如
``?style=halo&panel=1024x600``）；``style`` 把清单限定到该风格，某风格若没有对应的
``<W>x<H>/`` 目录，则回退到基准树，``_shared`` 文件始终包含在内。未携带 ``panel`` 的请求只返回
``<version>/`` 下的基准树，以兼容旧固件。``<W>x<H>/`` 下的文件映射到设备端同一
``/data/ui/styles/<style>/`` 路径。

.. code-block:: bash

   STORE=http://127.0.0.1:8080
   curl -fsS "$STORE/api/assets"
   curl -fsS "$STORE/api/assets/device/light"
   curl -fsS "$STORE/api/web"
   curl -fsS "$STORE/api/ui?style=halo&panel=1024x600"

设备类型资源按需拉取：

* ``GET /api/assets/device/TYPE`` —— 查询设备类型元数据，不下载文件。若类型未收录但有
  ``Assets/images/devices/TYPE.svg``，返回 ``icon`` 和空的 ``parameters`` 对象；
  否则缺少条目时返回 404。
* ``GET /api/assets/parameter/NAME`` —— 按参数名查询通用参数条目。
* ``GET /files/...`` —— 下载部署根目录下的文件，拒绝包含 ``..`` 或越界的路径。

Hub 每小时检查设备图标。若缺少 ``/data/images/devices/TYPE.svg``，Hub 直接从
``/files/Assets/images/devices/TYPE.svg`` 下载，不先查询元数据。插件自定义类型也使用此路径。
已有图标不会被覆盖。Hub 不下载参数图标。

批量更新时，Hub 在替换文件前校验清单提供的 ``sha256``。模型文件写入 ``/data/config/model``，
其中 ``devices.csv`` 和 ``parameters.csv`` 会触发源表合并和目录重载。Web 文件写入
``/data/web``，LCD UI 文件写入 ``/data/ui``。更新 LCD UI 后需重启设备。
内部剩余空间不足时，LCD UI 可先下载到外部 LittleFS，重启后再覆盖 ``/data/ui``。
``GET /api/update/notes`` 的 ``ui_update_error`` 在上次界面升级失败时给出原因，成功后为空字符串。

.. _rest-agent-api:

Agent 接口
~~~~~~~~~~

启用 ``CONFIG_MINIHUB_AGENT`` 后可用（依赖 ``CONFIG_MINIHUB_MCP_SERVER``）。
所有接口均需会话认证。Agent 基于 esp-claw 轻量核心与进程内 MiniHub MCP 工具运行；
``api_key``、``bot_token``、``app_secret`` 等密钥不会以明文返回。

* ``GET /api/v1/agent/status`` —— 返回 ``phase``（``idle`` / ``thinking`` / ``calling_tool`` /
  ``error``）、``llm_configured``、``active_request_id``、``last_tool``、``last_reply_preview``。
* ``GET /api/v1/agent/config`` —— 读取 ``/data/config/agent.json``；密钥字段脱敏为
  ``***`` 并附带 ``configured`` 布尔值。
* ``PUT /api/v1/agent/config`` —— 合并请求体并原子写入 ``agent.json``，随即热更新
  LLM、IM 与工具可见性。空字符串或掩码占位符表示保留已存储的密钥。
* ``POST /api/v1/agent/chat`` —— 请求体 ``{"session_id":"web_default","message":"..."}``，
  立即返回 **202 Accepted** 与 ``{"request_id": N, "status": "queued"}``；
  Agent 异步执行，避免阻塞 httpd 工作线程。
* ``GET /api/v1/agent/runs`` 与 ``GET /api/v1/agent/runs/<id>`` —— 最近 16 条运行记录
  （``request_id``、``session_id``、``status``、``phase``、``tool_calls``、``user_text``、``reply``、``error``、``ts_ms``）。
* ``GET /api/v1/agent/skills`` —— 已注册 Skills 列表（``id``、``summary``、``cap_groups``、``manage_mode``）。
* ``POST /api/v1/agent/skills`` —— 请求体 ``{"id":"...","content":"---...\\n---..."}``；
  校验 id 后写入 ``/data/agent/skills/<id>/SKILL.md`` 并发布。
* ``DELETE /api/v1/agent/skills/<id>`` —— 删除运行时 Skill。

``lcd_shortcuts`` 最多 4 条。每条含 ``id``、``label`` 和 ``prompt``；``id`` 或
``prompt`` 为空的条目会被丢弃。带屏产品在启用 ``CONFIG_MINIHUB_AGENT`` 后，
系统页 Agent 卡片用前两条的 ``label`` 作为按钮文字，点击后提交对应
``prompt``。卡片显示最近一次完整回复，回复区域可上下滑动查看全文。
``GET /api/v1/agent/status`` 的 ``last_reply_preview`` 仍只返回前 159 字节。
文件缺失或 JSON 无效时，默认两条为 ``晚安检查`` 和 ``全屋概览``。
Web 控制台的 **Agent** 页可编辑该列表。

规则动作的 ``type`` 可为 ``agent`` 或 ``notify``，字段与执行限制见
:doc:`/local_automation/rules_engine`。

启用 ``CONFIG_MINIHUB_AGENT_IM`` 后，Web 控制台 **Agent** 页可绑定 Telegram、飞书、
QQ 和微信。凭证保存在 ``/data/config/agent.json``。设备取得 IP 后按已保存配置重新
连接，重启后不必重新填写密钥或再次扫码。

用户在某个已启用渠道发来消息时，Agent 回复回到该会话，不会转发到其他已绑定渠道。
LCD 快捷指令、Web 对话和未指定 IM 目标的规则运行，在微信已有最近一次入站会话时，
也会把成功回复发到该微信会话。
微信 ClawBot 须等用户先发一条消息，固件才能拿到回复所需的会话令牌。令牌过期后，
须用户再发一条。QQ 单聊和群内 @ 同样须等用户先发一条消息，固件才能拿到该会话。

``notify`` 发给已启用、且填写了 ``default_chat_id`` 的 Telegram 与飞书。QQ 和微信
发给各自最近一次入站会话，尚未收到过入站时，该渠道跳过。多个渠道都可发送时，各发一条相同通知。
QQ 重启后向该会话发送主动消息。用户若关闭了「允许主动发送」，这次通知会失败。

.. _rest-http-errors:

HTTP 错误
---------

以下状态和正文适用于 Hub 的 HTTP 接口。部署服务器的 ``status`` 字段见 :ref:`deploy-catalog`，
设备端 MCP 工具错误见 :ref:`mcp-tool-errors`。

HTTP 状态
~~~~~~~~~

Hub 通过 ``httpd_resp_send_err()`` 返回的错误使用 ``text/plain`` 正文。
模块 RPC、Hub 重载等操作也可能在 HTTP 200 的 JSON 正文中返回 ``result: "fail"``；
客户端须同时检查 HTTP 状态和结果。

.. minihub-errors:: http

* 受保护接口认证失败返回 **401** 与 ``unauthorized``，并清除 ``mh_sess`` Cookie。
  登录凭据错误或改密码时旧密码错误（``wrong old password``）也返回 **401**，
  但不会清除 Cookie。
* **500** 的正文可能为 ``oom`` 或 ``no mem`` （内存分配失败），也可能是被调用方返回的
  ESP-IDF 错误名。``ESP_ERR_TIMEOUT`` 表示 Hub 内部操作超时。
* **409** 表示与当前状态冲突，例如 OTA 正在运行、初始密码已设置或商店安装、升级冲突。

HTTP 服务器可在调用 MiniHub 处理函数之前直接返回错误：URI 未注册为 **404**，
方法不受支持为 **405**，URI 超出缓冲区为 **414**，建立连接后未收到请求为 **408**，
HTTP 版本不是 1.0 或 1.1 为 **505**，无法确定请求体长度为 **501**。服务器不接受
``Transfer-Encoding``，例如 ``curl -T -`` 发送的流式请求可能在读取请求体之前被拒绝。
发送请求体时应提供已知长度。

错误正文
~~~~~~~~

按响应正文查找返回该错误的端点。

.. minihub-errors:: messages

* ``empty body`` 表示处理函数读到 0 字节。``invalid json`` 表示请求体不是合法 JSON，
  或因超过缓冲区而被截断。使用定长缓冲区的端点（如仅接收 255 字节的
  ``/api/store/install``）会截断超长请求体，解析随后可能失败。使用 ``read_http_body()``
  的端点会拒收超长请求体，返回 ``invalid body`` 或 ``body too large``。
* ``missing`` 后的字段名表示请求缺少该字段。必填字段见 :ref:`rest-host` 或 :ref:`rest-store` 中的接口说明。
* 最后一列为函数名时，错误来自工作线程或共享辅助函数，可能对应多个端点。
* ``esp_err_to_name()`` 在运行时生成的 ``ESP_*`` 正文不逐项列出，可按 HTTP 状态码查询。
