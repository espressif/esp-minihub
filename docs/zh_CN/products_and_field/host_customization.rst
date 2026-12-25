Host 二次开发
=============

:link_to_translation:`en:[English]`

自定义产品放在 ``application/`` 下，与其它产品共用 ``components/`` 中的 Core 和适配器。
产品目录和配置文件的作用见 :doc:`/products_and_field/host_products/index`。

分步示例：创建 ``myhub``
------------------------

1. **复制产品源文件**

   在仓库根目录执行以下命令。示例从当前提交提取 :doc:`/products_and_field/host_products/minihub`，
   不复制本地配置、构建产物或未提交的修改。

   .. code-block:: bash

      mkdir application/myhub && git archive HEAD:application/minihub | tar -x -C application/myhub

   将 ``application/myhub/CMakeLists.txt`` 中的 ``project(minihub)`` 改为
   ``project(myhub)``。保留 ``minihub_import.cmake`` 和 ``minihub_register_kconfig()``。
   产品发布后请保持项目名不变。使用外部暂存时，Host 会拒绝项目名不同的 OTA 镜像。

2. **选择板型和构建特性**

   编辑 ``application/myhub/configs/sdkconfig/app.yml``。``board`` 指定
   ``esp_board_manager`` 使用的板型。保留 ``features`` 中的 ``board``，并在
   ``configs/sdkconfig/feature/board.defaults`` 中将 ``CONFIG_MINIHUB_BOARD``
   设为产品的板级 ID。商店和升级请求使用此 ID，留空时不发送 ``board`` 参数。

   按硬件选择网络、分区和外设特性。协议栈和射频模式见 :doc:`/products_and_field/kconfig_options`、:doc:`/device_connectivity/radios_and_access_overview`。
   修改分区布局后，核对生成的 ``sdkconfig`` 中的分区表文件名及 OTA 选项。

3. **调整产品清单**

   在 ``application/myhub/manifest.yml`` 中保留 ``extends: _host_base``，
   按需调整组件依赖、板型和分区表元数据。只改清单中的 ``board`` 或
   ``partition_table`` 不会切换构建配方。默认 ``store_preinstall: []`` 不预装插件，
   预装步骤见 :doc:`/products_and_field/deployment_and_production`。

4. **设置出厂配置**

   在 ``application/myhub/configs/adapters.json`` 中设置各适配器的 ``enabled``。
   编入协议栈并不等于启动适配器。按需添加 ``rules.json`` 和 ``scenes.json``，
   覆盖仓库的默认规则和场景。设备类型和控件由 :doc:`/how_the_hub_works/device_types_and_widgets` 中的目录定义。

5. **添加产品代码（可选）**

   将源文件放入 ``application/myhub/main/``，在该目录的 ``CMakeLists.txt`` 中
   加入 ``SRCS``，也可创建产品专用组件。点位、命令路由、适配器和网络接口见
   :doc:`/plugins_and_api/api_reference/host_c_api`。

6. **编译烧录**

   .. code-block:: bash

      ./tools/build_firmware.py -app myhub -p PORT build flash monitor

   将 ``PORT`` 替换为开发板串口。首次配网、登录和单独烧录应用的注意事项见 :doc:`/products_and_field/deployment_and_production`。

切换构建配置（可选）
--------------------

同一产品的多个版本共用代码和产品清单，但板型或外设配置不同时，可以为每个版本保存一份构建配方。
如果只维护一个版本，直接编辑 ``app.yml`` 即可。

例如，产品 ``myhub`` 有三种配置：``app1``、``app2`` 和 ``app3``。将 ``app.yml`` 复制三份，
按下列文件名放入 ``variants/`` 目录，再按各版本的硬件调整每份配方中的 ``board`` 和 ``features``。

.. code-block:: text

   application/myhub/configs/sdkconfig/
   ├── app.yml             # 构建时读取的当前配方
   └── variants/
       ├── app1.yml
       ├── app2.yml
       ├── app3.yml
       └── default.yml     # 可选，供 --restore 使用

.. warning::

   恢复和切换配方都会覆盖整个 ``app.yml``，不会自动备份。若修改过 ``app.yml``，请先将修改保存到
   ``variants/`` 下对应的配方文件中。

