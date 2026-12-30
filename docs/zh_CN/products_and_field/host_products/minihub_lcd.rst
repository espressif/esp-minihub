minihub_lcd
===========

:link_to_translation:`en:[English]`

``application/minihub_lcd/`` 是带屏 Host 产品，适用于 ESP32-S31-Korvo-1
（``esp32_s31_korvo1``），配备 800 × 480 RGB 屏和 GT1151 触摸控制器。

默认支持的功能
--------------

* **网络**：通过 Wi-Fi STA 联网。可在触摸屏上配置 Wi-Fi，也可使用
  :doc:`配网热点 </networking_and_remote_access/networking_and_routing>`。以太网与 RGB 屏共用部分引脚，不能同时启用。
* **触摸屏操作**：通过 Brookesia 界面查看设备状态、控制设备、配置规则和执行场景。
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

构建配方位于 :file:`application/minihub_lcd/configs/sdkconfig/app.yml`。
不要与 ``minihub`` 共用 ``sdkconfig``。

从仓库根目录执行下列命令，把 ``/dev/ttyUSB0`` 换成开发板串口，构建并完整烧录空白板：

.. code-block:: bash

   ./tools/build_firmware.py -app minihub_lcd -p /dev/ttyUSB0 build flash monitor

按 :doc:`/networking_and_remote_access/networking_and_routing` 将 Hub 连上 Wi-Fi，再通过串口日志中的 IP 地址访问 Web 控制台。
