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

2. **修改板型、构建特性和组件**

   编辑 ``application/myhub/manifest.yml``，保留 ``extends: _host_base``，并在同一处
   维护 ``board``、``features``、组件依赖、``partition_table`` 和 ``store_preinstall``：
   该文件是构建配置的唯一真源。``board`` 指定 ``esp_board_manager`` 使用的板型。保留
   ``features`` 中的 ``board``。构建时会将板名直接写入
   ``cmake/generated/minihub_board.defaults`` 中的 ``CONFIG_MINIHUB_BOARD``，即商店和
   升级请求携带的板级 ID 就是 ``board`` 指定的板名本身。商店和升级请求使用此 ID，
   留空时不发送 ``board`` 参数。

   按硬件选择网络、分区和外设特性。协议栈和射频模式见 :doc:`/products_and_field/kconfig_options`、:doc:`/device_connectivity/radios_and_access_overview`。
   修改分区布局后，核对生成的 ``sdkconfig`` 中的分区表文件名及 OTA 选项。默认
   ``store_preinstall: []`` 不预装插件，预装步骤见
   :doc:`/products_and_field/deployment_and_production`。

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

同一产品的多个版本共用代码和组件依赖，但板型或外设配置不同时，可在 ``variants/`` 下
为每个版本保存一份仅含 ``board`` 与 ``features`` 的覆盖配置。
如果只维护一个版本，直接编辑 ``manifest.yml`` 中的 ``board`` 与 ``features`` 即可。
与板绑定的 capability 片段按 ``<feature>_<board>.defaults`` 命名。``features`` 只写
``<feature>`` ，构建时会根据 ``board`` 自动加载对应片段，因此共用同一份 ``features``
时只需修改 ``board`` 。

例如，产品 ``myhub`` 支持 ``myhub_board_a``、``myhub_board_b`` 和 ``myhub_board_c``
三块板。每份覆盖配置按板名命名，只包含 ``board`` 和 ``features``。

.. code-block:: text

   application/myhub/
   ├── manifest.yml        # board + features + 组件依赖（唯一真源）
   └── configs/sdkconfig/
       └── variants/
           ├── myhub_board_a.yml   # 出厂默认板
           ├── myhub_board_b.yml
           └── myhub_board_c.yml

.. note::

   切换或恢复板型时，脚本只修改 ``manifest.yml`` 中的 ``board`` 和 ``features``，
   组件依赖、注释和排版保持不变；同时删除已保存的 ``sdkconfig`` 文件，
   以免 Kconfig 沿用上一块板的选项。

产品目录和仓库根目录下的 ``configs/sdkconfig/local.overrides`` 仍会生效。
请检查这两个文件，注释掉不再需要的覆盖项。配置优先级见 :doc:`/products_and_field/kconfig_options`。

在仓库根目录执行：

.. code-block:: bash

   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh myhub_board_b && \
       ./tools/build_firmware.py -app myhub build

``myhub`` 是产品目录名，``myhub_board_b`` 是覆盖配置文件名，不带 ``.yml`` 后缀，
与 ``boards/`` 下的板名一致；``--list`` 会列出 ``application/`` 下所有产品的配置及其板名与硬件参数。

**恢复默认配置（可选）**

直接切换配置无需先执行 ``--restore``。``--restore`` 会应用产品的出厂默认板，
该默认板在 ``tools/apply_sdkconfig_variant.sh`` 的 ``DEFAULT_VARIANT`` 中配置
（自定义产品需为 ``myhub`` 增加一项），也可直接传入默认板名：

.. code-block:: bash

   MINIHUB_APP=myhub ./tools/apply_sdkconfig_variant.sh --restore

板级配置
--------

自定义板型可放在 ``application/myhub/boards/`` 下。构建脚本根据 ``manifest.yml`` 中的
``board`` 调用 ``esp_board_manager``，生成 ``components/gen_bmgr_codes/``。
不要手工修改生成文件。若需手动生成，在产品目录下执行：

.. code-block:: bash

   idf.py bmgr -c ./boards -b BOARD_NAME

以太网与参考板的 RGB LCD 共用引脚。启用 ``CONFIG_MINIHUB_LCD_UI`` 前须关闭
``CONFIG_MINIHUB_NET_ETH``。带屏产品需要额外的显示和触控组件，请以 :doc:`/products_and_field/host_products/minihub_lcd`
为模板创建独立产品，仅切换 ``minihub`` 的构建配置无法引入这些依赖。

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
