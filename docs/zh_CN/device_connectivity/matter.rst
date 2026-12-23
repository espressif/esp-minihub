Matter
======

:link_to_translation:`en:[English]`

MiniHub 使用 `乐鑫 Matter SDK <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/index.html>`_。
构建时选择以下一种角色，运行时不能切换：

* :ref:`matter-role-commissioner` （默认）：Hub 为 Wi-Fi、以太网或 Thread
  上的 Matter 设备配网，并通过点位控制设备。
* :ref:`matter-role-bridge`：Hub 将支持的点位映射为 Matter 端点，
  供 Google Home、Apple「家庭」等平台控制。网桥自身通过 Wi-Fi 或以太网接入。

.. _matter-build:

配置角色并构建固件
------------------

准备好 `ESP-IDF <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/index.html>`_ 和
`ESP-Matter <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/developing.html>`_ 后，
在 MiniHub 仓库根目录设置 ``ESP_MATTER_PATH`` 并打开 ``menuconfig``：

.. code-block:: bash

   export ESP_MATTER_PATH=/path/to/esp-matter
   ./tools/build_firmware.py --app minihub menuconfig

1. 进入 **MiniHub → Builtin Adapters → Matter**，勾选 **Enable Matter stack**
   （``CONFIG_MINIHUB_MATTER_ADAPTER``）。
2. 在 **Matter role** 中选择 **Commissioner** （``CONFIG_MINIHUB_MATTER_ROLE_COMMISSIONER``）
   或 **Bridge** （``CONFIG_MINIHUB_MATTER_ROLE_BRIDGE``）。
3. 按需启用其他协议栈，见 :ref:`matter-over-thread` 或 :ref:`matter-bridge-build`。

保存并退出，执行：

.. code-block:: bash

   ./tools/build_firmware.py --app minihub build

脚本根据 ``sdkconfig`` 选择角色。检查构建日志中的 ``MINIHUB_MATTER_ROLE``：
控制器为 ``commissioner``，网桥为 ``bridge``。若命令行显式指定 ``matter`` 或
``matter_bridge``，脚本会优先采用指定的角色，但不会启用已在 ``sdkconfig`` 中关闭的 Matter。
协议栈选择规则见 :doc:`/products_and_field/kconfig_options`。

按 :doc:`/quick_start/getting_started` 烧录固件后，在 Web 控制台的 **配置** → **适配器配置** 中
启用 Matter（``adapters.matter.enabled: true``）。

.. _matter-role-commissioner:

控制器（Commissioner）
----------------------

控制器基于 `Matter Controller <https://docs.espressif.com/projects/esp-matter/en/latest/|idf_target|/controller.html>`_。
构建脚本加载 ``matter.defaults``、``matter_memory.defaults`` 和 ``matter_ble.defaults``。
带以太网的产品还会加载 ``matter_over_eth.defaults``，启用 ``CONFIG_ENABLE_ETHERNET_TELEMETRY``
并禁用 ``CONFIG_ETHERNET_NETWORK_COMMISSIONING_DRIVER``，避免 CHIP 重复初始化以太网 PHY。
未编入 Thread 时，``CONFIG_MINIHUB_NET_WIFI_STA`` 会选中 CHIP 的 ``CONFIG_ENABLE_WIFI_STATION``。

.. _matter-over-thread:

接入 Matter over Thread 设备
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

若要通过 BLE 为新设备下发 Thread 运行数据集，请在 ``menuconfig`` 中启用
:doc:`Thread 边界路由器 </device_connectivity/thread>` 并选择射频模式。返回 **MiniHub → Builtin Adapters → Matter**，
确认已勾选 **Commission new Thread devices over BLE** （``CONFIG_MINIHUB_MATTER_THREAD_VIA_BLE_COMMISSION``）。
外接 RCP 的接线和探测选项见 :ref:`zh-thread-rcp`。

