点位与适配器配置
================

:link_to_translation:`en:[English]`

**一个逻辑设备对应一个点位。** 例如，厨房灯的电源和亮度是同一个点位的两个参数。
一台物理设备可以包含多个逻辑设备：Matter 控制器可为多个端点分别注册点位，
Modbus 适配器则为每条映射注册一个点位，即使一条映射包含多个寄存器。

.. contents:: 点位字段与协议配置
   :local:
   :depth: 2

点位、参数与摘要
----------------

Core 用同一个 ``minihub_point_t`` 结构表示不同类型的设备。以下是
:ref:`GET /api/points <rest-points>` 返回的一个点位示例（省略部分字段）：

.. code-block:: JSON

   {
     "point_id": "sim.js_kitchen",
     "type": "light",
     "adapter": "color_bulb_js",
     "value": "on",
     "online": true,
     "props": {
       "manufacturer": "Espressif",
       "category": "Color Bulb",
       "model": "Bulb-42",
       "sw_version": "1.2.0",
       "hw_version": "3",
       "ota": { "available": false },
       "params": {
         "power": { "value": true, "access": "RW" },
         "brightness": { "value": 80, "access": "RW", "max": 80 }
       }
     }
   }

* ``point_id`` 是 Hub 内唯一的点位 ID，通常写作 ``协议.设备``。规则和场景按完整 ID
  引用设备。迁移后若 ID 改变，需同步更新这些引用。
* ``type`` 是设备类型，决定 :doc:`类型目录 <device_widgets>` 提供哪些默认控件。
  ``adapter`` 是处理命令的适配器名，不一定与 ID 前缀相同。
* ``online`` 表示在线状态。``value`` 是字符串摘要，例如 ``"on"``，不包含全部参数。
* ``props.params`` 保存实例参数。示例中 ``brightness.value`` 是当前亮度，
  ``brightness.max`` 将这盏灯的上限设为 80，``access: "RW"`` 表示可读写。
  不要为亮度另建 ``sim.js_kitchen.brightness`` 点位。

点位 ID 最多占 63 字节，类型和摘要各 31 字节，适配器名 15 字节，均不含字符串结尾的空字符。
接口声明见 :ref:`host-c-core`。

.. figure:: ../_static/data_model/point_lifecycle.zh_CN.svg
   :alt: 状态从设备经适配器写进 props.params，用户通过概览页、规则与场景读取，命令按原路回到设备
   :width: 100%

设备属性
--------

适配器和插件可在 ``props`` 中补充设备信息。这些字段与 ``params`` 同级。

* ``manufacturer``、``model``、``sw_version``、``hw_version``：厂商、型号、软件版本和硬件版本。
  例如，Zigbee 从 Basic 簇读取设备信息，BLE Mesh 使用 Composition Data 中的 CID、PID 和 VID，
  Matter 从 Basic Information 簇读取。
* ``ieee``、``uuid``、``node_id``：分别标识 Zigbee、BLE Mesh 和 Matter 设备。
  这些协议标识不能替代命令中的 ``point_id``。
* ``category``：品类显示名，也可使用 ``product`` 或 ``product_name``。它不改变设备类型和控件。
* ``owner``：关联插件。该插件对应的适配器启用时，控制台按它分组；命令仍由原来的
  ``adapter`` 处理。
* ``ota``：终端设备的升级信息。``available`` 控制升级入口，``file``、``url``、
  ``version`` 和 ``status`` 描述镜像来源和状态，见 :ref:`rest-device-ota`。

更新属性时，注意区分替换和合并：

* ``minihub_point_set()`` 传入非空属性指针时替换整个 ``props``；传入 ``NULL`` 保留原属性。
* ``minihub_point_merge_params()`` 替换整个 ``props.params``，保留其他顶层字段。
* ``minihub_point_merge_props()`` 只替换补丁中的同名顶层字段，不递归合并。
  若补丁包含 ``params``，请提供要保留的全部参数。

JS 插件对应的接口见 :doc:`api/js_host_core`。状态变化何时通知客户端，见 :doc:`data_flow`。

.. _adapters-JSON:

``adapters.json``
-----------------

``/data/config/adapters.json`` 保存适配器配置，不是实时点位列表。
``adapters`` 下的键对应内置适配器名或插件清单中的 ``adapter``。
以下片段仅展示配置结构，不代表 :doc:`出厂默认值 <application/index>`：

.. code-block:: json

   {
     "adapters": {
       "wifi": { "enabled": true },
       "zigbee": { "enabled": false, "devices": [] },
       "mqtt_broker": { "enabled": true, "port": 1883 }
     }
   }

请将 ``enabled`` 显式设为布尔值。注册表跳过没有配置项或明确设为 ``false`` 的适配器。
省略该字段或写成字符串 ``"false"`` 不能可靠地停用适配器。部分服务（如 MQTT Broker）
还会单独检查是否为 ``true``。即使配置已启用，仍须满足构建选项和 :doc:`射频限制 <radios>`。

在 Web 控制台的 **配置** → **适配器配置** 中修改开关。通过 :ref:`rest-adapter-config`
写入时，请先读取完整文档，保留其他适配器的配置。JSON 配置包如何参与合并，见
:doc:`plugins/develop_json`。

.. only:: not hide_l3

   原生模块也使用自己的适配器键，见 :doc:`plugins/develop_elf`。

Zigbee
~~~~~~

``adapters.zigbee.devices[]`` 用于配置已有设备的映射，设备表最多容纳 16 条记录。
添加设备的步骤见 :doc:`zigbee`。

