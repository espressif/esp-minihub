射频与接入总览
==============

:link_to_translation:`en:[English]`

Zigbee 和 BLE Mesh 适配器按节点注册点位，Matter 控制器按端点注册点位。
每个点位代表一个逻辑设备，见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。选择接入方式时，先区分设备协议与网络服务：

* :doc:`/networking_and_remote_access/networking_and_routing`：Wi-Fi STA 由 ``wifi`` 适配器启动。以太网不占用 Host 射频。
* :doc:`/device_connectivity/thread`：边界路由器在 Thread 网络与局域网之间转发 IPv6 数据包。
  :ref:`Matter over Thread 设备 <matter-over-thread>` 由 Matter 控制器管理。
* :doc:`/device_connectivity/mqtt`：内置 Broker 和环回客户端只传输消息，设备点位由插件注册。

射频组合
--------

片上 Zigbee 和片上 Thread 共用 Host 的 IEEE 802.15.4 射频，不能同时运行，
也不能与 Wi-Fi STA 或 BLE Mesh 同时运行。使用外接 UART Spinel 射频协处理器（RCP）
的协议栈不占用 Host 射频。适配器注册表按下表仲裁已编入固件且启用的适配器：

.. list-table::
   :header-rows: 1
   :widths: 50 50

   * - 已启用的适配器
     - 仲裁结果
   * - Wi-Fi STA + BLE Mesh
     - 两者均启动。
   * - Wi-Fi STA 或 BLE Mesh（任一或两者）与片上 Zigbee 或片上 Thread
     - 保留 Wi-Fi STA 和 BLE Mesh 中已启用的适配器，跳过片上 802.15.4 适配器。
   * - Wi-Fi STA 或 BLE Mesh（任一或两者）与 UART RCP Zigbee 或 UART RCP Thread
     - 允许同时启动。
   * - 片上 Zigbee 与片上 Thread，且未启用 Wi-Fi STA 和 BLE Mesh
     - 保留先注册的适配器（内置产品为 Zigbee）。
   * - 片上 Zigbee 与 UART RCP Thread，或 UART RCP Zigbee 与片上 Thread
     - 未启用 Wi-Fi STA 和 BLE Mesh 时允许两者启动；否则跳过片上适配器。
   * - UART RCP Zigbee 与 UART RCP Thread
     - 使用不同 UART 端口且各接一颗 RCP 时允许同时启动。使用同一 UART
       端口时保留先注册的适配器（内置产品为 Zigbee）。

注册表跳过适配器时会记录 ``radio mutex`` 告警，不改写 ``adapters.json``。
请按支持的组合设置 ``enabled``，不要过度依赖仲裁解决配置冲突，应在产品设计时，规划好射频的使用。
内置产品会在注册表启动适配器前，按 ``adapters.thread.enabled`` 初始化 Thread 边界路由器。

构建选项与运行时开关
--------------------

* **构建时**：Wi-Fi STA、BLE Mesh、Zigbee 和 Thread 可同时编入固件（请根据 flash 大小综合评估需要编入的协议栈）。
  Zigbee 和 Thread 分别选择片上射频（默认）或 UART RCP。更改射频模式或 UART 端口
  需要重新构建并烧录，见 :doc:`/products_and_field/kconfig_options`。
* **运行时**：在 Web 控制台的 **配置** → **适配器配置** 中设置 ``enabled`` 并保存。
  例如，使用片上 Zigbee 时，启用 ``zigbee``，关闭 ``wifi``、``ble_mesh`` 和片上
  ``thread``，通过以太网进行上行传输。若要从已运行的 Zigbee 或 BLE Mesh 切换到与其冲突的协议栈，
  保存后请重启 Hub。:doc:`软重载 </how_the_hub_works/host_architecture_and_runtime>` 可以停用适配器，但不会完全释放底层协议栈。

.. _radios-rcp:

外接 UART RCP
--------------

1. 为外接芯片（如 ESP32-C6 或 ESP32-H2）烧录兼容的 Spinel RCP 固件，参见 ESP-IDF 的
   ``examples/openthread/ot_rcp``。两板供电并共地，Host TX 接 RCP RX，Host RX 接 RCP TX。
2. Host 默认使用 UART1、460800 波特率、RX GPIO4、TX GPIO5。按板卡接线配置引脚，
   两端波特率须一致。Zigbee 和 Thread 同时外接 RCP 时，各用一颗 RCP、独立的 UART 和引脚。
3. 构建时按 :doc:`/device_connectivity/zigbee` 或 :doc:`/device_connectivity/thread` 选择 UART RCP。已有 ``sdkconfig`` 保存了
   UART RCP 选项时，仅取消环境变量不会切回片上射频，还需显式选择片上模式。

Zigbee 和 Thread 默认在启动前探测 Spinel 响应。未检测到 RCP 时，相应协议栈暂不启动，
Host 继续运行。以下两种重试方式可同时启用：

* **定时重试** （默认开启）：通过 ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_POLL_INTERVAL_SEC``
  或 ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC`` 设置间隔，默认 60 秒，范围为 5–3600 秒。
* **GPIO 中断重试** （默认关闭）：启用 ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ``
  或 ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ``，再用对应的
  ``CONFIG_MINIHUB_ZIGBEE_UART_RCP_PROBE_IRQ_GPIO`` 或 ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO``
  指定独立检测引脚。默认值 ``-1`` 不启用中断。不要使用 UART RX 或 TX 引脚。

.. _radios-permit:

打开和关闭入网窗口
------------------

在 **概览** 页的 Zigbee 或 BLE Mesh 分组中选择 **允许入网**。

