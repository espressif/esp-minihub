版本
====

:link_to_translation:`en:[English]`

固件、Web 控制台和 LCD 界面可以独立发布。固件 OTA 不改变已安装的 Web 和 LCD 界面版本。

查看当前版本
------------

在 Web 控制台的 **系统** 页查看 Host 固件和网页版本，在 LCD 的 **系统** 页查看
固件和 LCD 界面版本。自动化查询使用以下接口：

* ``GET /api/system``：``version`` 是固件的产品版本；``commit`` 取自 ESP-IDF
  应用程序描述符的 ``version``，不一定是 Git 提交哈希。
* ``GET /api/update/notes``：``firmware_version`` 为运行中的固件版本，
  ``web_version`` 来自 ``/data/web/version.txt``。``ui_version`` 优先读
  ``/data/ui/active.json`` 的 ``version``，没有则读
  ``/data/ui/styles/<style>/version.txt``，再没有则读 ``/data/ui/version.txt``。
  读不到对应文件时返回空字符串。发布说明的来源见 :doc:`/products_and_field/release_notes/index`。
* ``GET /api/update/hints``：读取缓存的可用更新和发布说明，不会发起检查。
  要刷新结果，请在 **系统** 页点击 **检查更新**，或按 :ref:`更新与 OTA <rest-updates>` 发起检查。

设置发布版本
------------

LCD Brookesia UI 用三组 Kconfig（ :file:`components/minihub_lcd/Kconfig.minihub` ）：

* ``MINIHUB_LCD_UI_PACK_*``（多选）— 预装进 ``/data/ui/styles/<id>/``
* ``MINIHUB_LCD_UI_DEFAULT_*``（单选，须 ⊆ PACK）— 首次启动的 ``active.json`` 与工厂
  shell/theme 头文件
* ``MINIHUB_LCD_UI_CONTRACT_*``（多选，且未 PACK）— 并入固件并集 ``ui_contract.gen.h``，
  供 OTA/Store 换皮预留，不预装资源

可选皮：``aurora`` 、 ``cobalt``（原有）、``halo`` 、 ``obsidian`` 。预装皮写入
``/data/ui/styles/<style>/`` 与 ``/data/ui/shared/`` ，``/data/ui/active.json`` 记 DEFAULT。每套的版本号在 ``ui_styles/<style>/manifest.json`` 中独立维护；显式设置
``MINIHUB_LCD_UI_VERSION`` 才会覆盖它。Host 构建写入
``/data/ui/styles/<style>/version.txt`` ；``tools/deploy.sh`` 发布
``LCD_UI/<style>/v<ver>/`` 与 ``LCD_UI/_shared/v<ver>/`` ，清单为 ``GET /api/ui`` 。
``POST /api/update/apply`` 配 ``"type":"ui"`` 写入 ``/data/ui`` ，之后需重启。
升级前核对 ``/data/ui`` 已占用空间与 ``storage`` 剩余空间之和是否够放下新界面。
剩余空间放不下新 UI 资源时，若 SD 卡或 U 盘已挂上 LittleFS，Hub 会先把文件下载到该介质，
重启后、加载界面之前，删除 ``/data/ui`` 并复制新 UI 资源到 ``/data/ui``，搬运中断则下次启动重新拷贝。

``aurora`` 、 ``halo`` 、 ``obsidian`` 三套在 manifest 中通过 ``standby.enabled`` 和
``standby.idle_seconds`` 开启待机环境钟：30 秒无触摸操作后，面板显示时间、日期、环境读数与设备状态；
轻触唤醒。``cobalt`` 的 ``standby.enabled`` 保持为 false 。

在产品配置中使用不带前导 ``v`` 的点分数字版本。``tools/deploy.sh`` 先查找产品目录下的
``build/sdkconfig``，文件不存在时读取 ``sdkconfig``。以版本 ``0.1.0``、芯片 ``esp32s31`` 为例：

* ``CONFIG_MINIHUB_VERSION``：固件版本，参考产品在仓库根目录的 ``configs/sdkconfig/common.defaults``
  中设置。部署目录为 ``Firmwares/esp32s31/0.1.0/``。
* ``CONFIG_MINIHUB_WEB_VERSION``：网页版本，默认跟随固件版本。部署目录为
  ``Webs/v0.1.0/``。构建时写入 ``/data/web/version.txt`` 和 ``window.mhWebVersion``。
