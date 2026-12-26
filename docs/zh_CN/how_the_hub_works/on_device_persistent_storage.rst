设备上的持久化存储
==================

:link_to_translation:`en:[English]`

点位注册表、事件队列和点位历史只保存在内存中。重启后，适配器和插件根据设备清单、
协议栈记录或重新发现的设备注册点位。需要跨重启保留的配置应写入文件系统或 NVS。

两个文件系统
------------

* ``storage`` 挂载到 ``/data``，保存 Hub 配置、JSON 配置包、类型目录和界面资源。
* ``modstore`` 挂载到 ``/store``，保存已安装的模块、本地安装包和产品预置文件。

构建 ``storage`` 镜像时，优先选用 ``application/APP/configs/`` 下的出厂 JSON，
缺少的文件从仓库 ``configs/`` 补齐。运行时缺少文件不等于恢复出厂版本。
仅烧录应用镜像不会替换这两个文件系统；重烧对应的 LittleFS 镜像会覆盖整个分区。
清除和保留的内容见 :ref:`minihub-factory-reset`。

配置与设备清单
--------------

以下路径相对于 ``/data/config/``，路径常量见 :src:`components/minihub_config/include/minihub_paths.h`。

.. list-table::
   :header-rows: 1
   :widths: 36 64

   * - 路径
     - 内容
   * - ``adapters.json``
     - 适配器开关、设备清单和协议配置，见 :ref:`adapters-JSON`。
   * - ``rules.json``、``scenes.json``
     - :doc:`规则 </local_automation/rules_engine>` 和 :doc:`场景 </local_automation/scenes>` 的定义，不保存执行进度。
   * - ``devices.csv``、``parameters.csv``
     - :doc:`类型目录 </how_the_hub_works/device_types_and_widgets>` 的源表，运行时按参数名合并到内存中。
   * - ``devices_temp.csv``、``parameters_temp.csv``
     - 上传的源表副本，用于排查合并失败。
   * - ``packs/``
     - 已安装的 :doc:`JSON 配置包 </plugins_and_api/store_plugins/json_plugins_configuration_packs>`，加载时合入适配器配置。
   * - ``product_params/``
     - Zigbee 和 BLE Mesh 等产品参数。先加载 ``/store/preinstall/product_params/``，再加载此目录。

插件可以在自己的适配器配置中保存设备清单、会话或设备标识，也可以使用私有存储。
导出配置或提供排障信息前，请按 :doc:`/products_and_field/security_model` 删除凭据和个人信息。

界面资源与模块
--------------

* ``/data/web/``：Web 控制台。设备 SVG 图标位于 ``/data/images/devices/``。
* ``/data/ui/``：带屏产品的 LCD 界面及资源。共享字体和图标位于 ``/data/ui/shared/``，
  打包风格位于 ``/data/ui/styles/``。设备 PNG 图标位于 ``/data/ui/shared/images/devices/``。
* ``/data/tmp/``：临时文件，不适合保存需要持久化的状态。
* ``/store/modules/ID/``：安装后解包的模块。JS 模块包含 ``module.json``、``main.js``
  和可选的 ``web/``。通过 ``store_preinstall`` 预装的模块也在此目录。
* ``/store/files/``：本地商店的安装包。存在 ``.mhub`` 文件不表示已安装。
* ``/store/preinstall/``：产品预置文件，恢复出厂后保留。此目录与预装模块清单不同。
* ``/store/packs/``：旧版配置包目录，当前版本将配置包安装到 ``/data/config/packs/``。

NVS 与其他分区
--------------

以下命名空间位于默认 ``nvs`` 分区：

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 命名空间
     - 内容
   * - ``minihub_wifi``
     - Wi-Fi STA 凭据（SSID 与密码）；见 :doc:`/networking_and_remote_access/networking_and_routing`。
   * - ``mh_net``
     - Wi-Fi / 以太网接口的 DHCP 或静态 IP 配置；见 :doc:`/networking_and_remote_access/networking_and_routing`。
   * - ``minihub_ts``
     - Tailscale（MicroLink 版）启用标志、主机名与可选 auth key；见
       :doc:`/networking_and_remote_access/tailscale`、:doc:`/products_and_field/security_model`。
   * - ``minihub``
     - Web 控制台密码哈希、时区，以及 Vibe 的设备选择、
       待确认、结果、SHA 等状态键。
   * - ``mh_store``
     - 自定义 Store 基址与是否禁用默认源的标志。
   * - ``zb_map`` / ``bm_map``
     - Zigbee 与 BLE Mesh 的设备映射表（点位 ID、类型、地址等），不含协议栈的绑定信息。

``fctry`` 是独立的 NVS 分区，用于保存 RainMaker 的出厂数据。应用槽、启动选择和
维护分区的用途见 :doc:`/products_and_field/deployment_and_production`，镜像暂存与写入流程见 :doc:`/products_and_field/hub_firmware_upgrade`。
