部署与量产
==========

:link_to_translation:`en:[English]`

空白板、切换产品或更改分区布局时，请完整烧录。通用固件可从
`MiniHub <https://minihub.espressif.com/>`_ 下载。现场只更新应用程序时，使用
:doc:`/products_and_field/hub_firmware_upgrade` 可保留用户配置和已安装插件。

发布配置
--------

``./tools/build_firmware.py -app minihub --release build`` 加载
``configs/sdkconfig/feature/release.defaults``，并改写已保存的 ``sdkconfig``，
将应用默认日志级别、最高日志级别和引导加载程序日志级别设为 Warning。
也可将 ``release`` 加入产品 ``manifest.yml`` 的 ``features``。该选项不启用安全启动或加密。

量产前请检查产品和仓库两处的 ``local.overrides`` 及最终 ``sdkconfig``，
按 :doc:`/products_and_field/security_model` 核对 Wi-Fi 凭据、Bearer 令牌和出厂适配器配置。

分区布局
--------

minihub 和 minihub_lcd 均使用 16 MB Flash：

* **外部暂存（默认）**：``minihub`` 和 ``minihub_lcd`` 各自的 ``partitions.csv``
  为 Host 分配一个 ``ota_0`` 槽（9.375 MiB）。Vibe Mode 从外部介质复制镜像。
* **内置双槽**：``application/minihub/partitions_int.csv`` 为 ``ota_0`` 和
  ``ota_1`` 各分配 6 MiB，同时缩小 ``storage`` 和 ``modstore``，并保留
  ``vibe_mode`` 工厂分区。要使用此表，在 ``minihub`` 的 ``manifest.yml`` 中用
  ``partitions_16m_int`` 替换 ``partitions_16m``，并关闭
  ``CONFIG_MINIHUB_OTA_EXTERNAL_STORAGE``。``partitions_16m_int`` 只切换分区表。
  若产品已有 ``sdkconfig``，重新构建后核对分区表文件名为 ``partitions_int.csv``，
  且外部暂存已关闭。新布局在完整烧录后生效。升级过程见 :doc:`/products_and_field/hub_firmware_upgrade`。

发布前请按所选分区表核对应用程序和两个 LittleFS 镜像的大小。各分区用途如下：

* ``nvs``：网络凭据、登录和商店设置、Zigbee 网络数据及 Vibe Mode 交接状态。
* ``otadata``：启动槽选择；
* ``phy_init``：射频初始化数据。
* ``vibe_mode``：工厂恢复镜像。参考产品将 Host 应用烧入 ``ota_0``，不写入工厂槽。
* ``fctry``：RainMaker 工厂 NVS。
* ``storage``：挂载为 ``/data``，保存配置、设备资源、Web 控制台和可选的 LCD 界面。
* ``modstore``：挂载为 ``/store``，保存模块和本地商店文件。
  已安装的 JSON 配置包保存在 ``/data/config/packs/``，见 :doc:`/how_the_hub_works/on_device_persistent_storage`。

.. _zh-factory-preinstall:

工厂预装插件
------------

在产品 ``manifest.yml`` 的 ``store_preinstall`` 中列出模块 ID。两款参考产品默认为空。
例如，预装仓库中的 JavaScript 示例：

.. code-block:: yaml

   store_preinstall:
     - color_bulb_js

在仓库根目录指定插件源码目录并重新构建：

.. code-block:: bash

   export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins"
   ./tools/build_firmware.py -app minihub --release build

预装时忽略模块清单中的 ``preinstall``。构建后，检查
``build/modstore_image/modules/color_bulb_js/`` 中是否有 ``module.json`` 和 ``main.js``，
再完整烧录或执行 ``modstore-flash``。仅在 ``build/modstore_image/files/`` 中看到
``.mhub`` 不代表已预装。

.. only:: not hide_l3

   常规 ``build`` 后的自动打包跳过原生和混合模块。原生模块的构建和加载要求见
   :doc:`/plugins_and_api/store_plugins/elf_native_plugins` 和 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

发布前检查
----------

构建后，可用 `esp-idf-sbom <https://github.com/espressif/esp-idf-sbom>`_ 生成
软件物料清单 (SBOM) 并检查依赖项的已知漏洞：

.. code-block:: bash

   pip install esp-idf-sbom
   esp-idf-sbom create -o minihub.spdx application/minihub/build/project_description.json
   esp-idf-sbom check minihub.spdx

