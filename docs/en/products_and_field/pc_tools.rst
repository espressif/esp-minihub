PC tools
========

:link_to_translation:`zh_CN:[中文]`

Build and deploy scripts under ``tools/`` default to ``application/minihub/``. Pick
another product with ``MINIHUB_APP``. Command-line flags win: ``-app`` for
``build_firmware.py``, ``--app`` for ``deploy.sh``. Common flows are in
``tools/README.md``.

Build a product
---------------

.. minihub-tools:: Build a product

Pack and publish
----------------

Packing, publishing, and local serving must use the same :ref:`deploy root <rest-deploy-index>`:

* ``pack_store_module.py``, ``publish_firmware.py``, and ``store_server.py`` prefer
  ``--deploy``, then ``MINIHUB_PLUGINS_DEPLOY_DIR``, defaulting to ``~/workspace/minihub_store``.
* ``deploy.sh`` reads ``MINIHUB_DEPLOY_DIR``. When unset, it uses ``MiniHub_store/`` in the
  repo if present, otherwise ``~/workspace/minihub_store``.

.. minihub-tools:: Pack and publish

Build and release checks
------------------------

.. minihub-tools:: Check and gate

Work with a running Hub
-----------------------

.. minihub-tools:: Work with a running Hub

Plugin development
------------------

``minihub_plugin_mcp.py`` exposes create, validate, and pack tools to the editor over
stdio. To control a running Hub, use :doc:`/plugins_and_api/api_reference/mcp_api`.

.. minihub-tools:: For plugin authors

Documentation build
-------------------

.. minihub-tools:: The guide itself

``./tools/build_docs.sh`` builds English and Chinese by default. Pass ``zh_CN`` or
``en`` to build one language. Both modes check that RST paths match between languages
and treat Sphinx warnings as errors.
