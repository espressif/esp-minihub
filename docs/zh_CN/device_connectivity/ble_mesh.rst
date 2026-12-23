BLE Mesh
========

:link_to_translation:`en:[English]`

MiniHub 作为 BLE Mesh 配网器（Provisioner）将节点加入 Mesh 网络、绑定模型并同步状态。
每个可识别的节点对应一个点位。BLE Mesh 配网与通过 BLE 为 Matter 设备配网是不同的操作。

构建
----

启用 ``CONFIG_MINIHUB_BLE_MESH_SDK``。要显式选择 BLE Mesh 协议栈，执行：

.. code-block:: bash

   ./tools/build_firmware.py --app minihub ble_mesh build

共存
----

BLE Mesh 可与 Wi-Fi STA 同时运行。若还需运行 Zigbee 或 Thread，须为相应协议栈配置
外接 UART RCP，见 :doc:`/device_connectivity/radios_and_access_overview`。Zigbee 入网窗口与 BLE Mesh 配网窗口仍然互斥。

运行时配置
----------

在 Web 控制台的 **配置** → **适配器配置** 中启用 BLE Mesh
（``adapters.ble_mesh.enabled: true``）。在 **概览** 页的 BLE Mesh 分组中选择
**允许入网**，让待配网设备进入未配网状态。窗口状态见 :ref:`radios-permit`。

设备筛选、模型绑定和已绑定节点的配置见 :ref:`BLE Mesh 适配器配置 <zh-ble-mesh-config>`。
JSON 配置包可补充设备筛选和模型绑定的默认设置，示例见 :src:`examples/plugins/ble_mesh_pack`。
不要通过配置包向 ``devices[]`` 添加节点。

能力映射表
----------

构建时，``components/minihub_ble_mesh/config/ble_mesh_map.json`` 会编入固件。
该文件使用 ``models[]``、``classify[]``、``params[]``、``controls[]`` 和
``sensors[]`` 描述映射，并使用参数目录中的标准参数名。BLE Mesh 适配器会使用
上述五个区域完成设备识别、分类、参数初始化、控制和状态解码。

适配器先从节点的组成数据（Composition Data）取得模型列表，
并将模型 ID 转换为能力；再根据能力及 Sensor Property ID 选择设备类型并建立
``props.params``。控制和上报沿同一组标准参数反向或正向转换。

.. list-table:: BLE Mesh 运行时使用的映射字段
   :header-rows: 1
   :widths: 14 23 41 22

   * - JSON 区域
     - 当前生效的字段
     - 字段如何组合并产生结果
     - 当前限制或补充
   * - ``models[]``
     - ``id``、``cap``、``also``、``client``、``get``、``alias``
     - ``id`` 是节点组成数据中的 Model ID，``cap`` 是该模型对应的能力。
       ``also`` 补充同时具备的能力；``client`` 和 ``get`` 指定绑定及读取状态所需的
       客户端模型和 Get 操作；``alias`` 是 ``devices[].models[]`` 可使用的公开名称。
     - 未出现在表中的模型不会产生能力，也不会自动进入绑定和读取流程。
   * - ``classify[]``
     - ``type``、``priority``、``any_caps``、``all_props``、``any_props``
     - 规则把 ``models[]`` 得到的能力和节点公布的 Sensor Property ID 组合成点位
       ``type``。规则同时匹配时，``priority`` 较高者优先。
     - 没有任何规则匹配时，只记录日志并增加未分类节点计数，不注册点位。
   * - ``params[]``
     - ``cap``、``prop``、``param``、``access``、``init``
     - ``cap`` 或 ``prop`` 将设备能力或 Sensor Property ID 对应到标准参数
       ``param``。参数还必须属于所选 ``type`` 的参数目录，才会以 ``init`` 初值和
       ``access`` 访问属性加入 ``props.params``。
     - 映射表不能凭空增加节点没有提供的模型或传感器属性。
   * - ``controls[]``
     - ``param``、``kind``、``model``、``fallback``、``field``
     - ``param`` 选择 MiniHub 参数；其余字段选择写入函数、目标服务端模型和协议
       字段。首选 ``model`` 不可用时可使用 ``fallback``，例如在 Lightness 与
       Generic Level 之间回退。
     - 只能使用适配器已实现的写入函数。
   * - ``sensors[]``
     - ``property``、``param``、``size``、``signed``、``scale``、``unknown``、
       ``bool_threshold``、``min``、``max``
     - ``property`` 是 Sensor Property ID，``param`` 是目标标准参数。其余字段定义
       原始字节长度、符号、缩放、未知值、布尔阈值和取值范围，解码结果写入
       ``props.params``。
     - 字节长度和特殊值必须符合对应的 Bluetooth SIG Sensor Property 定义。
   * - ``report``
     - ``group``、``period_s``、``retransmit_count``、``retransmit_ms``、``ttl``
     - 配置节点 Publication 和 Hub 本地客户端模型订阅，用于主动状态上报。
     - 只有加载了有效配置后，Hub 才会配置 Publication 和订阅状态组。

