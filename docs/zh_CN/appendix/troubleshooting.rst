故障排查
========

:link_to_translation:`en:[English]`

先确认 Hub 的网络地址和 Web 服务，再排查具体功能。以下示例中的 ``HUB`` 表示设备的 IPv4 地址。

若串口缺少下文的启动日志，请检查固件的日志级别。使用 ``--release`` 构建时，
默认和最高日志级别均为 Warning。要查看 Info 日志，需调整构建配置并重新编译、烧录。

.. _zh-trouble-web:

无法打开 Web 控制台
-------------------

.. list-table::
   :header-rows: 1
   :widths: 16 40 44

   * - 检查
     - 方法
     - 处理
   * - 接口地址
     - 在串口日志中查找 ``eth ip=``、``wifi ip=`` 或 ``wifi_ap ip=``。
     - 用客户端可达的接口地址访问 ``http://HUB/``。DHCP 分配的地址在重启后可能变化。
   * - HTTP 服务
     - 打开 ``http://HUB/api/auth/status``，检查是否返回含 ``login_auth`` 的 JSON。
     - 若连接超时，检查网线、Wi-Fi 连接、客户端路由和接入点隔离设置。
   * - 首页
     - 若 API 可用但 ``GET /`` 返回 404，检查响应正文。
     - ``Web UI disabled`` 表示固件未启用 ``CONFIG_MINIHUB_WEB_UI``。更换网页文件无法启用该功能。
   * - 网页文件
     - 用 ``curl --compressed -i http://HUB/web/index.html`` 检查首页文件；启用登录时另查 ``/login``。
     - 404 表示找不到对应文件。若状态码为 406、正文为 ``gzip required``，请使用支持 gzip 的客户端。
   * - 登录状态
     - 在同一浏览器中查看 ``GET /api/auth/status`` 的 ``logged_in``。单独运行 curl 不会携带浏览器的 Cookie。
     - 启用登录后，若会话已过期或被另一次登录替换，请重新登录。见 :doc:`/products_and_field/security_model`。

若网页文件缺失且仍能登录，可按 :doc:`/quick_start/web_console` 上传缺失的文件。
只有在可以覆盖整个 ``/data`` 时才使用 ``storage-flash``。

Wi-Fi 未连接或未获取地址
------------------------

* **只有配网热点**：``wifi_ap ip=`` 是热点地址，不是 Hub 在目标网络中的地址。
  按 :ref:`zh-web-first-login` 配置 Wi-Fi，再检查 ``wifi ip=``。
* **STA 未尝试连接**：检查 Wi-Fi 适配器是否启用。保存空 SSID 会断开并停用 STA，
  不等同于首次配网。可通过以太网访问控制台，重新填写 SSID 并保存。
* **反复断开**：查找 ``Wi-Fi STA disconnected reason=``，根据断开原因核对 SSID、
  密码和信号强度。
* **已关联但没有 IPv4 地址**：检查 DHCP 服务和地址池。使用静态地址时，核对 IP 地址、
  子网掩码和网关。配置方法见 :doc:`/networking_and_remote_access/networking_and_routing`。

射频适配器已启用但未启动
------------------------

1. 在 Web 控制台的 **配置** → **适配器配置** 中检查固件支持情况。
   若标有 **固件不支持**，须将协议栈编入固件并重新烧录（见 :doc:`/products_and_field/kconfig_options`）。
2. 确认已保存开关并完成重载。检查设备当前的 ``adapters.json``，不要只核对
   产品的初始配置。``enabled: true`` 表示请求启用，不代表射频已就绪。
3. 在串口日志中搜索 ``radio mutex``。按 :doc:`/device_connectivity/radios_and_access_overview` 关闭冲突的适配器。
   若 Zigbee 与 Thread 均使用外接 RCP，检查两者是否都使用了默认的 UART1。
   同时运行需要两颗 RCP、不同的 UART 端口和互不冲突的引脚。