检查结果取决于组件元数据和漏洞库。未匹配到已知漏洞不代表自有代码已通过检查。
可使用仓库的 ``.clang-tidy`` 配置和构建生成的 ``compile_commands.json`` 检查自有代码：

.. code-block:: bash

   ./tools/build_firmware.py -app minihub lint
   ./tools/build_firmware.py -app minihub build --lint

建议使用 ``idf_tools.py install esp-clang`` 安装与目标芯片兼容的工具链。

工厂烧录
--------

在仓库根目录选择一种方式，将 ``PORT`` 替换为目标板串口：

.. code-block:: bash

   # 完整烧录
   ./tools/build_firmware.py -app minihub -p PORT --release build flash

   # 生成供工装烧录的合并镜像
   ./tools/build_firmware.py -app minihub --release build merge

* ``flash`` 按 ``build/flasher_args.json`` 写入各个镜像，包括 ``storage`` 和 ``modstore``，
  不会擦除整片 Flash。需要清空原有 NVS 数据时，应在烧录前单独处理。
* ``merge`` 按同一份文件生成 ``application/minihub/build/minihub_merged.bin``。
  从地址 ``0x0`` 烧录合并镜像会覆盖原有 NVS 数据。合并镜像不能用于 OTA。

烧录已下载的部署目录时，``Firmwares/<chip>/<version>/flash_command.txt`` 里是可直接执行的
esptool 命令：``--port`` 写在 ``write_flash`` 之前（esptool v5 全局选项；不指定时 esptool 会扫描
所有串口），``--flash-mode`` / ``--flash-freq`` / ``--flash-size`` 写在 ``write_flash`` 之后。
生成该目录时传入板子串口（``gen_flash_binaries.py --port``，或 ``tools/deploy.sh --flash-port``），
否则运行前先把 ``<PORT>`` 换成实际串口。

开发时可单独烧录分区。以下命令各自独立：

.. code-block:: bash

   # 仅写入 ota_0，保留 /data 和 /store
   ./tools/build_firmware.py -app minihub -p PORT app-flash

   # 替换整个 /data，包括配置、控制台和可选的 LCD 资源
   ./tools/build_firmware.py -app minihub -p PORT storage-flash

   # 替换整个 /store，包括已安装模块
   ./tools/build_firmware.py -app minihub -p PORT modstore-flash

``app-flash`` 不切换启动槽。使用 A/B 布局时，若设备仍从 ``ota_1`` 启动，
仅更新 ``ota_0`` 不会让新固件生效。

首次配网
--------

烧录后按 :ref:`zh-web-first-login` 完成设密和配网，再 :ref:`核对适配器与设备 <zh-web-adapters>`。
使用私有部署服务器时，在 **商店** 中设置自定义 URL，或通过 :ref:`rest-store-config` 配置。
固件发布要求见 :doc:`/products_and_field/versions`。

.. _minihub-factory-reset:

恢复出厂
--------

在 **系统** 页确认 **恢复出厂**，或长按产品配置的恢复出厂按键
（``minihub`` 默认长按 BOOT 键 5 秒，使用 GPIO61）。自动化操作可向 ``POST /api/system/reset`` 发送
``{"confirm":true}``。Hub 清除以下数据后重启，不会重新格式化 LittleFS：

* 默认 ``nvs`` 分区，包括运行时保存的 Wi-Fi 凭据、商店设置和管理员密码哈希。
* ``/data/config/`` 下的 ``adapters.json``、``rules.json`` 和 ``scenes.json``。
* 启用商店时，还会清除 ``/data/config/packs/``、``/store/modules/`` 和
  ``/store/packs/``，包括通过 ``store_preinstall`` 预装到 ``/store/modules/`` 的模块。

``/data/web/``、``/data/ui/``、``/store/preinstall/`` 和 ``fctry`` 分区保留。
编入应用程序镜像的令牌和 Wi-Fi 设置不会改变。

出厂 JSON 在完整烧录后写入 ``storage``。恢复出厂删除这些文件后，重启时规则和场景为空。
固件支持 Wi-Fi STA 时，Wi-Fi 默认开启，其它内置适配器默认关闭。参考产品的出厂配置
还会开启 MQTT Broker。请重新设密、配网，并在 **配置** → **适配器配置** 中核对开关。
若需恢复随产品发布的配置或预装模块，请分别重烧 ``storage`` 或 ``modstore`` 分区。
