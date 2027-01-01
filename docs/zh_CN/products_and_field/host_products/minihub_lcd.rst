minihub_lcd
===========

:link_to_translation:`en:[English]`

``application/minihub_lcd/`` 是带屏 Host 产品，一个产品内可放置多块板定义，通过
``configs/sdkconfig/variants/`` 中的预设配置切换构建目标：

* 默认预设（``variants/esp32_s31_korvo1.yml``）：ESP32-S31-Korvo-1（``esp32_s31_korvo1``），
  配备 800 × 480 RGB 屏、GT1151 触摸控制器，默认使用 ``halo`` 界面风格。
* ``zx7`` 预设（``variants/zx7d00ce30s_102460.yml``）：ZX7D00CE30S-102460（``zx7d00ce30s_102460``），
  配备 1024 × 600 RGB888 屏、GT911 触摸控制器和 LEDC 背光。全部界面风格
  （``aurora`` / ``cobalt`` / ``halo`` / ``obsidian``）均按设计分辨率
  800 × 480 编写，构建时自动展开到目标面板。

两块板的硬件定义均位于 :file:`application/minihub_lcd/boards/`，构建脚本根据当前
``manifest.yml`` 中的 ``board`` 调用 ``esp_board_manager`` 生成 ``components/gen_bmgr_codes/``。
``apply_sdkconfig_variant.sh`` 切换预设时会自动删除旧的 ``sdkconfig``，避免沿用上一块板的配置；``--list`` 可查看各预设对应的板名与硬件参数。
如只需为单次构建指定板型，可在构建命令前设置环境变量 ``MINIHUB_BOARD=<board>``，无需修改 ``manifest.yml``；构建脚本同样会自动删除属于其它板的旧 ``sdkconfig``。

默认支持的功能
--------------

* **网络**：通过 Wi-Fi STA 联网。可在触摸屏上配置 Wi-Fi，也可使用
  :doc:`配网热点 </networking_and_remote_access/networking_and_routing>`。以太网与 RGB 屏共用部分引脚，不能同时启用。
* **触摸屏操作**：通过 Brookesia 界面查看设备状态、控制设备、配置规则和执行场景。
  默认风格随板型预设而定（Korvo-1 为 ``halo``，ZX7 为 ``obsidian``）。
  在 **系统** → **适配器** 中可查看版本并启用或停用带开关的适配器。
* **插件扩展**：可在触摸屏或 :doc:`Web 控制台 </quick_start/web_console>` 的
  **商店** 中安装 JSON 配置包和 JavaScript 插件。出厂不预装插件。
* **消息通信与外部访问**：与 :ref:`minihub <minihub-default-features>` 一样，默认提供
  :doc:`MQTT Broker </device_connectivity/mqtt>` （TCP 端口 1883，允许匿名连接）、:doc:`REST API </plugins_and_api/api_reference/rest_api>`、
  WebSocket 事件流和 :doc:`设备端 MCP 服务 </plugins_and_api/api_reference/mcp_api>`。
* **固件与界面升级**：默认通过外部介质暂存 :doc:`固件镜像 </products_and_field/hub_firmware_upgrade>`。
  在 **系统** → **LCD UI 更新** 中可单独更新 ``/data/ui/`` 下的
  :doc:`界面资源 </products_and_field/versions>`，重启后生效。
* **恢复出厂**：可在 Web 控制台的 **系统** 页 :ref:`恢复出厂设置 <minihub-factory-reset>`。
  默认未启用 GPIO61 恢复出厂按键。

已编入固件但出厂未启用的功能
----------------------------

* :doc:`BLE Mesh </device_connectivity/ble_mesh>`：可与 Wi-Fi STA 同时运行。在触摸屏的 **系统** → **适配器**
  或 Web 控制台的 **配置** → **适配器配置** 中启用。
* :doc:`Zigbee </device_connectivity/zigbee>`：默认使用片上射频，Wi-Fi STA 或 BLE Mesh 启用时，
  Hub 会跳过片上 Zigbee。要保留 Wi-Fi 上行，须连接 :ref:`外接 UART RCP <radios-rcp>`，
  在 ``menuconfig`` 中选择 Zigbee UART Spinel RCP 模式并重新构建。

需要重新构建的可选功能
----------------------

在 ``menuconfig`` 中启用所需功能，重新构建并烧录固件。配置入口见 :doc:`/products_and_field/kconfig_options`。

* **设备接入**：:doc:`Matter 控制器或网桥 </device_connectivity/matter>`、:ref:`Modbus <zh-modbus-config>`。
  烧录后还需启用对应适配器。
* **录像**：RTSP 录像（``CONFIG_MINIHUB_RTSP_CAM``）依赖 ``CONFIG_MINIHUB_USB_MSC``。
  使用前请确认开发板支持 USB 主机模式并接入 U 盘。
* **远程访问**：将 Hub 加入 :doc:`Tailscale 私有网络 </networking_and_remote_access/tailscale>`，或启用默认关闭的
  :doc:`ESP RainMaker </networking_and_remote_access/rainmaker>` 桥（``CONFIG_MINIHUB_RAINMAKER=y``），绑定账号后远程控制设备。

带屏产品的 ``lcd.defaults`` 关闭以太网和 Thread。启用 ``CONFIG_MINIHUB_LCD_UI``
时须关闭 ``CONFIG_MINIHUB_NET_ETH``。如需使用 Thread 边界路由器，请选用 :doc:`/products_and_field/host_products/minihub`。

构建与烧录
----------

构建配置（``board`` 与 ``features``）位于
:file:`application/minihub_lcd/manifest.yml` 。 ``manifest.yml`` 只需列出共享的
``- lcd`` ，构建时会按 ``board:`` 自动加载板级片段
``feature/lcd_<board>.defaults`` （Korvo-1 为
``feature/lcd_esp32_s31_korvo1.defaults`` ，ZX7 为
``feature/lcd_zx7d00ce30s_102460.defaults`` ），以决定分辨率、色深、背光和默认 UI 风格。
``configs/sdkconfig/variants/esp32_s31_korvo1.yml`` 与
``configs/sdkconfig/variants/zx7d00ce30s_102460.yml`` 提供各板型的
``board`` 与 ``features`` 覆盖预设。不要与 ``minihub`` 共用 ``sdkconfig`` 。

从仓库根目录执行下列命令，把 ``/dev/ttyUSB0`` 换成开发板串口，构建并完整烧录空白板。

Korvo-1（默认预设）：

.. code-block:: bash

   ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor

ZX7（切换到 ``zx7`` 预设，脚本会自动清除旧 ``sdkconfig``；用完后可恢复默认预设）：

.. code-block:: bash

   MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --list
   MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh zx7d00ce30s_102460
   ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor
   MINIHUB_APP=minihub_lcd ./tools/apply_sdkconfig_variant.sh --restore

也可以不改 ``manifest.yml``，直接用 ``MINIHUB_BOARD`` 为本次构建指定 ZX7 板型：

.. code-block:: bash

   MINIHUB_BOARD=zx7d00ce30s_102460 ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor

按 :doc:`/networking_and_remote_access/networking_and_routing` 将 Hub 连上 Wi-Fi，再通过串口日志中的 IP 地址访问 Web 控制台。
