Thread
======

:link_to_translation:`zh_CN:[中文]`

MiniHub's ``thread`` adapter runs an OpenThread Border Router. On-chip Thread
and on-chip Zigbee are not started together; UART RCP Thread can start beside
Zigbee (if Zigbee also uses UART RCP on the same UART port, Zigbee starts and
Thread does not). Summary table: :doc:`radios`.

Radio path
----------

Choose under *MiniHub → Thread*:

* **Native** (``CONFIG_MINIHUB_THREAD_RADIO_NATIVE``) — Host SoC IEEE 802.15.4.
  On-chip Thread is not started when Wi-Fi or BLE Mesh is also ``enabled``.
* **UART Spinel RCP** (``CONFIG_MINIHUB_THREAD_RADIO_UART_RCP``) — Host talks to
  an external radio (ESP32-C6 or ESP32-H2) over UART Spinel. Host Wi-Fi and
  Thread then use separate radios. Defaults: UART port 1, 460800 baud, Host
  RX GPIO4 / TX GPIO5 (``CONFIG_MINIHUB_THREAD_RCP_*``).

Bring-up: ``MINIHUB_THREAD_UART_RCP=1 ./tools/build_firmware.py --app minihub thread build``
(applies ``configs/sdkconfig/feature/thread_uart_rcp.defaults``). Wire common GND,
Host TX→RCP RX and Host RX→RCP TX; flash ESP-IDF ``examples/openthread/ot_rcp`` at
the same baud. Enable ``adapters.wifi`` and ``adapters.thread``, then check
``GET /api/thread/status``.

External RCP probe
------------------

``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND`` (default on) checks that
the external RCP answers before the border router starts. With no reply the
border router stays down and the Host keeps running. The probe runs only when
Thread is enabled.

The two options under *UART RCP probe method* may both be on, or both off:

* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL`` — retry every
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC`` seconds (default 60).
* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ`` — off by default. When on, a level
  interrupt wakes the retry. ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO``
  must be a dedicated detect pin, not UART RX or TX. ``-1`` leaves the
  interrupt unarmed. The trigger is low (default) or high.

Adapter behaviour
-----------------

A border router registers no Hub points and has no ``devices[]``.

Enable ``CONFIG_MINIHUB_THREAD_ADAPTER`` (also ``select``s ``MINIHUB_MATTER_ADAPTER``).
Keep CHIP ``CONFIG_ENABLE_WIFI_STATION`` off so MiniHub owns STA. Dataset:
``GET`` / ``POST /api/thread/dataset``; live role/channel from ``GET /api/thread/status``.
Fields: :doc:`data_model` (:ref:`adapters-JSON`).

Start or stop the border router (no body; same login as other writes). These
routes exist only with that option:

* ``POST /api/thread/start`` — JSON ``status`` is ``ok``, or an ``esp_err``
  name plus optional ``message``
* ``POST /api/thread/stop`` — same ``status`` field; ``ok`` when the stack was
  already down

A JSON pack that injects a Thread ``devices[]`` creates paper devices nothing can
talk to, and a ``thread_ota`` plugin would have nothing to update, so do not
ship one. That is a convention, not an enforced limit: the validator lists
``thread`` as an injectable Host adapter and the Host pack loader merges the
devices into ``adapters.thread``, where the border router ignores them. Such a
pack loads normally and simply has nothing to talk to.