**完整切换并重新构建（推荐）**

从 ``app1`` 切换到 ``app2`` 时，建议先备份并移走旧的 ``sdkconfig``，避免沿用上一次构建的选项。
产品目录和仓库根目录下的 ``configs/sdkconfig/local.overrides`` 仍会生效。
请检查这两个文件，注释掉不再需要的覆盖项。配置优先级见 :doc:`/products_and_field/kconfig_options`。

在仓库根目录执行：

.. code-block:: bash

   # 备份旧配置，首次构建时跳过
   if [ -f application/myhub/sdkconfig ]; then
       mv application/myhub/sdkconfig "application/myhub/sdkconfig.$(date +%Y%m%d_%H%M%S).bak"
   fi &&
   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh app2 && \
       ./tools/build_firmware.py -app myhub build

``myhub`` 是产品目录名，``app2`` 是配方文件名，不带 ``.yml`` 后缀。
切换脚本将 ``variants/app2.yml`` 复制为 ``app.yml``。要使用其他配方，将 ``app2`` 换成
``app1`` 或 ``app3`` 即可。

**恢复默认配方（可选）**

直接切换配方无需先执行 ``--restore``。要按默认配方重新构建，将上述命令中的 ``app2``
替换为 ``--restore`` 即可。若只需恢复 ``app.yml``，执行：

.. code-block:: bash

   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh --restore

``--restore`` 将 ``variants/default.yml`` 复制为 ``app.yml``，不重置 ``sdkconfig``，
也不恢复上一次使用的配方。

板级配置
--------

自定义板型可放在 ``application/myhub/boards/`` 下。构建脚本根据 ``app.yml`` 中的
``board`` 调用 ``esp_board_manager``，生成 ``components/gen_bmgr_codes/``。
不要手工修改生成文件。若需手动生成，在产品目录下执行：

.. code-block:: bash

   idf.py bmgr -c ./boards -b BOARD_NAME

以太网与参考板的 RGB LCD 共用引脚。启用 ``CONFIG_MINIHUB_LCD_UI`` 前须关闭
``CONFIG_MINIHUB_NET_ETH``。带屏产品需要额外的显示和触控组件，请以 :doc:`/products_and_field/host_products/minihub_lcd`
为模板创建独立产品，仅切换 ``minihub`` 的构建配方无法引入这些依赖。

自定义 Web 和 LCD 界面
-----------------------

**Web 控制台**：将 ``CONFIG_MINIHUB_CUSTOM_WEB_SRC`` 设为自定义目录，例如
``application/myhub/web``。该目录替代默认资源树，不会与默认文件合并。详见 :doc:`/quick_start/web_console`。

**LCD 界面**：启用 ``CONFIG_MINIHUB_LCD_UI`` 后，构建按 ``MINIHUB_LCD_UI_PACK_*`` 把
``components/minihub_lcd/ui_styles/`` 中的风格写入 ``storage`` 镜像。打包后的风格位于
``/data/ui/styles/``，共享资源位于 ``/data/ui/shared/``。``/data/ui/active.json``
记录 ``MINIHUB_LCD_UI_DEFAULT_*`` 指定的默认风格。设备启动时先读 ``active.json``，
再从当前风格目录加载 ``root.json``：

* ``assets`` 按顺序列出主题、图标、模板、屏幕和 ``flows/main.json``。
  新增屏幕时，将文件加入 ``assets``，并在流程中配置导航。
* ``variants`` 根据界面语言加载相应的文案。中文显示还需要
  ``/data/ui/shared/fonts/minihub_sc.otf``。

修改布局时，保留该风格 ``ui_contract.json`` 规定的视图路径和动作名。在仓库根目录运行
``python3 tools/test_lcd_ui_contract.py`` 检查兼容性。该套件检查 ``MINIHUB_LCD_UI_STYLE``
指定的风格；未设置时检查 ``halo``。固件会读的每个视图路径和动作名都必须存在于 JSON 中。
``root.json`` 必须带上契约要求的版本。设备槽位数必须与模板一致。新增固件尚未实现的动作时，
还需修改并更新固件。

