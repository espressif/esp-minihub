minihub
=======

:link_to_translation:`en:[English]`

``application/minihub/`` 是默认 Host 产品，适用于 ESP32-S31-Function-Coreboard-1
（``esp32_s31_function_coreboard_1``），不带 LCD。带屏产品见 :doc:`/products_and_field/host_products/minihub_lcd`。

.. _minihub-default-features:

默认支持的功能
--------------

* **网络**：以太网和 Wi-Fi STA 可同时连接，默认 IPv4 路由优先使用以太网。
  未配置 Wi-Fi 凭据时，Hub 开启 :doc:`配网热点 </networking_and_remote_access/networking_and_routing>`。
* **设备管理与自动化**：在 :doc:`Web 控制台 </quick_start/web_console>` 查看设备状态、控制设备，
  配置本地 :doc:`规则 </local_automation/rules_engine>` 和 :doc:`场景 </local_automation/scenes>`。
* **消息通信**：内置 :doc:`MQTT Broker </device_connectivity/mqtt>`，默认监听 TCP 端口 1883，允许匿名连接。
  将 MQTT 设备显示在控制台中还需插件解析消息并注册点位。
* **插件扩展**：可从 :doc:`商店 </plugins_and_api/store_plugins/plugin_overview>` 安装 JSON 配置包和 JavaScript 插件。
  出厂不预装插件。
* **开放接口**：提供 :doc:`REST API </plugins_and_api/api_reference/rest_api>`、WebSocket 事件流和
  :doc:`设备端 MCP 服务 </plugins_and_api/api_reference/mcp_api>`。
* **存储与升级**：支持挂载 U 盘。:doc:`升级固件 </products_and_field/hub_firmware_upgrade>` 时，Hub 默认将镜像暂存到外部介质，
  重启后由 Vibe Mode 写入应用槽。改用内置双槽时，须同时切换分区表和 OTA 配置。
* **恢复出厂**：在 Web 控制台的 **系统** 页操作，或长按 BOOT 键（GPIO61）5 秒。
  清除范围见 :ref:`minihub-factory-reset`。

已编入固件但出厂未启用的功能
----------------------------

在 Web 控制台的 **配置** → **适配器配置** 中启用相应适配器并保存：

* :doc:`BLE Mesh </device_connectivity/ble_mesh>`：Hub 作为配网器，可与 Wi-Fi STA 同时运行。
* :doc:`Zigbee </device_connectivity/zigbee>`：Hub 作为协调器，默认使用片上射频。请先通过以太网连接控制台，
  关闭 Wi-Fi 和 BLE Mesh，再启用 Zigbee 并重启 Hub。若需与 Wi-Fi 或 BLE Mesh 同时运行，
  须改用 :ref:`外接 UART RCP <radios-rcp>` 并重新构建。

需要重新构建的可选功能
----------------------

在 ``menuconfig`` 中启用所需功能，重新构建并烧录固件。配置入口见 :doc:`/products_and_field/kconfig_options`。

* **设备接入**：:doc:`Thread 边界路由器 </device_connectivity/thread>`、:doc:`Matter 控制器或网桥 </device_connectivity/matter>`、
  :ref:`Modbus <zh-modbus-config>`。烧录后还需启用对应适配器。
* **录像**：启用 ``CONFIG_MINIHUB_RTSP_CAM`` 后，可将 RTSP 视频流录制到 U 盘。
* **远程访问**：将 Hub 加入 :doc:`Tailscale 私有网络 </networking_and_remote_access/tailscale>`，或启用默认关闭的
  :doc:`ESP RainMaker </networking_and_remote_access/rainmaker>` 桥（``CONFIG_MINIHUB_RAINMAKER=y``），绑定账号后远程控制设备。

构建
----

在仓库根目录执行：

.. code-block:: bash

   ./tools/build_firmware.py -app minihub build

产品配置文件见 :doc:`/products_and_field/host_products/index`，创建新产品见 :doc:`/products_and_field/host_customization`。
