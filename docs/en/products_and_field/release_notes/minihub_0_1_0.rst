MiniHub 0.1.0
=============

:link_to_translation:`zh_CN:[中文]`

First public MiniHub Host release on ESP-IDF 6.2, targeting ESP32-S31 in preview support.

Reference products
------------------

* :doc:`/products_and_field/host_products/minihub`: ``ESP32-S31-Function-Coreboard-1``, Ethernet and Wi-Fi STA,
  no LCD, optional Thread.
* :doc:`/products_and_field/host_products/minihub_lcd`: ``ESP32-S31-Korvo-1``, Wi-Fi STA and touch UI; default
  recipe disables Ethernet and Thread. Local configuration and separate LCD UI updates.

Main features
-------------

* Configure the network, manage adapters, and install Store plugins from the Web console.
  SoftAP provisioning when no Wi-Fi credentials are available.
* Built-in MQTT Broker, local rules and scenes, optional BLE Mesh, Zigbee, and Matter.
* REST API, WebSocket events, and on-device MCP; remote device control via RainMaker.
* Separate updates for firmware, Web console, and device assets. Default firmware upgrade
  uses external staging and Vibe Mode.

Build and flash: :doc:`/quick_start/getting_started`.