仅修改资源时，可在 LCD 上更新整套界面（见 :doc:`/products_and_field/versions`）。开发时也可启用
``CONFIG_MINIHUB_DEV_FS_UPLOAD``，通过 ``PUT /api/dev/fs/ui/`` 加相对路径上传单个文件
（上限 2 MiB）。更新后重启 Hub。

LCD 风格包与能力清单
----------------------

风格源码位于 ``components/minihub_lcd/ui_styles/``。``_shared/`` 存放字体、图标和多语言文案，
每个风格目录存放 ``screens/``、``templates/``、``flows/``、``manifest.json``、
``root.json``、``ui_contract.json`` 和 ``constants/theme.json``。``index.json`` 列出仓库中的风格。
``MINIHUB_LCD_UI_PACK_*`` 选择其中哪些风格写入 ``storage`` 镜像。

固件按 ``manifest.json`` 中的 ``shell.layout`` 绘制屏幕布局。该字段取 ``sidebar``、
``bottom`` 或 ``grid``。

更换风格或扩展屏幕布局时：

* 同一 ``shell.layout``：修改该风格的 JSON 与 ``constants/theme.json``。
* Wi-Fi 与以太网图标：像素数据在固件
  ``components/minihub_lcd/icons/wifi_icons.inc`` 和 ``eth_icon.inc`` 中。更换图标时替换这两个文件。
* 新布局或新的固件绘制组件：同时修改固件代码、``capabilities.json`` 和 ``ui_contract.json``。

``components/minihub_lcd/ui_styles/capabilities.json`` （schema ``minihub.lcd.capabilities/1``）
是 C 固件与风格包之间的能力契约。``tools/check_lcd_ui_capabilities.py`` 读取该文件，
并同时读取各风格的 ``manifest.json``、``constants/theme.json``、``ui_contract.json``，
以及 ``minihub_lcd_app.cpp`` 读取的宏：

* ``layouts``：按 ``shell.layout`` 列出固件绘制的组件（``c_chrome``，可带 ``when`` 生效条件）、
  ``manifest.json`` 必填与推荐字段，以及示例风格。
* ``theme_required``：``constants/theme.json`` 必须提供的颜色角色，值须为 ``#RRGGBB``。
* ``theme_optional``：可选颜色角色及其 ``fallback``。省略时使用指定的回退角色。
  ``on_accent`` 回退到 ``#ffffff``。
* ``pack_required_files``：每个风格包必须自带的文件，包括 ``manifest.json``、``root.json``、
  ``ui_contract.json``、``constants/theme.json`` 和 ``screens/standby.json``。
* ``notes``：固件绘制与 JSON 配置的边界约定，例如待机时钟 ``screens/standby.json`` 由 C 以
  ``GuiLayer::Top`` 临时屏挂载，其几何由 ``manifest.json`` 的 ``standby.panel`` 与
  ``screens/standby.json`` 的 ``placement`` 共同确定。

用检查工具核对风格包缺口：

.. code-block:: bash

   python3 tools/check_lcd_ui_capabilities.py
   python3 tools/check_lcd_ui_capabilities.py --style aurora
   python3 tools/check_lcd_ui_capabilities.py --styles aurora,cobalt
   python3 tools/check_lcd_ui_capabilities.py --all
   python3 tools/check_lcd_ui_capabilities.py --all --json

未指定 ``--style``、``--styles`` 或 ``--all`` 时，检查 ``MINIHUB_LCD_UI_STYLE`` 指定的风格；
未设置该变量时检查 ``halo``。``--all`` 检查 ``index.json`` 中的全部风格。

退出码 ``0`` 表示无必填缺口（可选主题键缺失仅打印警告），``1`` 表示存在必填缺口
（缺失包文件、必填主题色、未知 ``shell.layout``，或 ``ui_contract.json`` 未声明固件读取的
``LCD_VIEW_*`` / ``LCD_ACTION_*`` / ``LCD_ENUM_*`` / ``LCD_COUNT_*`` / ``LCD_TEMPLATE_*`` 宏），
``2`` 表示用法错误、未知风格，或 ``capabilities.json`` 缺失或无法读取。
加 ``--strict-optional`` 可将可选主题键缺失也视为必填缺口。
打包 LCD UI 资源时，CMake 会在 minify 之前对已选打包风格运行
``check_lcd_ui_capabilities.py --styles``。
