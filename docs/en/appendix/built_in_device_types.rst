Built-in device types
=====================

:link_to_translation:`zh_CN:[中文]`

Look up default icons, parameter lists, and primary parameters for device types by ``device_id`` in ``devices.csv``.
For example, ``light`` lists parameters such as ``power`` and ``brightness``; the primary parameter is ``power``.
Which parameters a specific device exposes is determined by the point's ``props.params``. Providing a brightness value does not mean brightness can be changed.

Default controls and value ranges for parameters are in :doc:`/appendix/built_in_parameters`. Type definitions and instance configuration are in :doc:`/how_the_hub_works/device_types_and_widgets`.

Download the source table: :download:`devices.csv <../../_static/catalog/model/devices.csv>`.

.. minihub-catalog:: devices