4. 使用外接 RCP 时，检查供电、共地、TX/RX 交叉接线和两端波特率。
   对于 Thread，查看 ``GET /api/thread/status`` 的 ``ready``、``last_error`` 和
   ``rcp_probe_pending`` （如有）。探测和重试设置见 :doc:`/device_connectivity/thread` 和 :doc:`/device_connectivity/zigbee`。

.. _zh-trouble-store:

商店刷新或安装失败
------------------

1. 在 **MiniHub 商店** 中核对服务器根地址，保存后点击 **刷新目录**。自建商店请填写 Hub 可达的
   局域网地址和端口，不要填 ``localhost``、``0.0.0.0`` 或附加 ``/api/catalog``。
2. 使用 REST 时，``POST /api/store/refresh`` 返回 ``pending`` 表示刷新正在进行。
   轮询 ``GET /api/store/refresh``，不要重复提交。若 ``result`` 为 ``error``，
   查看 ``error`` 字段；若为 ``aborted``，核对商店配置后重新刷新。
3. 刷新成功但找不到目标插件时，检查 ``targets`` 是否匹配芯片、``requires`` 所需能力是否启用。

通过 :ref:`rest-store-install` 安装时，按 HTTP 状态码处理：

* **400**：检查请求体是否为有效 JSON，``type`` 和 ``id`` 是否都是字符串。
* **404**：核对商店地址，刷新目录后使用 ``GET /api/store/catalog`` 返回的 ``type`` 和 ``id``。
* **409**：确认是否已安装或未通过升级检查。更新到新版本时选择升级；
  覆盖当前版本时选择 **重新安装**。
* **500**：检查响应正文和串口日志，核对所需能力、存储空间以及下载和解包结果。

.. _zh-trouble-plugin:

插件安装后未生效
----------------

先在 **MiniHub 商店** → **已安装** 中确认插件已启用。安装成功后，Host 默认异步请求重载。
等重载完成，再按插件类型检查：

* :doc:`JSON 配置包 </plugins_and_api/store_plugins/json_plugins_configuration_packs>`：用 ``GET /api/packs`` 确认配置包是否存在。
  检查 ``inject.adapter`` 指定的适配器是否已启用并处理了配置。
* :doc:`JavaScript 模块 </plugins_and_api/store_plugins/js_javascript_plugins>`：用 ``GET /api/modules`` 检查 ``enabled`` 和
  ``firmware_supported``。确认固件已启用 ``CONFIG_MINIHUB_DYNAMIC_MODULES`` 和
  ``CONFIG_MINIHUB_JS_PLUGINS``。``loaded`` 为 ``true`` 不代表 ``setup(host)`` 已成功执行。

按插件 ID 查找启动或重载时的串口日志：

* ``required capability is off``：检查 ``requires`` 所需的能力是否已编入固件并启用。
* ``missing main.js``：检查插件包中是否包含入口脚本。
* ``no setup(host) function``：检查入口脚本是否定义了 ``setup`` 函数。
  若出现 ``JS exception``，按异常信息定位脚本错误。
* ``invalid module manifest``：检查 ``module.json`` 的格式。
* ``module table full`` 或 ``duplicate module id``：分别检查模块容量和 ID 是否重复。

.. _zh-trouble-cards:

设备卡片缺失或控件不可用
------------------------

先确认适配器或插件已启动，再用 ``GET /api/points`` 查找目标 ``point_id``。

* **没有点位**：检查适配器是否已注册设备。对于 JavaScript 模块，检查是否调用了
  ``host.point.register()``。点位 ID 以注册时的值为准，不能仅凭适配器名推断。
* **有点位但没有卡片**：``props.visible`` 为 ``false`` 时，**概览** 隐藏整张卡片。
  卡片显示离线时，检查 ``online`` 和设备连接。
