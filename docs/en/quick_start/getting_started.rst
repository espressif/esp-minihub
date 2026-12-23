Getting Started
===============

:link_to_translation:`zh_CN:[中文]`

The steps below use the reference product ``application/minihub/`` on an
``esp32_s31_function_coreboard_1`` board with 16 MB Flash. You need a serial connection
and a trusted LAN. For Ethernet, connect the board to a network that provides DHCP.

.. _minihub-toolchain-pin:

Prepare the build environment
-----------------------------

MiniHub requires ESP-IDF 6.2 or later. The reference product pins a fixed revision on
the ``release/v6.2`` branch (``git describe`` reports ``qa-test-full-v6.2-20261115``).
First follow the `ESP-IDF installation guide <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/get-started/index.html#installation>`_
for Python 3.10 or later and system dependencies.

If ESP-IDF is not installed yet, from the MiniHub repository root run:

.. code-block:: bash

   git clone -b release/v6.2 https://github.com/espressif/esp-idf.git
   git -C esp-idf checkout 2b10d1278a547f5dc92efbe516144b4ae85f80cb
   git -C esp-idf submodule update --init --recursive
   ./esp-idf/install.sh esp32s31
   . ./esp-idf/export.sh

If ESP-IDF is already installed, source ``export.sh`` from that tree. The build script
prefers ``IDF_PATH``; when unset it uses ``esp-idf/`` under the repository. Confirm the
revision matches the commit above, install PyYAML, and initialize the submodule needed
for the on-device MCP enabled by default:

.. code-block:: bash

   git -C "$IDF_PATH" rev-parse HEAD
   python3 -m pip install pyyaml
   git submodule update --init components/esp-claw

Set ``ESP_MATTER_PATH`` to a local ESP-Matter checkout only when building :doc:`Matter </device_connectivity/matter>`.

Build and flash
---------------

For a first flash or after a partition layout change, run a full flash. Replace
``/dev/ttyUSB0`` with your board's serial port and run from the MiniHub repository root:

.. warning::

   A full flash overwrites configuration, Web files, and installed plugins in the
   ``storage`` and ``modstore`` partitions. On a deployed device, back up anything you
   need to keep first.

.. code-block:: bash

   ./tools/build_firmware.py -app minihub -p /dev/ttyUSB0 build flash monitor

The build script generates build files from the :doc:`product configuration </products_and_field/host_products/index>`. The application image is ``application/minihub/build/minihub.bin``.
After flashing, ``monitor`` prints the serial log.

.. only:: not hide_l3

   Native modules are built separately; see :doc:`/plugins_and_api/store_plugins/elf_native_plugins`.

.. note::

   After a full flash, if the product and partition layout are unchanged, later updates
   can use ``app-flash`` to replace only the application image and keep existing
   configuration, Web files, and plugins. If the serial monitor is still running, press
   ``Ctrl+]`` to exit first.

   .. code-block:: bash

      ./tools/build_firmware.py -app minihub -p /dev/ttyUSB0 build app-flash monitor

Find the Hub address
--------------------

In the serial log, look for ``HTTP server on port 80`` and an IPv4 address on one of
these interfaces. ``MiniHub ready`` means initialization finished; it does not mean an
address is available yet.

* **Ethernet:** Read the address after ``eth ip=``.
* **Configured Wi-Fi:** Read the address after ``wifi ip=``.
* **First-time Wi-Fi provisioning:** With no saved Wi-Fi credentials, the reference
  product starts an open hotspot ``PROV_MiniHub``. Join that hotspot from a PC or phone,
  then read the address after ``wifi_ap ip=``, usually ``192.168.4.1``.

On the same network, open ``http://HUB/`` and replace ``HUB`` with the address you
chose. Next, finish :ref:`web-first-login` in the Web console. If you get no address or
the page does not load, see :ref:`trouble-web`.
