JS 插件 Host API
================

:link_to_translation:`en:[English]`

JavaScript 插件通过 ``host`` 对象访问 Hub。清单和运行环境见 :doc:`/plugins_and_api/store_plugins/js_javascript_plugins`，
安装与远程调用见 :ref:`rest-store`。

插件入口 setup(host)
--------------------

Hub 每次加载或重载已启用的插件时，调用一次 ``main.js`` 中的 ``setup(host)``，
传入提供各项接口的 ``host`` 对象。若未定义 ``setup`` 函数，Hub 会记录警告并跳过初始化。
Host 不等待 ``setup`` 返回的 Promise。请在首次 ``await`` 前注册 RPC 处理函数。

.. code-block:: javascript

   function setup(host) {
     host.log.info("Plugin loaded");
   }

每个 ``main.js`` 在独立的函数作用域内执行，但所有插件共用一个 JS 上下文和工作线程。
避免写入 ``globalThis``，并保持回调简短。点位注册和命令处理示例见 :doc:`/plugins_and_api/store_plugins/your_first_store_plugin`。

按功能查找接口
--------------

.. toctree::
   :maxdepth: 1

   核心接口：点位、命令、事件、定时器、HTTP、配置与 RPC </plugins_and_api/api_reference/js_plugin_core_host_api>
   网络与加密：host.net、host.crypto </plugins_and_api/api_reference/js_plugin_network_and_crypto_api>
   BLE 广播扫描：host.ble </plugins_and_api/api_reference/js_plugin_ble_host_api>
   mDNS 服务发现：host.mdns </plugins_and_api/api_reference/js_plugin_mdns_host_api>
   MQTT 发布与订阅：host.mqtt </plugins_and_api/api_reference/js_plugin_mqtt_host_api>
