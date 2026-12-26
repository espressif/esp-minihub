System time
===========

:link_to_translation:`zh_CN:[中文]`

Scheduled rules use UTC. The Web console displays and edits time in the Hub time
zone. The time zone only changes how times are shown and entered; it does not
calibrate the system clock or change trigger times already saved.

Time sync
---------

Both reference products start SNTP in ``app_main()``, by default requesting time from
``pool.ntp.org``. On a custom product, see initialization in
:src:`application/minihub/main/main.c` in ``sntp_init_sync()``. Ensure the device
can resolve the server name and reach the time server.

``CONFIG_LWIP_SNTP_UPDATE_DELAY`` sets the poll interval. When
``CONFIG_LWIP_SNTP_STARTUP_DELAY`` is enabled, the first request is delayed
randomly; the maximum delay is ``CONFIG_LWIP_SNTP_MAXIMUM_STARTUP_DELAY``.

An inaccurate clock can make HTTPS certificate checks fail. The rules engine skips
scheduled checks while the UTC year is before 2020; after 2020 it checks against
system time and does not require SNTP to have synced. Point-triggered rules do not
depend on calendar time.

In the Web console, the browser compares its time, time zone, and coordinates with the Hub
once per session. If the clock differs by more than 10 seconds, the time zone differs, no
coordinates are saved, or coordinates moved by more than 0.01 degrees, the console asks
whether to sync. Confirming writes them with ``POST /api/system/time`` and
``POST /api/location``; the coordinates also feed weather queries (see :ref:`rest-system`).

Setting the time zone
---------------------

The default time zone is UTC+8 (East 8). Choose a fixed offset in the Web console, or write
``{"id":"UTC+8"}`` with ``POST /api/system/timezone``. Offsets run from UTC−12 to
UTC+14; daylight saving is not applied automatically. Zero offset is written as
``UTC``; non-zero offsets use hour values from 1 upward without a leading zero;
minutes may be 00, 15, 30, or 45.

For example, with time zone UTC+8, a daily run at 20:00 local time is stored in
:doc:`/local_automation/rules_engine` as ``at`` ``"12:00"``. After switching to UTC+9, the same rule runs at
21:00 local. To keep a 20:00 local run, edit and save the rule again.

Reading timestamps
------------------

* Point ``updated_ms`` and event ``timestamp_ms`` count milliseconds since device boot.
* :ref:`Point history <rest-point-history>` ``ts_ms`` uses a Unix timestamp in
  milliseconds (seconds times 1000) when system Unix time exceeds 1700000000 seconds;
  otherwise it uses milliseconds since boot. Records before and after time sync may
  use different bases.
