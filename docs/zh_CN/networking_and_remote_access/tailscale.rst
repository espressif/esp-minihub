Tailscale
=========

:link_to_translation:`en:[English]`

MiniHub 使用 `MicroLink <https://components.espressif.com/components/camm2325/microlink>`_
作为叶子节点加入 Tailscale 私有网络（tailnet）。授权设备可通过 Hub 的 ``100.x`` 地址
和原监听端口访问已启用的 Web、REST 和 MCP 服务。加入网络不会自动开放对局域网其他设备的访问。

构建
----

Tailscale 默认不编入固件。启用 ``CONFIG_MINIHUB_TAILSCALE`` 后重新构建并烧录。
``CONFIG_MINIHUB_TAILSCALE_HOSTNAME`` 提供备用主机名，运行时保存的主机名优先。
首次连接若需固定名称，请在登录前通过 Web 控制台保存主机名。

启用与登录
----------

按 :doc:`/networking_and_remote_access/networking_and_routing` 为 Hub 配置以太网或 Wi-Fi 上行。Hub 需要 IPv4 地址，并能访问
Tailscale 控制服务。仅有配网热点的本地地址不足以建立隧道。

交互登录是日常配置的首选方式：

1. 在手机或管理电脑上安装官方 Tailscale 客户端，并登录目标 tailnet。
2. 在 Hub Web 控制台的 **配置** → **Tailscale** 中设置主机名，勾选 **启用 Tailscale**，再选择 **应用**。
3. 选择 **交互登录**。Hub 会清除旧的 MicroLink 节点会话并请求新的授权。若未提前勾选，交互登录也会自动启用服务。
4. 页面出现登录链接和二维码后，用已经登录 Tailscale 的设备完成授权。链接可能在
   请求后数秒才出现。
5. 状态变为 ``connected`` 且获得隧道地址后，使用页面显示的 ``http://100.x.y.z/``
   或远程控制台二维码访问 Hub。

.. only:: html

   .. raw:: html

      <div style="container-type:inline-size">
        <style>@container (max-width:735px) { iframe.tailscale-demo { height:1000px } }</style>
        <iframe class="tailscale-demo" src="../_static/tailscale/index.html?lang=zh_CN" title="通过 Tailscale 访问 MiniHub（交互演示）" loading="lazy"
                height="620" style="display:block;width:100%;border:0"></iframe>
        <p style="text-align:center"><a href="../_static/tailscale/index.html?lang=zh_CN" target="_blank" rel="noopener">在新窗口打开演示</a></p>
      </div>

交互登录会忽略已保存的注册密钥（auth key），但不会删除它。
若不再使用该密钥，先勾选 **清除已保存的 auth key** 并选择 **应用**，再执行交互登录。

Auth key 适合自动部署或无人工扫码的设备。在 **可选 auth key** 中输入密钥、勾选
**启用 Tailscale**，再选择 **应用**。输入框不会回显已保存值，状态行只显示
"已保存 auth key"。应用后隧道会按新配置启动或重启。

标签（tag）和密钥到期策略由 Tailscale 控制服务管理，Hub 不会自动重新授权。

状态
----

Web 控制台和 ``GET /api/tailscale/status`` 使用以下状态：

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - ``state``
     - 含义
   * - ``disabled``
     - 运行时配置未启用，隧道未启动。
   * - ``waiting_net``
     - 已启用，但 Hub 尚未取得 IPv4 地址。
   * - ``starting``
     - 正在连接、注册或重连控制面。
   * - ``needs_login``
     - 需要完成交互授权；响应通常包含 ``login_url``。
   * - ``connected``
     - 隧道已建立；响应包含 ``ipv4`` 时可通过该地址访问 Hub。
   * - ``reauth_required``
     - 节点认证已失效，需要重新执行交互登录或配置有效 auth key。
   * - ``error``
     - MicroLink 初始化或运行失败；查看响应中的 ``error`` 和设备日志。

状态响应始终包含 ``enabled``、``auth_key_set``、``state`` 和 ``hostname``；
``ipv4``、``login_url``、``error`` 仅在有值时返回。``auth_key_set`` 只表示 NVS
中存在密钥，不表示控制面已经接受该密钥。

保存与退出
----------

运行时配置保存在 NVS 命名空间 ``minihub_ts``：

* ``enabled`` 控制取得 IPv4 后是否自动启动。
* ``hostname`` 是控制面中的节点名称。
* ``auth_key`` 是可选注册密钥，状态接口和 Web 页面都不返回明文。

关闭 **启用 Tailscale** 并选择 **应用** 会停止隧道，但保留主机名和 auth key。
选择 **登出** 会清除 MicroLink 节点会话、停止隧道并将 ``enabled`` 设为 false。
默认仍保留 auth key；同时勾选 **清除已保存的 auth key** 才会删除它。

REST 接口
---------

以下路由只在编入 Tailscale 时注册，并使用 Host API 认证：

.. list-table::
   :header-rows: 1
   :widths: 30 30 40

   * - 接口
     - 请求
     - 结果
   * - ``GET /api/tailscale/status``
     - 无请求体
     - 返回上述状态字段。
   * - ``POST /api/tailscale/config``
     - 必填布尔字段 ``enabled``；可选 ``hostname``、``auth_key`` 或
       ``clear_auth_key: true``
     - 保存 NVS，并按新配置启动、重启或停止隧道。
   * - ``POST /api/tailscale/login``
     - 请求体未被使用
     - 启用服务、清除旧节点会话并开始交互登录；响应包含当前状态。
   * - ``POST /api/tailscale/logout``
     - 可选 ``clear_auth_key: true``
     - 清除节点会话并禁用服务；按请求决定是否删除 auth key。

* ``config`` 的请求体上限为 512 字节。``enabled`` 缺失或不是布尔值、JSON 无效或请求体过大时
  返回 HTTP 400。省略 ``auth_key`` 或传入空字符串会保留原密钥。``clear_auth_key: true``
  优先于同一请求中的新密钥。
* ``logout`` 仅解析不超过 256 字节的请求体。正文无效或超出上限时仍执行登出，但保留密钥。
  如需确认已删除，检查状态接口的 ``auth_key_set`` 是否为 ``false``。
* ``GET /api/`` 中的 ``tailscale_enabled`` 只表示固件包含此功能。配置或登录请求返回
  ``result: "ok"`` 不表示隧道已连接，请检查状态接口的 ``state`` 和 ``ipv4``。

安全边界
--------

Tailscale 只保护隧道传输，不改变 Hub 在设备本地提供控制台的方式（默认 HTTP，仅预置证书时使用 HTTPS）。继续启用 Host 登录，使用 tailnet ACL 限制访问者，并避免把 ``100.x`` 地址上的
管理服务开放给不需要控制 Hub 的账号或 tag。详情见 :doc:`/products_and_field/security_model`。

Auth key 以明文形式保存在设备 NVS 中，不会通过状态接口返回。为自动部署生成权限受限的
密钥，并按控制面策略设置有效期和 tag。不要把密钥写入公开的产品 defaults、文档或日志。

许可与命名
----------

MicroLink 使用 MIT 许可证，并包含 WireGuard 等相关声明。发行含该组件的固件或源码时，
保留其版权和 LICENSE 文本。MicroLink 是独立协议实现，**与 Tailscale Inc. 无隶属、
未获背书**；Tailscale 和 WireGuard 均为各自权利人的商标。产品使用 Tailscale 名称或
Logo 前，应向 Tailscale 确认授权；使用托管控制面还须遵守其账号与服务条款。