* **缺少参数**：检查 ``props.params`` 中是否有该参数，以及参数的 ``visible`` 是否为
  ``false``。类型目录未收录的实例参数仍可按参数名显示。
* **无法操作**：``access`` 为 ``R`` 表示只读。可写控件置灰时，检查 ``requires``
  指定的条件是否满足。见 :doc:`/how_the_hub_works/device_types_and_widgets`。

规则不触发或动作未执行
----------------------

1. 在控制台检查规则是否启用，核对 ``when`` 中的点位 ID、参数名或时间。也可用
   ``GET /api/rules`` 核对规则配置。
2. **点位触发**：首次取得的值用于建立基准。之后，只有被监测的值发生变化且新值满足条件，
   才会触发。例如，条件为大于 20 时，从 21 变为 22 也满足条件，重复上报 22 则不会触发。
   快速变化可能被合并，检查 ``CONFIG_MINIHUB_POINT_DEBOUNCE_MS`` （默认 1000 毫秒）。
3. **定时触发**：``time`` 和 ``once`` 按 UTC 匹配到分钟。系统时钟的 UTC 年份早于
   2020 时跳过检查；时钟有效时不要求 NTP 已同步。核对实际时间和时区，见 :doc:`/local_automation/system_time`。
4. **检查附加条件**：``if`` 只在 ``when`` 命中时判断。之后即使 ``if`` 成立，也不会单独触发动作。
5. **已触发但动作未执行**：检查命令失败日志。动作队列最多容纳 16 个待执行任务，
   队列满时新任务会丢失。重新加载规则也会取消旧规则的待执行动作。见 :doc:`/local_automation/rules_engine`。

升级失败，或 Hub 又回到旧版本
-----------------------------

* 如果 Hub 仍可访问，打开 **系统**，查看 OTA 错误和运行版本。内置 A/B 在切槽前失败时
  仍运行旧镜像；启用回滚时，若新镜像在启动确认前失败，则可能回到上一槽。
* 外部暂存通常需要重启两次。若停在 Vibe Mode，查看串口日志，区分复制失败、介质缺失与
  ``ota_0`` 无效。按 :doc:`/products_and_field/hub_firmware_upgrade` 恢复介质，或按 :doc:`/products_and_field/deployment_and_production` 完整烧录。
* 如果只有网页版本未变，请 :ref:`zh-web-update`。

REST 返回 401 或 MCP 返回 HUB_NOT_READY
----------------------------------------

* **REST 401**：浏览器登录不会自动认证 curl 请求。按 :ref:`rest-login` 获取并发送
  ``mh_sess`` Cookie，或提供有效的 Bearer 令牌。检查会话是否已过期或被替换，
  以及编译时配置的令牌是否与请求一致。见 :doc:`/products_and_field/security_model` 和 :ref:`rest-http-errors`。
* **MCP HUB_NOT_READY**：等待启动或重载完成，不要重复提交 ``hub.reload``。
  ``{"ok":true}`` 只表示请求已提交，且每 5 秒最多提交一次。可在重载前订阅
  ``/ws/events``，成功后会收到 ``hub.reloaded`` 事件。若迟迟未收到，请检查串口日志
  和 Hub 状态。见 :ref:`mcp-tool-errors`。

.. _zh-trouble-report:

求助时请附上
------------

不要附上完整的 ``GET /api/system`` 响应：其中的网络数据可能包含
已保存的 Wi-Fi 密码。分享日志、配置和截图前，请去除密码、令牌、会话 Cookie 和其他私密数据。

1. ``GET /api/system`` 中的 ``version``、``commit``、``idf_version``、``chip``、
   ``chip_revision``、``flash_size`` 和 ``ram``。
2. 从启动到故障的相关串口日志，先脱敏。
3. 相关规则、适配器配置或插件清单的脱敏片段。
4. 按顺序列出复现步骤、预期结果、实际现象，以及重启后是否仍能复现。
