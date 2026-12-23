插件概览
========

:link_to_translation:`en:[English]`

Host 固件提供 Core、射频栈和内置适配器。商店插件以 ``.mhub`` 包分发，
可在不更换固件的情况下配置或扩展已有功能。L1、L2 是插件的打包层级，不是 Host 的软件分层。

不要将厂商云凭证写入插件包或通用出厂配置。需要凭证时，在安装后单独配置。

插件开发方式
------------

.. list-table::
   :header-rows: 1
   :widths: 14 38 30 18

   * - 实现形态
     - 适用
     - 约束
     - 说明
   * - JSON（L1）
     - 为已有适配器提供默认参数，如 BLE Mesh 模型绑定、UUID 过滤或 Modbus 寄存器映射。
     - 只合并配置，不执行代码，也不代替射频设备入网。
     - :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`
   * - JS（L2）
     - 自动化、HTTP 轮询、设备控制、Web 面板，无需交叉编译。
     - 需要 Host 启用 JS 运行时。所有 JS 插件共用一个工作线程，回调串行执行。
     - :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`

.. only:: not hide_l3

   .. list-table::
      :header-rows: 1
      :widths: 14 38 30 18

      * - 实现形态
        - 适用
        - 约束
        - 说明
      * - ELF（L3）
        - 用 C/C++ 实现原生适配器。
        - 针对目标芯片编译，遵循 Host 的 ABI 和符号白名单。
        - :doc:`/plugins_and_api/store_plugins/elf_native_plugins`
      * - Hybrid
        - 同一模块既要原生适配器又要 JS。
        - 同一包内提供 ``.so`` 和 ``main.js``。设置 ``runtime: hybrid``，
          ``entry`` 取 ``native`` 或 ``js``。如需注入配置，另装 JSON 配置包。
        - :doc:`/plugins_and_api/store_plugins/elf_native_plugins` 与 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`

一个逻辑设备对应一个点位（``协议.设备``），实时参数保存在 ``props.params`` 中。
控制台根据点位的 ``type`` 和实例参数选择标准控件，见 :doc:`/how_the_hub_works/points_and_adapter_configuration` 和
:doc:`/how_the_hub_works/device_types_and_widgets`。示例：:src:`examples/plugins/ble_mesh_pack` 和
:src:`examples/plugins/color_bulb_js`。

.. only:: not hide_l3

   原生插件可用 ``python3 tools/new_store_module.py --tier l3 --id my_native`` 生成脚手架。

``module.json`` 字段
--------------------

.. list-table::
   :header-rows: 1
   :widths: 24 76

   * - 字段
     - 约定
   * - ``id``
     - 与源码目录名、商店目录条目和安装请求中的 ID 一致。脚手架要求以小写字母开头，
       只能包含小写字母、数字和下划线，最长 31 个字符。
   * - ``runtime``
     - JSON 配置包用 ``pack``，JS 插件用 ``js``。
   * - ``adapter``
     - JS 插件的适配器名，对应 ``adapters.json`` 中的键。JSON 配置包用
       ``inject.adapter`` 指定目标。适配器名最多 15 个 UTF-8 字节。
   * - ``name``、``version``
     - 显示名称和版本。请显式填写版本号：缺省时加载器使用 ``0.0.0``，目录生成器使用 ``1.0.0``。
   * - ``enabled``
     - 默认 ``true``。商店首次安装时强制启用，升级时保留设备上原有的启用状态。
   * - ``requires``
     - 必需的 Host 能力名称数组。无依赖时写 ``[]`` 或省略。
   * - ``targets``
     - 适用芯片列表。``["any"]`` 表示不限芯片；省略时 JS 插件不限芯片，JSON 配置包默认仅适用于 ``esp32s31``。
   * - ``inject``
     - 仅用于 JSON 配置包，合并规则见 :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`。
   * - ``preinstall``
     - 不参与工厂打包，见 :ref:`store-preinstall`。

JS 插件的界面描述 ``ui`` 和功能声明 ``capabilities`` 优先取自同目录的 ``meta.json``，
缺失时回退到清单。``capabilities`` 中的 ``auth`` 影响认证适配器的选择，不参与商店过滤。

