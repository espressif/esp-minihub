贡献指南
========

:link_to_translation:`en:[English]`

贡献采用与仓库相同的 Apache License 2.0，见仓库根目录的 ``LICENSE``。
提交前请检查变更范围，按变更类型完成验证，并在评审说明中列出验证结果。

变更应放在哪里
--------------

.. list-table::
   :header-rows: 1
   :widths: 35 65

   * - 变更类型
     - 修改位置
   * - OEM Host 产品（板级、分区、出厂配置）
     - ``application/APP/``，见 :doc:`/products_and_field/host_products/index` 和 :doc:`/products_and_field/host_customization`。
   * - 厂商云 / 生态逻辑
     - 将商店插件源码放在 ``MINIHUB_PLUGIN_DIRS`` 指定的目录中。仓库内的演示插件放在
       ``examples/plugins/ID/``，见 :doc:`/plugins_and_api/store_plugins/plugin_overview`。
   * - 共享 Host Core 修复
     - 共享组件位于 ``components/minihub_*``，内置协议适配器位于
       ``components/minihub_protocol_adapters/``。
   * - 设备类型目录（文案 / 控件）
     - ``components/minihub_device_widget/model/*.csv``。每台设备对应一个点位，
       不按类型新增 C 结构。见 :doc:`/how_the_hub_works/device_types_and_widgets`。
   * - 面向用户的文档
     - ``docs/en/`` 和 ``docs/zh_CN/`` 下相同相对路径的 ``.rst`` 文件。

.. only:: not hide_l3

   模块 ABI 和导出符号的定义见 ``docs/module_sdk/`` 和 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

请勿提交 Wi-Fi 密码、令牌或 OEM 密钥。不要将厂商专用规则写入通用 Host 的出厂配置。

Git 工作流
----------

* **提交信息**：使用约定式提交，例如 ``feat:``、``fix:``、``docs:``。
* **分支名**：用下划线分隔单词，不使用连字符，例如 ``feature/modbus_tcp_client``。
* **作者**：使用贡献者的 Git ``user.name`` 和 ``user.email``。提交信息中不添加 AI 工具署名。

验证文档
--------

1. 同步更新中英文页面。使用 AI 助手时，按 :doc:`/plugins_and_api/developing_minihub_with_ai_assistants` 选择文档开发任务。
2. 检查 RST 标记。中文标题的下划线应至少与标题的显示宽度相同。
   行内代码中的占位符使用 ``APP`` 或 ``ID``，不要加尖括号。
3. 按 ``docs/README.md`` 准备构建环境，在仓库根目录运行：

   .. code-block:: bash

      ./tools/build_docs.sh

   仅预览中文时可运行 ``./tools/build_docs.sh zh_CN``。单语言构建也会检查
   两个语言目录中的 ``.rst`` 文件路径是否一致。
4. 在 ``docs/_build/en/html/`` 和 ``docs/_build/zh_CN/html/`` 下检查生成的页面。

GitLab 的 ``docs:html`` 任务使用同一脚本构建两种语言。Sphinx 警告会导致构建失败。

验证代码与固件
--------------

* 构建参考 Host：``./tools/build_firmware.py -app minihub build``。脚本会自动同步产品清单。
* 验证插件：按 :doc:`/plugins_and_api/store_plugins/pack_and_deploy` 打包，再按 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin` 安装并检查运行结果。
* 持续集成（CI）入口为 ``.gitlab-ci.yml``，文档构建任务定义在 ``.gitlab/ci/build_docs.yml``。

.. only:: not hide_l3

   * 编译原生模块：先通过 ``MINIHUB_PLUGIN_DIRS`` 指定含原生模块的插件目录，
     再运行 ``./tools/build_firmware.py -app minihub modules``。原生模块不作为商店包发布。
   * GitLab 的 ``build:plugin_standalone`` 任务使用
     ``python3 tools/build_plugin_standalone.py --all --no-demos --pack``，不编译 Host 工程。
   * 若变更 ELF 模块可见的 Host 符号，需更新
     ``docs/module_sdk/host_export_allowlist.json``，并按
     :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins` 中的步骤重新生成导出列表。

评审要点
--------

* 修改公开接口时，同步更新头文件和编程指南。
* 新增 ``module.json`` 字段或模块 RPC 时，更新对应的插件开发说明或 :ref:`rest-store`。
* 说明已验证的产品、板型和操作步骤，区分编译通过与设备实测。

.. only:: not hide_l3

   * ABI 升级时，同步更新 ``abi_version``、``core_api_min`` 与 ``core_api_max`` 的说明，
     并核对 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins` 中的兼容性要求。

问题反馈
--------

在项目中提交 Issue 时，请按 :ref:`故障反馈清单 <zh-trouble-report>` 提供复现信息和脱敏日志。
