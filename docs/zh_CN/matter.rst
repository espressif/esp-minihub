Matter
======

:link_to_translation:`en:[English]`

MiniHub 使用 `乐鑫 Matter SDK <https://docs.espressif.com/projects/esp-matter/en/latest/esp32/>`_
的两种 **互斥** 角色之一（Kconfig ``MINIHUB_MATTER_ROLE``）：

* :ref:`matter-role-commissioner` （默认）— Matter 控制器：给 Matter 终端配网并控制。
* :ref:`matter-role-bridge` — Matter 服务器 + Aggregator：把 MiniHub 目录设备桥成
  endpoint，供 Google Home、Apple「家庭」等 Matter 网络（fabric）控制。

同一固件不要同时开两种角色：esp-matter 的 Commissioner 与 Matter Server
Kconfig 互斥，构建系统用 ``MINIHUB_MATTER_ROLE`` choice 保证只选其一。

上游文档：

* `SDK 开发指南 <https://docs.espressif.com/projects/esp-matter/en/latest/esp32/developing.html>`_
* `Matter Controller <https://docs.espressif.com/projects/esp-matter/en/latest/esp32/matter_controller.html>`_
* `ESP-IDF <https://docs.espressif.com/projects/esp-idf/en/latest/esp32/>`_

.. _matter-role-commissioner:

Commissioner
------------

Hub 作为 Matter **控制器**：把 Matter 终端配进织物，并通过 ``adapters.matter``
下的 Hub 点控制它们。每台设备可选 ``transport``：``wifi`` / ``ethernet`` /
``thread``。

构建
^^^^

使能 ``CONFIG_MINIHUB_MATTER_ADAPTER``，导出 ``ESP_MATTER_PATH``，用 stack
``matter`` 编译（不要用 ``matter_bridge``）。Matter-over-Thread 还需使能
``CONFIG_MINIHUB_THREAD_ADAPTER`` （与 Zigbee 互斥）。Thread 独占 2.4 GHz 射频，
此时 Hub 上行走以太网（见 :doc:`radios`）。

.. code-block:: bash

   export ESP_MATTER_PATH=/path/to/esp-matter
   ./tools/build_firmware.py -app minihub matter build

合成 sdkconfig 时带上 ``matter.defaults``，以及需要的
``matter_over_eth.defaults`` / ``matter_ble.defaults``；开 Thread 时另带
``thread.defaults``。

Thread 侧 dataset 见 ``GET/POST /api/thread/dataset``，再配网 Thread 终端。

运行时配置
^^^^^^^^^^

在 ``/data/config/adapters.json`` 中启用（出厂配置：
``application/minihub/configs/adapters.json``）：

.. code-block:: JSON

   {
     "adapters": {
       "matter": {
         "enabled": true,
         "devices": [
           {
             "node_id": 2,
             "point_id": "matter.light.2",
             "endpoint_id": 1,
             "transport": "wifi"
           }
         ]
       }
     }
   }

JSON 字段见 :ref:`adapters-JSON`。

REST 接口
^^^^^^^^^

* ``GET /api/matter/status`` — 控制器就绪 / 配网状态，并按 node 给出
  ``subscriptions`` 活性（JSON）
* ``POST /api/matter/commission`` — 仅启动配网
* ``POST /api/matter/devices`` — 可选配网 + 写入 ``adapters.json``

配网（仅配对）
~~~~~~~~~~~~~~

**网络发现** （设备已在局域网 / multi-admin）：

.. code-block:: bash

   curl -s -X POST http://HUB/api/matter/commission \
     -H 'Content-Type: application/json' \
     -d '{"node_id":2,"setup_pin":20202021,"discovery":"network"}'

**BLE + 设备 Wi-Fi** （首次；须 ``pairing_code``，不可用 ``setup_pin``）：

.. code-block:: JSON

   {
     "node_id": 2,
     "pairing_code": "MT:...",
     "discovery": "ble_wifi",
     "wifi_ssid": "MyHome",
     "wifi_password": "secret"
   }

