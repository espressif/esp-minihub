Thread
======

:link_to_translation:`zh_CN:[中文]`

Thread is an IPv6 mesh over IEEE 802.15.4. MiniHub runs an OpenThread Border Router
that forwards IPv6 between the Thread network and Ethernet or Wi-Fi LAN. The
``thread`` adapter does not register device points. Device commissioning steps are in
:ref:`matter-over-thread`.

Build
-----

Open ``menuconfig`` per the :ref:`Matter build steps <matter-build>`.

Under **MiniHub → Builtin Adapters → Thread**, enable **Enable Thread radio**
(``CONFIG_MINIHUB_THREAD_ADAPTER``). That option also selects
``CONFIG_MINIHUB_MATTER_ADAPTER``.

Choose the radio under **Thread IEEE 802.15.4 radio**:

* **Native** (``CONFIG_MINIHUB_THREAD_RADIO_NATIVE``, default) — on-chip radio and
  Ethernet uplink. Do not enable Wi-Fi STA, BLE Mesh, or on-chip Zigbee at the same time.
* **UART Spinel RCP** (``CONFIG_MINIHUB_THREAD_RADIO_UART_RCP``) — external
  co-processor; uplink over Ethernet or Wi-Fi STA. Set port and pins under **UART
  Spinel RCP** to match wiring.

If you previously set ``MINIHUB_THREAD_UART_RCP=1``, clear it before switching back to
**Native**. Clearing the variable alone does not reset a saved radio mode.

.. _thread-rcp:

UART RCP wiring and probe
-------------------------

Wiring, default pins, and dual-RCP rules are in :ref:`radios-rcp`. Thread uses:

``CONFIG_MINIHUB_THREAD_RCP_UART_PORT``,
``CONFIG_MINIHUB_THREAD_RCP_UART_BAUD``,
``CONFIG_MINIHUB_THREAD_RCP_UART_RX_GPIO``, and
``CONFIG_MINIHUB_THREAD_RCP_UART_TX_GPIO``.

``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_WORKAROUND`` is on by default. The two retry
modes are independent:

* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL`` (default on) — retry every
  ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_POLL_INTERVAL_SEC`` seconds (default 60).
* ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ`` (default off) — dedicated sense pin,
  not UART RX or TX. Pin from ``CONFIG_MINIHUB_THREAD_UART_RCP_PROBE_IRQ_GPIO``
  (``-1`` disables interrupt). Default active low; active high is supported.

Starting and stopping the Border Router
---------------------------------------

1. Check radio combinations in :doc:`/device_connectivity/radios_and_access_overview` and connect Ethernet or Wi-Fi. Wi-Fi
   uplink requires Wi-Fi STA enabled.
2. In the Web console under **Config** → **Adapters**, enable Thread and save. To stop,
   clear the checkbox and save.
3. Confirm startup through the :ref:`Border Router status API <rest-thread-status>`.
   If the Hub is still waiting for an external RCP, check :ref:`wiring, baud, and RCP
   firmware <radios-rcp>`.

Automation can call the :ref:`start/stop APIs <rest-thread-start-stop>`. Stopping the
Border Router does not delete the network dataset.

Creating or joining a Thread network
------------------------------------

The operational dataset holds network key, channel, and related parameters. The Hub
keeps it in ``adapters.thread.dataset`` and reuses it on later starts. Setting
``adapters.thread.channel`` alone does not change the channel.

* **New network** — On first start, if no dataset is configured, the Hub creates a
  network and saves the dataset.
* **Join existing** — Obtain the operational dataset from the target network and write
  it through the :ref:`dataset API <rest-thread-dataset>`. Do not leak the dataset in
  logs, screenshots, or public configuration.

.. warning::

   Writing an empty dataset attempts to form a new network. Devices on the previous
   network do not migrate automatically.
