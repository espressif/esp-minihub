设备上的持久化存储
===============================

:link_to_translation:`en:[English]`

重启后仍保留的 Hub 状态写在哪里：LittleFS 目录、NVS，以及只留在 RAM 里的部分。
``application/``\ *产品名*\ ``/configs/`` 下的出厂 JSON 在首次启动时复制到
``/data/config/``；之后的写入落在下表路径。分区角色概览见 :doc:`architecture`。

两个挂载点
-------------------

.. list-table::
   :header-rows: 1
   :widths: 18 22 60

   * - 挂载点
     - 分区（通用 Host）
     - 内容
   * - ``/data``
     - ``storage`` （LittleFS）
     - Hub 配置、类型目录、Web 控制台、LCD UI、图标、临时文件
   * - ``/store``
     - ``modstore`` （LittleFS）
     - 已安装的 Store 模块（``.mhub`` / ``main.js``）、可选预装

路径宏在 ``components/minihub_config/include/minihub_paths.h``。

``/data/config``
--------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 路径
     - 内容
   * - ``adapters.json``
     - 按适配器分槽：``enabled``、协议侧设备列表；云端 Store 模块还在此写入
       会话与插件本地设备行。形态为
       ``{ "adapters": { "ADAPTER_ID": { … } } }``。
   * - ``rules.json``
     - 规则引擎加载的自动化规则。
   * - ``scenes.json``
     - 场景定义。
   * - ``devices.csv``
     - 运行时扁平类型目录（标签 / 控件 / 默认范围）。
   * - ``model/devices.csv``、``model/parameters.csv``
     - 可选上传的模型 CSV（远程目录 PUT）；用于生成上面的扁平表。
   * - ``packs/``
     - 可选 JSON pack 暂存（视产品而定）。

云模块登录与设备（例：MIoT L2）
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

诸如 ``miot_js`` 的 Store 模块 **不会** 另建密钥文件，而是写在
``adapters.json`` 里自己的适配器键下：

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 字段（``adapters.ADAPTER_ID`` 下）
     - 内容
   * - ``session``
     - 登录后的云会话（``user_id``、``service_token``、``ssecurity``、
       ``device_id``、``region`` 等）。 **不存** 账号明文密码；登录用密码摘要换
       token。
   * - ``home_id``
     - 当前家庭。
   * - ``devices``
     - 同步下来的设备行（id、token、Spec 精简字段、最近 params 等）。加载时再
       ``register`` 成 Core 点。
   * - ``spec_profiles``
     - 按 model 缓存的 Spec 精简档（模块持久化时）。
   * - ``pending_2fa``
     - 登录未完成时的验证码 / 2FA 临时态。

其它云模块同一约定：每个 ``adapter`` id 一个槽，经 L2 ``host.config`` 或 Host
配置 API 写入。

活点（points）
----------------------

Core 点（ ``minihub_point_t`` ）在 RAM。『有哪些设备』的持久化因适配器而异：云插件
通常镜像到 ``adapters.json`` 的 ``devices``；Matter / Zigbee / BLE Mesh 的配网态
在各自协议栈 NVS，设备条目仍可出现在 ``adapters.json`` （见对应射频章节）。

``/data`` 上的资源（非 Hub 配置 JSON）
---------------------------------------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 路径
     - 内容
   * - ``/data/web/``
     - Host Web 控制台（HTML / JS / i18n）。
   * - ``/data/ui/``
     - LCD Brookesia UI 树（产品带屏时）。
   * - ``/data/images/``
     - 设备与参数图标（SVG）。
   * - ``/data/tmp/``
     - 临时目录（加载器、验证码图等）。部分流程会清理；不是产品状态的可靠存储。

Store 挂载点
-------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 路径
     - 内容
   * - ``/store/modules/``\ *id*\ ``/``
     - 已安装模块包（``module.json``、``main.js`` 或 ``.mhub``，可选
       ``meta.json`` / ``web/``）。
   * - ``/store/preinstall/``
     - 出厂预装附加内容（视产品而定）。

NVS 与其它分区
-----------------------

.. list-table::
   :header-rows: 1
   :widths: 28 72

   * - 存储
     - 内容
   * - NVS（如 ``minihub_wifi``）
     - Wi-Fi STA 凭据；见 :doc:`networking`。
   * - NVS（``minihub_ts``）
     - Tailscale（MicroLink 版）启用标志、主机名与可选 auth key；见
       :doc:`tailscale`、:doc:`security`。
   * - NVS（鉴权 / Store URL）
     - Web 控制台密码、API token、Store 基址覆盖等。
   * - 射频栈 NVS（常在 ``fctry``）
     - Zigbee / Matter / BLE Mesh 栈侧绑定，不是完整 Hub 设备表。见
       :doc:`zigbee`、:doc:`matter`、:doc:`ble_mesh`。
   * - ``otadata`` / OTA 槽
     - 启动哪份应用镜像、OTA 载荷。不含 ``adapters.json``。

不会落盘的内容
-------------------------

* 控制台或 LCD 登录向导里正在输入的密码。
* 仅存在于 RAM、适配器尚未写入设备列表的活点。
* 插件只放在进程负缓存里的 Spec HTTP 应答。

相关章节
----------------

* :doc:`architecture` — 启动顺序与存储略图
* :doc:`source_tree` — 仓库布局与设备路径对照
* :doc:`rules` — 规则语义（文件为 ``rules.json``）
* :doc:`host_customization` — 出厂 ``configs/`` 种子
* :doc:`security` — 凭据与控制台鉴权
