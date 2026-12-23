设备类型与控件
==============

:link_to_translation:`en:[English]`

类型目录定义一类设备可用的参数和默认控件，:doc:`点位 </how_the_hub_works/points_and_adapter_configuration>` 描述某台设备实际提供的参数。
例如，目录中的灯支持亮度和色温，但一盏只上报亮度的灯不会因此多出色温控件。

* **接入已有类型的设备**：注册点位时提供 ``type`` 和 ``props.params``，无需修改目录。
* **只调整一台设备**：在实例参数上设置 ``visible``、``access`` 或范围等覆盖项。
* **增加类型或修改通用样式**：修改设备类型和参数源表。新增类型无需在 Core 中定义新的 C 结构。

控件如何确定
------------

Web 控制台读取 :ref:`点位列表 <rest-points>` 和 :ref:`类型目录 <rest-widgets>` 后，
按设备类型和参数名生成详情页：

1. 只显示实例提供且未设为 ``visible: false`` 的参数。``ui.hidden`` 不生成控件行。
   隐藏参数仍保存在点位中。
2. 优先使用实例指定的 ``ui_element``、``options``、访问权限、范围、步长和单位，
   缺省时采用目录默认值。``access: "R"`` 只显示数值；可写控件还受 ``requires`` 限制。
3. 即使设备类型未收录或参数不在该类型的列表中，控制台仍会按参数名查找通用样式。
   找不到时使用参数名作为标签，按可用信息选择控件。

概览卡片上的电源开关单独判断。只读或明确隐藏的实例电源参数不显示开关。
未提供实例电源参数时，已知类型按目录判断；未知类型则检查摘要是否为
``on``、``off``、``true`` 或 ``false``。实现见
:src:`dwHasPowerControl <components/minihub_web/web/js/device_widgets.js>`。

.. figure:: ../../_static/data_model/widget_styles.svg
   :alt: toggle、slider、dropdown、text、button、hidden 这些参数控件各自的形状

实例级控件覆盖
~~~~~~~~~~~~~~

未在 ``parameters.csv`` 中收录的参数，只要实例声明了 ``ui_element`` 也能渲染为对应的控件：Web 与 LCD 都先读取在线点位上的
控件描述，没有时再回退到目录。``props.params.NAME`` 的全部字段和完整示例，
见 :doc:`/how_the_hub_works/points_and_adapter_configuration` 的“实例参数”。与控件选择直接相关的规则如下：

* ``ui_element``：``ui_elements.csv`` 中的六种控件标识之一。Web 按它选择控件；LCD 用它
  判断 toggle、dropdown、hidden，滑杆则由 ``min`` 和 ``max`` 决定。
* ``options``：``{"value": ..., "labels": {"zh": ..., "en": ...}}`` 数组，供
  ``ui.dropdown`` 使用，覆盖目录里的选项列表。
* ``min``、``max``、``step``、``unit``：``ui.slider`` 的范围，LCD 需要同时提供 ``min`` 和
  ``max`` 才会绘制滑杆。
* ``access``、``visible``：``R`` 只显示数值，``visible: false`` 只隐藏这一台设备上的参数。

与插件 ``devices.json`` 在构建期做白名单校验不同，实例条目属于运行期数据：填写封闭集合之外的
标识不会被拒绝，Web 回退为文本输入，LCD 回退为普通表单行。目录行继续作为类型级默认值，
无需为单个产品单独新增一行：

.. code-block:: json

   {
     "point_id": "zigbee.00124b0023456789",
     "type": "switch",
     "adapter": "zigbee",
     "props": {
       "params": {
         "state_l1": {
           "value": true,
           "access": "RW",
           "ui_element": "ui.toggle"
         },
         "power_on_behavior": {
           "value": "previous",
           "access": "RW",
           "ui_element": "ui.dropdown",
           "options": [
             {"value": "off", "labels": {"zh": "关闭", "en": "Off"}},
             {"value": "on", "labels": {"zh": "开启", "en": "On"}},
             {"value": "previous", "labels": {"zh": "上次状态", "en": "Previous"}}
           ]
         }
       }
     }
   }

