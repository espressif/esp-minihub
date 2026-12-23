Kconfig 选项
============

:link_to_translation:`en:[English]`

``menuconfig`` 的 **MiniHub** 菜单由
``cmake/minihub_bundle/Kconfig.projbuild`` 及其引用的组件配置定义。
选项表列出 Kconfig 默认值，产品实际配置以构建结果为准。

构建配置来源与优先级
--------------------------

``tools/build_firmware.py`` 按以下顺序生成 ``SDKCONFIG_DEFAULTS``。同一选项在多个
片段中出现时，后面的默认值覆盖前面的默认值。

1. 按 ``application/APP/configs/sdkconfig/app.yml`` 的 ``features`` 展开配置片段。
   同名片段先加载仓库 ``configs/sdkconfig/`` 下的文件，再加载产品目录下的文件。
2. 按需追加协议栈、射频模式、内存和发布等配置，再加载
   ``cmake/generated/sdkconfig_stacks.gen``。
3. 先加载产品的 ``configs/sdkconfig/local.overrides``，再加载仓库根目录的
   ``configs/sdkconfig/local.overrides``。这两个文件均可省略，不要提交到 Git。

``board_manager.defaults`` 由 ``esp_board_manager`` 单独注入。构建脚本会打印
``SDKCONFIG_DEFAULTS``，但已保存的 ``sdkconfig`` 通常优先于默认值。
修改片段后，请在产品目录的 ``build/config/sdkconfig.h`` 中核对最终值。

.. minihub-features:: minihub

协议栈与射频模式
----------------

在 ``build``、``-p PORT`` 等 ESP-IDF 参数之前指定协议栈，例如
``./tools/build_firmware.py -app minihub zigbee thread build``。
未指定时，脚本从 ``zigbee`` 和 ``ble_mesh`` 开始选择。

若产品已有 ``sdkconfig``，脚本先移除其中明确关闭的协议栈，即使命令行指定了该栈；
再补入其中已启用的 Matter、Thread 和 Zigbee。请核对构建日志中的 ``stacks=``。
若日志显示 ``dropping stack``，请在 ``menuconfig`` 中启用对应选项后重新构建。

脚本还会直接改写 ``sdkconfig`` 中的协议栈、Matter 角色、RainMaker 和发布配置。
若最终列表不含 Thread，脚本会关闭 ``CONFIG_MINIHUB_THREAD_ADAPTER`` 和
``CONFIG_OPENTHREAD_ENABLED``。

Thread 和 Zigbee 可同时编入固件。射频模式在构建时选择，适配器在运行时通过设备
当前使用的 ``adapters.json`` 启用。构建 UART RCP 版本时，可设置
``MINIHUB_ZIGBEE_UART_RCP=1`` 或 ``MINIHUB_THREAD_UART_RCP=1``。选中相应协议栈后，
构建脚本应用 ``zigbee_uart_rcp.defaults`` 或 ``thread_uart_rcp.defaults`` 片段，
并更新已有 ``sdkconfig`` 中的射频选项。取消环境变量不会重置已保存的选择；
切回片上模式时，在 ``menuconfig`` 中选中 Native。射频组合和设置步骤见 :doc:`/device_connectivity/radios_and_access_overview`。

核心与内存
----------

.. minihub-kconfig:: Core

设备目录
--------

在 **Device catalog** 菜单中配置是否把类型目录编进固件。默认构建把源表写入 ``storage``，加载时再合并。

.. minihub-kconfig:: Device catalog

组网与配网
----------

.. minihub-kconfig:: Networking

.. minihub-kconfig:: Provisioning

插件
----

在 **Plugins** 菜单中配置商店、原生模块加载和 QuickJS。

.. minihub-kconfig:: Store

.. minihub-kconfig:: Modules

.. minihub-kconfig:: JS plugins

内置适配器
----------

在 **Builtin Adapters** 菜单中选择编入固件的适配器。
启用 MQTT Broker 时会同时启用本机 MQTT 客户端（``MINIHUB_MQTT_ADAPTER``），
无需单独配置。Wi-Fi 和以太网上行在 **Networking** 菜单中配置。

.. minihub-kconfig:: BLE Mesh

.. minihub-kconfig:: Matter

启用 Matter 时只能选择一种角色：``matter`` 用于控制器，``matter_bridge`` 用于桥接器。
切换角色时，构建脚本将所选角色的默认配置写入已保存的 ``sdkconfig``。见 :doc:`/device_connectivity/matter`。

.. minihub-kconfig:: MQTT broker

.. minihub-kconfig:: Modbus

.. minihub-kconfig:: RTSP camera

.. minihub-kconfig:: Thread

.. minihub-kconfig:: Zigbee

界面
----

在 **UI** 菜单中配置 LCD 和 Web 控制台。

.. minihub-kconfig:: LCD UI

.. minihub-kconfig:: Web UI

登录与 Bearer 鉴权选项位于 **UI** → **Web UI** → **Auth**。

.. minihub-kconfig:: Auth

设备端 MCP
----------

.. minihub-kconfig:: MCP

云
--

**Cloud** 菜单包含 RainMaker 和 :doc:`/networking_and_remote_access/tailscale`。

.. minihub-kconfig:: RainMaker

.. minihub-kconfig:: Tailscale

固件升级
--------

在 **Firmware update** 菜单中配置 OTA 和 Vibe Mode。分区布局见 :doc:`/products_and_field/deployment_and_production`。

.. minihub-kconfig:: OTA

.. minihub-kconfig:: Vibe Mode

外设
----

在 **Peripherals** 菜单中配置 USB 大容量存储设备。

.. minihub-kconfig:: USB MSC

产品配置要点
------------

* **版本与板型**：固件、Web 和 LCD UI 的版本见 :doc:`/products_and_field/versions`。
  ``MINIHUB_BOARD`` 是商店和升级请求中的板级 ID，不是硬件配方中的 ``board``。
* **网络与射频**：``MINIHUB_LCD_UI`` 要求关闭 ``MINIHUB_NET_ETH``。
  片上 Zigbee 或 Thread 与 Wi-Fi 的运行限制见 :doc:`/device_connectivity/radios_and_access_overview`。
  ``MINIHUB_LOCAL_MAP`` 默认关闭，启用后会向第三方服务请求定位和地图数据。
* **配网与登录**：保留 ``MINIHUB_WIFI_SSID`` 的默认值 ``YOUR_SSID``，避免将
  Wi-Fi 凭据编入应用程序镜像。``MINIHUB_WEB_LOGIN_AUTH_TOKEN`` 默认非空，
  出货前请按 :doc:`/products_and_field/security_model` 配置鉴权。
* **恢复出厂**：``MINIHUB_FACTORY_RESET_BUTTON`` 默认关闭，``minihub`` 配方在
  GPIO61 上启用此功能。清除范围见 :ref:`minihub-factory-reset`。
* **部署地址**：``MINIHUB_STORE_URL`` 默认为 ``https://minihub.espressif.com``。
  在 **商店** 中设置自定义地址时，填写服务器根地址，不要附加 ``/api/catalog``。
  插件目录合并见 :ref:`rest-store`，升级索引见 :ref:`rest-deploy-index`。
