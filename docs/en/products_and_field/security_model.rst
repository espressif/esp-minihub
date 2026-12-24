Security model
==============

:link_to_translation:`zh_CN:[中文]`

Today, Web login limits access to the console and protected APIs only. By default the
console is plain HTTP and is not encrypted; it serves HTTPS only when the operator has
provisioned a certificate and key (see Transport and updates). The MQTT Broker is on by default
and allows anonymous clients. Before shipment, set access control per
:doc:`/device_connectivity/mqtt`, or disable an unused Broker.

Login and sessions
------------------

``CONFIG_MINIHUB_WEB_LOGIN_AUTH`` is on by default and depends on ``CONFIG_MINIHUB_WEB_UI``.
With login or Web UI off, REST still runs, but this login and Bearer flow does not apply.
With Web UI off, ``GET /`` returns 404.

* **Administrator:** The username is fixed to ``admin``. Password length is 6–64 bytes.
  First sign-in sets the password; after setup, the session is established automatically.
* **Session:** The Host keeps one ``mh_sess`` session; a new login replaces the previous
  one. Idle timeout is 5 minutes; absolute lifetime is 8 hours. Authenticated home page
  loads and write requests on protected APIs (POST, PUT, PATCH, DELETE) refresh idle time;
  background GET polling and static assets do not.
* **Bearer token:** For scripts and LAN programs calling protected HTTP APIs, send
  ``Authorization: Bearer TOKEN``. ``TOKEN`` comes from ``CONFIG_MINIHUB_WEB_LOGIN_AUTH_TOKEN``
  (default ``espressif``). The token does not create or refresh ``mh_sess``. Devices that
  keep the default share the same token. Before shipment, set a build-time value unique
  to the deployment, or clear the compiled value. When the compiled value is empty,
  protected HTTP APIs accept session cookies only.

Provisioning and factory reset
------------------------------

When Wi-Fi starts, if there are no usable STA credentials and
``CONFIG_MINIHUB_WIFI_PROVISIONING`` is on, the Host opens the open SoftAP
``PROV_MiniHub``. Until the admin password is set, any client that can reach the setup
API can set the password. After first boot or :ref:`factory reset <minihub-factory-reset>`,
finish password setup and :doc:`provisioning </networking_and_remote_access/networking_and_routing>` on a controlled network.

Public resources and APIs
---------------------------

With login on, unauthenticated ``GET /`` redirects to ``/login``; protected REST returns
401. Console scripts, icons, and module pages are readable without authentication. Do not
store secrets in those files. These APIs need no authentication:

* ``GET /api/``, ``GET /api/auth/status``, and POST ``setup``, ``login``, and ``logout``
  under ``/api/auth/``.

Transport and updates
---------------------

By default the Host serves plain HTTP on port 80, so passwords, Bearer tokens, and
configuration travel in cleartext. When both ``/data/config/web_https_cert.pem`` and
``/data/config/web_https_key.pem`` are present and valid, the Host serves HTTPS on port
443 instead and sets the session cookie with ``Secure``. The firmware never generates
a certificate. Restrict guest access to the Hub. Remote access can use VPN, a reverse proxy, or
:doc:`/networking_and_remote_access/tailscale`, with Hub login and network ACLs still in place. Tailscale protects the
tunnel; the Hub still serves its own console on the device.

Publish firmware, assets, and plugins from controlled HTTPS servers. The download URL
decides what the Hub writes. Assets, Web, and LCD UI verify ``sha256`` before replacing
files. The firmware index ``sha256`` is used for metadata comparison; downloads do not
verify the image with that field (:doc:`/products_and_field/hub_firmware_upgrade`). Plugin packages are not checked with
``sha256`` (:doc:`/plugins_and_api/api_reference/rest_api`). Secure boot verifies signatures on boot images; flash
encryption protects stored content.

Where secrets live
------------------

* **NVS:** Namespace ``minihub`` holds the password hash ``web_pw``. Namespace
  ``minihub_ts`` holds Tailscale settings and an optional auth key.
* **Application image:** ``CONFIG_MINIHUB_WIFI_SSID``, ``CONFIG_MINIHUB_WIFI_PASS``,
  and ``CONFIG_MINIHUB_WEB_LOGIN_AUTH_TOKEN`` are compiled in. Keep the default SSID
  ``YOUR_SSID`` and provision field credentials through the provisioning flow. Set the
  Bearer token as above for each deployment or clear it.
* **Config files:** ``GET /api/config/adapters`` returns the full adapter configuration.
  Do not put cloud credentials in public factory config; adapter config is not private
  storage. See :doc:`/how_the_hub_works/on_device_persistent_storage`.

Developer APIs and production
-----------------------------

``CONFIG_MINIHUB_DEV_FS_UPLOAD`` is on by default and gates only ``PUT /api/dev/fs/*``.
Turning it off does not disable ``/api/dev/web/*``, ``/api/dev/assets/*``, or
``/api/dev/catalog/*`` registered with the Web UI. With login on, those file APIs require
authentication.

Reference recipes do not enable secure boot, flash encryption, or NVS encryption. Before
production, follow the
`ESP-IDF security guide <https://docs.espressif.com/projects/esp-idf/en/latest/|idf_target|/security/index.html>`_
for signatures, key handling, and USB serial and JTAG policy, then burn eFuses. Products
still need audit, vulnerability response, and radio compliance plans. See :doc:`/products_and_field/deployment_and_production`.
