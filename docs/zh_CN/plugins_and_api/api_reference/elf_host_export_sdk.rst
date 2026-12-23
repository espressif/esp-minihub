ELF Host 导出 SDK
===================

:link_to_translation:`en:[English]`

概述
----

独立 SDK 提供原生 ELF 模块所需的头文件、模板、符号白名单和构建脚本。使用与 Host
匹配的交叉编译器即可编译模块，无需安装 ESP-IDF 或克隆 MiniHub 仓库。

下载并解压 :download:`module_sdk.zip <../../../_static/module_sdk.zip>`，将
``-I module_sdk/include`` 加入编译选项。在仓库根目录构建时改用
``-I docs/module_sdk/include``。模块源文件包含汇总头：

.. code-block:: c

   #include "minihub_plugin_sdk.h"

libc 函数由工具链头文件声明，Host 接口由 ``minihub_plugin_sdk/`` 下的分类头文件声明。
无论声明来自何处，模块引用的外部符号都必须在 :ref:`l3-host-export-allowlist` 中。
同一编译单元不要混用独立 SDK 和 ESP-IDF 头文件。

以下示例在解压目录中为 ESP32-S31 编译 ELF 共享对象，不链接 Host 应用。
使用 ``-fvisibility=hidden`` 时，入口 ``minihub_module_entry`` 须显式声明为
``__attribute__((visibility("default")))``。

.. code-block:: bash

   riscv32-esp-elf-gcc -std=gnu17 -fPIC -shared -nostdlib -nostartfiles \
     -fdata-sections -ffunction-sections -fvisibility=hidden \
     -Wl,-z,max-page-size=4 -Wl,-z,common-page-size=4 \
     -Wl,--gc-sections -Wl,--allow-shlib-undefined \
     -I module_sdk/include \
     -o my_native.so module_entry.c my_native_adapter.c

该命令仅生成 ELF 文件，未添加 MHMD 头。生成可加载的模块见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

头文件布局
----------

.. code-block:: text

   module_sdk/include/
     minihub_plugin_sdk.h          # 汇总头
     minihub_plugin_sdk/
       esp_idf.h                   # err、log、HTTP、NVS、heap、timer
       lwip.h
       cjson.h
       mbedtls.h
       psa.h
       freertos.h
       minihub.h                   # 点位、ABI、worker、net、BLE GATT

分类 API：

* :doc:`/plugins_and_api/api_reference/plugin_sdk_minihub`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_esp_idf`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_cjson`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_mbed_tls`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_psa_crypto`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_lwip`
* :doc:`/plugins_and_api/api_reference/plugin_sdk_freertos`

Host ABI 校验
-------------

启用 ``CONFIG_MINIHUB_DYNAMIC_MODULES`` 时，Host 构建系统运行
``tools/check_plugin_sdk.py`` 并编译生成的检查文件，验证以下内容：

1. **声明覆盖**：除工具链提供的 libc 和 libgcc 等符号外，白名单中的符号均在 SDK 头文件中声明。
2. **结构体大小**：使用相同的交叉编译器时，关键结构体的 ``sizeof`` 与 Host 一致。
3. **函数原型**：在包含 Host 头文件的编译单元中检查 SDK 声明是否兼容。

在仓库根目录可单独检查声明覆盖或生成检查文件。``emit-check`` 生成的 C 文件仍需在 Host 构建时编译。

.. code-block:: bash

   python3 tools/check_plugin_sdk.py coverage
   python3 tools/check_plugin_sdk.py emit-check \
     --cc riscv32-esp-elf-gcc \
     --sizes-out /tmp/plugin_sdk_sizes.h \
     --check-out /tmp/plugin_sdk_abi_check.c