**响应**

.. code-block:: JSON

   { "status": "started" }

错误时 ``status`` 为 ``ESP_ERR_*`` 名称；可选 ``message`` 字符串。

discovery 取值（``discovery`` 字段）
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Web 添加对话框始终走 BLE 配网并注入凭据，入网后再在 fabric 上用 DNS-SD 解析设备：

* ``ble_thread`` （关闭 Wi-Fi 开关时的默认）— BLE + 注入 Hub Thread 数据集。
  依赖 ``CONFIG_MINIHUB_MATTER_THREAD_VIA_BLE_COMMISSION`` （默认 y，且依赖 Thread adapter）。
  该选项为 n 时，``GET /api/matter/status`` 返回 ``ble_thread: false``，
  对话框改为发送 ``network``。
* ``ble_wifi`` / ``first_time`` — BLE + 注入 **设备** Wi-Fi 凭据

``POST /api/matter/commission`` 仍可接受 ``network`` （仅 DNS-SD / multi-admin）和
``ble_ethernet``。概览对话框不再提供这两项。

只有 ``ble_ethernet`` 那条会让 CHIP 同时浏览所有发现类型。
对话框用的两条走 esp-matter 自己的 Wi-Fi / Thread 配网入口。

正在进行的配网可以用 ``POST /api/matter/commission`` 配 ``{"cancel": true}`` 中止
（对话框上是 **取消配网**）。应答 ``status`` 为 ``cancelled``。

配网并持久化设备
~~~~~~~~~~~~~~~~

``POST /api/matter/devices`` 在提供 ``pairing_code`` 时 **立刻 upsert** 设备并写入
``commission_phase: "waiting"`` （概览显示 **等待入网中**），再启动配网，并立即返回
``commission: "started"``，**不会** 阻塞 HTTP 处理线程。成功后清除 phase，卡片变为
正常设备；失败或配网看门狗超时则保留卡片为 ``commission_phase: "failed"``
（可删除）。看门狗时长由 ``CONFIG_MINIHUB_MATTER_COMMISSION_WAIT_MS`` 决定，缺省
**300 秒** （可配 60–900 秒）。首次 DNS-SD 浏览可能要几分钟，旧笔记里的 180 秒
已经过期。用 ``GET /api/matter/status`` 轮询 ``commission``：``idle`` |
``running`` | ``ok`` | ``failed``。省略 ``pairing_code`` 时仍只 upsert、不配网
（``commission: "skipped"``）。

.. code-block:: JSON

   {
     "pairing_code": "MT:...",
     "node_id": 2,
     "endpoints": [1],
     "discovery": "ble_thread",
     "transport": "thread",
     "merge": true,
     "reload": true
   }

* ``node_id`` — 省略或 < 2 时自动分配下一 id
* ``endpoints`` — 数字数组或逗号字符串 ``"1,2"``；默认 ``[1]``
* ``merge`` — 默认 true；与现有 ``devices[]`` 合并
* ``reload`` — 默认 true；upsert / 收尾后异步热重载 Hub
* ``delete`` — 为 true 时按 ``point_id`` 删除（同 points/remove）

**立即响应（配网已启动）**

.. code-block:: JSON

   {
     "result": "ok",
     "node_id": 2,
     "synced": 1,
     "reloaded": true,
     "commission": "started"
   }

**成功之后**：``GET /api/matter/status`` 的 ``commission`` 变为 ``ok``，概览卡片
去掉「等待配网中」。

**删除示例**

.. code-block:: JSON

   { "delete": true, "point_id": "matter.light.2", "reload": true }

控制
^^^^

CASE 会话成功后，通过标准 Hub 命令 API 控制：

.. code-block:: bash

   curl -s -X POST http://HUB/api/command \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"matter.light.2","cmd":"turn_on"}'

