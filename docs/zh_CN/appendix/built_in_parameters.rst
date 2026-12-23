内置参数表
==========

:link_to_translation:`en:[English]`

按参数名查找标签、数据类型、默认范围、控件和使用该参数的 :doc:`设备类型 </appendix/built_in_device_types>`。
设备实例可覆盖默认范围、步长和单位。

“控件”列省略了 ``ui.`` 前缀。例如，``brightness`` 的控件显示为 ``slider``，
在 ``parameters.csv`` 的 ``ui_element`` 列中应填写 ``ui.slider``。
“只读”标记来自源表的 ``properties`` 列。实际写入条件见 :doc:`/how_the_hub_works/device_types_and_widgets`。

枚举选项和 ``requires`` 条件见源表：:download:`parameters.csv <../../_static/catalog/model/parameters.csv>`。

.. minihub-catalog:: parameters
