开发 ELF（原生）插件
====================

:link_to_translation:`en:[English]`

原生插件（L3）必须针对目标芯片和 Host ABI 编译。Host 检查 ``.so`` 的 MHMD 头，
再加载 ELF 并调用 ``minihub_module_entry``。安装时不转换 ABI。

端到端流程
----------

1. **准备源码**：仓库外用独立 CMake 工程，仓库内用 L3 脚手架。两种工程不能直接互换。
2. **编译**：选择下列一种方式，生成带 MHMD 头的 ``.so``。原始 ELF 只是中间产物。
3. **部署**：将清单和镜像部署到设备，或用 IDE 打包后手工上架。常规 ``pack`` 命令跳过原生插件。
4. **验证**：在启用 ``CONFIG_MINIHUB_DYNAMIC_MODULES`` 的目标 Host 上检查加载状态和适配器行为。

两种编译方式
------------

仓库外单独编
^^^^^^^^^^^^^^

独立工程使用 :doc:`/plugins_and_api/api_reference/elf_host_export_sdk` 提供的
:download:`module_sdk.zip <../../../_static/module_sdk.zip>` 和目标芯片的交叉编译器，
无需 ESP-IDF 或 MiniHub 源码树。在同一编译单元中混用 SDK 与 ESP-IDF 头文件会导致定义冲突。

独立 CMake 配置
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

解压后保持 SDK 目录完整。L3 脚手架是 ESP-IDF 组件，不能直接作为独立项目配置。
要验证独立构建，请新建 ``my_native`` 目录，把下列代码保存为 ``module_entry.c``：

.. code-block:: c

   #include "minihub_plugin_sdk.h"

   static const minihub_adapter_t adapter = { .name = "my_native" };

   esp_err_t minihub_module_entry(const minihub_module_host_api_t *host,
                                 const cJSON *config,
                                 const minihub_adapter_t **out_adapter)
   {
       (void)host;
       (void)config;
       if (!out_adapter) {
           return ESP_ERR_INVALID_ARG;
       }
       *out_adapter = &adapter;
       return ESP_OK;
   }

将下面的 ``CMakeLists.txt`` 保存到同一目录。CMake 片段需要显式的源文件列表；
扩展示例时将新增源文件加入列表。

.. code-block:: cmake

   cmake_minimum_required(VERSION 3.16)
   project(my_native C)
   set(MINIHUB_MODULE_ID my_native)
   set(MINIHUB_MODULE_SRCS module_entry.c)
   include("${MINIHUB_MODULE_SDK_PATH}/minihub_plugin_standalone.cmake")

在 ``my_native`` 中运行以下命令。确保 ``PATH`` 中有 CMake、Python 3 和交叉编译器，
并将 SDK 路径设为解压得到的 ``module_sdk`` 目录：

.. code-block:: bash

   cmake -S . -B build \
     -DMINIHUB_MODULE_SDK_PATH=/path/to/module_sdk \
     -DCMAKE_C_COMPILER=riscv32-esp-elf-gcc \
     -DCMAKE_SYSTEM_NAME=Generic \
     -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
   cmake --build build

``build/lib/my_native.so`` 是原始 ELF；``build/my_native.so`` 是 MHMD 镜像。
CMake 的 ``pack`` 目标和 ``build_plugin_standalone.py --pack`` 都不会生成原生
``.mhub``。部署实际插件时，请提供自己的适配器实现和下文所示的清单。

仓库内跟 Host 一起编
^^^^^^^^^^^^^^^^^^^^

仓库内的脚手架用 ``idf_component_register`` 注册组件。``REQUIRES`` 只列出实际使用的公开库。
启用 ``CONFIG_MINIHUB_DYNAMIC_MODULES`` 时，脚手架使用 ``-fPIC`` 编译。
在运行 CMake 前设置 ``MINIHUB_PLUGIN_DIRS``，包括使用仓库示例目录时：

.. code-block:: bash

   python3 tools/new_store_module.py --tier l3 --id my_native
   export MINIHUB_PLUGIN_DIRS="$PWD/examples/plugins"
   ./tools/build_firmware.py -app minihub module my_native

