Web 控制台
==========

:link_to_translation:`en:[English]`

.. _zh-web-first-login:

首次登录与配网
--------------

1. 在浏览器中打开 ``http://HUB/``，将 ``HUB`` 替换为 :doc:`/quick_start/getting_started` 中获取的地址。
2. 参考产品默认启用登录。首次访问时，为 ``admin`` 设置 6–64 字节的密码。
   设置成功后自动进入 **概览**。如果已设置密码，请直接登录。会话规则见 :doc:`/products_and_field/security_model`。
3. 如需连接 Wi-Fi，进入 **配置** → **网络**，选择 **Wi-Fi**，填写 SSID 和密码，
   点击 **保存 Wi-Fi**。保存空 SSID 会断开并停用 Wi-Fi 连接。
4. 如果此前连接的是配网热点，请将电脑或手机切换到目标网络，
   用串口日志中 ``wifi ip=`` 后的新地址重新打开控制台。
5. 打开 **系统**，核对固件和网页版本。

.. _zh-web-adapters:

启用适配器并查看设备
--------------------

在 **配置** → **适配器配置** 中勾选所需的适配器，点击 **保存**。Host 会保存配置并请求重载。
标有 **固件不支持** 的适配器未编入固件，不能直接启用。开关不会改变编译时选定的
射频模式；如果提示冲突，请按 :doc:`/device_connectivity/radios_and_access_overview` 检查片上射频和外接协处理器的组合。

适配器注册设备后，**概览** 按点位显示设备卡片。打开卡片可查看参数，操作可写控件后，
检查设备状态是否更新。通用产品不预装商店插件；如果尚未接入设备，可按
:doc:`/plugins_and_api/store_plugins/your_first_store_plugin` 安装示例插件并验证灯的开关状态。

**MiniHub 商店** 显示插件包及版本，不列出标记为 ``managed: false`` 的 Host RPC 条目。
在 **适配器配置** 中可查看适配器版本；若未提供该版本，则显示可用的模块版本。
运行时上报但未在 ``adapters.json`` 中配置的适配器只显示状态，不提供开关。

.. _zh-web-update:

单独更新网页
------------

控制台文件位于 ``storage`` 分区的 ``/data/web/``，不随 ``app-flash`` 或固件 OTA 更新。
在 **系统** 页点击 **检查更新**，有新版本时点击 **更新网页**。
Hub 根据部署服务器的 ``/api/web`` 索引更新网页。更新完成后刷新浏览器，核对网页版本。

定制控制台
----------

源码与设备路径
~~~~~~~~~~~~~~

``CONFIG_MINIHUB_WEB_UI`` 默认开启。构建时，``tools/minify_web_assets.py``
处理 ``components/minihub_web/web/`` 下的文件，并将 ``CONFIG_MINIHUB_WEB_VERSION``
指定的版本号写入网页资源。

* ``GET /`` 对应 ``/data/web/index.html``。启用登录时，未通过鉴权的请求会重定向到 ``/login``。
* ``GET /login`` 对应 ``/data/web/login.html``。
* ``GET /web/`` 加相对路径可访问 ``/data/web/`` 下的静态资源，无需登录。

文件不存在时，Host 会在 ``/store/preinstall/web/`` 下查找同名文件。
仍找不到首页时，参考产品显示固件内置提示页；找不到登录页时，``GET /login`` 返回 404。

Web 文件有三种存储方式，均在 **MiniHub** → **UI** → **Web UI** 中配置：

* ``MINIHUB_WEB_ASSET_GZIP`` （默认）：可压缩文件仅保留 ``.gz``。访问这些文件时，
  客户端须发送 ``Accept-Encoding: gzip``，否则返回 406。
* ``MINIHUB_WEB_ASSET_PLAIN``：仅保留未压缩文件。
* ``MINIHUB_WEB_ASSET_BOTH``：两种格式都保留，支持 gzip 的客户端优先使用压缩文件。

``login.html``、``version.txt``、``manifest.json`` 和 ``release_notes.txt`` 始终不压缩。

自定义登录页通过 ``GET /api/auth/status`` 判断是否需要设置密码或登录，见 :ref:`rest-login`。
设备卡片结合 ``GET /api/device_widgets`` 返回的类型目录和 ``GET /api/points`` 返回的实例参数
生成控件，通过 ``POST /api/devices/control`` 提交控制命令，见 :doc:`/how_the_hub_works/device_types_and_widgets` 和
:ref:`rest-control`。

构建时替换
~~~~~~~~~~

1. 将 ``CONFIG_MINIHUB_CUSTOM_WEB_SRC`` 设为仓库相对路径（如 ``application/myhub/web``）
   或绝对路径。留空则使用默认目录。构建要求目录中包含 ``index.html``；
   启用登录时还需提供 ``login.html``。
2. 重新构建并烧录 ``storage``。以下以 ``minihub`` 为例：

   .. code-block:: bash

      ./tools/build_firmware.py -app minihub build
      ./tools/build_firmware.py -app minihub -p PORT storage-flash

.. warning::

   ``storage-flash`` 会替换整个 ``/data``，包括适配器配置、规则、场景和 LCD 资源。
   若要保留现场配置，请 :ref:`zh-web-update`。

发布自定义网页
~~~~~~~~~~~~~~

``tools/deploy.sh`` 固定从 ``components/minihub_web/web/`` 发布，不读取
``CONFIG_MINIHUB_CUSTOM_WEB_SRC``。发布自定义控制台时，请显式指定资源目录和版本，例如：

.. code-block:: bash

   python3 tools/minify_web_assets.py --src application/myhub/web \
     --deploy-root "$HOME/workspace/minihub_store" --web-version v0.1.1 --encoding both

确认部署服务器提供了新版本后，按 :ref:`zh-web-update` 在设备上更新。

调试单个文件
~~~~~~~~~~~~

用 ``PUT /api/dev/web/`` 加相对路径替换单个文件，单次上限 512 KiB。
以下示例沿用 :ref:`rest-login` 中的 ``HUB`` 环境变量和 ``cookies.txt``：

.. code-block:: bash

   curl -fsS -b cookies.txt -X PUT "$HUB/api/dev/web/index.html" \
     --data-binary @components/minihub_web/web/index.html

上传未压缩文件会删除旧的同名 ``.gz`` 文件。若需保留两种格式，先上传未压缩文件，
再上传对应的 ``.gz`` 文件。请同步更新所有相关文件，避免页面与脚本版本不一致。

语言目录
~~~~~~~~

控制台共用一套页面，文案文件为 ``web/i18n/zh_CN.json`` 和 ``web/i18n/en.json``。
浏览器优先使用 ``localStorage`` 中的 ``minihub.lang``；未设置时，浏览器语言以
``zh`` 开头则使用中文，否则使用英文。切换语言后页面重新加载。

模块界面
~~~~~~~~

启用 ``CONFIG_MINIHUB_MODULE_THIRD_PARTY_UI_WEB`` 后，模块可通过
``/modules/ID/web/`` 提供 ``/store/modules/ID/web/`` 下的静态资源。
模块自行管理界面语言，见 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`。
