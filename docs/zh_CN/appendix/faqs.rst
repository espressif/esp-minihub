常见问题
========

:link_to_translation:`en:[English]`

哪些改动需要重新编译 Host？
---------------------------

更换开发板、调整分区或添加未编入固件的协议栈时，需要重新构建 :doc:`Host 产品 </products_and_field/host_customization>`。
如果固件已具备所需能力，可直接在 :ref:`控制台 <zh-web-adapters>` 启用适配器或安装插件。
仅替换网页时，按 :ref:`zh-web-update` 操作。

修改出厂配置会影响已部署的设备吗？
----------------------------------

不会自动生效。例如，构建时优先选用 ``application/APP/configs/adapters.json``，
没有该文件时使用 ``configs/adapters.json``。设备运行时读取 ``/data/config/adapters.json``，
仅烧录应用程序镜像不会替换该文件。可在控制台修改适配器开关；自动化脚本应先读取完整配置，
再整体写回，见 :ref:`rest-adapter-config`。

如何只修改一台设备的参数范围？
------------------------------

在该设备的 ``props.params`` 中覆盖参数的 ``min``、``max``、``step`` 或 ``unit``。
要修改该参数在各类设备上的默认值，请修改 ``parameters.csv``。
新增类型或调整控件见 :doc:`/how_the_hub_works/device_types_and_widgets`。

厂商云集成应放在哪？
--------------------

将厂商云接口封装为 :doc:`JavaScript 插件 </plugins_and_api/store_plugins/js_javascript_plugins>`，打包为 ``.mhub``。
JSON 配置包只能向已有适配器注入配置，不能直接调用云接口。不要把厂商逻辑写入 Host Core。

.. _faq-store-install:

能直接上传 .mhub 文件安装插件吗？
---------------------------------

不能通过 ``POST /api/store/install`` 直接上传文件。Hub 按商店目录条目中的 ``url`` 下载插件。
调试本地插件时，可按 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin` 启动商店服务器，再从控制台安装。
安装失败时，见 :ref:`商店刷新与安装错误码 <zh-trouble-store>`。

.. _faq-plugin-load:

插件已安装，为什么没有新增设备？
--------------------------------

安装插件不等于注册设备。JSON 配置包由目标适配器处理，JavaScript 模块也可以只提供服务。
如果插件应当添加设备，请先检查 :ref:`插件加载日志 <zh-trouble-plugin>`，
再检查 :ref:`点位和卡片 <zh-trouble-cards>`。

.. only:: not hide_l3

   模块加载失败 (load_guard)
   -------------------------

   Host 在加载原生模块前将 ``/store/modules/ID/.load_guard`` 标记为 ``loading``。
   若加载中断且标记未清除，下次启动会跳过该模块。确认并修复加载问题后，
   用 ``POST /api/modules`` 清除标记并重载：

   .. code-block:: JSON

      { "id": "my_native", "clear_load_guard": true, "reload": true }

   检查 ``module.json`` 中的 ``abi_version`` 是否与 Host 匹配，以及模块声明的兼容范围
   是否包含当前 Core API 版本。见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

合并镜像能否用于 OTA？
----------------------

不能。工装烧录使用 ``build merge`` 生成的合并镜像；
固件 OTA 使用应用程序镜像。分别见 :doc:`/products_and_field/deployment_and_production` 和 :doc:`/products_and_field/hub_firmware_upgrade`。
