Capacity limits and defaults
============================

:link_to_translation:`zh_CN:[中文]`

The tables list Host compile-time constants and Kconfig defaults. A product can
override Kconfig defaults; actual values follow that product's ``sdkconfig`` at build
time. C string buffer sizes include the terminating null.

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

Adjusting capacity
------------------

Check the definition location first. Kconfig options can be changed through
:doc:`product configuration </products_and_field/kconfig_options>`; fixed constants in headers or source need a
component edit and rebuild, which may affect every product that uses that component.

* **Device count**: all adapters share one point registry. One Matter node can use
  several points. When enlarging node tables, check both ``CONFIG_MINIHUB_MAX_POINTS``
  and subscription capacity in :doc:`/device_connectivity/matter`.
* **Queues and history**: when the event queue is full, new events are dropped; when
  the history buffer is full, oldest records are overwritten. The two are independent;
  see :ref:`point-events`.
* **Memory and stacks**: ``MINIHUB_JS_HTTP_BODY_MAX`` limits the response body size a
  JS request can receive, not worker thread stack size. When estimating memory,
  check heap use for concurrent requests, JS worker stack, and Hub reload task stack
  separately.
* **Flash**: when firmware, UI assets, or preinstalled plugins grow, check free space
  in the application slot, ``storage``, and ``modstore``; see :doc:`/products_and_field/deployment_and_production`.