``thread.defaults`` 关闭 CHIP 的 ``CONFIG_ENABLE_WIFI_STATION`` 和 ``CONFIG_ENABLE_ROUTE_HOOK``。
MiniHub 自行管理 Wi-Fi 连接，OpenThread 边界路由器提供 lwIP 路由钩子。

烧录后，在 **配置** → **适配器配置** 中启用 Matter 和 Thread。配网前，通过
:ref:`边界路由器状态接口 <rest-thread-status>` 确认 ``ready`` 和 ``dataset_set`` 均为 ``true``，
并核对 Hub 使用的是目标 Thread 网络的数据集。设备已联网且可通过 DNS-SD 发现时，
可使用 ``network`` 方式配对，无需再通过 BLE 下发数据集。

运行时配置
^^^^^^^^^^

通过 Web 控制台添加设备时，Hub 自动写入 ``adapters.matter.devices[]``，
无需预先填写。只有手动登记已配网端点时，才需要按以下格式配置：

.. code-block:: JSON

   {
     "adapters": {
       "matter": {
         "enabled": true,
         "devices": [
           {
             "node_id": "2",
             "point_id": "wifi.matter_n2_ep1",
             "endpoint_id": 1,
             "transport": "wifi"
           }
         ]
       }
     }
   }

配置文件中的 ``node_id`` 必须为字符串。节点 1 由控制器占用，设备节点 ID 从 2 开始。
``transport`` 记录终端的连接方式，不决定 Hub 的上行接口。Matter over Thread 端点同样保存在
``adapters.matter.devices[]`` 中，``transport`` 为 ``thread``。不要通过配置包向
``adapters.thread.devices[]`` 添加设备。字段见 :ref:`adapters-JSON`。

通过 Web 控制台配网
^^^^^^^^^^^^^^^^^^^^

1. 在 **概览** 页的 Matter 分组中选择 **添加**，输入配对码。节点 ID 留空时由 Hub
   自动分配。根据设备说明填写端点，默认值为 1。
2. 为新 Wi-Fi 设备配网时，打开 Wi-Fi 选项并填写目标网络的 SSID 和密码。
   为新 Thread 设备配网时，先完成 :ref:`matter-over-thread` 中的准备工作，再关闭 Wi-Fi 选项。
   若对话框提示仅支持已联网设备，则不能用它为新 Thread 设备配网。
3. 选择 **添加**。卡片先显示 **等待入网中**，配网成功后显示设备状态。
   需要中止操作时，在设备卡片或分组标题中选择 **取消入网**。

REST 接口（自动化时）
^^^^^^^^^^^^^^^^^^^^^

按 :ref:`rest-login` 设置 ``HUB`` 并取得 ``cookies.txt``。添加设备时选择以下一种流程，
无需依次调用两个接口：

* ``POST /api/matter/devices`` — :ref:`matter-commission-persist`，与控制台的 **添加** 操作相同。
* ``POST /api/matter/commission`` — 仅配对，不写入 ``adapters.json``，也不自动注册点位。

发现方式
~~~~~~~~

``discovery`` 决定如何发现和配网，``transport`` 用于记录终端的连接方式。
两个 REST 接口均默认使用 ``network``，所有 BLE 方式均要求 ``pairing_code``。

* ``network`` — 仅通过 DNS-SD 发现已接入网络的设备，适用于多管理员配网。
* ``ble_wifi`` （别名 ``first_time``）— 通过 BLE 下发 Wi-Fi 凭据。
  SSID 或密码为空时，Hub 会尝试用自己的 Wi-Fi 凭据补齐相应字段。
  若终端连接其他网络，须明确提供该网络的凭据。
* ``ble_thread`` — 通过 BLE 下发 Hub 的 Thread 数据集，前提见 :ref:`matter-over-thread`。
* ``ble_ethernet`` — 通过 BLE 发现设备，不下发 Wi-Fi 凭据或 Thread 数据集。

