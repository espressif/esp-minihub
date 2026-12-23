Zigbee
======

:link_to_translation:`en:[English]`

MiniHub 的 Zigbee 适配器作为协调器运行，负责组建和管理 Zigbee 网络。
设备入网后，适配器按节点注册点位。向 ``adapters.zigbee.devices[]`` 添加条目不能代替入网。

构建
----

在仓库根目录打开 ``menuconfig``：

.. code-block:: bash

   ./tools/build_firmware.py --app minihub menuconfig

进入 **MiniHub → Builtin Adapters → Zigbee**，勾选 **Enable Zigbee adapter**
（``CONFIG_MINIHUB_ZIGBEE_SDK``）将 Zigbee 编入固件。不需要 Zigbee 时，取消勾选即可。

启用 Zigbee 后，在 **Zigbee IEEE 802.15.4 radio** 中选择射频模式：

* **Native** （``CONFIG_MINIHUB_ZIGBEE_RADIO_NATIVE``，默认）：使用片上射频。
  请使用以太网上行。启用 Wi-Fi STA 或 BLE Mesh 时，Host 会跳过片上 Zigbee。
* **UART Spinel RCP** （``CONFIG_MINIHUB_ZIGBEE_RADIO_UART_RCP``）：使用外接射频协处理器，
  可与 Wi-Fi STA 和 BLE Mesh 同时运行。在 **UART Spinel RCP** 子菜单中按接线配置串口和引脚。

保存并退出，重新构建固件：

.. code-block:: bash

   ./tools/build_firmware.py --app minihub build

也可用以下命令直接构建 UART RCP 版本：

.. code-block:: bash

   MINIHUB_ZIGBEE_UART_RCP=1 ./tools/build_firmware.py --app minihub zigbee build

若 ``sdkconfig`` 已明确关闭 Zigbee，须先在 ``menuconfig`` 中重新启用。
``MINIHUB_ZIGBEE_UART_RCP=1`` 会覆盖已保存的射频选择。切回片上射频时，
请取消该环境变量并在 ``menuconfig`` 中选择 **Native**。

构建选项在重新烧录固件后生效，烧录步骤见 :doc:`/quick_start/getting_started`。

UART RCP 接线与探测
-------------------

接线、默认引脚和双 RCP 要求见 :ref:`radios-rcp`。Zigbee 使用以下选项匹配板卡接线：
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_PORT``、
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_BAUD``、
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_RX_GPIO`` 和
``CONFIG_MINIHUB_ZIGBEE_RCP_UART_TX_GPIO``。

``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_WORKAROUND`` 默认开启。以下两种重试方式可独立启停：

* ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_POLL`` （默认开启）：每隔
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_POLL_INTERVAL_SEC`` 秒重试（默认 60 秒）。
* ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ`` （默认关闭）：使用独立检测引脚，
  不要使用 UART RX 或 TX。通过 ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ_GPIO``
  设置引脚（``-1`` 表示不启用中断）。默认低电平触发，也可改为高电平触发。

运行时配置
----------

1. 在 Web 控制台的 **配置** → **适配器配置** 中启用 Zigbee
   （``adapters.zigbee.enabled: true``）。使用片上射频时，先接通以太网，
   再关闭 Wi-Fi、BLE Mesh 和片上 Thread。共存条件见 :doc:`/device_connectivity/radios_and_access_overview`。
2. 等待协调器组网或恢复已有网络。若设备使用安装码，先通过下方接口写入安装码。
3. 在 **概览** 页的 Zigbee 分组中选择 **允许入网**，按设备说明让设备加入网络。
   窗口状态和互斥规则见 :ref:`radios-permit`。

REST 接口（自动化时）
---------------------

``/api/zigbee/`` 下的接口仅在启用 ``CONFIG_MINIHUB_ZIGBEE_SDK`` 时可用。
运行示例前，按 :ref:`rest-login` 设置 ``HUB`` 并取得 ``cookies.txt``。

