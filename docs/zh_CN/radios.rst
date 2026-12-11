射频与接入总览
==============

:link_to_translation:`en:[English]`

Host **静态适配器** 把射频 / IP 流量变成 Core 点位。开发者逻辑（关联、云目录、OTA
标记）由商店插件承载，写在 **同一** ``point_id`` 上。一台物理设备就是一条点；再登记
第二个点，在 Core 看来就是第二台设备。

Thread 适配器运行 OpenThread Border Router。MQTT / Modbus 只有配置块，见
:doc:`data_model`。

稀缺的是 Host SoC 上的 2.4 GHz 射频。Wi-Fi 与 BLE Mesh 可在同一颗射频上共存。
片上 Zigbee、片上 Thread 占用这颗射频（IEEE 802.15.4），不能和 Wi-Fi 或 BLE Mesh
同时启动，彼此也不能同时启动。Zigbee 或 Thread 走 **外挂 UART Spinel RCP**
（ESP32-C6 / H2 等）时不占 Host 这颗射频，可以和 Wi-Fi、BLE Mesh 同时开；两者都走
外挂 UART RCP 时，不同 UART 端口可以共存，同一个 UART 端口不能共存（启动 Zigbee，
不启动 Thread）。见 :doc:`zigbee`、:doc:`thread`。

* Wi-Fi 或 BLE Mesh 与片上 Zigbee / 片上 Thread 同时 ``enabled`` → 不启动片上的
  Zigbee 和 Thread，留下 Wi-Fi 与 BLE Mesh
* 外挂 UART RCP 的 Zigbee 与 Thread 不参与上面这条，可以和 Wi-Fi、BLE Mesh 同时启动
* 片上 Zigbee 与片上 Thread 同时 ``enabled`` （没有 Wi-Fi、没有 BLE Mesh）→
  启动 Zigbee，不启动 Thread
* Zigbee 与 Thread 都走外挂 UART RCP 且共用同一个 UART 端口 → 启动 Zigbee，不启动
  Thread；不同 UART 端口可同时启动
* 不启动的适配器不会 init / start、不产生点、不被 poll，日志有 ``radio mutex``
  WARN，且不回写 ``adapters.json``

Zigbee 与 Thread 可以一起编进固件。哪个启动由 ``adapters.json`` 里该项的
``enabled`` 决定。两个 Kconfig 选项之间没有 ``depends on`` / ``select`` 依赖。

Wi-Fi STA 是 Host 适配器（ ``adapters.wifi`` ）。以太网由 ``minihub_net_init()``
启动，本身不是适配器，也不参与射频竞争。

.. list-table::
   :header-rows: 1
   :widths: 50 50

   * - 已启用的射频组合
     - 结果
   * - Wi-Fi + BLE Mesh
     - 正常
   * - Wi-Fi + Zigbee（native）
     - **不启动 Zigbee**
   * - Wi-Fi + Zigbee（UART RCP）
     - 正常（Zigbee 在外挂芯片上）
   * - Wi-Fi + Thread（native）
     - **不启动 Thread**
   * - Wi-Fi + Thread（UART RCP）
     - 正常（Thread 在外挂芯片上）
   * - BLE Mesh + 片上 Zigbee，或 BLE Mesh + Thread（native）
     - **不启动片上 Zigbee 或片上 Thread**
   * - BLE Mesh + Zigbee / Thread（UART RCP）
     - 正常
   * - Zigbee（native）+ Thread（native）
     - **启动 Zigbee，不启动片上 Thread**
   * - 片上 Zigbee + Thread（UART RCP），或 Zigbee（UART RCP）+ 片上 Thread
     - 正常（各占一颗射频）
   * - Zigbee（UART RCP）+ Thread（UART RCP）
     - 不同 UART 端口正常；同一端口 **启动 Zigbee，不启动 Thread**
   * - Wi-Fi + BLE Mesh + 片上 Zigbee 或片上 Thread
     - **不启动片上 Zigbee / Thread**，Wi-Fi + BLE Mesh 保留

身份、关联、OTA
----------------

总览卡片不展示身份信息（``manufacturer`` / ``uuid`` / ``node_id`` 等）。
详情页展示厂商 / 型号 / 版本。关联后若插件槽 ``enabled``，卡片从射频分组移到
``props.owner`` 对应分组；命令仍走 ``point.adapter`` （射频 Host）。

.. list-table::
   :header-rows: 1
   :widths: 14 28 30 28

   * - 适配器
     - Hub 点
     - 身份（Host 写）
     - 空中升级
   * - wifi
     - **无** 设备点（STA 上行）
     - —
     - —
   * - :doc:`zigbee`
     - ``zigbee.zb_XXXX`` 一台一点
     - Basic 0x0004/0x0005 等
     - 桩（``NOT_SUPPORTED``）
   * - :doc:`ble_mesh`
     - ``ble_mesh.bm_XXXX`` 一台一点
     - Composition CID/PID/VID；
       ``uuid``
     - 桩（Firmware Update /
       BLOB）
   * - :doc:`matter`
     - ``{transport}.matter_n{node}_ep{ep}``
       **按 endpoint**
     - EP0 Basic Information；
       ``node_id``
     - CSA Provider ``0x0029`` +
       BDX
   * - :doc:`thread`
     - **无** 设备点
     - —
     - 走 Matter 点

仓库内没有任何射频演示插件：关联与 OTA 逻辑作为自己的插件作用于
同一个 ``point_id``。Thread 也不需要 —— 它的端设备就是 Matter 点，
不要做 ``thread_ota`` 插件。

关联（``props.owner``）与 OTA 就绪块（``props.ota``）都是 **插件侧约定**: Host
代码不写这两个键，也不会替插件去拉厂商目录。何时算「有固件可升」由插件自行
判断（用它自己的 ``adapters.json`` 配置项、NVS 状态或定时抓取）。插件用
``MINIHUB_PLUGIN_DIRS`` 打包，
**不要** 写进公开 Host ``store_preinstall``。

端设备 OTA REST：``POST /api/devices/ota`` （:doc:`api/host_rest`）。Hub
**自身** 固件升级是另一条路径：:doc:`ota`。

JSON 不要往 ``zigbee`` / ``matter`` / ``ble_mesh`` 的 ``devices[]`` 里编造纸面设备，
也不要给 Thread 发明设备列表。见 :doc:`plugins/develop_json`。
