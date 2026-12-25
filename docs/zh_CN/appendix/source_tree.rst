源码目录
========

:link_to_translation:`en:[English]`

.. contents::
   :local:
   :depth: 2

顶层目录
--------

.. list-table::
   :header-rows: 1
   :widths: 24 76

   * - 路径
     - 内容与用途
   * - ``application/``
     - 各产品的板级配置、分区表、构建选项和出厂配置。通过 ``--app APP`` 选择
       ``application/APP/``，见 :doc:`/products_and_field/host_products/index`。
   * - ``components/``
     - 各产品按需链接的共享 Core、服务和适配器。
   * - ``configs/``
     - ``minihub_manifest.yml`` 中的共享配置 ``_host_base``、``sdkconfig/`` 下的构建默认值，
       以及 ``adapters.json``、``rules.json``、``scenes.json`` 等出厂配置。
       产品专用配置放在 ``application/APP/configs/``，见 :doc:`/products_and_field/host_customization`。
   * - ``cmake/``
     - ``minihub_bundle/`` 引入组件并注册 Kconfig；``minihub_product_assets.cmake``
       选择产品配置文件和预装插件。
   * - ``tools/``
     - 开发机上使用的构建、打包和发布脚本，命令行参数见 :doc:`/products_and_field/pc_tools`。
   * - ``examples/plugins/``
     - JSON 配置包示例 ``ble_mesh_pack`` 和 JavaScript 模块示例 ``color_bulb_js``、
       ``meter_plug_js``。外部插件目录通过 ``MINIHUB_PLUGIN_DIRS`` 指定。
   * - ``docs/``
     - ``en/`` 和 ``zh_CN/`` 下的编程指南、``module_sdk/`` 下的插件 SDK 与模板，
       以及 ``_extensions/`` 和 ``_static/`` 下的构建扩展与静态资源。

``components/`` 按职责
----------------------

.. image:: ../../_static/source_tree/component_map.svg
   :align: center
   :alt: MiniHub 组件按职责分为核心与服务、设备模型与界面、商店与模块、射频、可选硬件

核心与服务
    ``minihub_core/`` 管理点位、命令和事件。``minihub_net/`` 负责网络连接，
    ``minihub_hub/`` 协调重载，``minihub_update/`` 处理固件和资源更新。
    ``minihub_agent/`` 运行设备端 Agent。``minihub_claw/`` 存放 MCP、Agent
    和 HTTP 复用仍在编译的 C 模块。

设备模型与 UI
    ``minihub_device_widget/model/`` 存放设备类型和参数源表，``minihub_web/web/``
    存放 Web 控制台源码。规则引擎和设备端 MCP 分别位于 ``minihub_rules/`` 和 ``minihub_mcp_server/``。

商店与模块
    ``minihub_store/`` 管理插件目录和安装，``minihub_module/`` 校验并加载模块，
    ``minihub_js/`` 提供 QuickJS 运行环境。

射频
    ``minihub_adapter/`` 管理适配器注册和射频仲裁。内置协议适配器位于
    ``minihub_protocol_adapters/``，见 :doc:`/device_connectivity/radios_and_access_overview`。

可选硬件
    仅在需要时编入：带屏设备的本地 UI、RTSP 拉流与录制、USB 存储挂载。

.. only:: not hide_l3

   原生模块通过 Host 导出的符号表链接，ABI 说明见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

``tools/`` 按任务分类
---------------------

构建与烧录
    ``build_firmware.py`` 调用 ``sync_host_manifest.py`` 同步产品清单，按
    ``compose_sdkconfig.py`` 解析的配置组合调用 ESP-IDF。``gen_flash_binaries.py`` 生成
    量产烧录套件，``publish_firmware.py`` 发布固件。

商店模块
    ``new_store_module.py`` 创建插件骨架。``pack_store_module.py`` 打包 ``.mhub``，
    并调用 ``sync_store_catalog.py`` 写入插件的 ``catalog.json``。``build_store_modules.py``
    可批量处理插件。``store_server.py`` 启动本地部署服务器，供 Hub 查询目录和下载文件。

.. only:: not hide_l3

   树外交叉编译与校验用 ``tools/build_plugin_standalone.py``、
   ``tools/check_plugin_sdk.py`` 和 ``tools/check_module_so_layout.py``。


生成文件
--------

请修改源文件，再运行对应脚本。手动修改的生成文件会在下次生成时被覆盖。

.. list-table::
   :header-rows: 1
   :widths: 52 48

   * - 路径
     - 生成脚本
   * - ``application/APP/main/idf_component.yml``、
       ``application/APP/main/adapters_setup.generated.c``、
       ``cmake/generated/minihub_components.cmake``
     - ``tools/sync_host_manifest.py``
   * - ``cmake/generated/sdkconfig_stacks.gen``
     - ``tools/build_firmware.py``
   * - 构建目录下的 ``ui_controls.json``；``minihub_device_widget_gen.c``
       仅在 ``CONFIG_MINIHUB_DW_EMBEDDED_CSV=y`` 时编进固件
     - ``components/minihub_device_widget/tools/gen_device_widget.py``
   * - ``components/minihub_module/include/minihub_abi_symbols.gen.h``
     - ``tools/gen_abi_contract.py``
   * - ``docs/_static/architecture/``
     - ``docs/_extensions/stage_architecture.py``

设备上的路径
------------

``storage`` 镜像包含 ``/data/config/devices.csv`` 和 ``/data/config/parameters.csv``
两份源表。Host 加载时在内存中合并两表，不会用内嵌目录覆盖源文件。
其他设备路径与分区见 :doc:`/how_the_hub_works/on_device_persistent_storage`。
