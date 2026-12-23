Built-in parameters
===================

:link_to_translation:`zh_CN:[中文]`

Look up labels, data types, default ranges, controls, and :doc:`device types </appendix/built_in_device_types>` that use each parameter by parameter name.
Device instances may override default range, step, and unit.

The control column omits the ``ui.`` prefix. For example, the control for ``brightness`` appears as ``slider``;
in the ``ui_element`` column of ``parameters.csv``, enter ``ui.slider``.
Read-only marks come from the ``properties`` column in the source table. See :doc:`/how_the_hub_works/device_types_and_widgets` for actual write conditions.

Enum options and ``requires`` conditions are in the source table: :download:`parameters.csv <../../_static/catalog/model/parameters.csv>`.

.. minihub-catalog:: parameters
