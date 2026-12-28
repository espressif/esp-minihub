Networking and routing
======================

:link_to_translation:`zh_CN:[中文]`

MiniHub reaches the LAN over Ethernet or Wi-Fi STA. ``minihub_net_init()`` starts
Ethernet; Wi-Fi is started by the ``wifi`` adapter. Both interfaces can be up; the
default IPv4 route prefers Ethernet. Coexistence with other wireless stacks is in
:doc:`/device_connectivity/radios_and_access_overview`.

Lower layers: ESP-IDF `ESP-NETIF <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/api-reference/network/esp_netif.html>`_
and `Wi-Fi driver <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/api-guides/wifi-driver/index.html>`_.

Kconfig
-------

* ``CONFIG_MINIHUB_NET_ETH`` — compile Ethernet support.
* ``CONFIG_MINIHUB_NET_WIFI_STA`` — compile Wi-Fi STA. At runtime, also enable
  ``adapters.wifi.enabled``.
* ``CONFIG_MINIHUB_WIFI_PROVISIONING`` — if no credentials at Wi-Fi start, open a
  provisioning SoftAP.
* ``CONFIG_MINIHUB_NET_WIFI_SOFTAP`` — declares SoftAP use outside ``minihub_net``; does
  not control the provisioning SoftAP above.
* ``CONFIG_MINIHUB_WIFI_COUNTRY_CODE`` — Wi-Fi country code, default ``CN`` (2.4 GHz
  channels 1-13).

Credentials and provisioning
----------------------------

The Wi-Fi adapter prefers credentials in the ``minihub_wifi`` NVS namespace. If no
non-empty SSID is stored, it falls back to ``CONFIG_MINIHUB_WIFI_SSID`` and
``CONFIG_MINIHUB_WIFI_PASS``. An empty SSID or placeholder ``YOUR_SSID`` in the build
means unset. An existing Ethernet connection does not block Wi-Fi startup.

1. Open the Web console over Ethernet, or join provisioning SoftAP ``PROV_MiniHub`` and
   visit ``http://192.168.4.1/``. The hotspot has no password, uses channel 1, and
   allows up to four clients. Provision only on a trusted network.
2. Under **Config** → **Network** → **Wi-Fi**, enter SSID and password and choose
   **Save Wi-Fi**. The Hub writes credentials to NVS. When saving over the provisioning
   hotspot, the Hub keeps the hotspot up and tries the target network.
3. After STA has an IPv4 address, join the target network on your PC or phone and open
   the console at the new address. After reboot, the Hub uses saved credentials and
   does not reopen the provisioning hotspot.

Country code and channels
-------------------------

The Wi-Fi regulatory domain defaults to country code ``CN``, which enables 2.4 GHz
channels 1-13. 802.11d is disabled so the configured country is not overridden by the
AP's country IE; ESP-IDF selects the allowed channels and transmit power from the code.

Under **Config** → **Network** → **Wi-Fi**, select a country code and choose **Apply
country**, or call ``POST /api/net/country``. The setting is saved to NVS; if Wi-Fi is
already running, STA reconnects to use the new channel list. ``GET /api/system`` returns
the active ``country``, starting channel ``schan``, and channel count ``nchan`` under
``net.wifi``.

Default route
-------------

When an interface gets IPv4 or the link drops,
``minihub_net_refresh_default_netif()`` picks the default interface in this order:

1. Ethernet with IPv4.
2. Wi-Fi STA with IPv4.
3. If neither has IPv4, prefer the Ethernet interface if created, else Wi-Fi STA.

This does not test Internet reachability. If Ethernet has an address but the gateway is
down, traffic does not fall back to Wi-Fi. Apps may need new TCP connections after
uplink changes.

REST: network configuration
---------------------------

Under **Config** → **Network**, choose **Ethernet** or **Wi-Fi** and set **DHCP mode**
to **Auto** or **Manual**. For manual mode, enter IPv4 address, mask, and gateway. DNS
servers are configured independently of the IP mode: you can set primary and backup DNS
in either mode, and they take precedence over every other source. The resolved order is
custom DNS, then DHCP-provided DNS, then the gateway IP: with both DNS fields empty, the
Hub uses the DHCP-provided servers, falling back to the gateway IP when DHCP supplies none.
In Auto mode, saving both fields empty also triggers a DHCP renew for the latest DNS.
The Hub saves per-interface settings and restores them after reboot. After changing the
active interface address, reconnect at the new address.

Click **Save network config** to save DHCP mode, IPv4 addresses, and DNS. In the Wi-Fi
section, **Save Wi-Fi** saves only the SSID/password, and **Apply country** applies the
Wi-Fi country code.

Automation uses ``POST /api/net/wifi`` for Wi-Fi credentials and ``POST /api/net/config``
for addresses and DNS. Example static Ethernet:

.. code-block:: JSON

   {
     "iface": "eth",
     "dhcp": false,
     "ip": "192.168.1.50",
     "netmask": "255.255.255.0",
     "gw": "192.168.1.1",
     "dns": ["8.8.8.8", "1.1.1.1"]
   }

To switch Wi-Fi to DHCP, POST ``{"iface":"wifi","dhcp":true}``. DNS can be set in the
same way with DHCP enabled, for example
``{"iface":"wifi","dhcp":true,"dns":["223.5.5.5","1.1.1.1"]}``; send an empty ``dns``
array (or empty ``dns_main``/``dns_backup``) to clear the custom override. In DHCP
mode that also triggers a renew so the latest DNS is installed. Parameters and
responses are in :ref:`rest-net-config`.

Expected log lines
------------------

* ``Ethernet started`` — driver up; physical link may still be down.
* ``Ethernet link up, MAC …`` — link up.
* ``eth got IP`` / ``wifi got IP`` — IPv4 on Ethernet or Wi-Fi STA.
* ``wifi_ap got IP`` — provisioning hotspot has a local address; STA may not be online.
* ``MiniHub ready`` — local services up; uplink may still be missing.

Troubleshooting
---------------

* **STA down, no provisioning hotspot** — Check that the Wi-Fi adapter is enabled and
  credentials are correct. Wrong credentials fail connection but count as "set"; they do
  not reopen the hotspot automatically.
* **Network config failed** — HTTP 400 when the body exceeds 2048 bytes, JSON is
  invalid, ``iface`` is not ``eth`` or ``wifi``, or ``dhcp`` is missing or not boolean.
  If the response is ``result: "fail"``, check ``error``, interface availability, and
  static address format.

Optional Internet paths
-----------------------

Use :doc:`/networking_and_remote_access/tailscale` for remote Hub access, or :doc:`/networking_and_remote_access/rainmaker` to bridge points to the
cloud. The LAN :doc:`/device_connectivity/mqtt` broker does not depend on either service.

C API
-----

``minihub_net_has_ip()`` also considers the provisioning hotspot. A hotspot-only
address still makes the function return ``true``; that is not uplink. Use
``minihub_net_get_iface_status()`` for Ethernet and Wi-Fi STA separately. Definitions
are in :ref:`host-c-net`.
