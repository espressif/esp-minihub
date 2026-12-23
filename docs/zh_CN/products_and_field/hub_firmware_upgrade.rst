Hub 固件升级
============

:link_to_translation:`en:[English]`

Hub OTA 只更新应用程序镜像。请使用对应产品的应用程序 ``.bin``，不要上传整机合并镜像。
Web 控制台和 LCD 界面单独更新，见 :doc:`/products_and_field/versions`。终端设备升级见 :doc:`/plugins_and_api/api_reference/rest_api`。

升级路径
--------

当前布局由构建决定。分区表、切换步骤和完整烧录见 :doc:`/products_and_field/deployment_and_production`。

* **外部暂存（默认）**：Hub 将镜像暂存到 SD 卡或 U 盘的 LittleFS 卷，核对项目名，
  记录介质和镜像的 SHA-256 摘要，然后重启进入 Vibe Mode。Vibe Mode 在写入 ``ota_0``
  前校验摘要，写入后再次重启。若 ``ota_0`` 的应用描述符有效且项目名非空，
  Vibe Mode 会拒绝项目名不同的镜像；应用 ELF 摘要相同时跳过复制。
* **内置双槽 A/B**：Hub 将镜像写入非活动槽，校验通过后切换启动槽并重启一次。

.. note::

   当前固件在两种布局下都会拒绝 RainMaker 云 OTA 任务。请使用部署服务器、自定义 URL 或本地上传。

在 Web 控制台升级
-----------------

打开 ``http://HUB/``，登录后进入 **系统** 页。

1. 使用外部暂存时，在 **升级写入位置** 选择 **SD 卡**、**U 盘** 或两者，并接入相应介质。
   同时选择两者时，Hub 优先尝试 SD 卡。介质须使用 LittleFS，
   **否则会要求格式化，格式化会清除介质上的所有数据。** 接入前请备份数据。量产时请保持
   ``CONFIG_MINIHUB_VIBE_FORMAT_ON_FAIL`` 关闭，避免挂载失败时自动格式化。
2. 选择一种升级方式：

   * **部署服务器**：点击 **检查更新**。出现新版本时，点击版本徽标查看发布说明，
     再点击 **更新固件**。Hub 使用商店配置中的服务器地址，查询 ``/api/firmware``
     而非插件目录 ``/api/catalog``。查不到已发布的固件时，请核对 :doc:`/products_and_field/versions` 中的板级 ID 和 ``boards.txt``。
   * **自定义 URL**：在 **自定义固件升级** 中填入应用程序镜像地址，点击 **从 URL 升级**。
     请使用可信的 HTTPS 地址。
   * **本地上传**：选择应用程序 ``.bin`` 文件，点击 **上传并升级**。文件由浏览器直接发送给 Hub。

3. 查看进度。使用外部暂存时，保持介质连接，直到 Hub 完成重启。重新登录后，
   在 **系统** 页确认正在运行的固件版本。

自动化升级
----------

以下示例沿用 :ref:`登录与会话 <rest-login>` 中的 ``HUB`` 和 ``cookies.txt``。

从部署服务器更新时，向 ``POST /api/update/apply`` 发送 ``{"type":"firmware"}``。
Hub 选择匹配芯片和板型的最高版本，仅在判定需要更新时启动 URL OTA。
请求成功不代表已开始下载，请查询 ``GET /api/ota``。索引中的 ``sha256``
用于判断构建产物是否变化。Vibe Mode 校验的是 Hub 暂存镜像后计算的摘要。

**URL OTA**：``POST /api/ota`` 一次最多读取 255 字节的 JSON 请求体，包含键名和引号。
Hub 会在下载地址中追加 ``chip``，并按可用信息追加 ``mac``、``board`` 和 ``cur_version``。
若预签名 URL 不允许追加查询参数，请改用本地上传。

.. code-block:: bash

   curl -fsS -b cookies.txt "$HUB/api/ota" \
     -H 'Content-Type: application/json' \
     -d '{"url":"https://updates.example/minihub.bin"}'

**上传 OTA**：``POST /api/ota/upload`` 的请求体必须是原始镜像，并带有非零
``Content-Length``。不要使用表单上传。

.. code-block:: bash

   curl -fsS -b cookies.txt "$HUB/api/ota/upload" \
     -H 'Content-Type: application/octet-stream' \
     --data-binary @application/minihub/build/minihub.bin

URL 请求返回 ``{"result":"started"}`` 表示任务已启动；上传返回 ``{"result":"ok"}``
表示镜像已就绪。已有任务进行时，两者均返回 HTTP 409。下载失败后需重新发起，不支持断点续传。

状态与介质处理
--------------

轮询 ``GET /api/ota``。``progress`` 为 0–100，未知时为 ``-1``；
``bytes_written`` 为已写入的字节数。根据 ``state`` 处理：

* ``0``：空闲。
* ``1``：正在下载或写入。
* ``2``：镜像已就绪，不代表新固件已启动。重启后核对 ``GET /api/system`` 的 ``version``。
* ``3``：升级失败，查看 ``error``。
* ``4``：外部介质需要格式化，``needs_format`` 指示 ``sdmmc`` 或 ``usb``。
  即使上传请求失败，也应检查是否处于此状态。

外部暂存可通过 ``POST /api/ota/targets`` 设置介质，例如 ``{"targets":["sdmmc","usb"]}``。
``GET /api/ota`` 的 ``ota_targets`` 返回已保存的选择。

状态为 ``4`` 时，调用 ``POST /api/ota/abort`` 可取消任务并保留介质数据。
确认可擦除后，向 ``POST /api/ota/format`` 发送与 ``needs_format`` 一致的目标，
例如 ``{"target":"usb"}``。格式化成功后，Hub 会尝试重新发起待处理的 URL 下载。
上传任务需重发文件；Web 控制台若仍保有所选文件，会自动重发。

启动与恢复
----------

启用引导回滚后，新镜像首次启动须确认可用。默认固件在进入应用程序前自动确认。
内置双槽下，新镜像若在确认前启动失败，设备会退回上一槽。确认后如需恢复，
请装入已知可用的应用程序镜像，或重新烧录。

外部暂存没有第二个运行槽。Vibe Mode 未找到介质或镜像时也会尝试启动 ``ota_0``。
若无法选中有效的 ``ota_0``，设备会停留在 Vibe Mode。复制失败可触发重启，
再次复制仍需待处理标志或强制恢复 GPIO。连续三次复制失败后停止自动重启。

检查串口日志和 NVS 命名空间 ``minihub`` 中的 ``vibe_result``，再选择恢复方式：

* **Host 仍能启动**：用已知可用的同产品镜像重新升级。
* **设备停留在 Vibe Mode**：若已配置强制恢复 GPIO，在 LittleFS 介质的 ``/Firmware/``
  目录中放入 ``firmware.bin`` 和 ``firmware.bin.sha256``。后者以 64 个十六进制字符
  保存镜像的 SHA-256 摘要。重启设备，在 Vibe Mode 启动时按住该 GPIO。
  未配置强制恢复 GPIO 时，请通过串口完整烧录。