* ``point_id`` 和 ``type`` 必填。``ieee`` 是 64 位 IEEE 地址的十六进制字符串，
  可带 ``0x`` 前缀。``short_addr`` 是网络短地址，``endpoint`` 是端点号，默认 1。
* ``type`` 为 ``sensor`` 且 ``kind`` 为 ``contact`` 时，按 IAS Zone 门磁处理。
  其他 ``sensor`` 条目使用 ``caps`` 位图，默认支持温度和湿度。
  位 0–5 依次表示开关、温度、湿度、IAS Zone、电气测量和电能计量。
* 手动配置的非 ``sensor`` 条目按开关能力处理，忽略 ``kind`` 和 ``caps``。

.. _zh-ble-mesh-config:

BLE Mesh
~~~~~~~~

``adapters.ble_mesh.provision`` 指定配网策略。``uuid_filters`` 和 ``bind_models``
也可放在适配器配置的顶层，优先读取 ``provision`` 中的同名字段。

* ``uuid_filters[]`` 最多 8 条。``prefix_hex`` 或 ``hex`` 指定 UUID 前缀，
  ``offset`` 指定起始字节（0–15），偏移与前缀字节数之和不得超过 16。
  ``uuid_match_disabled`` 为 ``true`` 或没有有效过滤器时，不限制 UUID。
* ``bind_models[]`` 最多 12 条，在内置绑定集合之外追加模型。``model_id`` 可用整数或
  ``"0x1000"`` 形式的字符串，``name`` 和 ``company_id`` 可选，SIG 模型的公司 ID 默认为 ``0xFFFF``。

``devices[]`` 描述已绑定节点，设备表最多 16 条记录。每条须有 ``point_id``。
``uuid`` 为 32 个十六进制字符，``unicast`` 为单播地址，``elem_num`` 为元素数，默认 1。
能力和类型按以下顺序确定：

1. 有 ``models[]`` 时，以模型列表确定能力。条目可为整数、十六进制字符串或
   :doc:`ble_mesh` 列出的模型别名。未提供 ``type`` 时，适配器根据能力推断类型。
2. 没有 ``models[]`` 时，必须提供 ``type``，适配器根据类型查找映射能力。
3. 模型均无法识别、无法推断类型或没有映射能力时，跳过该条目。

Thread
~~~~~~

:doc:`thread` 使用 ``adapters.thread.dataset`` 保存运行数据集，不注册设备点位。
缺少有效数据集时，请先确认是否要加入已有网络。Matter over Thread 终端配置在 ``adapters.matter`` 下。

Matter
~~~~~~

``adapters.matter.devices[]`` 每项描述一个端点。``point_id`` 必填，``type`` 默认为
``light``。``node_id`` 应为十进制或带 ``0x`` 前缀的十六进制字符串；节点 1 由控制器占用。
``endpoint_id`` 为 0–65535 的整数，默认 1。``transport`` 记录连接方式，
如 ``wifi``、``ethernet`` 或 ``thread``。配网示例及容量限制见 :doc:`matter`。

MQTT
~~~~

:doc:`mqtt` 使用 ``adapters.mqtt_broker`` 指定监听端口、认证和连接限额。
设备点位由处理 MQTT 消息的插件注册。

.. _zh-modbus-config:

Modbus
~~~~~~

两款参考产品默认未启用 ``CONFIG_MINIHUB_MODBUS``。编入 Modbus 后，
将 ``adapters.modbus.enabled`` 设为 ``true``，并在 ``gateways[]`` 中配置网关和映射。
``poll_ms`` 为轮询周期，默认 2000 ms，小于 500 ms 时使用默认值。
最多配置 8 个网关，所有网关合计最多 64 条映射。

每个网关的配置如下：

* ``id`` 最多 31 字节，默认依次为 ``gw0``、``gw1`` 等。
  ``unit_id`` 是默认从站地址，默认 1。``timeout_ms`` 默认为 1000。
* ``transport`` 为 ``tcp`` （默认）或 ``rtuovertcp`` 时，``host`` 必填，
  最多 63 字节，``port`` 默认 502。``rtu_over_tcp`` 和 ``gateway`` 也表示 RTU over TCP。
* ``transport`` 为 ``rtu`` （也可写 ``rs485`` 或 ``serial``）时，配置 ``uart_port``、
  ``tx_pin``、``rx_pin`` 和 ``rts_pin``。``baudrate`` 默认 9600，``parity`` 可选
  ``none`` （默认）、``even`` 或 ``odd``，``data_bits`` 为 5–8（默认 8），``stop_bits``
  为 1 或 2（默认 1）。

每个网关下的 ``maps[]`` 将寄存器或线圈映射到点位：

* ``point_id`` 必填，``type`` 默认 ``sensor``。``unit_id`` 可覆盖网关的默认从站地址。
* ``fc`` 指定数据区：``coil`` 或 ``coils``、``discrete`` 或 ``di``、``input`` 或 ``ir``，
  其他值按保持寄存器处理。``address`` 是从 0 开始的 PDU 地址，``count`` 默认 1。
* ``datatype`` 可选 ``u16`` （默认）、``s16``、``u32``、``s32`` 或 ``f32``。
  ``scale`` 和 ``offset`` 用于读值换算，分别默认为 1 和 0。``writable`` 为 ``true`` 时允许写入。
* ``batch_as_props`` 为 ``true`` 且 ``count`` 大于 1 时，另将原始批量值写入
  ``props`` 的 ``r0`` 至 ``r31``，最多 32 项。