.. only:: not hide_l3

   原生和混合插件另需指定 ``binary``，即解压后的 ``.so`` 文件名。清单示例见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

能力与芯片过滤
^^^^^^^^^^^^^^

``requires`` 区分大小写，填写能力名称，不是适配器名。可用值如下：

* ``WiFi`` 表示 Wi-Fi STA 上行。``WiFi_SoftAP`` 为预留值，当前不可用。
* ``Zigbee``、``Thread_Matter``、``Matter`` 分别对应 Zigbee、Thread 和 Matter 适配器。
* ``BLE`` 和 ``BLE_mesh`` 都取决于 BLE Mesh 适配器。仅扫描 BLE 广播时用 ``BLE``。
* ``MQTT_Broker`` 和 ``Modbus`` 分别对应内置 MQTT Broker 和 Modbus 适配器。

Hub 请求 ``GET /api/catalog`` 时通过 ``chip`` 和 ``caps`` 报告芯片与能力。
本地商店按 ``targets`` 和 ``requires`` 过滤条目。安装后，Host 在启动或重载时再次检查能力：
任一依赖不满足，就跳过对应的配置合并或插件加载，不删除已安装的文件。

源码与设备路径
--------------

插件源码放在 ``examples/plugins/ID/`` 或外部目录。``MINIHUB_PLUGIN_DIRS`` 可指定
插件目录或其父目录，多个路径用冒号或分号分隔。例如，在仓库根目录运行：

.. code-block:: bash

   export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins:$PWD/../my_plugins"

按 ID 打包时，工具优先搜索指定路径，再查找仓库示例。批量打包默认扫描仓库示例；
指定有效路径后，仅扫描这些路径。Host 构建时要纳入示例，也需显式指定示例目录。

商店安装 JSON 配置包时，将清单保存为 ``/data/config/packs/ID.json``。JS 插件安装目录如下：

.. code-block:: text

   /store/modules/ID/
     module.json
     main.js
     meta.json         # 可选：ui + capabilities

.. only:: not hide_l3

   .. code-block:: text

      /store/modules/ID/ID.so        # ELF / Hybrid（文件名见清单的 binary）
      /store/modules/ID/.load_guard  # Host 加载原生模块时写入

.. _store-preinstall:

工厂预装
--------

JS 插件可通过产品清单的 ``store_preinstall`` 预装，见 :ref:`zh-factory-preinstall`。
仅含清单的 JSON 配置包不支持这种预装方式，见 :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`。

.. only:: not hide_l3

   参考产品不会自动将原生构建产物复制到 ``modstore``。原生与混合插件的部署见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

开发者脚本
----------

.. list-table::
   :header-rows: 1
   :widths: 46 54

   * - 脚本
     - 用途
   * - ``tools/new_store_module.py``
     - 生成 L1 / L2 脚手架；不编译、不安装

       .. only:: not hide_l3

          也生成 L3 脚手架。
   * - ``tools/pack_store_module.py``
     - 打包 JSON 和 JS 插件，生成 ``.mhub`` 和 ``catalog.json``
   * - ``tools/sync_store_catalog.py``
     - 根据已有包重建 ``catalog.json``；指定 ``all`` 时先从源码打包 L1 和 L2 插件
   * - ``tools/store_server.py``
     - 以 HTTP 提供部署根目录；``GET /api/catalog`` 在请求时聚合目录
   * - ``tools/minihub_plugin_mcp.py``
     - 供 IDE 使用的脚手架、校验和打包工具，见 :doc:`/plugins_and_api/developing_minihub_with_ai_assistants`

打包命令、部署路径和目录同步注意事项见 :doc:`/plugins_and_api/store_plugins/pack_and_deploy`。

.. only:: not hide_l3

   ABI 契约
   --------

   ``abi_version`` 须与 Host 一致，``core_api_min`` 和 ``core_api_max`` 须覆盖 Host 的
   Core API 版本。``abi_version`` 和 ``core_api_min`` 默认取 Host 的对应版本，
   ``core_api_max`` 默认值为 0，表示不设上限。符号白名单与虚表见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。