Web 对话框打开 Wi-Fi 选项时使用 ``ble_wifi``。关闭时，若 ``GET /api/matter/status``
返回 ``ble_thread: true``，则使用 ``ble_thread``，否则使用 ``network``。
该标志表示编译支持，不表示边界路由器已就绪。

配网（仅配对）
~~~~~~~~~~~~~~

``POST /api/matter/commission`` 省略 ``node_id`` 时固定使用 2，不自动分配。
请指定未占用的节点 ID。仅在 ``network`` 模式下可用 ``setup_pin`` 代替 ``pairing_code``：

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/matter/commission" \
     -H 'Content-Type: application/json' \
     -d '{"node_id":2,"setup_pin":20202021,"discovery":"network"}'

通过 BLE 为 Wi-Fi 设备配网时，请求体如下：

.. code-block:: JSON

   {
     "node_id": 2,
     "pairing_code": "MT:...",
     "discovery": "ble_wifi",
     "wifi_ssid": "YOUR_DEVICE_NETWORK",
     "wifi_password": "YOUR_DEVICE_WIFI_PASSWORD"
   }

**响应**

.. code-block:: JSON

   { "status": "started" }

``started`` 表示已启动，非配网结果。要取消配网，向同一接口提交 ``cancel: true`` 和
目标 ``node_id``；要取消所有配网请求，提交 ``{"cancel": true, "all": true}``。
取消成功时返回 ``status: "cancelled"``。

.. _matter-commission-persist:

配网并保存设备
~~~~~~~~~~~~~~~~

向 ``POST /api/matter/devices`` 提交配对码和端点列表。若仅登记已配网设备，
省略 ``pairing_code`` 并指定已有的 ``node_id``，响应为 ``commission: "skipped"``。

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

* ``node_id`` — 省略或小于 2 时自动分配。请求可用数字或字符串，保存时写为字符串。
* ``endpoints`` — 数字数组或以逗号分隔的字符串 ``"1,2"``，默认 ``[1]``。
* ``transport`` — ``wifi``、``ethernet`` 或 ``thread``。省略时按 BLE 发现方式推断。
  使用 ``network`` 且未指定连接方式时，新点位的 ID 前缀为 ``Unknown``。
* ``merge`` — 默认 ``true``。更新已有节点的同一端点时保留原 ``point_id``。
  新增和合并更新时，接口均将 ``type`` 写为 ``light``，不会自动识别设备类型。
* ``reload`` — 默认 true；请求异步重同步 Matter 适配器。应答的 ``reloaded``
  反映请求选项，不表示已完成。

提供配对码时，Hub 先检查配网条件。检查失败时不写入配置，请查看响应中的
``commission`` 和 ``message``。检查通过后，Hub 写入设备条目及 ``commission_phase: "waiting"``，
再启动配网。启动成功时立即返回：

.. code-block:: JSON

   {
     "result": "ok",
     "node_id": 2,
     "synced": 1,
     "reloaded": true,
     "commission": "started"
   }

通过 ``GET /api/matter/status`` 的 ``commission`` 跟踪进度：``idle``、``running``、
``ok`` 或 ``failed``。成功后清除 ``commission_phase``，失败或超时后保留
``commission_phase: "failed"``，可在控制台删除。``CONFIG_MINIHUB_MATTER_COMMISSION_WAIT_MS``
指定超时时间，默认 300 秒，可设为 60–900 秒。

示例中，新节点 2 的端点 1 生成 ``thread.matter_n2_ep1``。控制或删除前，
使用 ``GET /api/points`` 确认实际 ID。

.. _matter-control-removal:

控制与删除
^^^^^^^^^^

建立基于证书的安全会话（CASE）后，可通过设备卡片控制灯。开关控制使用 OnOff 集群，
支持 ``turn_on``、``turn_off`` 和 ``toggle``。例如，通过 REST 打开 Thread 示例中的灯：

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/command" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"thread.matter_n2_ep1","cmd":"turn_on"}'

