Thread
======

:link_to_translation:`en:[English]`

Thread 是基于 IEEE 802.15.4 的 IPv6 网状网络协议。MiniHub 运行 OpenThread 边界路由器，
在 Thread 网络与以太网或 Wi-Fi 局域网之间转发 IPv6 数据包。
``thread`` 适配器不注册设备点位。设备配网步骤见 :ref:`matter-over-thread`。

构建
----

按 :ref:`Matter 构建说明 <matter-build>` 打开 ``menuconfig``。
进入 **MiniHub → Builtin Adapters → Thread**，勾选 **Enable Thread radio**
（``CONFIG_MINIHUB_THREAD_ADAPTER``）。该选项会同时选中 ``CONFIG_MINIHUB_MATTER_ADAPTER``。

在 **Thread IEEE 802.15.4 radio** 中选择射频模式：

* **Native** （``CONFIG_MINIHUB_THREAD_RADIO_NATIVE``，默认）：使用片上射频和以太网上行。
  不要同时启用 Wi-Fi STA、BLE Mesh 或片上 Zigbee。
* **UART Spinel RCP** （``CONFIG_MINIHUB_THREAD_RADIO_UART_RCP``）：使用外接射频协处理器，
  可通过以太网或 Wi-Fi STA 上行。在 **UART Spinel RCP** 子菜单中按接线设置串口和引脚。

若曾设置 ``MINIHUB_THREAD_UART_RCP=1``，切回片上射频前请取消该环境变量，
再选择 **Native**。仅取消环境变量不会重置已保存的射频模式。

.. _zh-thread-rcp:

UART RCP 接线与探测
-------------------

接线、默认引脚和双 RCP 要求见 :ref:`radios-rcp`。Thread 使用以下选项匹配板卡接线：
``CONFIG_MINIHUB_THREAD_RCP_UART_PORT``、
``CONFIG_MINIHUB_THREAD_RCP_UART_BAUD``、
``CONFIG_MINIHUB_THREAD_RCP_UART_RX_GPIO`` 和
``CONFIG_MINIHUB_THREAD_RCP_UART_TX_GPIO``。

``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND`` 默认开启。以下两种重试方式可独立启停：

* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL`` （默认开启）：每隔
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC`` 秒重试（默认 60 秒）。
* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ`` （默认关闭）：使用独立检测引脚，
  不要使用 UART RX 或 TX。通过 ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO``
  设置引脚（``-1`` 表示不启用中断）。默认低电平触发，也可改为高电平触发。

启停边界路由器
--------------

1. 按 :doc:`/device_connectivity/radios_and_access_overview` 检查射频组合，连接以太网或 Wi-Fi。使用 Wi-Fi 上行时，须启用 Wi-Fi STA。
2. 在 Web 控制台的 **配置** → **适配器配置** 中启用 Thread 并保存。要停用时，取消勾选并保存。
3. 通过 :ref:`边界路由器状态接口 <rest-thread-status>` 确认启动结果。
   若 Hub 仍在等待外接 RCP，请检查 :ref:`接线、波特率和 RCP 固件 <radios-rcp>`。

自动化程序可直接调用 :ref:`启停接口 <rest-thread-start-stop>`。停止边界路由器不会删除网络数据集。

创建或加入 Thread 网络
----------------------

Thread 运行数据集（Operational Dataset）包含网络密钥、信道等参数。Hub 将数据集保存在
``adapters.thread.dataset`` 中，后续启动时沿用。单独设置 ``adapters.thread.channel`` 不会改变信道。

* **创建新网络**：首次启动时，若未配置数据集，Hub 会自动创建网络并保存数据集。
* **加入已有网络**：从目标网络获取运行数据集，通过 :ref:`数据集接口 <rest-thread-dataset>`
  写入 Hub。请勿在日志、截图或公开配置中泄露数据集。

.. warning::

   写入空数据集会尝试创建新网络。原网络中的设备不会自动迁移。
