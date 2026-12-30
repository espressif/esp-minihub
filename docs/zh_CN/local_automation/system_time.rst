系统时间
========

:link_to_translation:`en:[English]`

定时规则使用 UTC，Web 控制台按 Hub 的时区显示和编辑时间。时区只改变显示和输入的换算方式，
不校准系统时钟，也不改变已经保存的触发时刻。

校时
----

两款参考产品在 ``app_main()`` 中启动 SNTP，默认向 ``pool.ntp.org`` 请求时间。
使用自定义产品时，可在 :src:`application/minihub/main/main.c` 的 ``sntp_init_sync()``
中查看初始化方式。请确保设备能够解析服务器域名并访问时间服务器。

``CONFIG_LWIP_SNTP_UPDATE_DELAY`` 控制轮询间隔。启用 ``CONFIG_LWIP_SNTP_STARTUP_DELAY``
时，首次请求会随机延迟，最长延迟由 ``CONFIG_LWIP_SNTP_MAXIMUM_STARTUP_DELAY`` 设置。

时钟不准确时，HTTPS 证书校验可能失败。规则引擎在 UTC 年份早于 2020 年时跳过定时检查；
达到 2020 年后即按系统时间检查，不要求 SNTP 已同步。点位变化触发的规则不依赖日历时间。

在 Web 控制台中，浏览器会话内会比较浏览器的时间、时区与坐标和 Hub 的状态。时间偏差大于 10 秒、
时区不一致、Hub 未保存坐标或坐标移动超过 0.01 度时，控制台会确认是否同步。确认后通过
``POST /api/system/time`` 与 ``POST /api/location`` 写入，位置同时供天气查询使用，见 :ref:`rest-system`。

设置时区
--------

默认时区为 UTC+8（东八区）。通过 Web 控制台选择固定偏移，或使用 ``POST /api/system/timezone``
写入 ``{"id":"UTC+8"}``。偏移范围为 UTC−12 至 UTC+14，不自动切换夏令时。
零偏移写作 ``UTC``；非零偏移的小时部分从 1 开始，不加前导零，分钟可为 00、15、30 或 45。

例如，在 UTC+8 时区设置每天 20:00 执行，:doc:`规则 </local_automation/rules_engine>` 保存的 ``at`` 是 ``"12:00"``。
改为 UTC+9 后，同一规则在当地 21:00 执行。若仍需在当地 20:00 执行，请重新编辑并保存规则。

辨别时间戳
----------

* 点位的 ``updated_ms`` 和事件的 ``timestamp_ms`` 按设备启动以来的毫秒数计时。
* :ref:`点位历史 <rest-point-history>` 的 ``ts_ms`` 在系统 Unix 时间超过 1700000000 秒时
  使用 Unix 时间戳（秒数乘以 1000），否则使用启动以来的毫秒数。校时前后的记录可能采用不同的时间基准。
