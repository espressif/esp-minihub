使用 AI 助手开发 MiniHub
=========================

:link_to_translation:`en:[English]`

开发机上的插件 MCP 用于创建、校验和打包插件，不连接 Hub。
要查询设备状态或发送控制命令，请使用设备端 MCP 或 REST API。

选择开发任务
------------

将仓库根目录作为工作区打开。让助手先阅读 ``AGENTS.md``，再按任务读取
``.agent/skills/`` 下对应目录中的 ``SKILL.md``。

* **定制 Host 产品**：使用 ``minihub-host``。指定 ``application/`` 下的产品、板型和
  所需协议栈，见 :doc:`/products_and_field/host_customization` 和 :doc:`/device_connectivity/radios_and_access_overview`。
* **扩展已有适配器**：使用 ``minihub-plugin-l1`` 编写 JSON 配置包，见 :doc:`/plugins_and_api/store_plugins/json_plugins_configuration_packs`。
* **编写 JavaScript 插件**：使用 ``minihub-plugin-l2``，见 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins` 和 :doc:`/plugins_and_api/api_reference/js_plugin_host_api`。
* **修改编程指南**：使用 ``minihub-docs``，见 :doc:`/appendix/contributing`。

.. only:: not hide_l3

   原生 ELF 模块使用 ``minihub-plugin-l3``，见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins` 和 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

请明确告诉助手允许修改的目录和验收条件。例如，开发灯控插件时，指定插件 ID 和输出目录，
要求只注册一个灯的点位，将开关和亮度写入同一份 ``props.params``，见 :doc:`/how_the_hub_works/points_and_adapter_configuration`。
厂商集成和演示插件的存放位置见 :doc:`/appendix/contributing`。

在开发机上使用插件 MCP
-----------------------

Cursor 和 VS Code 的项目配置分别位于 ``.cursor/mcp.json`` 和 ``.vscode/mcp.json``，
两者都链接到 ``.agent/mcp/`` 下的配置文件。IDE 通过标准输入输出与
``python3 tools/minihub_plugin_mcp.py`` 通信，提供以下工具：

* ``plugin_guide``：查询插件开发说明。
* ``scaffold_plugin``：生成插件骨架。
* ``validate_plugin``：校验插件。
* ``pack_plugin``：在本地打包插件，默认在插件目录下生成 ``ID.mhub``。

本地打包不会更新部署服务器的目录，也不会将插件安装到 Hub。
按 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin` 发布到开发机上的商店，在 Web 控制台安装并验证设备状态。

操作已运行的 Hub
----------------

设备端 MCP 默认开启（``CONFIG_MINIHUB_MCP_SERVER``）。将客户端连接到
``http://HUB:18791/mcp``，把 ``HUB`` 替换为设备的 IPv4 地址。
未启用设备端 MCP 时，仍可通过 :doc:`/plugins_and_api/api_reference/rest_api` 操作 Hub。

先用 ``points.list`` 核对点位。确认目标设备和允许的操作范围后，再让助手调用
``command.invoke``。使用 ``hub.api`` 前，用 ``hub.routes`` 查询允许的方法和路径，
见 :doc:`/plugins_and_api/api_reference/mcp_api`。不要在提示词中粘贴密码、令牌或会话 Cookie。
