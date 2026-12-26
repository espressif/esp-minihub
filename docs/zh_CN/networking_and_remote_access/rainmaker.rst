RainMaker
=========

:link_to_translation:`en:[English]`

`ESP RainMaker <https://rainmaker.espressif.com/>`_ 桥将 Hub 注册为一个 ``Gateway`` 节点。节点包含 Hub 自身的状态设备，
以及由点位映射而来的 RainMaker 设备。云端控制通过 MiniHub 命令通道交给相应适配器执行。
RainMaker 使用独立的云端 MQTT 连接，不依赖 Hub 的 :doc:`/device_connectivity/mqtt` Broker。

构建与启动
----------

``CONFIG_MINIHUB_RAINMAKER`` 默认为 ``n``，RainMaker 桥默认关闭；未启用时组件仅编译桩实现。
产品 profile 中的 ``rainmaker`` feature 只声明 ``rainmaker.defaults`` （节点自注册与
On-Network 账号映射等 claim 设置），不会启用桥。要启用 RainMaker，任选以下一种方式：

1. 在产品保存的 ``sdkconfig`` 中开启 ``CONFIG_MINIHUB_RAINMAKER=y``（例如通过 ``menuconfig``）。
2. 构建时设置 ``MINIHUB_BUILD_RAINMAKER=1``，构建脚本会在保存的 ``sdkconfig`` 中写入
   ``CONFIG_MINIHUB_RAINMAKER=y``，并自动追加 ``rainmaker`` 加载 ``rainmaker.defaults``。

启用后可构建并烧录：

.. code-block:: bash

   MINIHUB_BUILD_RAINMAKER=1 ./tools/build_firmware.py -app minihub build

要关闭 RainMaker，在产品保存的 ``sdkconfig`` 中关闭 ``CONFIG_MINIHUB_RAINMAKER``；也可以在构建时设置
``MINIHUB_BUILD_RAINMAKER=0``，防止自动追加 ``rainmaker`` 和 ``rainmaker.defaults``。

RainMaker 在本地 Web、适配器和点位注册完成后异步启动。``MiniHub ready`` 只表示
本地服务就绪；日志出现 ``MQTT connected`` 后，桥才会接收点位事件并向云端上报。

账号绑定（仅限自测）
--------------------

.. warning::
   以下 On-Network 绑定流程仅供自测和评估。正式产品使用 RainMaker 时，请联系
   sales@espressif.com 安排节点烧录、证书与量产流程。请勿在量产中依赖 self-claim
   或未验证设备持有证明（PoP）的 On-Network 映射。

以下步骤要求启用 ``CONFIG_ESP_RMAKER_ON_NETWORK_CHAL_RESP_ENABLE`` （启用 RainMaker 时默认已启用）：

.. container:: rainmaker-flow-row

   .. container:: flow-steps

      1. 编译并烧录 Host，再按 :doc:`/networking_and_remote_access/networking_and_routing` 连接具有互联网访问能力的网络。
      2. 首次启动时等待 self-claim 完成。通过 ``RainMaker Node ID:`` 确认节点 ID，
         通过 ``MQTT connected`` 确认云端连接。
      3. 确认日志出现 ``On-Network user mapping READY``。Hub 通过 mDNS 服务
         ``_esp_rmaker_chal_resp._tcp`` 在端口 ``8081`` 提供映射服务。端口 ``80`` 仍由
         MiniHub Web 控制台使用。
      4. 将手机接入能通过 mDNS 发现 Hub 的局域网，在 ESP RainMaker App 中选择
         **On-Network** 添加设备。
      5. 映射完成后，Hub 和桥接点位出现在当前 App 账号中，On-Network 服务随即关闭。

      不要把端口 ``8081`` 暴露到不受信任的网络。

   .. only:: html

      .. raw:: html

         <div class="flow-embed">
         <iframe src="../_static/rainmaker/index.html" title="RainMaker App 添加设备流程"
                 style="display:block;width:100%;height:462px;border:0"></iframe>
         <p style="text-align:center"><a href="../_static/rainmaker/index.html" target="_blank">全屏查看</a></p>
         </div>

设备与参数映射
--------------

每个 Hub 点位对应一个 RainMaker 设备，设备名来自 ``point_id``。点位类型决定映射方式：

