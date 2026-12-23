PC 端脚本
=========

:link_to_translation:`en:[English]`

``tools/`` 下的构建和部署脚本默认使用 ``application/minihub/``。
可通过 ``MINIHUB_APP`` 选择其他产品。命令行参数优先：``build_firmware.py`` 使用
``-app``，``deploy.sh`` 使用 ``--app``。常用流程见 ``tools/README.md``。

构建一个产品
------------

.. minihub-tools:: Build a product

打包与发布
----------

打包、发布和本地服务须使用同一 :ref:`部署根目录 <rest-deploy-index>`：

* ``pack_store_module.py``、``publish_firmware.py`` 和 ``store_server.py`` 优先使用
  ``--deploy``，其次使用 ``MINIHUB_PLUGINS_DEPLOY_DIR``，默认值为 ``~/workspace/minihub_store``。
* ``deploy.sh`` 读取 ``MINIHUB_DEPLOY_DIR``。未设置时，若仓库中有 ``MiniHub_store/``
  则使用该目录，否则使用 ``~/workspace/minihub_store``。

.. minihub-tools:: Pack and publish

构建与发布检查
--------------

.. minihub-tools:: Check and gate

连接运行中的 Hub
-----------------

.. minihub-tools:: Work with a running Hub

插件开发
--------

``minihub_plugin_mcp.py`` 为编辑器提供创建、校验和打包插件的工具，使用标准输入输出通信。
控制运行中的 Hub 请使用 :doc:`/plugins_and_api/api_reference/mcp_api`。

.. minihub-tools:: For plugin authors

文档构建
--------

.. minihub-tools:: The guide itself

``./tools/build_docs.sh`` 默认构建中英文指南。追加 ``zh_CN`` 或 ``en`` 可只构建一种语言。
两种方式都会检查中英文 RST 文件路径是否一致，并将构建警告视为错误。