写入其他控制参数时，使用 ``set_param``，在 ``params`` 中提供字符串 ``param`` 和数值
``value``，例如 ``{"param":"brightness","value":50}``。写入能力与回读能力见
:ref:`matter-capability-map`。

按 :ref:`radios-remove` 删除设备时，**只删除所选端点的配置，但解除配对作用于整个节点**。
同一节点的其他端点仍保留在配置中，却可能失去连接。Hub 还会尝试取消配网。
成功响应不代表这些异步操作已完成，也不代表远端设备已复位。

对于 Matter over Thread 设备，停止边界路由器或更换数据集不能代替解除配对。
删除设备时，若本地边界路由器已就绪且服务注册协议（SRP）服务器可用，
Hub 会尝试清理对应的 SRP 记录。

通过配对码配网时，如果目标节点 ID 没有成功配网的记录，Hub 也会尝试清理旧记录。
为其他设备配网时，请使用未占用的节点 ID。

.. _matter-state-reporting:

状态上报
^^^^^^^^

``/api/command`` 将 OnOff 命令提交给 CHIP 时，Hub 就会把目标值写入点位。
例如，发送开灯命令后，即使卡片已显示开启，也不能据此确认灯已打开。
设备通过属性订阅上报实际状态。

Matter 适配器为每个已配网节点建立一条订阅，覆盖 :ref:`matter-capability-map` 收集的属性路径
（如 OnOff ``0x0006/0x0000``、Level ``0x0008/0x0000``、Color ``0x0300`` 及各传感器集群），
作用于该节点在 ``adapters.json`` 中的所有端点。适配器启动（``start``）时建立订阅，
配网成功后在同步配置（``resync``）时为新节点建立订阅。订阅中断后，由 ``poll`` 重新建立。
OnOff 上报写对应端点的 ``value`` 为 ``on`` 或 ``off``。仅当集群在 ``sensors[]`` 中有解码规则时，
数值上报才会合并到 ``props.params``，并保留同一点位上的其他参数。内置映射为各传感器集群提供
了解码规则，但尚未提供 Level 和 Color 的回读解码规则。
若设备记录仍包含 ``commission_phase``，则不更新点位值，也不将设备标记为在线。

布尔上报经 ``minihub_matter_set_attr_cb()``，数值上报经 ``minihub_matter_set_attr_typed_cb()``。
两个回调槽各只能注册一个处理函数；Matter 适配器在 ``init`` 时注册，之后不再注销。

检查订阅状态和上报次数
~~~~~~~~~~~~~~~~~~~~~~~~

.. code-block:: bash

   curl -fsS -b cookies.txt "$HUB/api/matter/status"

.. code-block:: JSON

   {
     "ready": true,
     "last_error": "subscribe connect failed: Error CHIP:0x00000032",
     "subscriptions": [
       { "node_id": 2, "endpoints": [1], "live": true, "reports": 3 }
     ]
   }

* ``ready`` — 控制器是否就绪，不表示各节点均在线。
* ``live`` — 节点的订阅是否有效，同一节点的所有端点共用此状态。
* ``reports`` — 该节点的属性回调累计次数，包括订阅后主动读取属性产生的回调，
  不等于设备主动上报次数或点位值变化次数。重新订阅不会清零，删除或复用订阅记录时才会清零。
* ``last_error`` — 控制器最近一次错误，仅在非空时返回。该字段不按节点记录，
  后续操作（如发送开关命令或为其他设备配网）可能覆盖或清除错误信息。

若建立订阅失败，``poll`` 每分钟检查一次是否需要重试。虽然最短退避时间为 30 秒，
首次重试通常在下一次检查时进行。若持续失败，重试间隔依次增至约 2、4、8 分钟，最长 10 分钟。

