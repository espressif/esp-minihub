快速开始
========

:link_to_translation:`en:[English]`

以下步骤以通用产品 ``application/minihub/`` 为例，适用于配备 16 MB Flash 的
``esp32_s31_function_coreboard_1`` 开发板。准备好串口连接和可信局域网。
如需使用以太网，请将开发板接入提供 DHCP 服务的网络。

.. _minihub-toolchain-pin-zh:

准备构建环境
------------

MiniHub 需要 ESP-IDF 6.2 或更高版本。参考产品使用 ``release/v6.2`` 分支的固定修订
（``git describe`` 为 ``qa-test-full-v6.2-20261115``）。请先按
`ESP-IDF 安装指南 <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/get-started/index.html#installation>`_
准备 Python 3.10 或更高版本及系统依赖。

如果尚未安装 ESP-IDF，在 MiniHub 仓库根目录执行：

.. code-block:: bash

   git clone -b release/v6.2 https://github.com/espressif/esp-idf.git
   git -C esp-idf checkout 2b10d1278a547f5dc92efbe516144b4ae85f80cb
   git -C esp-idf submodule update --init --recursive
   ./esp-idf/install.sh esp32s31
   . ./esp-idf/export.sh

已有 ESP-IDF 时，加载对应目录下的 ``export.sh``。构建脚本优先使用 ``IDF_PATH``，
未设置时使用仓库下的 ``esp-idf/``。确认修订号与上述提交一致，再安装 PyYAML，
并初始化默认启用的设备端 MCP 所需的子模块：

.. code-block:: bash

   git -C "$IDF_PATH" rev-parse HEAD
   python3 -m pip install pyyaml
   git submodule update --init components/esp-claw

仅在构建 :doc:`Matter </device_connectivity/matter>` 时，才需将 ``ESP_MATTER_PATH`` 指向本地 ESP-Matter 仓库。

编译与烧录
----------

首次烧录或分区布局变更时，请执行完整烧录。将 ``/dev/ttyUSB0`` 替换为开发板的实际串口，
在 MiniHub 仓库根目录运行：

.. warning::

   完整烧录会覆盖 ``storage`` 和 ``modstore`` 分区中的配置、网页和已安装插件。
   在已部署的设备上操作前，请先备份需要保留的数据。

.. code-block:: bash

   ./tools/build_firmware.py -app minihub -p /dev/ttyUSB0 build flash monitor

构建脚本根据 :doc:`产品配置 </products_and_field/host_products/index>` 生成构建文件。应用程序镜像为
``application/minihub/build/minihub.bin``。烧录完成后，``monitor`` 显示串口日志。

.. only:: not hide_l3

   原生模块需单独编译，见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

.. note::

   已完整烧录过的开发板，如果产品和分区布局未变，后续可用 ``app-flash`` 只更新应用程序镜像，
   保留现有配置、网页和插件。若串口监视器仍在运行，先按 ``Ctrl+]`` 退出。

   .. code-block:: bash

      ./tools/build_firmware.py -app minihub -p /dev/ttyUSB0 build app-flash monitor

获取 Hub 地址
-------------

在串口日志中查找 ``HTTP server on port 80`` 和以下任一接口的 IPv4 地址。
``MiniHub ready`` 表示初始化完成，不代表已经获取地址。

* **以太网**：读取 ``eth ip=`` 后的地址。
* **已配置 Wi-Fi**：读取 ``wifi ip=`` 后的地址。
* **首次通过 Wi-Fi 配网**：没有可用的 Wi-Fi 凭据时，参考产品启动开放热点
  ``PROV_MiniHub``。将电脑或手机连接到该热点，读取 ``wifi_ap ip=`` 后的地址，
  通常为 ``192.168.4.1``。

在同一网络中打开 ``http://HUB/``，将 ``HUB`` 替换为所选接口的地址。
接下来，在 Web 控制台完成 :ref:`zh-web-first-login`。
如果没有获取地址或页面打不开，见 :ref:`zh-trouble-web`。
