JS plugin BLE Host API
======================

:link_to_translation:`zh_CN:[中文]`

All plugins share one passive advertisement scanner under ``host.ble``, reference-counted.
Available when ``CONFIG_MINIHUB_BLE_MESH_SDK`` is enabled (``CONFIG_MINIHUB_BLE_SDK`` is
kept in sync). When disabled, these calls throw ``host.ble disabled``. Handle that in
``setup(host)``. Plugins that need this API should declare ``"requires": ["BLE"]`` in
``module.json``.

host.ble.ensureScan()
---------------------

On first use, starts continuous scan with no UUID filter. Each successful call adds a
reference and returns the new count; repeated calls from the same plugin count too. At
most 16 references across all plugins; exceeding that throws.

host.ble.releaseScan()
----------------------

Releases one reference and returns the remaining count. Stops scan when the count
reaches zero. Returns ``0`` if already zero. References are not tracked per plugin
today, and a JS runtime reload does not reset the count. Call ``releaseScan()`` once
for each successful ``ensureScan()`` when done; do not acquire references every poll.

host.ble.getAds({ company?, uuid16?, max? })
--------------------------------------------

Returns an array of advertisement snapshots. ``max`` defaults to 24, clamped to 0–24.
``company`` matches ``mfgCompany``; ``uuid16`` matches advertisement ``uuid16`` or
service data ``svcUuid16``. With both filters, an ad must match both.

Array elements::

  { addr: "aabbccddeeff", addrType: 0, rssi: -62, name: "sensor",
    uuid16: 0xfdcd,                        // only when present in the ad
    mfgCompany: 0x0499,                    // only with Manufacturer Data
    mfgData: [0x99, 0x04, 0x05, ...],     // small integers, raw bytes
    svcUuid16: 0xfdcd,                     // only with Service Data
    svcData: [0xcd, 0xfd, ...] }           // small integers, raw bytes

``mfgData`` and ``svcData`` are byte arrays; the first two bytes are little-endian
company ID and UUID16. For payload after the company ID, use ``ad.mfgData.slice(2)``
without Base64.

Poll advertisements with ``host.adapter.poll``. BLE bursts can fill a small event queue.