节点的端点列表发生变化时，适配器先终止原订阅（``send_shutdown_subscription``），再按新列表订阅。
从 ``adapters.json`` 删除节点时，适配器也会释放相应的订阅记录。重新配网后，设备可能使用新的节点 ID。

验证设备状态上报
~~~~~~~~~~~~~~~~~~

1. 在 ``GET /api/matter/status`` 的响应中确认目标节点的 ``live`` 为 ``true``。
2. 等待首次属性回读完成后，通过
   ``GET /api/points`` 记录当前点位值，通过 ``GET /api/matter/status`` 记录 ``reports``。
3. 使用设备按键或其他控制器改变开关状态。验证期间不要调用 ``/api/command`` 或重载 Hub。
4. 再次查询 ``reports`` 和点位值，确认计数增加且点位值与设备实际状态一致。

控制器请求的最短和最长上报间隔分别为 5 秒和 30 秒，不是从按下按键到卡片更新的实测时延。

限制
^^^^

* **配网**：控制器一次只能为一台设备配网。
* **节点和端点**：``CONFIG_MINIHUB_MATTER_MAX_NODES`` （默认 128，可设为 16–1024）
  分别限制订阅表的节点数和适配器加载的端点记录数。每个节点最多订阅 16 个端点，
  每个端点占一个全局点位，见 :doc:`/appendix/capacity_limits_and_defaults`。适配器忽略超出容量的配置条目并记录日志；
  订阅表已满时返回 ``ESP_ERR_NO_MEM``，``last_error`` 为 ``subscribe: table full``。
* **属性回读**：发起订阅后，适配器调用 ``minihub_matter_read_attrs()`` 读取映射属性。
  ``ESP_ERR_NOT_FINISHED`` 表示读取结果将通过属性回调异步返回。正常运行时依靠订阅更新状态，
  不进行周期性属性轮询。
* **在线状态**：适配器每 12 次轮询按订阅状态更新已配网设备的 ``online``。
  收到设备上报时也会将设备标记为在线。
  首次更新前，``online`` 反映注册时控制器是否就绪。此时即使设备显示在线，``live`` 也可能为
  ``false``、``reports`` 为 0，点位值仍是旧值。请同时检查 ``subscriptions``。
* **间歇性连接设备（ICD）**：暂不支持需要 ICD 注册的设备。
* **事件订阅**：MiniHub 只订阅属性，不订阅或转发 Matter 事件。

.. _matter-capability-map:

能力映射表
^^^^^^^^^^

构建时，``components/minihub_protocol_adapters/adapter_matter/matter_map.json`` 编入固件。
Matter 适配器按两个方向使用这张表：

* **设备上报：** OnOff 状态写入点位的 ``value``；数值属性按集群 ID 和属性 ID 匹配
  参数，经过传感器解码后写入 ``props.params``。
* **参数控制：** MiniHub 参数名 + 目标值 → ``controls[]`` 条目 → 由 ``field`` 选择内置写入函数
  → Matter 命令。

该文件使用 ``models[]``、``classify[]``、``params[]``、``controls[]`` 和
``sensors[]`` 描述映射，并使用参数目录中的标准参数名。Matter 适配器当前只使用
其中与属性路径、参数路由、控制和数值解码有关的字段。

Matter 属性由集群 ID 和属性 ID 共同标识。例如，LevelControl 集群的 CurrentLevel 属性为
``0x0008/0x0000``。MiniHub 参数名是 ``power``、``brightness``、``temperature`` 等用于
``props.params`` 和 ``set_param`` 的名称。点位类型单独配置在
``adapters.matter.devices[].type`` 中，不由映射表推断。

