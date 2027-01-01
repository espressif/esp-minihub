安全模型
========

:link_to_translation:`en:[English]`

当前，Web 登录只限制控制台和受保护 API 的访问。默认情况下控制台使用未加密的明文 HTTP；
仅当运维人员预置了证书和密钥时才提供 HTTPS（见“传输与更新”）。
默认启用 MQTT Broker 并允许匿名连接。出货前请按 :doc:`/device_connectivity/mqtt`
单独配置访问权限，或关闭不使用的 Broker。

登录与会话
----------

``CONFIG_MINIHUB_WEB_LOGIN_AUTH`` 默认开启，依赖 ``CONFIG_MINIHUB_WEB_UI``。
关闭登录或 Web UI 后，REST 服务仍可用，但不再执行这套登录和 Bearer 鉴权。
关闭 Web UI 后，``GET /`` 返回 404。

* **管理员**：用户名固定为 ``admin``，密码长度为 6–64 字节。首次登陆需要设置密码，设密成功后自动登录。
* **会话**：Host 只保留一个 ``mh_sess`` 会话，重新登录会替换原会话。
  空闲 5 分钟或登录满 8 小时后过期。通过鉴权的首页访问和受保护 API 的写请求
  （POST、PUT、PATCH、DELETE）会重置空闲计时，后台 GET 轮询和静态资源请求不会。
* **Bearer 令牌**：供脚本和局域网程序访问受保护的 HTTP 接口，请求头为
  ``Authorization: Bearer TOKEN``。``TOKEN`` 来自
  ``CONFIG_MINIHUB_WEB_LOGIN_AUTH_TOKEN``，默认为 ``espressif``。
  该令牌不创建、不刷新 ``mh_sess`` 会话。使用默认值的设备共用同一令牌。
  出货前请改成该部署专用的编译值，或清空编译值。
  编译值为空时，受保护的 HTTP 接口只接受会话 Cookie。

配网与恢复出厂
--------------

启动 Wi-Fi 时，若没有可用的 STA 凭据且启用了 ``CONFIG_MINIHUB_WIFI_PROVISIONING``，
Host 会创建无密码热点 ``PROV_MiniHub``。管理员密码尚未设置时，任何能访问初始化接口的
客户端都可以设置密码。首次启动或 :ref:`恢复出厂 <minihub-factory-reset>` 后，
请在受控网络中完成设密和 :doc:`配网 </networking_and_remote_access/networking_and_routing>`。

公开资源与接口
--------------

启用登录时，``GET /`` 未通过鉴权会重定向到 ``/login``，受保护的 REST 接口返回 401。
控制台脚本、图标和模块页面无需鉴权即可读取，不要在这些文件中保存密钥。
以下接口无需鉴权：

* ``GET /api/``、``GET /api/auth/status``，以及 ``/api/auth/`` 下的
  ``setup``、``login`` 和 ``logout`` POST 请求。

传输与更新
----------

默认情况下，Host 在 80 端口以明文 HTTP 提供服务，密码、Bearer 令牌和配置会在网络中明文传输。
当 ``/data/config/web_https_cert.pem`` 和 ``/data/config/web_https_key.pem`` 同时存在且有效时，
Host 改为在 443 端口提供 HTTPS，并为会话 Cookie 设置 ``Secure``。固件不会自动生成证书。
请限制访客网络访问 Hub。远程访问可通过 VPN、反向代理或 :doc:`/networking_and_remote_access/tailscale`，
并保留 Hub 登录和网络访问控制。Tailscale 保护隧道传输，Hub 端仍在设备本地提供控制台服务。

请使用受控的 HTTPS 服务器发布固件、资源和插件。下载来源决定 Hub 写入的内容。
资源、Web 和 LCD UI 在替换文件前核对 ``sha256``。固件索引里的 ``sha256``
用于比较元数据，下载时不按该字段校验镜像，见 :doc:`/products_and_field/hub_firmware_upgrade`。插件包不使用
``sha256`` 校验，见 :doc:`/plugins_and_api/api_reference/rest_api`。安全启动验证启动镜像的签名，
Flash 加密保护存储内容。

密钥放在哪
----------

* **NVS**：``minihub`` 命名空间保存密码哈希 ``web_pw``。
  ``minihub_ts`` 保存 Tailscale 配置和可选的授权密钥。
* **应用程序镜像**：``CONFIG_MINIHUB_WIFI_SSID``、``CONFIG_MINIHUB_WIFI_PASS``
  和 ``CONFIG_MINIHUB_WEB_LOGIN_AUTH_TOKEN`` 会编入镜像。请保留默认 SSID
  ``YOUR_SSID``，通过配网流程写入现场凭据。Bearer 令牌请按上文改成部署专用值或清空。
* **配置文件**：``GET /api/config/adapters`` 返回完整的适配器配置。
  不要在公共出厂配置中写入云凭据，也不要将适配器配置视为私密存储。见 :doc:`/how_the_hub_works/on_device_persistent_storage`。

开发接口与量产
--------------

``CONFIG_MINIHUB_DEV_FS_UPLOAD`` 默认开启，只控制 ``PUT /api/dev/fs/*``。
关闭该选项不会禁用随 Web UI 注册的 ``/api/dev/web/*``、``/api/dev/assets/*``
和 ``/api/dev/catalog/*``。启用登录时，这些文件接口都需要鉴权。

参考产品的预设默认不启用安全启动、Flash 加密或 NVS 加密。量产前请按
`ESP-IDF 安全指南 <https://docs.espressif.com/projects/esp-idf/zh_CN/latest/|idf_target|/security/index.html>`_
验证签名、密钥管理及 USB 串口和 JTAG 访问策略，再烧写 eFuse。
产品还需自行制定审计、漏洞响应和射频合规方案。见 :doc:`/products_and_field/deployment_and_production`。
