MiniHub 0.1.0
=============

:link_to_translation:`en:[English]`

MiniHub Host 首次公开发布，基于 ESP-IDF 6.2，目标芯片为预览支持的 ESP32-S31。

参考产品
--------

* :doc:`/products_and_field/host_products/minihub`：``ESP32-S31-Function-Coreboard-1``，支持以太网和
  Wi-Fi STA，不带 LCD，可选配 Thread。
* :doc:`/products_and_field/host_products/minihub_lcd`：``ESP32-S31-Korvo-1``，使用 Wi-Fi STA 和触摸屏，
  默认预设不启用以太网和 Thread。支持本地配置和独立更新 LCD 界面。

主要功能
--------

* 通过 Web 控制台配置网络、管理适配器和安装商店插件。没有可用的 Wi-Fi 凭据时可通过 SoftAP 配网。
* 支持内置 MQTT Broker、本地规则和场景，可选配 BLE Mesh、Zigbee 和 Matter。
* 提供 REST API、WebSocket 事件流和设备端 MCP，支持通过 RainMaker 远程控制设备。
* 支持分别更新固件、Web 控制台和设备资源。默认固件升级使用外部介质暂存和 Vibe Mode。

构建和烧录见 :doc:`/quick_start/getting_started`。
