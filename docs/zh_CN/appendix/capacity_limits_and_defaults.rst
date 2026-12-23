容量限制与默认值
================

:link_to_translation:`en:[English]`

以下各表列出 Host 的编译期常量和 Kconfig 默认值。产品可以覆盖 Kconfig 默认值，
实际值以该产品构建时的 ``sdkconfig`` 为准。C 字符串缓冲区大小包含结尾的空字符。

.. minihub-limits:: core

.. minihub-limits:: rules

.. minihub-limits:: scenes

.. minihub-limits:: store

.. minihub-limits:: web

.. minihub-limits:: auth

.. minihub-limits:: matter

.. minihub-limits:: radios

.. minihub-limits:: update

.. minihub-limits:: JS

.. minihub-limits:: hub

调整容量
--------

先查看“定义位置”。Kconfig 选项可通过 :doc:`产品配置 </products_and_field/kconfig_options>` 调整；头文件或源文件中的
固定常量需修改相应组件并重新构建，可能影响使用该组件的所有产品。

* **设备数量**：所有适配器共用点位注册表。一个 Matter 节点可占用多个点位。
  增大节点表时，同时核对 ``CONFIG_MINIHUB_MAX_POINTS`` 和 :doc:`/device_connectivity/matter` 的订阅容量。
* **队列与历史**：事件队列满时丢弃新事件，历史缓冲区满时覆盖最早记录。
  两者独立，见 :ref:`zh-point-events`。
* **内存与栈**：``MINIHUB_JS_HTTP_BODY_MAX`` 限制 JS 请求可接收的响应体大小，
  不是工作线程的栈大小。评估内存时，分别核对并发请求的堆占用、JS 工作线程栈和 Hub 重载任务栈。
* **Flash**：固件、界面资源或预装插件增大时，分别检查应用槽、``storage`` 和 ``modstore``
  的剩余空间，见 :doc:`/products_and_field/deployment_and_production`。