当前支持：OnOff 集群（``turn_on`` / ``turn_off`` / ``toggle``）。这次写入是乐观值，设备
自己的值怎么回来见 :ref:`matter-state-reporting`。

.. _matter-state-reporting:

状态上报
^^^^^^^^

``/api/command`` 在 OnOff 命令交给 CHIP 的那一刻就把请求值写进点位，所以卡片显示的是
Hub 想要什么，而不是设备最终是什么。设备自身的状态经属性订阅（attribute subscription）
上报。

Matter 适配器为每个已配网 node 建立 **一条** 订阅，覆盖该 node 在 ``adapters.json``
里所有 endpoint 上的 OnOff 属性（cluster ``0x0006``，attribute ``0x0000``）。订阅在
适配器 ``start`` 时建立；配网把「配网中」行变成正常设备时（适配器 ``resync``）再建一次；
订阅断开后由适配器 ``poll`` 重建。每条上报都会把对应 endpoint 的点位写成 ``on`` 或
``off``，但绝不覆盖 ``commission_phase`` 仍置位的行，也不会把这样的行标成在线。

上报出口只有一个回调位：``minihub_matter_set_attr_cb()``。Matter 适配器在 ``init`` 时
登记且从不清除，所以目前它是唯一的消费者。

怎么看上报有没有到
~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   curl -s http://HUB/api/matter/status

.. code-block:: JSON

   {
     "ready": true,
     "last_error": "subscribe connect failed: Error CHIP:0x00000032",
     "subscriptions": [
       { "node_id": 2, "endpoints": [1], "live": true, "reports": 3 }
     ]
   }

两种构建配置都会有 ``subscriptions``，stub 构建里它是空数组。上面的数字只是字段形状，
不是台架读数。

* ``live`` — 该 node 的订阅已建立。活性是按 **node** 统计而非按 endpoint：ESP-Matter 的
  建立 / 终止回调只带 ``(node_id, subscription_id)``，同一 node 的所有 endpoint 一起生、
  一起死。
* ``reports`` — 该 node 收到的布尔上报条数。当前只订阅了 OnOff，所以实际收到的就是
  OnOff 上报，但计数本身不按 cluster 过滤。它是按 node 累计的，只有当该 node 的行被拆除
  （``minihub_matter_drop_node``）或被重新分配给别的 node 时才清零；给一个非 live 的 node
  重新建立订阅并不清零。判断「上报到了」要看它，不要看 ``value``：
  ``minihub_point_set()`` 会忽略没变的值，所以 ``value`` 分不清「设备报了一次 off」和
  「什么都没发生」。
* ``last_error`` — 只保留最近一条控制器错误，非空时才显示（例如上面的 CHIP 连接错误）。
  它不是按 node 的日志：之后任何一次不相干的成功（OnOff 命令、新的配网）都会覆盖或清空
  它，所以失败的建立只在此之前可见。``poll`` 会重试一直无法建立的 node，但它每分钟才执行一
  次、且是在建立时才给该 node 的退避计数加一，因此用秒表能看到的是：下一分钟重试一次，
  之后大约 2 分钟、4 分钟、8 分钟各一次，最终停在 10 分钟的上限——名义上的 30 秒下限根本
  观测不到。
* endpoint 集合变了的 node 会先被真实拆除（``send_shutdown_subscription``）再重建；已经从
  ``adapters.json`` 删掉的 node 同样回收——重新配网的设备会拿到一个 **新的** node id，
  否则旧行会一直留着。

台架演示
~~~~~~~~

必须出现的判据（这是验收条件）：

1. ``GET /api/matter/status`` 里该 node 的 ``live`` 为 ``true``。
2. 先把卡片复位，免得把 Hub 自己的写入当成上报：``POST /api/hub/reload`` 重新发布配置的
   行；基线值看 ``GET /api/points``，基线 ``reports`` 看 ``GET /api/matter/status``，
   点位列表里不带 ``reports``。