同一套覆盖对 BLE Mesh 厂商 model 和 Matter 私有 cluster 同样有效。

控件前置条件
~~~~~~~~~~~~

``requires`` 决定可写控件何时禁用，不改变只读参数。有效的实例条件优先于目录默认条件。
留空表示不设条件。单个参数名 ``power`` 等价于 ``{"all": ["power"]}``。

* ``all``：任一参数明确关闭时禁用。
* ``any``：所有参数都明确关闭时禁用。
* ``not``：任一参数明确开启时禁用。可单独使用，也可与 ``all`` 或 ``any`` 组合，
  例如 ``{"all": ["power"], "not": ["child_lock"]}``。

``true``、``1``、``on`` 表示开启，``false``、``0``、``off`` 表示关闭。
未上报或无法判定的值不算开启，也不算关闭。例如，条件为
``{"any": ["power", "indicator"]}`` 时，若电源已关但指示灯状态未知，控件仍可操作。
同一条件中不能同时使用 ``all`` 和 ``any``，也不能重复或同时要求和排除同一参数。

图标
~~~~

设备图标可通过 ``props.icon`` 指定。Web 控制台将 ``./images/x.svg`` 映射为
``/img/x.svg``。未指定时使用类型目录图标，加载失败时可回退到内置字形。
参数行的小图标取自实例参数的 ``icon``。Web 和 LCD 图标路径见 :doc:`/how_the_hub_works/on_device_persistent_storage`。

目录源表
--------

源文件位于 ``components/minihub_device_widget/model/``：

* :download:`devices.csv <../../_static/catalog/model/devices.csv>`：类型及其参数列表，见 :doc:`/appendix/built_in_device_types`。
* :download:`parameters.csv <../../_static/catalog/model/parameters.csv>`：参数的默认文案、控件和范围，见 :doc:`/appendix/built_in_parameters`。
* :download:`ui_elements.csv <../../_static/catalog/model/ui_elements.csv>`：构建时校验控件标识符。
* :download:`services.csv <../../_static/catalog/model/services.csv>`：RainMaker 系统服务参考。

只有前两份源表随 ``storage`` 镜像写入 ``/data/config/``。运行时按参数名合并。
单表最多 128 KiB、24 列、256 行数据。表头不区分大小写，参数名区分大小写。
字段含逗号时须用双引号包围，字段内的双引号写成两个双引号。

.. _device-widgets-available:

可用控件
~~~~~~~~

.. minihub-catalog:: ui_elements

``devices.csv`` — 一行一个设备类型
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

表头必须包含 ``device_id`` 与 ``parameters`` 两列；``primary_param``、``image``
可选，缺列或留空按空值处理。列顺序任意：

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - 列
     - 含义
   * - ``device_id``
     - 类型标识，如 ``light``。插件 ``devices.json`` （如有）的 ``type`` 用它引用这个类型。
   * - ``parameters``
     - 该类型包含的参数名，逗号分隔，如 ``"power, brightness, cct"``；每个名字都要在
       ``parameters.csv`` 里有定义。
   * - ``primary_param``
     - 概括这台设备的参数，适配器可拿它作点位的简洁 ``value``。留空表示没有；填了就
       必须是 ``parameters`` 里的一项，否则生成器和固件都会拒绝。
   * - ``image``
     - 设备图标文件名，相对 ``images/devices/`` 目录，如 ``light.svg``；可留空，此时用该类型的
       默认图标。

``parameters.csv`` — 一行一个参数
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

