开发 JSON 插件（配置包）
========================

:link_to_translation:`en:[English]`

JSON 配置包（L1）通过 ``module.json`` 的 ``inject`` 字段为已有适配器提供默认参数，
无需编译。安装后，Hub 将清单保存为 ``/data/config/packs/ID.json``，不读取单独的 ``inject.json``。

适用场景
--------

配置包可设置 BLE Mesh 的 UUID 过滤和模型绑定、Modbus 寄存器映射或 MQTT Broker 参数。
它不执行代码，也不直接注册点位。把设备写入 ``devices`` 数组不能代替 Zigbee、Matter
或 BLE Mesh 的入网或配网流程。

如需访问云端或扩展已有点位，请用 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`。例如，用 ``host.point.mergeProps``
在点位的 ``props`` 顶层写入 ``manufacturer``、``category``、``owner`` 或 ``ota``。

.. only:: not hide_l3

   原生插件可用 Host 虚表的 ``point_merge_props`` 更新这些字段，见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

配置合并规则
------------

Hub 启动或整机重载（``POST /api/hub/reload``）时，Host 将已启用且满足 ``requires``
的配置包合并到内存。单个适配器软重载不会重新合并。合并操作本身不改写 ``adapters.json``；
之后若保存整份适配器配置，合并结果也会写入文件。

``inject.adapter`` 指定 ``adapters`` 下的目标键。目标配置明确设为 ``enabled: false``
时跳过该包；目标键不存在时，新建配置并默认启用。合并时：

* ``devices`` 数组直接追加，不按设备 ID 去重。
* ``provision.uuid_filters`` 和 ``provision.bind_models`` 追加到对应数组。
  直接写在 ``inject`` 下的 ``uuid_filters`` 和 ``bind_models`` 也追加到 ``provision`` 中。
* ``provision`` 内的其余字段及 ``inject`` 下的其他配置字段按键替换，不递归合并。

示例：追加 BLE Mesh 模型绑定
----------------------------

在仓库根目录生成脚手架：

.. code-block:: bash

   python3 tools/new_store_module.py --tier l1 --id my_pack

脚手架默认配置 MQTT Broker。将 ``examples/plugins/my_pack/module.json`` 替换为：

.. code-block:: JSON

   {
     "id": "my_pack",
     "name": "BLE Mesh 默认参数包",
     "version": "1.0.0",
     "runtime": "pack",
     "enabled": true,
     "requires": ["BLE_mesh"],
     "inject": {
       "adapter": "ble_mesh",
       "provision": {
         "bind_models": [
           { "model_id": "0x1000", "name": "gen_onoff_srv" }
         ]
       }
     }
   }

``BLE_mesh`` 是能力名称，``ble_mesh`` 是适配器键名。请先启用 BLE Mesh 适配器。
能力检查先于配置合并，不能靠这个包启用所依赖的适配器。另见 :doc:`/plugins_and_api/store_plugins/plugin_overview`
和仓库示例 :src:`examples/plugins/ble_mesh_pack`。

打包、安装与验证
----------------

.. code-block:: bash

   python3 tools/pack_store_module.py pack my_pack

按 :doc:`/plugins_and_api/store_plugins/pack_and_deploy` 启动本地服务，在 Hub 的 **商店** 中刷新目录并安装 ``my_pack``。
重载后，用 :ref:`plugin-store-rest-session` 中的 ``GET /api/config/adapters`` 检查
``adapters.ble_mesh.provision.bind_models`` 是否包含示例中的条目。无需查找新增设备卡片。

要随产品预置配置包，将清单作为 ``ID.json`` 放入产品的 ``configs/packs/``，
随 ``storage`` 镜像烧录。不要将纯配置包列入 :ref:`store-preinstall` 的 ``store_preinstall``。