``module my_native`` 同时生成原始 ELF ``application/minihub/build/modules/libadapter_my_native.so``
和带 MHMD 头的 ``application/minihub/build/my_native.so``。``modules`` 构建全部原生插件；
常规固件 ``build`` 不编译这些目标。

``python3 tools/pack_store_module.py mhmd in.so out.so`` 只为原始 ELF 添加 MHMD 头，
不编译源码。不要重复封装已有的 MHMD 镜像。

ELF 常用脚本
^^^^^^^^^^^^^^

* ``tools/generate_devices_property_from_json.py``：根据 ``devices.json`` 生成 ``device_desc.gen.h``。
* ``tools/build_plugin_standalone.py ID``：构建已支持独立 CMake 的插件。
* ``tools/check_plugin_sdk.py``：检查 SDK 声明、部分 ABI 类型与布局以及符号白名单。

目录结构（脚手架 ``my_native`` ）
---------------------------------

.. code-block:: text

   examples/plugins/my_native/
     module.json
     module_entry.c       # 导出 minihub_module_entry（可选 minihub_module_rpc）
     hello_adapter.c      # minihub_adapter_t 实现
     CMakeLists.txt

如需界面描述或设备描述，可自行添加 ``meta.json`` 或 ``devices.json``。

``module.json`` （ELF）
-------------------------

.. code-block:: JSON

   {
     "id": "my_native",
     "name": "示例原生适配器",
     "version": "0.1.0",
     "enabled": true,
     "runtime": "native",
     "adapter": "my_native",
     "binary": "my_native.so",
     "requires": [],
     "abi_version": 1,
     "core_api_min": 1,
     "core_api_max": 1
   }

``adapter`` 必须与入口返回的 ``minihub_adapter_t.name`` 一致。``binary`` 是设备解压目录内的
文件名。示例将 Core API 版本限定为 1；不设上限时省略 ``core_api_max`` 或将其设为 0。
``requires`` 列出依赖的 Host 能力，取值见 :doc:`/plugins_and_api/store_plugins/plugin_overview`。

``module_entry.c`` 模式
-----------------------

.. code-block:: c

   #include "minihub_plugin_sdk.h"

   extern const minihub_adapter_t my_native_adapter;

   /* 虚表归 Host 所有，只在模块被加载期间有效：存进文件级 static，
      在 init / start / poll 里通过它调用。 */
   static const minihub_module_host_api_t *s_host;

   esp_err_t minihub_module_entry(
       const minihub_module_host_api_t *host,
       const cJSON *config,
       const minihub_adapter_t **out_adapter)
   {
       if (!out_adapter) {
           return ESP_ERR_INVALID_ARG;
       }
       s_host = host;
       (void)config;
       *out_adapter = &my_native_adapter;
       return ESP_OK;
   }

可选 RPC（``POST /api/modules/ID/rpc`` ）：

.. code-block:: c

   esp_err_t minihub_module_rpc(const char *method, const cJSON *params, cJSON **out);

Host 虚表（``minihub_module_host_api_t`` ）
-------------------------------------------

通过 ``minihub_module_entry`` 传入的虚表调用 Core 服务。使用后续版本在表尾追加的字段前，
先检查 ``host->struct_size`` 是否覆盖该字段，再检查函数指针是否为空。虚表提供以下接口：

* ``point_register`` / ``point_unregister`` / ``point_get`` / ``point_set``：管理点位。
* ``point_merge_params``：替换整个 ``props.params``，保留其他顶层字段。
  ``point_merge_props``：按顶层键合并 ``props``。
* ``command_register_adapter``
* ``event_publish`` / ``event_subscribe``：扩展已有设备时，可订阅 ``point.registered``
  和 ``point.updated``，沿用 Host 的 ``point_id``。
* ``config_get_adapters`` / ``config_save_adapters``
* ``hub_reload`` / ``adapter_soft_reload``
* ``module_read_file``：读取模块安装目录下的文件。