.. list-table:: Matter 运行时使用的映射字段
   :header-rows: 1
   :widths: 14 22 42 22

   * - JSON 区域
     - 当前生效的字段
     - 字段如何组合并产生结果
     - 当前限制
   * - ``models[]``
     - ``id``、``cap``
     - ``id`` 是 Matter 集群 ID，``cap`` 是映射表为该集群使用的能力名称。
       ``params[]`` 使用 ``cap`` 时，会在这里查找集群 ID。例如 ``id: 0x0008``、
       ``cap: level`` 表示 ``level`` 对应 LevelControl 集群。
     - ``also``、``client`` 和 ``alias`` 当前不参与运行时处理。
   * - ``classify[]``
     - 不读取
     - Matter 适配器不读取这一部分。点位 ``type`` 由
       ``adapters.matter.devices[]`` 指定。
     - 未指定 ``type`` 时使用 ``light``。
   * - ``params[]``
     - ``param``，以及 ``prop`` 或 ``cap``
     - ``param`` 是 MiniHub 参数名。``prop`` 直接填写集群 ID；``cap`` 通过
       ``models[]`` 查到集群 ID。两者最终建立“集群 ID → 参数名”的后备映射，例如
       ``0x0008`` → ``brightness``。只有没有匹配到更精确的 ``controls[]`` 或
       ``sensors[]`` 路径时才使用该映射。
     - 不创建 ``props.params``。``access`` 和 ``init`` 当前不参与运行时处理。
   * - ``controls[]``
     - ``param``、``model``、``field``、``attr``
     - ``model`` 虽名为 model，实际填写 Matter 集群 ID；``attr`` 是属性 ID。
       两者共同组成订阅和回读路径，并把收到的属性对应到 ``param``。处理 ``set_param``
       时，适配器按 ``param`` 找到条目，再用 ``field`` 选择内置写入函数。
     - 当前可写 ``power``、``brightness`` 和 ``cct``。hue 和 saturation 尚未实现写入。
       Level 和 Color 数值上报还需要 ``sensors[]`` 解码规则，才能更新 ``props.params``。
       ``kind`` 和 ``fallback`` 当前不参与运行时处理。
   * - ``sensors[]``
     - ``property``、``param``、``attr``、``scale``、``min``、``max``、
       ``bool_threshold``
     - ``property`` 是 Matter 集群 ID，``attr`` 是属性 ID，``param`` 是
       ``props.params`` 中的目标参数。普通数值按“原始值 × ``scale``”换算，并限制在
       ``min`` 到 ``max`` 之间；配置 ``bool_threshold`` 时，结果为
       “原始值 > ``bool_threshold``”。
     - 同一集群只使用第一条解码规则。``signed`` 会被解析，但当前不影响换算；正负由
       CHIP TLV 提供。``size`` 不会被读取。

例如，内置 ``controls[]`` 中的 ``brightness`` 条目会订阅 ``0x0008/0x0000``，也允许
``set_param`` 写入亮度。但内置 ``sensors[]`` 没有 LevelControl 解码规则，因此
CurrentLevel 上报目前不会更新 ``props.params.brightness``。

``sensors[]`` 中的温度条目将 ``0x0402/0x0000`` 对应到 ``temperature``，并设置
``scale: 0.01``。设备上报原始值 ``2350`` 时，适配器将 ``23.5`` 写入
``props.params.temperature``。

修改映射表可以为现有适配器能够解码的集群增加订阅路径和数值路由；不能据此完成设备分类、
预先填充点位参数或实现新的 Matter 命令。

系统先加载固件内置映射，再依次加载 ``/store/preinstall/matter_map.json`` （modstore 镜像）和
``/data/config/matter_map.json`` （storage 分区）。后加载文件可按相同 ``id`` 替换
``models[]``，按相同 ``param`` 替换 ``controls[]``，也可替换同一集群的 ``params[]`` 映射。
``sensors[]`` 只追加，查询时使用同一集群的第一项，因此覆盖文件可增加新的传感器集群，不能替换
内置集群的解码规则。修改覆盖文件后须重启 Hub；软重载适配器不会重新加载映射表。可选文件缺失
时直接忽略；JSON 格式错误时，系统保留此前已加载的条目，并在日志中记录解析告警。若固件内置
映射本身加载失败，适配器回退到 OnOff 上报，此时数值参数不可用。

