Thread
======

:link_to_translation:`en:[English]`

MiniHub 的 ``thread`` 适配器运行 OpenThread Border Router。
片上 Thread 与片上 Zigbee 不能同时启动；外挂 UART RCP 的 Thread 可以和 Zigbee 同时
启动（若 Zigbee 也是 UART RCP 且共用同一个 UART 端口，则启动 Zigbee、不启动 Thread）。
总表见 :doc:`radios`。

射频路径
--------

在 *MiniHub → Thread* 下选择：

* **Native** （``CONFIG_MINIHUB_THREAD_RADIO_NATIVE``）— 使用 Host SoC 片上
  IEEE 802.15.4。与 Wi-Fi 或 BLE Mesh 同时 ``enabled`` 时，片上 Thread 不启动。
* **UART Spinel RCP** （``CONFIG_MINIHUB_THREAD_RADIO_UART_RCP``）— Host 经 UART
  Spinel 连接外挂射频（ESP32-C6 或 ESP32-H2），Wi-Fi 与 Thread 各用各的射频。
  默认：UART1、460800、Host RX=GPIO4 / TX=GPIO5（``CONFIG_MINIHUB_THREAD_RCP_*``）。

联调：``MINIHUB_THREAD_UART_RCP=1 ./tools/build_firmware.py --app minihub thread build``
（应用 ``configs/sdkconfig/feature/thread_uart_rcp.defaults``）。共地，Host TX→RCP RX、
Host RX→RCP TX；RCP 烧 ESP-IDF ``examples/openthread/ot_rcp`` （波特率与 Host 一致）。
打开 ``adapters.wifi`` 与 ``adapters.thread``，查 ``GET /api/thread/status``。

外挂 RCP 探测
-------------

``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND`` （缺省开）在启动 Border Router
之前先确认外挂 RCP 有应答。没有应答时不启动 Border Router，Host 继续运行。Thread
未使能时不做探测。

*UART RCP probe method* 里的两项可以同时打开，也可以都不开：

* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL`` — 按
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC`` （缺省 60 秒）重试。
* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ`` — 缺省关闭。打开后用电平中断唤醒重试。
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO`` 必须是独立检测脚，不能用 UART
  RX 或 TX。``-1`` 表示不挂中断。触发电平只有低（缺省）和高。

适配器行为
----------

Border Router **不** 登记 Hub 设备点、也 **没有** ``devices[]``。

使能 ``CONFIG_MINIHUB_THREAD_ADAPTER`` （同时 ``select`` ``MINIHUB_MATTER_ADAPTER``）。
保持 CHIP ``CONFIG_ENABLE_WIFI_STATION`` 关闭。dataset：``GET`` / ``POST /api/thread/dataset``；
角色/信道：``GET /api/thread/status``。字段见 :doc:`data_model` （:ref:`adapters-JSON`）。

启停 Border Router（无请求体；鉴权与其它写接口相同）。仅在打开上述选项时存在：

* ``POST /api/thread/start`` — JSON ``status`` 为 ``ok``，或 ``esp_err`` 名，
  失败时可能带 ``message``
* ``POST /api/thread/stop`` — 同样的 ``status``；协议栈本来就没开时也是 ``ok``

用 JSON 往 Thread 注入 ``devices[]``，只会造出没人能通信的纸面设备；
``thread_ota`` 插件也没有任何东西可升级，所以不要发布这样的 pack。这是约定，
不是强制限制：校验器把 ``thread`` 列为可注入的 Host 适配器，Host 的 pack
加载器也会把设备合并进 ``adapters.thread``，而 Border Router 直接忽略它们。
这样的 pack 照常加载，只是没有任何东西可通信。