* ``CONFIG_MINIHUB_LCD_UI_VERSION``：LCD 界面版本覆盖项；未设置时，各风格使用自身
  ``manifest.json`` 中的版本。部署目录为 ``LCD_UI/STYLE/v0.1.0/`` 与
  ``LCD_UI/_shared/v0.1.0/``。基准树按风格的设计面板（800x480）展开，其它面板发布在
  ``LCD_UI/STYLE/v0.1.0/<W>x<H>/`` 下（``tools/deploy.sh`` 默认发布 800x480 与 1024x600，
  可用 ``MINIHUB_LCD_UI_PANELS`` 覆盖），Hub 通过 ``GET /api/ui?style=<id>&panel=<W>x<H>`` 选择。
  构建时写入 ``/data/ui/styles/STYLE/version.txt``。

不重新编译固件发布 LCD 界面
---------------------------

LCD 界面的 OTA 内容是 ``GET /api/ui`` 列出的部署树，不需要先编译固件。发布某个风格的基准树、面板变体和共享资源：

.. code-block:: bash

   python3 tools/minify_lcd_ui_assets.py \
     --src components/minihub_lcd/ui_styles/halo \
     --shared components/minihub_lcd/ui_styles/_shared \
     --deploy-root "$HOME/workspace/minihub_store" \
     --style halo --ui-version v1.0.0 \
     --panels 800x480,1024x600 \
     --notes components/minihub_lcd/ui_styles/halo/release_notes.txt

基准树按该风格的设计面板放在 ``LCD_UI/halo/v1.0.0/``，其它面板放在
``LCD_UI/halo/v1.0.0/<W>x<H>/``，共享资源放在 ``LCD_UI/_shared/v1.0.0/``。
省略 ``--panels`` 时只发布基准树。``tools/deploy.sh`` 会按 ``MINIHUB_LCD_UI_PANELS``
为选中的风格执行这一步。需要可上传的 ZIP 产物时运行
``python3 tools/pack_store_resources.py --out-dir ci_deploy --ui-style halo``
（全部风格用 ``--all-ui-styles``），生成含基准树和面板树的
``minihub-ui-<style>-<ver>.zip``，以及 Web 和 Assets 的 ZIP。完整参数见
:doc:`/products_and_field/pc_tools` 与 ``tools/README.md``。

发布自定义控制台时，另行指定 Web 源目录，见 :doc:`/quick_start/web_console`。
部署脚本的 ``--fw-version`` 只指定发布目录，不会修改已编译的固件版本。

.. important::

   ``tools/store_server.py`` 按固件版本目录过滤板型，目录内的所有应用程序镜像共用
   ``boards.txt``。同一芯片的不同产品若不兼容，请勿将镜像放在同一版本目录。

   两款参考产品的请求都带有 ``board`` 参数。版本目录中须有 ``boards.txt``，
   每行一个 ``CONFIG_MINIHUB_BOARD``，例如 ``minihub`` 使用 ``esp32_s31_function_coreboard_1``。
   仅在镜像适用于该芯片的所有板型时才使用 ``*``。
   ``tools/deploy.sh`` 不会生成此文件，须手动添加或使用 ``tools/publish_firmware.py``
   的 ``--board`` 参数发布。未带 ``board`` 的请求不按板型过滤。

更新与重新安装
--------------

* **固件**：Hub 在匹配芯片和板型的镜像中按数字段选择最高版本，例如 ``0.1.10`` 高于
  ``0.1.9``。若有与当前版本对应的已生效 OTA 记录，服务器镜像大小或 SHA-256
  摘要发生变化也可能触发更新提示。
* **Web 和 LCD 界面**：Hub 比较服务器最高版本与本机版本，
  忽略数字前的 ``v`` 或 ``V``。网页读 ``/data/web/version.txt``。LCD 界面读
  ``active.json``、``styles/<style>/version.txt`` 或 ``/data/ui/version.txt``。
  两者不同就可能提示更新，即使服务器版本较低。
* **重新安装**：优先下载当前版本。若服务器上已无该版本，则选取匹配的最高版本。

在 Web 控制台可更新固件、网页和设备资源；在 LCD 上可更新固件和 LCD 界面。
更新 LCD 界面后需重启。自动化操作使用 ``POST /api/update/apply``，通过 ``type``
指定固件（``firmware``）、网页（``web``）、设备资源（``asset``）或 LCD 界面（``ui``）。
重新安装时另设 ``"force":true``。固件升级流程见 :doc:`/products_and_field/hub_firmware_upgrade`。

商店插件独立版本管理和升级接口见 :ref:`rest-store`。

.. only:: not hide_l3

   原生模块与 Host 的兼容性取决于 ABI 和导出符号，见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。