.. list-table::
   :header-rows: 1
   :widths: 24 35 41

   * - Hub 点位类型
     - RainMaker 设备
     - 参数与控制
   * - ``switch``
     - 标准 Switch
     - ``power`` 使用开关控制；存在于 ``props.params`` 的电压、电流、功率、电量、
       温度和故障参数只读，指示灯参数在实例未标记 ``access: "R"`` 时可写。
   * - ``light``、``light_strip``、``fan_light``
     - 标准 Lightbulb
     - ``power``、``brightness`` 以及实际存在的 ``cct``、``hue``、
       ``saturation``、``intensity``。
   * - ``sensor_temp_humidity``
     - 标准 Temperature Sensor
     - 上报温度，以及点位实际包含的湿度和其他已支持传感器参数。
   * - ``sensor`` 和其他 ``sensor_*``
     - 通用 Sensor
     - 只公开点位实际包含的湿度、CO2、PM2.5、气压、照度、接触、运动、占用、
       烟雾、防拆、漏水和电池参数。
   * - ``camera``
     - Camera
     - 可控制 ``power``，并上报只读的 ``Recording`` 状态。
   * - ``speaker``
     - Entertainment 设备
     - 映射电源、音量、静音、播放/暂停、上一首和下一首。音量在 Hub 的 0–100
       与 RainMaker 的 0–20 之间换算。
   * - 其他类型
     - ``esp.device.<type>``
     - 为 ``props.params`` 中每个实时参数建立同名 RainMaker 参数。控件和范围优先
       使用类型目录，云端写入转换为点位的通用 ``set`` 命令。

通用映射及按参数表添加的字段遵循实例级 ``access: "R"``。标准设备自带的电源等字段
使用各自的读写规则。``visible: false`` 只控制界面显示，不阻止参数映射到云端。
不要把凭据或其他敏感数据写入 ``props.params``。

RainMaker 设备结构在点位注册时建立。参数值变化会持续上报；若运行时增加或删除参数名，
应让适配器先注销再重新注册该点位，使云端设备结构重新生成。桥接设备数量受
``CONFIG_MINIHUB_MAX_POINTS`` 限制。

双向控制与状态同步
------------------

标准开关命令映射为 ``turn_on`` 或 ``turn_off``，亮度和色温分别映射为
``set_brightness`` 和 ``set_color_temp``。通用设备参数及音箱的播放、静音和音量控制
通过 ``set`` 写入。云端显示控件并不表示适配器支持相应命令。

命令提交成功后，桥通常先回显云端值，最终状态以点位更新为准。音箱播放控制不回显操作指令，
而是从点位读取播放状态。

MQTT 首次连接或重连时，桥会重新读取完整点位列表，删除已经不存在的云端设备，补充新点位，
并上报当前值。在线期间，``point.registered``、``point.unregistered`` 和
``point.updated`` 事件驱动增删和状态更新。短时间内连续增删点位时，设备结构上报按约
1 秒合并；参数值上报不受影响。

Hub 状态与远程操作
------------------

RainMaker 节点还包含 ``MiniHub Gateway`` 设备。它公开固件版本，并每 60 秒更新网络接口、
IP 地址、运行时间、空闲堆、空闲 PSRAM 和已桥接设备数。``Reboot`` 是可写触发器，
会立即重启 Hub。给 RainMaker 账号授权时，应将该远程管理能力一并纳入权限评估。

云端 OTA
--------

RainMaker OTA 使用 ESP RainMaker 的参数式 OTA，并接入 MiniHub 的统一 OTA 状态。
``GET /api/ota`` 中的 ``source`` 为 ``rainmaker`` 时，表示当前升级来自该通道。
本地升级正在进行或只有一个应用程序分区时，Hub 会拒绝 RainMaker OTA。
其他升级方式见 :doc:`/products_and_field/hub_firmware_upgrade`。

生产与存储边界
--------------

RainMaker 的 node ID、claim 数据和 MQTT 凭据保存在 ``fctry`` NVS 分区
（``CONFIG_ESP_RMAKER_FACTORY_PARTITION_NAME``），参考
:src:`application/minihub/partitions.csv`。在通用固件中，该分区为 40 KiB。
量产烧录、证书、账号归属和恢复策略需统一设计，改分区表后须整片烧录，详见 :doc:`/products_and_field/deployment_and_production`。
