打包与部署
==========

:link_to_translation:`en:[English]`

``pack_store_module.py`` 将 JSON 配置包（L1）和 JS 插件（L2）打包到开发机的部署目录。
启动本地商店服务后，Hub 即可通过局域网安装或升级插件。

前置条件
--------

* 开发机：打包无需编译固件。插件目录及 ``MINIHUB_PLUGIN_DIRS`` 的用法见 :doc:`/plugins_and_api/store_plugins/plugin_overview`。
* Hub：通过商店安装 ``.mhub`` 需要 ``CONFIG_MINIHUB_STORE`` 和 ``CONFIG_MINIHUB_DYNAMIC_MODULES``。
  运行 JS 插件还需启用 ``CONFIG_MINIHUB_JS_PLUGINS``。

.. only:: not hide_l3

   原生和混合插件不参与此打包流程，见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。

打包命令
--------

在 MiniHub 仓库根目录运行以下任一命令，将 ``ID`` 替换为插件 ID：

.. code-block:: bash

   # 按 ID 打包 L1 / L2，或打包找到的全部 L1 / L2 插件
   python3 tools/pack_store_module.py pack ID
   python3 tools/pack_store_module.py pack all

``pack`` 同时生成 ``.mhub`` 和 ``catalog.json``，无需再同步目录。
``tools/build_firmware.py`` 成功执行 ``build`` 后默认也会批量打包。可设置
``MINIHUB_SKIP_MHUB=1`` 跳过构建后的打包步骤。

部署目录与本地服务
------------------

部署根目录 ``DEPLOY`` 默认为 ``~/workspace/minihub_store``，可通过环境变量
``MINIHUB_PLUGINS_DEPLOY_DIR`` 或命令行参数 ``--deploy`` 指定。命令行参数优先。
两类插件都放在 ``Common`` 下，即使 ``targets`` 限定了芯片：

.. code-block:: text

   DEPLOY/Stores/Common/ID/catalog.json
   DEPLOY/Stores/Common/ID/ID.mhub

在仓库根目录启动商店服务并保持运行。服务与打包命令必须使用同一部署根目录：

.. code-block:: bash

   python3 tools/store_server.py --port 8080

服务收到 ``GET /api/catalog`` 请求时，聚合各插件的 ``catalog.json``，不依赖静态总索引。
如需根据已有包重建目录条目，在仓库根目录运行 ``python3 tools/sync_store_catalog.py``。

.. only:: not hide_l3

   请将手工发布的原生和混合插件放在独立部署根目录。同步脚本扫描已有包时会删除这两类插件的目录。

在运行中的 Hub 上安装
---------------------

1. 打开 Hub 的 Web 控制台，进入 **商店**。
2. 将自定义商店 URL 设为开发机的局域网地址，例如 ``http://192.168.1.20:8080``。
   不要填写 ``0.0.0.0`` 或附加 ``/api/catalog``。
3. 保存并刷新目录，选择插件安装。两个商店有相同 ID 的插件时，Hub 优先使用自定义商店的条目。

若目录为空，检查服务端返回的 ``status`` 和 ``reason``。``no_plugin_for_version`` 表示没有
适用的条目。先检查部署目录、``targets`` 和 ``requires``；若有 ``abi_version_unknown`` 或
``abi_mismatch``，核对服务端源码与 Hub 固件的 ABI 版本和符号表。

验证安装
--------

在 **商店** 中确认插件已安装。安装成功后 Hub 默认异步重载，安装响应不代表插件初始化完成。

* **JSON 配置包**：核对目标适配器的合并配置，见 :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`。配置包本身不创建卡片。
* **JS 插件**：检查串口日志 ``JS module 'ID' setup ok``。若插件注册设备，在 **概览** 中核对卡片及状态。

.. _plugin-store-rest-session:

可选：建立 REST 会话
~~~~~~~~~~~~~~~~~~~~~

Web 登录默认开启。若尚未设置 ``admin`` 密码，请先在 Web UI 中设置。在未运行商店服务
的终端里，把示例 IP 换成 Hub 的局域网 IP，然后按提示输入密码：

.. code-block:: bash

   HUB_URL='http://192.168.1.50'
   HUB_COOKIE="$(mktemp)"
   python3 -c 'import getpass, json; print(json.dumps({"username": "admin", "password": getpass.getpass("Hub Web password: ")}))' |
     curl -fsS -c "$HUB_COOKIE" -X POST "$HUB_URL/api/auth/login" \
       -H 'Content-Type: application/json' --data-binary @-

在同一个终端复用会话：

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/modules"
   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/packs"
   curl -fsS -b "$HUB_COOKIE" "$HUB_URL/api/config/adapters"

升级 / 卸载
-----------

发布新版本前，先提高 ``module.json`` 中的版本号并重新打包。在 **商店** 中刷新目录，
再选择升级或卸载。整机重载会清除所有 JS 插件的定时器和轮询回调，再对符合加载条件的
插件调用 ``setup``。

使用 REST 自动升级时，先发送 ``POST /api/store/refresh``，轮询 ``GET /api/store/refresh``
直到 ``result`` 为 ``ok``。按目录返回的 ``type`` 和 ``id`` 提交请求。
以下命令分别用于升级和卸载 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin` 中的 ``my_js``，按需选择一条：

.. code-block:: bash

   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/store/upgrade" \
     -H 'Content-Type: application/json' \
     -d '{"type":"module","id":"my_js"}'

   curl -fsS -b "$HUB_COOKIE" -X POST "$HUB_URL/api/store/uninstall" \
     -H 'Content-Type: application/json' \
     -d '{"type":"module","id":"my_js"}'

安装、升级或卸载时可传 ``"reload": false`` 跳过自动重载，见 :ref:`rest-store`。
用完示例后运行 ``rm -- "$HUB_COOKIE"`` 删除 Cookie 文件。

``catalog.json`` 条目
---------------------

目录示例和完整字段见 :ref:`deploy-catalog-fields`。排查安装问题时，重点核对以下字段：

* ``type`` 和 ``runtime``：本地打包器对两类插件都写入 ``"type": "module"``。
  ``runtime`` 为 ``pack`` 时是配置包，为 ``js`` 时是 JS 插件。
* ``url``：`MiniHub 插件平台 <https://minihub.espressif.com/plugins/>`_ 与本地服务的下载路径可能不同。
  使用 :ref:`deploy-catalog` 返回的 ``url``，不要根据 ID 和版本拼接。
* ``size``：Hub 安装时核对大于 0 的 ``size`` 与整个 ``.mhub`` 的实际字节数，
  不校验目录中的 ``sha256``。``binary_size`` 不是包大小。
