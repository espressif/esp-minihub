Host 架构与运行
===============

:link_to_translation:`en:[English]`

Host 固件由共享核心（Core）、内置适配器和产品选用的服务组成。Core 管理点位、
路由命令并分发事件，不直接调用具体的设备协议。产品决定编入哪些协议栈和服务，
运行时配置决定启用哪些适配器。

各层如何协作
------------

.. image:: ../../_static/architecture/layered.svg
   :align: center
   :alt: 用户入口通过 Core 将命令发给适配器，设备状态经点位和事件总线返回界面与规则引擎

以控制一盏 Zigbee 灯为例：

1. Web 控制台根据灯的 :doc:`点位 </how_the_hub_works/points_and_adapter_configuration>` 和 :doc:`类型目录 </how_the_hub_works/device_types_and_widgets>` 显示开关。
   外部应用也可以通过 :doc:`/plugins_and_api/api_reference/rest_api` 或 :doc:`/plugins_and_api/api_reference/mcp_api` 操作同一盏灯。
2. Core 按点位的 ``adapter`` 字段查找命令处理函数。Zigbee 适配器将命令转换为设备操作，
   由 Zigbee 协议栈负责通信。
3. 适配器把设备状态写回点位。界面、规则引擎和订阅事件的插件据此更新显示或执行动作。
   下发命令和确认设备状态是两个环节，见 :doc:`/how_the_hub_works/commands_and_state_updates`。

不是每个适配器都会注册设备点位。例如，Thread 边界路由器提供网络连接，
Matter over Thread 设备由 Matter 控制器管理。内置 MQTT Broker 负责转发消息，
由 :doc:`JS 插件 </plugins_and_api/api_reference/js_plugin_mqtt_host_api>` 解析消息并注册设备。

启动顺序
--------

参考产品的启动流程见 :src:`application/minihub/main/main.c`：

1. 挂载 :doc:`文件系统 </how_the_hub_works/on_device_persistent_storage>`，初始化 Core，读取配置并注册内置适配器。
2. 加载模块，将 JSON 配置包合入内存中的适配器配置。注册表根据开关和
   :doc:`射频限制 </device_connectivity/radios_and_access_overview>` 选择要初始化的适配器。
3. 初始化网络和时间同步，加载规则与场景，启动 Web 服务和已启用的 MQTT Broker。
4. 启动适配器，加载 JS 脚本，再启动适配器轮询任务。

Web 服务先于适配器启动。能打开控制台时，设备可能仍在入网或同步状态。

配置变更与软重载
----------------

修改适配器配置或安装插件后，Hub 可在不重启设备的情况下重新加载配置。
完整重载会重新读取配置、合并配置包、重载模块和适配器，再加载 JS 脚本、规则和场景。
部分射频适配器可保持运行。支持原地同步的适配器还可单独刷新点位，见 :ref:`host-c-adapter`。

* :ref:`POST /api/hub/reload <rest-hub-reload>` 等待重载结束。
* :ref:`保存适配器配置 <rest-adapter-config>` 默认异步请求重载。
  :ref:`MCP hub.reload <mcp-hub-reload>` 也只提交请求。

完整重载成功后，Hub 发布 ``hub.reloaded``。客户端收到事件后应重新获取点位列表；
重连后也应主动查询，不能假定重载前的点位仍然存在。

选择扩展方式
------------

* 已有适配器只需增加配置，使用 :doc:`JSON 配置包 </plugins_and_api/store_plugins/json_plugins_configuration_packs>`。
  需要处理消息或调用外部服务时，可编写 :doc:`JS 插件 </plugins_and_api/store_plugins/js_javascript_plugins>`。
* 要增加底层协议栈、驱动或内置服务，需 :doc:`定制 Host </products_and_field/host_customization>`。
  组件路径见 :doc:`/appendix/source_tree`。
* 要将设备映射到云端，可启用 :doc:`/networking_and_remote_access/rainmaker`。只需远程访问现有服务时，
  :doc:`/networking_and_remote_access/tailscale` 提供 IP 通道，不转换设备模型。

.. only:: not hide_l3

   原生模块通过 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins` 和 Host 导出的符号访问服务，见 :doc:`/plugins_and_api/store_plugins/elf_native_plugins`。