映射表决定要绑定的模型、需要绑定应用密钥（AppKey）的客户端模型、参数初始值和控制命令。
对于适配器已有读写实现且参数目录已定义的模型，可通过修改 JSON 增加设备类型，无需修改固件代码。
``provision.bind_models`` 指定的是额外的绑定项。配置包可通过该字段追加厂商模型，不会替换内置模型。

OEM 不重编也能覆盖这张表：把同样结构的文件放在
``/store/preinstall/ble_mesh_map.json`` （modstore 镜像）或
``/data/config/ble_mesh_map.json`` （storage 分区）。按上述顺序加载时，后加载的文件仅覆盖其中列出的条目。
有效的 ``report`` 配置会替换原有上报设置；省略该配置或配置无效时保留原设置。

``tools/test_ble_mesh_map.py`` 检查映射表与控件目录、适配器使用的控制字段、公开的模型名称
以及蓝牙 SIG 规定的特征值长度是否一致。发现不一致时，脚本会报错。
``tools/test_capability_map.py`` 还检查 JSON 结构及标准参数名；它不代替 BLE Mesh
专用的运行时一致性检查。

设备类型
--------

内置 ``classify[]`` 按优先级匹配节点：

* **传感器**：按 Sensor Property ID 匹配 ``sensor_temp_humidity``、``sensor_air_quality``、
  ``sensor_illuminance``、``sensor_occupancy`` 或 ``sensor_motion``。例如，温湿度传感器
  须同时提供湿度（``0x0076``）和温度（``0x004F`` 或 ``0x0075``）。
* **灯** （``light``）：具有 Lightness、CTL、HSL 或 Level 能力之一。
* **开关** （``switch``）：具有 OnOff 能力且未匹配更高优先级的规则。

以下参数或设备类型不受当前 BLE Mesh 适配器支持：

* ``intensity`` — 类型目录中的 ``light`` 包含此参数，但 Mesh 照明模型没有对应的控制命令。
  适配器不会初始化此参数，写入时返回 ``ESP_ERR_NOT_SUPPORTED``。
* ``sensor_contact``、``sensor_smoke``、``sensor_tamper``、``sensor_water``、
  ``pm25`` 和 ``speaker`` — 内置映射未定义这些类型或参数的处理规则。
* ``battery`` — 映射表尚未包含 Generic Battery 模型。

状态同步
--------

Hub 不会周期性查询 BLE Mesh 节点的状态。收到节点响应或主动上报前，界面可能显示映射表中的
``init`` 初始值，不能据此判断设备的实际状态。

* **首次绑定后**：Hub 根据映射表中的 ``client`` 和 ``get`` 向已绑定的模型发送 Get 请求。对于 Sensor Server，
  Hub 先请求传感器描述符，再发送 Sensor Get 读取所有传感器属性。
* **Hub 重启后**：Hub 根据 NVS 中保存的模型绑定记录重新读取状态。
  已保存传感器属性 ID 时，Hub 直接发送 Sensor Get，不再请求描述符。
