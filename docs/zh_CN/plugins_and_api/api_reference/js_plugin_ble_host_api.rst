JS 插件 BLE Host API
====================

:link_to_translation:`en:[English]`

所有插件通过 ``host.ble`` 共用一个按引用计数管理的被动广播扫描器。在启用
``CONFIG_MINIHUB_BLE_MESH_SDK`` 时可用（内部 ``CONFIG_MINIHUB_BLE_SDK`` 与之同步）。
未启用时，调用这些方法会抛出 ``host.ble disabled``。可在 ``setup(host)`` 中处理此错误。
依赖此接口的插件应在 ``module.json`` 中声明 ``"requires": ["BLE"]``。

host.ble.ensureScan()
---------------------

首次调用时启动连续扫描，不按 UUID 过滤。每次成功调用都增加一次引用并返回新计数，
同一插件重复调用也会计数。所有插件最多持有 16 个引用，超出上限时抛出异常。

host.ble.releaseScan()
----------------------

释放一次引用并返回剩余计数。计数降至 0 时停止扫描。计数已为 0 时仍返回 0。
当前实现不按插件跟踪引用，JS 运行时重载也不会重置计数。停止使用扫描器时，
请为每次成功的 ``ensureScan()`` 调用一次 ``releaseScan()``，不要在轮询回调中反复申请引用。

host.ble.getAds({ company?, uuid16?, max? })
--------------------------------------------

返回广播快照数组。``max`` 默认为 24，取值限制在 0–24。
``company`` 匹配 ``mfgCompany``；``uuid16`` 匹配广播的 ``uuid16`` 或服务数据的 ``svcUuid16``。
同时指定两个过滤条件时，广播必须满足两者。

数组元素::

  { addr: "aabbccddeeff", addrType: 0, rssi: -62, name: "sensor",
    uuid16: 0xfdcd,                        // 仅当广播中存在
    mfgCompany: 0x0499,                    // 仅当有 Manufacturer Data
    mfgData: [0x99, 0x04, 0x05, ...],     // 原始字节的小整数数组
    svcUuid16: 0xfdcd,                     // 仅当有 Service Data
    svcData: [0xcd, 0xfd, ...] }           // 原始字节的小整数数组

``mfgData`` 和 ``svcData`` 都是字节数组，前两个字节分别为小端序的厂商 ID 和 UUID16。
例如，用 ``ad.mfgData.slice(2)`` 读取厂商 ID 之后的载荷，无需 Base64 解码。

请使用 ``host.adapter.poll`` 轮询广播。BLE 广播可能集中到达，事件队列容量有限。