3. **不经过 Hub** 改变设备：设备自己的按键、断电重连、或另一个控制器。观察期间不要调用
   ``/api/command``。
4. 再读 ``GET /api/matter/status`` 和 ``GET /api/points``。**通过** 的判据是 ``reports``
   变大、且点位值变成设备的真实状态。若值变了而 ``reports`` 不动，那是 Hub 命令写的，
   这一轮不作数。

``components/minihub_matter/matter_ctrl.cpp`` 里的订阅区间配置是
``MATTER_SUB_MIN_INTERVAL`` = 5 秒、``MATTER_SUB_MAX_INTERVAL`` = 30 秒，它们只是限制
设备最多多久报一次，**不是** 从按下按键到卡片更新的实测时延。

限制
^^^^

每一项上限，连同设定它的符号或 Kconfig 选项，见 :doc:`limits` 。

* **节点与端点上限。** 订阅表容量由 ``CONFIG_MINIHUB_MATTER_MAX_NODES`` 决定 ——
  缺省 **128**，可配 16–1024 —— 同一个符号也限制 ``adapters.matter.devices[]`` 的
  长度。超出上限的 node 不会被接受（``ESP_ERR_NO_MEM``，``last_error`` 为
  ``subscribe: table full`` ）。但表容量不等于能控的台数：Hub 不启用自己的 Matter
  server 时（ ``CONFIG_ESP_MATTER_ENABLE_MATTER_SERVER`` 未开），
  ``matter_project_config.h`` 把 ``CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES`` 设为
  **8** ，已配网的对等节点数以它为准。单 node 的 endpoint 列表上限 16，与一次配网的数量
  上限相同。全局 ``CONFIG_MINIHUB_MAX_POINTS`` （缺省 **64**，见 :doc:`limits`）
  同时约束点位注册表、RainMaker 桥和 Matter 桥槽位。
* **只解析布尔属性。** TLV 解不出 bool 的上报直接丢弃；当前也只订阅了 OnOff。亮度、颜色、
  位置（Cover）都需要各自的解码和按 cluster 的值映射。
* **每次重新挂订阅后都会复读。** 适配器在每次订阅 arm 之后都调一次
  ``minihub_matter_read_onoff()``，让断订阅把值刷歪的情况自愈，而不是一直停在
  ``off``。该调用返回 ``ESP_ERR_NOT_FINISHED``，值仍走同一个上报回调。除此之外仍然
  没有按需复读接口，也没有那份分钟级重挂之外的周期轮询：稳态靠订阅驱动。
* ``online`` **跟着这台设备的订阅走。** 已配网条目在轮询里由
  ``minihub_point_set_online(point, live)`` 写入，真实上报也会置在线，所以卡片显示
  在线意味着这台的订阅是活的 （或刚刚报过）。只有启动后的第一个窗口 —— 还没到
  每 12 次一跳的那次轮询 —— ``online`` 仍是登记时那个「控制器就绪」的值，这时才
  会出现 online 为真、同时 ``live`` 为假、``reports`` 为 0、值还是旧值。信卡片之前
  先看 ``subscriptions``。
* **休眠设备（ICD）配不进来。** 控制器显式关掉了 ICD 注册
  （``pairing.set_icd_registration(false)``），因为 esp-matter 默认开启的 ICD
  注册会让配网直接失败。所以 ICD 客户端是预期 **入网失败**，不是「能用但少报」。
* **多 fabric** 沿用现有配网代码的 ``get_fabric_index()`` 假设。
* **不订阅事件。** ESP-Matter 的订阅接口带一个事件路径列表和一个事件回调位；MiniHub 的
  订阅两者都不传（事件路径为空、回调是 ``nullptr``），所以现在既不订阅也不投递 Matter
  事件。

点位身份与插件扩展
^^^^^^^^^^^^^^^^^^