头文件：``#include "minihub_plugin_sdk.h"`` — :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`。
虚表类型在该 SDK 头中（亦见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`）。

符号白名单
----------

不要链接 Host ELF。``.so`` 引用的外部符号由 Host 在加载时解析，必须列入
``docs/module_sdk/host_export_allowlist.json``。射频栈 API 和 httpd URI 注册不在白名单中。
独立工程使用 ``minihub_plugin_sdk.h`` 中的声明，不要手写 Host 函数声明。
完整列表见 :ref:`l3-host-export-allowlist`。

Host 导出变更后：

.. code-block:: bash

   python3 tools/gen_host_export_symbols.py \
     --modules-dir application/minihub/build/modules \
     --out components/minihub_module/host_elf_symbols_generated.c

在仓库根目录运行，输入是为目标产品编译的适配器。该命令默认同时重写
``docs/module_sdk/host_export_allowlist.json``；如需只写 C 文件，添加 ``--skip-allowlist``。
请在目标产品的实际固件上验证原生插件。

手工发布
--------

1. 将 ``.so`` 放在源码目录中 ``binary`` 指定的位置。IDE MCP 工具 ``pack_plugin``
   可为原始 ELF 添加 MHMD 头，也可直接使用已封装的镜像。它只生成本地 ``.mhub``，
   不编译源码，也不生成商店目录条目。
2. 为本地商店指定独立部署根目录。以 ESP32-S31 为例，将 ``my_native.mhub`` 和手工维护的
   ``catalog.json`` 放在 ``Stores/esp32s31/my_native/``。不要对该根目录运行
   ``sync_store_catalog.py``，它在扫描已有包时会删除原生插件目录。
3. 将目录条目的 ``type`` 设为 ``module``，``runtime`` 设为 ``native``，填写匹配的
   ``id``、``adapter``、``version``、``targets`` 和 ``requires``。将 ``url`` 设为
   ``/files/Stores/esp32s31/my_native/my_native.mhub``，``size`` 设为整个包的字节数。
   若 Hub 同时报告 ABI 版本和总哈希，还需提供匹配的 ``abi`` 对象，包含 ``abi_version``
   和 ``symbols`` 中的逐符号哈希。

安装与调试
----------

手工上架后，按 :doc:`/plugins_and_api/store_plugins/pack_and_deploy` 启动独立的商店服务，在 Web 控制台的 **商店**
中刷新目录并安装。也可手工部署 ``module.json`` 和带 MHMD 头的 ``my_native.so``
到 ``/store/modules/my_native/``，再发送 ``POST /api/hub/reload``。``PUT /api/dev/fs/``
无法写入 ``/store``。

参考产品的 CMake 配置不会自动将原生构建产物复制到 ``modstore``。仅设置
``store_preinstall`` 不能预装原生插件。定制产品烧录前应检查镜像暂存目录中的清单和镜像。

检查串口日志 ``module 'my_native' load ok`` 和 ``GET /api/modules`` 的 ``loaded``、
``load_blocked``、``binary_stale``、``abi_version``。若找不到模块，先检查是否缺少 ``module.json``。

Host 在加载时将 ``/store/modules/my_native/.load_guard`` 设为 ``loading`` 。
若加载崩溃且该标记仍在，下次启动会跳过该模块。修复模块后清除标记并重试。

按 :ref:`plugin-store-rest-session` 建立会话，然后在同一个终端中运行：

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/modules" \
     -H 'Content-Type: application/json' \
     -d '{"id":"my_native","clear_load_guard":true,"reload":true}'

常见错误：

* ``abi_version`` 不匹配 — 对齐 ``MINIHUB_MODULE_ABI_VERSION``
* 重定位 / 未定义符号 — 查白名单；模块内勿调用 ``esp_wifi_*`` 等
* ``binary_stale`` 为 ``true``：磁盘上的镜像大小与清单中的 ``binary_size`` 不一致，检查镜像与清单是否配套。

设备类型与控件见 :doc:`/how_the_hub_works/device_types_and_widgets`，点位身份与适配器配置见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。

头文件说明：:doc:`/plugins_and_api/api_reference/elf_host_export_sdk`、:doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`、
:ref:`host-c-core`、:ref:`host-c-adapter`。