Install code
^^^^^^^^^^^^

``POST /api/zigbee/install_code`` 接收两个十六进制字符串：

* ``ieee`` — 设备的 64 位 IEEE 地址，可带 ``0x`` 前缀，不能为零。
* ``install_code`` — 含校验码的安装码，解码后须为 8、10、14 或 18 字节。

入网窗口
^^^^^^^^

``POST /api/zigbee/permit_join`` 按 ``seconds`` 指定的秒数打开窗口，超过 254 秒按
254 秒处理。窗口已打开时，再次请求打开会被拒绝，不会延长时限。

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/zigbee/permit_join" \
     -H 'Content-Type: application/json' \
     -d '{"seconds":60}'

移除设备
^^^^^^^^

按 :ref:`radios-remove` 删除设备。若设备离线或未处理离网请求，在将它加入其他协调器前，
还需复位设备或通过设备自身的操作使其离网。

控制
----

在 **概览** 页通过设备卡片控制灯具。自动化程序可发送 ``turn_on``、``turn_off``
或 ``toggle`` 命令，也可按参数控制。以下两种请求均用于开灯，任选一种：

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/command" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"zigbee.zb_0a1b","cmd":"turn_on"}'

   curl -fsS -b cookies.txt -X POST "$HUB/api/devices/control" \
     -H 'Content-Type: application/json' \
     -d '{"device":"light","parameter":"power","value":true,"point_id":"zigbee.zb_0a1b"}'

.. _zigbee-device-info:

设备信息与插件关联
------------------

每个 Zigbee 节点对应一个点位。注册点位时，适配器将节点的 IEEE 地址写入
``props.ieee``，格式为 ``0x`` 后跟 16 位十六进制数。

设备入网后，协调器读取 Basic 集群（``0x0000``）的属性，将读到的信息写入点位：

* ``props.manufacturer``：厂商名称（``0x0004``）。
* ``props.model``：型号标识（``0x0005``）。
* ``props.sw_version`` 和 ``props.hw_version``：应用版本和硬件版本，均以十进制字符串表示。

读取失败不影响设备入网。插件若根据厂商和型号 :ref:`关联设备 <radios-owner>`，
应等到点位包含这两个字段后再匹配。

Zigbee 集群与设备参数的映射
------------------------------

适配器根据映射表确定设备类型，将 Zigbee 集群库（ZCL）的属性映射到 ``props.params``，
并将参数写入请求转换为控制命令。参数名称和界面控件由 :doc:`/how_the_hub_works/device_types_and_widgets` 定义。

默认文件（编入固件）::

   components/minihub_zigbee/config/zigbee_cluster_map.json

运行时按以下顺序加载自定义映射。若多个文件定义了相同的条目，后加载的定义优先：

* ``/store/preinstall/zigbee_cluster_map.json`` — 商店 / 出厂预装
* ``/data/config/zigbee_cluster_map.json`` — 设备上覆盖

若设备使用已有的控制命令和解码方式，可按以下步骤添加设备类型，无需修改 ``zigbee_adapter.c``：

1. 在 ``devices.csv`` / ``parameters.csv`` 增加类型与参数
2. 扩展 ``zigbee_cluster_map.json`` （或自定义映射文件）：

   * ``classify`` — 根据家庭自动化（HA）设备 ID、集群能力名称（CAP）或两者的组合确定 MiniHub 设备类型 ``type``。
   * ``attrs`` — ``cluster`` + ``attr`` → 参数名、``access``、``report``
   * ``controls`` — 参数 → ``on_off`` / ``move_to_level`` / ``write_attr``

映射表只能选择已由 C 代码实现的 ZCL 操作。目前支持开关控制（On/Off）和属性写入。
虽然映射表允许指定 Level Control 命令 ``move_to_level``，但协议栈会返回 ``NOT_SUPPORTED``。
新增 ``report`` 解码类型时，还需在协议栈或适配器中实现相应的解码逻辑。