每个已配网 Matter **endpoint** 对应 **一条** Host 点（现有
``{transport}.matter_n{node}_ep{ep}``——``transport`` 为 ``thread`` /
``wifi`` / ``ethernet``——或 ``adapters.json`` 里的 ``point_id``）。
本次不把多 endpoint 合并成「一 node 一点」。登记后 Host 读 EP0 Basic
Information（cluster ``0x0028``，尽力而为；失败不阻断配网）：

* ``props.node_id`` — 十进制控制器 node id（对齐 Zigbee ``ieee`` / Mesh ``uuid``）
* ``props.manufacturer`` / ``props.model`` — VendorName / ProductName
* ``props.sw_version`` — SoftwareVersionString；没有字符串时用 SoftwareVersion
  十进制
* ``props.hw_version`` — HardwareVersionString 或 HardwareVersion
* ``props.category`` — Matter Host **不** 填写。缺省时 UI 用类型目录标签
  （``light`` →「灯」）

身份只 ``minihub_point_merge_props``，**不** 写进 ``adapters.json``。同一
node 的多个 endpoint 点合并同一份 Basic Information。

插件（JS）按 ``props.manufacturer`` 匹配，写在同一 ``point_id`` 上：

* **关联** — ``props.owner`` = 插件 ``adapter`` 名，由插件自己写；**不需要** 云端目录。
* **OTA 标记** — 插件按自己的判定 merge ``props.ota``；``POST /api/devices/ota``
  只读其中的 ``file`` / ``url`` / ``version``。

启动 OTA 用适配器命令 ``ota`` / ``start_ota`` （``path`` / ``file_path`` /
``url``），或 Host ``minihub_matter_ota_offer``。Hub 作为 CSA **OTA Provider** （cluster
``0x0029``）：向终端 **OTA Requestor** （``0x002A`` EP0）发
``AnnounceOTAProvider``，QueryImage 成功后走 **BDX**。镜像须为
Matter OTA 文件（CSA 头 ``0x1BEEF11E``）。本地文件由 Hub 在 loopback HTTP
上供给 BDX 下载器；``http(s)`` URL 则由 BDX 直接拉取。需要
``CONFIG_CHIP_DEVICE_ENABLE_DYNAMIC_SERVER`` 与
``CONFIG_ESP_MATTER_OTA_PROVIDER_ENABLED`` （``matter.defaults`` 已打开）。
Matter-over-Thread 终端也走 **Matter** 点，见 :doc:`thread`。

``MINIHUB_PLUGIN_DIRS`` 含该插件目录时才打包。

Wi-Fi 由谁管理？
^^^^^^^^^^^^^^^^

``MINIHUB_MATTER_ADAPTER`` 打开且 ``MINIHUB_THREAD_ADAPTER`` 关闭时，
``MINIHUB_NET_WIFI_STA`` 会 select CHIP 的 ``ENABLE_WIFI_STATION``。

Thread BR 产品保持 CHIP station 关闭（``thread.defaults``）：

* Host 上行是以太网，CHIP 不得调用 ``esp_wifi_connect()``。
* station 关闭时由 ``matter_over_eth.defaults`` 打开
  ``ENABLE_ETHERNET_TELEMETRY`` （CHIP 唯一能打开
  ``CHIP_DEVICE_CONFIG_ENABLE_ETHERNET`` / EspDnssd 的 Kconfig）。
* 并关掉 ``ETHERNET_NETWORK_COMMISSIONING_DRIVER``，避免
  ``ESPEthernetDriver::Init`` 再装一套 PHY。
* EMAC 由 MiniHub 接管；Hub 是 commissioner-only。

存在凭据时 MiniHub 通过 ``minihub_net_start_wifi()`` 连接 Host STA。默认路由
按 IPv4 上行选择 netif — 见 :doc:`networking`。

术语
^^^^

使用 **Matter 控制器** （ESP-Matter 用语）。**配网** = 将设备加入 fabric。
见 :doc:`faq`。

