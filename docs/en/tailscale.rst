Tailscale (MicroLink)
=====================

:link_to_translation:`zh_CN:[中文]`

``CONFIG_MINIHUB_TAILSCALE`` (default **off**) builds
``components/minihub_tailscale`` (based on
`MicroLink <https://components.espressif.com/components/camm2325/microlink>`_).
When enabled, the Hub joins a tailnet as a leaf with a ``100.x`` address;
existing Web / REST / MCP listeners stay as they are. Ethernet / Wi-Fi uplink
remains as in :doc:`networking`.

License and naming
------------------

MicroLink is MIT (with other notices for bundled pieces such as WireGuard-related
code). Redistribute its copyright and license texts with firmware or source that
includes it. MicroLink's own license states it is an independent protocol
implementation and is **not affiliated with or endorsed by Tailscale Inc.**;
Tailscale and WireGuard are their owners' trademarks. When a product needs to
name Tailscale or use its logo, contact Tailscale for authorization. Using the
hosted Tailscale control plane is also subject to that service's account terms.

Enable and use
--------------

* **Install the Tailscale app on the phone:** install the official Tailscale
  app from the App Store / Google Play and sign in to the tailnet you will join.
* **Interactive login (preferred):** Config → Tailscale → Interactive login, or
  ``POST /api/tailscale/login``. The page shows ``login_url`` and a QR code;
  scan or open on a phone, then wait for ``state: connected``.
* **Remote console:** once connected, the same page shows ``http://100.x.y.z/``
  and a QR code so a phone already on the tailnet can open the Hub Web UI.
* **Auth key (optional):** ``POST /api/tailscale/config`` with ``auth_key``. The
  key is stored in NVS namespace ``minihub_ts`` and is never returned by GET
  (secrets inventory: :doc:`security`).
* **Long-lived Hubs:** in the admin console for your control plane, tag the
  device and disable node key expiry when that option exists. Interactive-login
  nodes cannot renew an expired node key by themselves (status
  ``reauth_required``).

Enable with menuconfig, ``configs/sdkconfig/feature/tailscale.defaults``, or a
product sdkconfig (``CONFIG_MINIHUB_TAILSCALE=y``). That fragment also sets
``CONFIG_MINIHUB_RAINMAKER=n`` (see :doc:`rainmaker`) and
``CONFIG_LWIP_PPP_SUPPORT=y`` (the latter so WireGuard's plain lwIP netif does
not trip esp-netif's global callback — Load access fault on ``netif_set_up``).
Subnet router, MagicDNS, and Tailscale SSH are out of scope for this release.

REST: ``GET/POST /api/tailscale/status|config|login|logout`` (session auth, only
when the Kconfig is on). ``GET /api/`` reports ``tailscale_enabled``.
