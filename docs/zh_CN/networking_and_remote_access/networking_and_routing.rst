网络与路由
==========

:link_to_translation:`en:[English]`

MiniHub 可通过以太网或 Wi-Fi STA 接入局域网。``minihub_net_init()`` 启动以太网，
Wi-Fi 则由 ``wifi`` 适配器启动。两个接口可同时连接，默认 IPv4 路由优先使用以太网。
Wi-Fi 与其他无线协议的共存条件见 :doc:`/device_connectivity/radios_and_access_overview`。

底层接口见 ESP-IDF 的 `ESP-NETIF <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/api-reference/network/esp_netif.html>`_
和 `Wi-Fi 驱动 <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/api-guides/wifi-driver/index.html>`_。

Kconfig
-------

* ``CONFIG_MINIHUB_NET_ETH`` — 编入以太网支持。
* ``CONFIG_MINIHUB_NET_WIFI_STA`` — 编入 Wi-Fi STA 支持。运行时还需启用 ``adapters.wifi.enabled``。
* ``CONFIG_MINIHUB_WIFI_PROVISIONING`` — Wi-Fi 启动时若找不到凭据，开启配网热点。
* ``CONFIG_MINIHUB_NET_WIFI_SOFTAP`` — 声明产品在 ``minihub_net`` 之外使用 SoftAP，不控制上述配网热点。
* ``CONFIG_MINIHUB_WIFI_COUNTRY_CODE`` — Wi-Fi 国家码，默认 ``CN`` （2.4 GHz 信道 1~13）。

凭据与配网
----------

Wi-Fi 适配器优先使用 NVS 的 ``minihub_wifi`` 命名空间中保存的凭据。
若未读到非空 SSID，则使用 ``CONFIG_MINIHUB_WIFI_SSID`` 和 ``CONFIG_MINIHUB_WIFI_PASS``。
构建配置中的空 SSID 或占位值 ``YOUR_SSID`` 表示未设置。已有以太网连接不会阻止 Wi-Fi 启动。

1. 通过以太网打开 Web 控制台，或连接配网热点 ``PROV_MiniHub`` 后访问 ``http://192.168.4.1/``。
   热点无密码，使用信道 1，最多允许 4 个客户端连接。请在可信环境中配网。
2. 在 **配置** → **网络** → **Wi-Fi** 中填写 SSID 和密码，选择 **保存 Wi-Fi**。
   Hub 将凭据写入 NVS。通过配网热点保存时，Hub 会保留热点并尝试连接目标网络。
3. 确认 STA 获得 IPv4 地址后，将电脑或手机接入目标网络，用新地址打开控制台。
   重启后，Hub 使用已保存的凭据，不再开启配网热点。

国家码与信道
------------

Wi-Fi 监管域默认使用国家码 ``CN``，对应 2.4 GHz 信道 1~13。802.11d 关闭，
因此该设置不会被所连接 AP 的国家码覆盖；ESP-IDF 按国家码选择对应的信道范围和发射功率。

在 **配置** → **网络** → **Wi-Fi** 中选择国家码并点击 **应用国家码**，或调用
``POST /api/net/country``。设置会保存到 NVS，若 Wi-Fi 已启动则 STA 会重连以应用新的信道列表。
``GET /api/system`` 的 ``net.wifi`` 返回当前 ``country``、起始信道 ``schan`` 和信道数 ``nchan``。

默认路由
--------

接口获得 IPv4 地址或链路断开时，``minihub_net_refresh_default_netif()`` 按以下顺序选择默认接口：

1. 已有 IPv4 地址的以太网接口。
2. 已有 IPv4 地址的 Wi-Fi STA 接口。
3. 两者都没有 IPv4 地址时，优先选择已创建的以太网接口，否则选择 Wi-Fi STA。

该策略不检测互联网连通性。以太网有地址但网关不可达时，不会因此切换到 Wi-Fi。
上行切换后，应用可能需要重新建立 TCP 连接。

REST：网络配置
--------------

在 **配置** → **网络** 中选择 **以太网** 或 **Wi-Fi**，将 **DHCP 模式** 设为
**自动** 或 **手动**。手动设置时填写 IPv4 地址、掩码和网关。DNS 可独立于 IP 模式
单独设置：自动和手动模式下都可以填写首选、备用 DNS，设置后优先于其它来源。
DNS 取值顺序为「自定义 DNS、DHCP 下发的 DNS、网关 IP」：主、备 DNS 都留空时使用
DHCP 下发的 DNS，DHCP 未下发任何 DNS 时使用网关 IP；自动模式留空时还会触发一次
DHCP 续约以获取最新 DNS。Hub 按接口保存配置，重启后恢复。修改当前接口
的地址后，需用新地址重新连接。

点击 **保存网络配置** 保存 DHCP 模式、IPv4 地址和 DNS。Wi-Fi 区域的 **保存 Wi-Fi**
只保存 SSID / 密码，**应用国家码** 用于应用 Wi-Fi 国家码。

自动化程序使用 ``POST /api/net/wifi`` 设置 Wi-Fi 凭据，使用 ``POST /api/net/config``
设置地址和 DNS。例如，为以太网设置静态地址：

.. code-block:: JSON

   {
     "iface": "eth",
     "dhcp": false,
     "ip": "192.168.1.50",
     "netmask": "255.255.255.0",
     "gw": "192.168.1.1",
     "dns": ["8.8.8.8", "1.1.1.1"]
   }

要将 Wi-Fi 改为 DHCP，只需提交 ``{"iface":"wifi","dhcp":true}``。在 DHCP 模式下也
可通过同一接口单独设置 DNS，例如
``{"iface":"wifi","dhcp":true,"dns":["223.5.5.5","1.1.1.1"]}``；提交空 ``dns`` 数组
（或将 ``dns_main``、``dns_backup`` 置空）可清除自定义 DNS 覆盖，并在 DHCP 模式下
触发一次续约以获取最新 DNS。接口参数和返回值见
:ref:`rest-net-config`。

预期日志
--------

* ``Ethernet started`` — 以太网驱动已启动，物理链路可能尚未接通。
* ``Ethernet link up, MAC …`` — 物理链路已接通。
* ``eth got IP`` / ``wifi got IP`` — 以太网或 Wi-Fi STA 已获得 IPv4 地址。
* ``wifi_ap got IP`` — 配网热点已有本地地址，不表示 STA 已联网。
* ``MiniHub ready`` — 本地服务已就绪，不表示已有上行连接。

排障
----

* **STA 未连接，也没有配网热点**：检查 Wi-Fi 适配器是否启用，并核对已保存的凭据。
  凭据错误导致连接失败不等于未设置凭据，不会自动触发配网热点。
* **网络配置失败**：请求体超过 2048 字节、JSON 无效、``iface`` 不是 ``eth`` 或 ``wifi``、
  ``dhcp`` 缺失或不是布尔值时，接口返回 HTTP 400。若响应为 ``result: "fail"``，
  检查 ``error`` 字段、接口是否可用及静态地址格式。

可选的外网通路
--------------

通过 :doc:`/networking_and_remote_access/tailscale` 远程访问 Hub，或通过 :doc:`/networking_and_remote_access/rainmaker` 将点位桥接到云端。
局域网内的 :doc:`/device_connectivity/mqtt` Broker 不依赖这两项服务。

C API
-----

``minihub_net_has_ip()`` 也会检查配网热点。仅热点有地址时，该函数仍返回 ``true``，
不代表上行可用。要分别查询以太网和 Wi-Fi STA 的状态，使用
``minihub_net_get_iface_status()``。接口定义见 :ref:`host-c-net`。