* **运行期间**：Hub 根据 Set 响应或节点主动上报的状态更新点位。例如，用户按下墙面开关后，
  Hub 收到 OnOff Status 消息即可更新开关状态，无需另发 Get 请求。

主动上报配置
^^^^^^^^^^^^

Hub 的客户端模型订阅 ``report.group`` 指定的组地址。节点完成模型绑定后，Hub 发送
Config Model Publication Set，配置节点向该组地址发布状态。
首次启用 ``report`` 时，请对已入网的节点重新配网，或向这些节点补发该消息。
仅重启 Hub 不会更新节点的发布配置。

``ble_mesh_map.json`` 中的默认配置如下：

.. code-block:: json

   {
     "report": { "group": "0xC001", "period_s": 30, "retransmit_count": 2,
                 "retransmit_ms": 200, "ttl": 3 }
   }

如果各配置层均未提供有效的 ``report``，Hub 不配置节点发布，也不订阅状态组，仅通过 Get 和 Set 的响应同步状态。

字段取值：

* ``period_s`` — ``0`` 关闭周期发布。非零值必须能用 1–63 个步长精确表示，
  步长为 1 秒、10 秒或 600 秒。例如，70 秒有效，64 秒无效。
* ``group`` — 必须是组地址。
* ``retransmit_count`` — 重传次数，取 0–7。启用重传时，``retransmit_ms`` 须为 50 的正整数倍。
* ``ttl`` — 取 0–127；255 表示沿用节点自己的默认值。

若模型返回“发布参数无效”，Hub 会将周期设为 0 后重试一次。重试成功后，该模型仍可在状态变化时发布消息。

REST 接口（自动化时）
---------------------

配网窗口
^^^^^^^^

``POST /api/ble_mesh/permit_provision`` 仅在编入 BLE Mesh 时可用。
若协议栈尚未运行，打开窗口会尝试启动协议栈。设置 ``seconds: 0`` 会关闭窗口并中止正在进行的配网。

若窗口到期时仍有设备正在配网，Hub 会将窗口延长 30 秒，且只延长一次。
若延长后配网仍未完成，Hub 将中止配网并关闭窗口。例如，``seconds`` 为 60 时，窗口最长可保持打开约 90 秒。

运行示例前，按 :ref:`rest-login` 设置 ``HUB`` 并取得 ``cookies.txt``。

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/ble_mesh/permit_provision" \
     -H 'Content-Type: application/json' \
     -d '{"seconds":60}'

移除设备
^^^^^^^^

按 :ref:`radios-remove` 删除节点。Hub 会尝试清理本地配网数据库，成功响应不代表
远端节点已复位。若要将节点加入其他 Mesh 网络，请按设备说明复位节点。

射频 / 配网状态
^^^^^^^^^^^^^^^^

即使未编入 BLE Mesh，也可查询 ``GET /api/radio/provision``。
``ble_mesh_available`` 表示固件是否包含 BLE Mesh，``ble_mesh_running`` 表示协议栈是否运行。
``ble_mesh_provisioning`` 在配网窗口打开期间也为 ``true``，不能据此判断已有节点开始配网。

控制
----

节点绑定后，用 ``POST /api/command`` 与 Hub ``point_id`` 控制（OnOff 模型：
``turn_on`` / ``turn_off`` / ``toggle`` ）。见 :doc:`/plugins_and_api/api_reference/rest_api`。

.. _ble-mesh-device-info:

设备信息与插件关联
------------------

每个 BLE Mesh 节点对应一个点位。注册点位时，若已获取设备 UUID，适配器将其写入
``props.uuid``，格式为 32 位十六进制字符串，不含 ``0x`` 前缀。

节点组成数据（Composition Data Page 0）中的厂商标识（CID）非零时，适配器还会写入以下字段：

* ``props.manufacturer``：CID 为 ``0x02E5`` 时写入 ``Espressif``，其他非零值写为 ``0xNNNN``。
* ``props.model``：产品标识（PID），格式为 ``0xNNNN``。
* ``props.sw_version``：版本标识（VID），格式为 ``0xNNNN``。

插件可根据设备 UUID 或厂商和产品标识 :ref:`关联设备 <radios-owner>`。