参数名全局唯一，没有按设备区分的同名覆写。只有 ``parameter`` 与 ``label_zh``
两列是生成器和固件的硬性要求；``label_en`` 提供英文标签，构建时还会校验双语文案。
其余列按列名查找，缺列或留空都按空值处理，列顺序任意：

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - 列
     - 含义
   * - ``parameter``
     - 参数名，如 ``brightness``；大小写敏感，供 ``devices.csv`` 引用、点位 ``props.params`` 使用。
   * - ``label_zh`` / ``label_en``
     - 中英文显示名；控制台按语言取其一，见下文“显示语言”。
   * - ``data_type``
     - 取值类型（``Int`` / ``Bool`` / ``String`` / ``Enum`` 等），用于生成控件定义。
   * - ``properties``
     - 读写属性，``Read`` 或 ``Read/Write``；决定控件只读还是可改（映射到 ``style.access``）。
   * - ``min`` / ``max`` / ``step``
     - 数值范围与步长，用于滑杆；非数值参数留空。
   * - ``unit``
     - 单位，如 ``%``、``K``、``ppm``；显示在数值旁。
   * - ``ui_element``
     - 控件形状，取值须在 ``ui_elements.csv`` 集合内，如 ``ui.slider``、``ui.toggle``。
       Web 控制台据此画 CSS 控件，LCD 据此画 LVGL 控件，两端共用这一列。
   * - ``options``
     - 下拉项的 JSON 数组，每项用 ``labels`` 映射写各语言文案；非下拉参数留空。
   * - ``description``
     - 参数说明文字，不直接显示在卡片上。
   * - ``css``
     - 附加 CSS 类名，不是样式表路径。LCD 不使用此列。
   * - ``requires``
     - 可写控件生效的前提，见上文“控件前置条件”。

显示语言
~~~~~~~~

``GET /api/device_widgets`` 返回选定语言的 ``label``，并在 ``style.labels`` 中保留多语言文案。
非空查询参数 ``lang`` 优先，``en`` （不区分大小写）选择英文，其他值选择中文。
未指定时，``Accept-Language`` 包含 ``zh`` 则选择中文，否则选择英文。
缺少所选文案时先回退到中文，再回退到参数名。

扩展语言时，请同步更新 CSV 标签列、生成器的 ``LABEL_COLS``、固件的目录解析逻辑、
Web 服务的 ``dw_request_lang()`` 以及控制台语言选项和文案。

注册设备与更新目录
------------------

为已有类型注册设备
~~~~~~~~~~~~~~~~~~

JS 插件可以直接调用 :doc:`host.point.register() </plugins_and_api/api_reference/js_plugin_core_host_api>`。
若插件使用 ``devices.json`` 描述静态设备，可只列出这台设备需要的参数：

.. code-block:: json

   {
     "device": "js_kitchen",
     "type": "light",
     "params": [
       { "name": "power", "init": true, "access": "RW" },
       { "name": "brightness", "init": 60, "max": 80, "requires": "power" },
       { "name": "cct", "init": 4000, "visible": false }
     ]
   }

``devices.json`` 是插件的描述文件，Core 不会自动加载它。插件注册时将 ``init`` 转为
实例参数的 ``value``，并保留各项覆盖设置。多台设备可用对象数组描述，示例见
:src:`examples/plugins/color_bulb_js` 和 :src:`examples/plugins/meter_plug_js`。

.. only:: not hide_l3

   原生插件修改描述文件后应重新生成 ``device_desc.gen.h``，不要手动编辑生成的头文件。
   见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

新增或修改设备类型
~~~~~~~~~~~~~~~~~~

1. 在 ``parameters.csv`` 中定义新参数，再在 ``devices.csv`` 中将参数加入目标类型。
   复用已有参数时无需重复定义。需要新图标时，将 SVG 文件放入
   ``components/minihub_device_widget/images/devices/``。
2. 在仓库根目录运行 ``python3 components/minihub_device_widget/tools/gen_device_widget.py --check``。
3. 出厂时将更新后的 ``storage`` 镜像烧录到设备。已有设备可通过 :ref:`rest-dev-catalog`
   增量更新源表，再用 :ref:`rest-widgets` 核对结果。上传 CSV 不会同时上传图标。

目录更新不会自动注册点位，也不会改变协议解析逻辑。新增设备能力时，还需核对
:doc:`/device_connectivity/zigbee`、:doc:`/device_connectivity/ble_mesh` 或 :doc:`/device_connectivity/matter` 的协议映射。
