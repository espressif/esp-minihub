Tailscale（MicroLink 版）
==========================

:link_to_translation:`en:[English]`

``CONFIG_MINIHUB_TAILSCALE``（默认 **关**）编入 ``components/minihub_tailscale``
（基于
`MicroLink <https://components.espressif.com/components/camm2325/microlink>`_）。
打开后 Hub 以叶子节点加入 tailnet，获得 ``100.x`` 地址；现有 Web / REST / MCP
监听不变。以太网 / Wi-Fi 上行仍见 :doc:`networking`。

许可与命名
----------

MicroLink 为 MIT（并含 WireGuard 等相关声明）。发行含该组件的固件或源码时，请
保留其版权与 LICENSE 文本。MicroLink 自带许可写明：这是独立协议实现，**与
Tailscale Inc. 无隶属、未获背书**；Tailscale、WireGuard 均为各自权利人的商标。
当产品需要表述 Tailscale 产品、使用 Logo 时，请联系 Tailscale 官方确认授权。
若连接托管的 Tailscale 控制面，还须遵守该服务的账号与条款。

打开与使用
----------

* **手机安装 Tailscale App：** 在 App Store / Google Play 安装官方 Tailscale，
  并登录要加入的 tailnet。
* **交互登录（推荐）：** 配置页 → Tailscale → 交互登录，或
  ``POST /api/tailscale/login``。页面会显示 ``login_url`` 和二维码，手机扫码或
  打开后等待 ``state: connected``。
* **远程控制台：** 连接成功后，同一页显示 ``http://100.x.y.z/`` 与二维码，供已在
  tailnet 上的手机打开 Hub Web。
* **Auth key（可选）：** ``POST /api/tailscale/config`` 带 ``auth_key``。密钥存在
  NVS 命名空间 ``minihub_ts``，GET **不回传** 明文（密钥清单见
  :doc:`security`）。
* **长期在线：** 在所用控制面的管理控制台给设备打 tag，并在有该选项时关闭 node
  key expiry。交互登录的节点无法自行续期过期的 node key（状态
  ``reauth_required``）。

用 menuconfig、``configs/sdkconfig/feature/tailscale.defaults`` 或产品 sdkconfig
打开（``CONFIG_MINIHUB_TAILSCALE=y``）。该 fragment 同时设
``CONFIG_MINIHUB_RAINMAKER=n``（见 :doc:`rainmaker`）与
``CONFIG_LWIP_PPP_SUPPORT=y``（后者避免 WireGuard 的裸 lwIP netif 在
``netif_set_up`` 时触发 esp-netif 全局回调导致 Load access fault）。本版不做
subnet router、MagicDNS、Tailscale SSH。

REST：``GET/POST /api/tailscale/status|config|login|logout``（需登录会话，仅 Kconfig
打开时注册）。``GET /api/`` 会带 ``tailscale_enabled``。
