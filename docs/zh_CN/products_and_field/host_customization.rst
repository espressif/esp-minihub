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

- ``tools/test_lcd_ui_contract.py`` 拿 ``ui/**/*.json`` 对照
  ``components/minihub_lcd/ui_styles/<style>/ui_contract.json`` 校验。固件会读的每个 view 路径和
  action 名都必须存在于 JSON 里。 ``root.json`` 必须带上契约要求的版本。device
  槽位数必须与模板一致。固件不认识的改名会让 ``idf.py`` configure 失败，而不是
  等到屏上才出错。
- ``CONFIG_MINIHUB_STORAGE_MIN_FREE_BYTES`` （在 Store 安装路径上检查）会拒绝
  吃掉 UI 与设备状态所需余量的包。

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

**LCD 界面**：启用 ``CONFIG_MINIHUB_LCD_UI`` 后，构建脚本将
``components/minihub_lcd/ui/`` 下的资源写入 ``storage`` 镜像。设备启动时从
``/data/ui/root.json`` 加载资源：

* ``assets`` 按顺序列出主题、图标、模板、屏幕和 ``flows/main.json``。
  新增屏幕时，将文件加入 ``assets``，并在流程中配置导航。
* ``variants`` 根据界面语言加载相应的文案。中文显示还需要
  ``/data/ui/fonts/minihub_sc.otf``。

修改布局时，保留 ``components/minihub_lcd/ui_contract.json`` 规定的视图路径和动作名。
在仓库根目录运行 ``python3 tools/test_lcd_ui_contract.py`` 检查兼容性。
新增固件尚未实现的动作时，还需修改并更新固件。

仅修改资源时，可在 LCD 上更新整套界面（见 :doc:`/products_and_field/versions`）。开发时也可启用
``CONFIG_MINIHUB_DEV_FS_UPLOAD``，通过 ``PUT /api/dev/fs/ui/`` 加相对路径上传单个文件
（上限 2 MiB）。更新后重启 Hub。