* **Web 控制台**：窗口时长为 120 秒，选择 **停止入网** 可提前关闭。
* **LCD**：窗口时长为 60 秒，选择 **停止** 可提前关闭。

即使 Zigbee 使用外接 RCP，两个窗口也不能同时打开。切换协议前请先关闭当前窗口。
自动化程序可通过 :ref:`REST API <rest-radios>` 查询配网状态、打开或关闭窗口。

设备接入后的插件关联与固件升级
--------------------------------

接入 Zigbee、BLE Mesh 或 Matter 设备无需安装插件。设备接入后，插件可根据设备信息
识别支持的设备，在已有点位上添加插件关联和固件更新信息。

查看设备信息
~~~~~~~~~~~~~~

在 Web 控制台的 **概览** 页打开设备卡片，选择 **详情** 查看厂商、型号和版本。
适配器将设备标识、厂商、型号和版本写入 ``props`` 顶层字段，将设备状态和控制参数写入
``props.params``。各协议的点位 ID 和设备标识如下：

.. list-table::
   :header-rows: 1
   :widths: 18 46 36

   * - 接入方式
     - 自动生成的点位 ID
     - 节点标识
   * - :ref:`Zigbee <zigbee-device-info>`
     - ``zigbee.zb_XXXX`` （``XXXX`` 为短地址）
     - ``props.ieee``：IEEE 地址
   * - :ref:`BLE Mesh <ble-mesh-device-info>`
     - ``ble_mesh.bm_XXXX`` （``XXXX`` 为单播地址）
     - ``props.uuid``：设备 UUID
   * - :ref:`Matter <matter-device-info>`
     - ``{transport}.matter_n{node}_ep{ep}``
     - ``props.node_id``：同一节点的各端点共用的节点 ID

这三个适配器均不填写 ``props.category``。插件可通过该字段指定 **品类** 的显示名称。
Web 控制台依次使用 ``props.category``、``props.product``、``props.product_name`` 中的首个非空值。
若均为空，则显示类型目录中的名称，如 ``light`` 显示为“灯”。

.. _radios-remove:

移除已接入的设备
~~~~~~~~~~~~~~~~~~

在 Web 控制台的 **概览** 页选择设备卡片上的 **删除**。自动化程序按 :ref:`rest-login`
设置 ``HUB`` 并取得 ``cookies.txt``，通过 ``GET /api/points`` 查到实际的 ``point_id``，
再调用统一移除接口：

.. code-block:: bash

   curl -fsS -b cookies.txt -X POST "$HUB/api/points/remove" \
     -H 'Content-Type: application/json' \
     -d '{"point_id":"zigbee.zb_0a1b"}'

成功响应表示点位及其在 Host 上的持久化登记已删除。各协议的清理范围如下：

* :doc:`/device_connectivity/zigbee` 请求设备离网，然后删除 Hub 中的 NVS、配置和实时点位记录；该操作不等待
  设备确认已经离网。
* :doc:`/device_connectivity/ble_mesh` 删除 Hub 中的节点映射、配置和实时点位，并尝试从本地配网数据库移除节点；
  该操作不确认远端节点已复位。
* :doc:`/device_connectivity/matter` 删除所选端点的配置条目，并尝试解除整个 Matter 节点的配对，因此同一节点
  中仍保留配置的其他端点也可能失去连接。

.. _radios-owner:

将设备关联到插件
~~~~~~~~~~~~~~~~~~

插件将自己的适配器名称写入已有点位的 ``props.owner``，即可关联该点位。
例如，插件根据厂商和型号匹配到一盏 Zigbee 灯并关联其点位后：

* 若 ``adapters.json`` 中已启用该插件适配器，灯的卡片从 Zigbee 分组移至插件对应的分组。
* 灯的 ``point_id`` 和负责通信的 ``point.adapter`` 均不变。开关灯命令仍由 Zigbee 适配器发送。

JS 插件可用 ``host.point.mergeProps()`` 更新 ``owner``、``category`` 或 ``ota``，
保留已有的设备标识和参数。不要重新注册点位，也不要通过 :doc:`JSON 配置包 </plugins_and_api/store_plugins/json_plugins_configuration_packs>`
向 Zigbee、BLE Mesh 或 Matter 的 ``devices[]`` 添加设备，也不要为 Thread 创建设备列表。

检查并升级终端设备固件
~~~~~~~~~~~~~~~~~~~~~~~~

插件可根据 ``adapters.json`` 中的插件配置、NVS 中保存的状态或定期获取的厂商固件目录，
判断是否有适用于该设备的新固件。Host 不代查厂商固件目录。
插件将检查结果写入原点位的 ``props.ota``。当 ``props.ota.available`` 为
``true`` 时，控制台显示升级入口。显示入口并不表示适配器支持传输镜像。

* Matter 通过 OTA Provider（``0x0029``）向设备提供更新，使用 BDX 传输镜像。
  构建要求见 :doc:`/device_connectivity/matter`。
* Zigbee 和 BLE Mesh 适配器暂不支持传输固件镜像，收到升级请求时返回 ``ESP_ERR_NOT_SUPPORTED``。

通过 REST 发起升级时，向 ``POST /api/devices/ota`` 提交目标设备的 ``point_id``。
若请求未指定镜像路径或 URL，Host 优先使用 ``props.ota.file``，其次使用 ``props.ota.url``。
请求成功仅表示适配器已接受升级请求，不代表设备已完成升级。参数见 :doc:`/plugins_and_api/api_reference/rest_api`。
升级 Hub 自身固件见 :doc:`/products_and_field/hub_firmware_upgrade`。