``tools/test_capability_map.py`` 检查 JSON 结构及标准参数名，但不验证 Matter
写入函数、订阅路径和解码器是否完整对应。当前没有覆盖这些运行时关系的 Matter
专用一致性检查。

.. _matter-device-info:

设备信息与插件关联
^^^^^^^^^^^^^^^^^^

每个已登记的 Matter 端点对应一个点位。同一节点的各端点共用 ``props.node_id``，
其值为配网时指定或自动分配的节点 ID，以十进制字符串表示。

配网成功后，控制器读取端点 0 的 Basic Information 集群（``0x0028``），
将读到的信息写入该节点各端点的点位：

* ``props.manufacturer``：厂商名称（``VendorName``）。
* ``props.model``：产品名称（``ProductName``）。
* ``props.sw_version`` 和 ``props.hw_version``：软件版本和硬件版本。
  优先使用版本字符串，缺失时将对应的版本号转换为十进制字符串。

读取失败不影响配网。控制器不会将读到的厂商名称、产品名称和版本信息写入 ``adapters.json``。
插件 :ref:`关联设备 <radios-owner>` 时，需为每个目标端点分别设置 ``props.owner``。

终端设备固件升级
^^^^^^^^^^^^^^^^

可通过适配器命令 ``ota`` 或 ``start_ota`` 发起升级，使用 ``path``、``file_path`` 或 ``url``
指定镜像。Host 也可调用 ``minihub_matter_ota_offer`` 发起升级。

Hub 作为固件提供方（OTA Provider，集群 ``0x0029``），向设备端点 0 上的固件请求方
（OTA Requestor，集群 ``0x002A``）发送 ``AnnounceOTAProvider`` 通知。
设备通过 ``QueryImage`` 查询到可用镜像后，使用批量数据传输协议（BDX）获取镜像。

镜像须为 Matter OTA 文件，文件头标识为 ``0x1BEEF11E``。对于本地文件，Hub 通过回环地址上的
HTTP 服务向 BDX 下载器提供镜像；对于 HTTP 或 HTTPS 地址，下载器直接从该地址获取镜像。构建时须启用
``CONFIG_CHIP_DEVICE_ENABLE_DYNAMIC_SERVER`` 与
``CONFIG_ESP_MATTER_OTA_PROVIDER_ENABLED`` （``matter.defaults`` 已打开）。

.. _matter-role-bridge:

网桥（Bridge）
--------------

Hub 作为 Matter 服务器，通过聚合器端点（Aggregator）将已接入的灯、开关、窗帘等设备
（``light``、``switch``、``curtain``）映射为 Matter 端点。Google Home、Apple「家庭」
及其他 Matter 控制器可通过局域网控制这些设备。类型映射见
``components/minihub_matter/model/matter_bridge_*.csv``。网桥角色不能为其他 Matter 设备配网。

.. note::

   MiniHub 暂不支持网桥自身通过 Thread 接入 Matter 网络（Matter Bridge over Thread）。
   启用 Thread 边界路由器不会改变网桥的接入方式。要为 Thread 终端配网，请使用
   :ref:`控制器角色 <matter-over-thread>`。

.. _matter-bridge-build:

配置桥接设备的协议栈
^^^^^^^^^^^^^^^^^^^^

选择 **Bridge** 后，在 **MiniHub → Builtin Adapters** 中启用待桥接设备所需的协议栈。
例如，同时桥接 :doc:`/device_connectivity/zigbee` 和 :doc:`/device_connectivity/ble_mesh` 设备时，将 Zigbee 的射频模式设为
**UART Spinel RCP**，接线见 :ref:`radios-rcp`。