.. _matter-role-bridge:

Bridge
------

Hub 作为 Matter **服务器**，带 Aggregator endpoint。已在 Hub 上的目录设备
（``light`` / ``switch`` / ``curtain`` 等）桥成 Matter endpoint，供 Google Home、
Apple「家庭」或其他控制器在局域网控制。类型映射见
``components/minihub_matter/model/matter_bridge_*.csv``。IP 配网 **不需要**
音箱中枢。

构建
^^^^

用 stack ``matter_bridge``，不要用 ``matter``。同一镜像可同时带 Zigbee、BLE Mesh
等其它射频栈。

.. code-block:: bash

   export ESP_MATTER_PATH=/path/to/esp-matter
   ./tools/build_firmware.py -app minihub zigbee ble_mesh matter_bridge build

合成 sdkconfig 时带上 ``matter_bridge.defaults``，以及需要的
``matter_over_eth.defaults`` / ``matter_ble.defaults``。

``CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT`` 必须 ≥
``MINIHUB_MAX_POINTS + CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT + 1``
（root + aggregator + 每点一个动态 endpoint）。``matter_bridge.defaults``
写成 64 / 66，编译期按该公式断言。全局 ``CONFIG_MINIHUB_MAX_POINTS``
（缺省 **64**）同时限制 Matter 桥槽位，见 :doc:`limits`。

加入织物
^^^^^^^^

在 Web 概览 Matter 分区操作里打开配网窗。``GET /api/matter/status`` 返回
``mode: "bridge"``，以及 ``qr_code`` / ``manual_pairing_code`` /
``fabric_count`` / ``commissioning_window_open``。用 Google Home / Apple「家庭」
扫码或输入配对码。

LCD（``minihub_lcd``）按编译角色切换 Matter 条：Bridge 显示入网/入桥状态，
按钮为「开配网窗」/「结束配网」（二维码仍在 Web）；Commissioner 仍为「添加」
并提示去 Web 完成配对。

REST：

* ``GET /api/matter/status`` — 上述桥字段
* ``POST /api/matter/commissioning_window`` — 打开基础配网窗；响应可带
  ``qr_code`` / ``manual_pairing_code``
* ``DELETE /api/matter/commissioning_window`` — 关闭配网窗
* ``POST /api/matter/fabric_reset`` — 清除 Matter 织物并重启（同时清掉持久化的
  point↔endpoint 映射）

桥接 endpoint 与重启
^^^^^^^^^^^^^^^^^^^^

每个能映射到支持类型的 Hub 点对应一个动态 Matter endpoint。桥在 NVS 里持久化
``point_id`` ↔ endpoint id，重启后 Google Home 仍看到同一批部件。未映射的残留
endpoint 可回收；开机不会对织物做 factory_reset。

Matter → Hub 控制
^^^^^^^^^^^^^^^^^

织物侧的属性写入异步入队为 Hub 命令（CHIP 回调不能卡在云端 RTT 上）。界面状态跟
Hub 总线上的 ``point.updated``。

* **电源只走 OnOff。** Matter→Hub 的开关只经 ``turn_on`` / ``turn_off``。
* **LevelControl** 不会把 ``CurrentLevel`` 最小值（1）映射成 Hub 关灯。CHIP 在 On
  的 EffectCallback 里会先写 minLevel 再爬到 OnLevel；若把这次写成关灯，会撤销刚下的
  Matter On。``MoveToLevelWithOnOff`` 到 min 仍通过 OnOff 关 Hub。不要从 Level 调
  miot ``set_brightness(0)`` — 很多灯会当成开灯。
* Matter OnOff 为 Off 时忽略 Level 写入，保留下次 On 的亮度，避免误唤醒灯泡。

Hub → Matter 的上报跟点位更新。冲突的 Hub 电源值会压住，直到 Hub 至少一次匹配过
最近一次 Matter OnOff（云端 / 轮询抖动很常见）。
