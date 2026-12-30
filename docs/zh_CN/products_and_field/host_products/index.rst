Host 产品
=========

:link_to_translation:`en:[English]`

每个 Host 产品都是 ``application/`` 下的独立 ESP-IDF 工程。参考产品均提供 Web 控制台：

* :doc:`/products_and_field/host_products/minihub` （ESP32-S31-Function-Coreboard-1）：支持以太网和 Wi-Fi，不带屏幕。
  使用片上 Zigbee 或 Thread 时，请通过以太网接入局域网。
* :doc:`/products_and_field/host_products/minihub_lcd` （ESP32-S31-Korvo-1 与 ZX7D00CE30S-102460）：
  通过 Wi-Fi 联网，也可直接在触摸屏上管理设备；两块板通过产品内 ``variants/`` 配方切换。

.. toctree::
   :hidden:
   :maxdepth: 1

   /products_and_field/host_products/minihub
   /products_and_field/host_products/minihub_lcd

首次构建时，若未指定协议栈且无本地配置覆盖，参考产品均编入 Zigbee 和 BLE Mesh，
但出厂 ``adapters.json`` 只启用 Wi-Fi 和 MQTT Broker。启用其他适配器前，请核对
:doc:`射频组合 </device_connectivity/radios_and_access_overview>`。

使用 ``tools/build_firmware.py`` 构建时，用 ``-app APP`` 指定产品目录名。
该选项优先于环境变量 ``MINIHUB_APP``。两者均未指定时，默认构建 ``minihub``。
构建步骤见 :doc:`/quick_start/getting_started`。

产品配置文件
------------

以下路径均相对于 ``application/APP/``：

* ``manifest.yml``：用 ``board`` 指定板型，用 ``features`` 指定配置片段及其加载顺序。
  配置优先级见 :doc:`/products_and_field/kconfig_options`。
* ``manifest.yml``：指定组件依赖、要注册的适配器和预装插件列表（``store_preinstall``）。
  请修改产品清单，不要直接编辑构建时生成的文件。
* ``configs/adapters.json``：设置适配器的出厂启用状态和参数，见 :ref:`adapters-JSON`。
* ``configs/rules.json`` 和 ``configs/scenes.json``：设置出厂规则和场景。
  参考产品均使用仓库根目录 ``configs/`` 下的同名文件。
* ``partitions.csv``：默认分区表。切换布局时，须同步调整分区表和 OTA 配置，见 :doc:`/products_and_field/deployment_and_production`。

若产品目录中缺少上述任一 JSON 文件，构建脚本会从仓库根目录的 ``configs/`` 读取同名文件。

创建产品、添加产品代码或定制界面见 :doc:`/products_and_field/host_customization`。
