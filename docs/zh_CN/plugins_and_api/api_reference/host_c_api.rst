Host C API
==========

:link_to_translation:`en:[English]`

以下 C 接口供编入 Host 固件的代码调用。局域网客户端使用 :doc:`/plugins_and_api/api_reference/rest_api` 或
:doc:`/plugins_and_api/api_reference/mcp_api`，JavaScript 插件使用 :doc:`/plugins_and_api/api_reference/js_plugin_host_api`。

.. contents:: 接口分类
   :local:
   :depth: 1

.. _host-c-core:

MiniHub Core API
----------------

MiniHub Core 提供点位注册表、状态存储、事件总线和命令路由。每个逻辑设备对应一个
``minihub_point_t``，``point_id`` 格式为 ``协议.设备``，参数保存在 ``props.params`` 中。
``minihub_point_set()`` 仅在 ``value`` 或 ``props`` 变化时发布 ``point.updated``。
防抖窗口内的写入会立即更新状态，但不立即发布事件，也不写入历史记录。
事件补发方式见 :ref:`zh-point-events`。

.. only:: not hide_l3

   原生 ELF 模块优先通过 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins` 中的 Host 虚表调用 Core 服务。

配置持久化
~~~~~~~~~~

``minihub_paths_data_root()`` 返回数据根目录 ``/data``。``minihub_config.h`` 中的
``minihub_config_save_adapters()`` 将完整配置写入 ``/data/config/adapters.json``。
通过 HTTP 读写配置见 :ref:`rest-adapter-config`。

点位、事件与命令
~~~~~~~~~~~~~~~~

读取点位时，按返回值的所有权选择接口：

* ``minihub_point_get()`` 返回注册表内部指针。点位删除或重载后，指针可能失效。
* ``minihub_point_get_snapshot()`` 复制单个点位。用完后调用 ``cJSON_Delete(snapshot.props)``。
* ``minihub_point_list()`` 及按类型、适配器查询的列表接口会复制每项的 ``props``。
  用完后调用 ``minihub_point_list_free(list, count)``，不能只释放数组。

.. include-build-file:: inc/minihub_core.inc

.. _host-c-adapter:

MiniHub Adapter API
-------------------

适配器实现 ``minihub_adapter_t``。静态适配器用 ``REGISTER_ADAPTER(symbol)``
将指针放入链接段。参考产品在 ``main/adapters_setup.generated.c`` 中按清单和编译选项
调用 ``minihub_adapter_register()``，仅声明宏不能替代注册。

``minihub_adapter_load_all()`` 在初始化前检查配置和 :doc:`/device_connectivity/radios_and_access_overview` 中的射频限制。
首次加载时，注册表只将符合条件的适配器的配置子树传给 ``init(config)``。
随后 ``minihub_adapter_start_all()`` 再次检查射频冲突，调用符合条件的适配器的 ``start()``。

适配器运行期间，Host 可以调用：

* ``poll()`` （可选）：周期性执行。
* ``handle_command(cmd)``：处理发往该适配器的命令，包括 :ref:`rest-command`。
  ``cmd->params`` 中的 ``parameter`` 可指定要更新的实例参数，无需为每个参数注册点位。
* ``resync(config)`` （可选）：根据新配置原地重新发布该适配器的点位，无需重启适配器。

停止并释放适配器时，Host 依次调用已实现的 ``stop()`` 和 ``deinit()``。
重载时，``minihub_adapter_stop_all()`` 可保留运行中的 Zigbee 和 BLE Mesh 适配器。
重新加载配置后，若适配器被禁用或不再符合射频限制，注册表会停止它；
继续运行的适配器不会重复调用 ``start()``。

Host 通过 ``minihub_adapter_resync()`` 调用 ``resync(config)``。HTTP 和 RPC 处理函数
应使用 ``minihub_hub_resync_adapter_async()``，避免等待 ``poll()`` 持有的生命周期锁。

异步任务收到 ``ESP_ERR_NOT_SUPPORTED`` 或 ``ESP_ERR_NOT_FOUND`` 时回退到完整重载；
其他错误只记日志。完整重载会注销已停止适配器的点位，直到适配器重新注册。
Matter 适配器可通过原地同步保持配网卡片可见。

适配器注册与生命周期
~~~~~~~~~~~~~~~~~~~~

.. include-build-file:: inc/minihub_adapter.inc

.. _host-c-net:

网络 C API
----------

``minihub_net`` 封装 Host 上行（以太网 / Wi-Fi STA）初始化、IPv4 查询与 DNS 诊断。
启动顺序与 Kconfig 见 :doc:`/networking_and_remote_access/networking_and_routing`。

网络配置的持久化接口见 ``minihub_net_cfg.h``。通过 HTTP 修改配置使用
:ref:`POST /api/net/config <rest-net-config>`。

.. only:: not hide_l3

   原生插件的 ELF 白名单导出 ``minihub_net_dns_probe`` 与 ``minihub_net_has_ip``。
   下列其他 Host 声明和 ``esp_wifi_*`` 均不向原生插件导出。见 :doc:`/plugins_and_api/api_reference/module_abi_elf_native_plugins`。

网络连接与诊断
~~~~~~~~~~~~~~

.. include-build-file:: inc/minihub_net.inc

网络配置持久化
~~~~~~~~~~~~~~

.. include-build-file:: inc/minihub_net_cfg.inc