构建脚本应用 ``matter_bridge.defaults``、``matter_memory.defaults`` 和 ``matter_ble.defaults``。
带以太网的产品还使用 ``matter_over_eth.defaults``；仅使用 Wi-Fi 的产品（如 ``minihub_lcd``）使用
``matter_bridge_wifi.defaults``。

``CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT`` 不得小于
``CONFIG_MINIHUB_MAX_POINTS + CONFIG_ESP_MATTER_AGGREGATOR_ENDPOINT_COUNT + 1``。
默认配置为 64 个点位、1 个聚合器端点和 1 个根端点，共 66 个端点。构建时会检查此约束。

将 Hub 添加到 Matter 控制平台
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

在 Web 控制台 **概览** 页的 Matter 分组中选择 **开配网窗**。
在 Google Home 或 Apple「家庭」中添加设备，扫描控制台显示的二维码或输入手动配对码。

通过 ``GET /api/matter/status`` 可确认当前角色（``mode: "bridge"``），并查询二维码内容
（``qr_code``）、手动配对码（``manual_pairing_code``）、已加入的 Matter 网络数量
（``fabric_count``）及配网窗口是否打开（``commissioning_window_open``）。

LCD（``minihub_lcd``）的 Matter 操作区随构建角色而变化。网桥模式显示配网和设备桥接状态，
按钮为「开配网窗」/「结束配网」（二维码仍在 Web）；控制器模式显示「添加」
并提示去 Web 完成配对。

自动化程序按 :ref:`rest-login` 认证后，可使用以下接口：

* ``POST /api/matter/commissioning_window`` — 请求打开配网窗口。响应可能包含
  ``qr_code`` 和 ``manual_pairing_code``。如果 ``result`` 为 ``pending``，轮询状态接口，
  等待 ``commissioning_window_open`` 为 ``true`` 后再配网。
* ``DELETE /api/matter/commissioning_window`` — 关闭配网窗口。
* ``POST /api/matter/fabric_reset`` — 发送 ``{"confirm":true}``，请求清除 Hub 保存的 Matter 配网信息
  并重启。Bridge 角色还会清除已保存的点位与端点映射，重启后需重新将 Hub 加入 Matter 网络。

写操作失败时，JSON 响应包含 ``result: "error"`` 和 ``error`` 字段。重置请求缺少确认字段或确认值无效时，返回 HTTP 400。

重启后保留桥接端点
^^^^^^^^^^^^^^^^^^^^

每个受支持的 Hub 点位对应一个动态 Matter 端点。网桥将 ``point_id`` 与端点 ID 的对应关系保存在 NVS 中。
Hub 重启后，Google Home 等平台仍能识别原有设备。已解除映射的端点可重新分配。
正常重启不会清除 Hub 的 Matter 配网信息。

Matter → Hub 控制
^^^^^^^^^^^^^^^^^

Matter 控制器写入属性时，网桥将操作转换为 Hub 命令并加入队列异步执行。
CHIP 回调无需等待云端响应。控制台根据 Hub 事件总线上的 ``point.updated`` 更新设备状态。

* 开关状态由 OnOff 集群控制，对应 Hub 命令 ``turn_on`` 和 ``turn_off``。
* LevelControl 集群的 ``CurrentLevel`` 为最小值（1）时，不表示关灯。开灯时，
  CHIP 的 ``EffectCallback`` 会先将亮度设为 ``minLevel``，再逐渐调至 ``OnLevel``。
  ``MoveToLevelWithOnOff`` 将亮度降至最小值时，仍由 OnOff 集群触发关灯。
* 灯处于关闭状态时，网桥忽略亮度写入，保留下次开灯时使用的亮度。

网桥根据 Hub 点位的变化向 Matter 控制器上报状态。收到 Matter 开关命令后，
在 Hub 首次上报与该命令一致的开关状态之前，网桥暂不转发与目标状态相反的开关值。
