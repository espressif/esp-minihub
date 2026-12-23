Tailscale
=========

:link_to_translation:`zh_CN:[中文]`

MiniHub uses `MicroLink <https://components.espressif.com/components/camm2325/microlink>`_
to join a Tailscale tailnet as a leaf node. Authorized devices can reach enabled Web,
REST, and MCP services on the Hub's ``100.x`` address and original listen ports.
Joining the tailnet does not expose other LAN devices by itself.

Build
-----

Tailscale is off in the firmware by default. Enable ``CONFIG_MINIHUB_TAILSCALE``,
then rebuild and reflash. ``CONFIG_MINIHUB_TAILSCALE_HOSTNAME`` is a fallback hostname;
the saved runtime hostname takes priority. To pin a name before first connect, save the
hostname in the Web console before login.

Enable and login
----------------

Configure Ethernet or Wi-Fi uplink per :doc:`/networking_and_remote_access/networking_and_routing`. The Hub needs IPv4 and reach
to the Tailscale control plane. A provisioning-hotspot address alone is not enough for
a tunnel.

Interactive login is the usual setup path:

1. Install the official Tailscale client on a phone or admin PC and sign in to the
   target tailnet.
2. In the Web console under **Config** → **Tailscale**, set the hostname, select
   **Enable Tailscale**, and choose **Apply**.
3. Choose **Interactive login**. The Hub clears the old MicroLink node session and
   requests new authorization. Interactive login also enables the service if it is still disabled.
4. After the page shows a login link and QR code, complete authorization on a device
   already signed in to Tailscale. The link may appear a few seconds after the request.
5. When state is ``connected`` and a tunnel address is shown, use ``http://100.x.y.z/``
   or the remote-console QR code on the page.

.. only:: html

   .. raw:: html

      <div style="container-type:inline-size">
        <style>@container (max-width:735px) { iframe.tailscale-demo { height:1000px } }</style>
        <iframe class="tailscale-demo" src="../_static/tailscale/index.html?lang=en" title="Access MiniHub over Tailscale (interactive demo)" loading="lazy"
                height="620" style="display:block;width:100%;border:0"></iframe>
        <p style="text-align:center"><a href="../_static/tailscale/index.html?lang=en" target="_blank" rel="noopener">Open demo in a new window</a></p>
      </div>

Interactive login ignores a saved auth key but does not delete it. To drop the key,
check **Clear saved auth key** and choose **Apply** before interactive login.

Auth keys suit unattended deploy or devices without someone to scan a QR. Enter the key
under **Optional auth key**, enable **Enable Tailscale**, then **Apply**. The field
does not echo a saved key; the status line shows **auth key saved**. Applying restarts
or starts the tunnel with the new settings.

Tags and key expiry are managed in the Tailscale control plane; the Hub does not
re-authorize by itself.

Status
------

The Web console and ``GET /api/tailscale/status`` use these states:

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - ``state``
     - Meaning
   * - ``disabled``
     - Disabled in runtime config; tunnel not running.
   * - ``waiting_net``
     - Enabled, but the Hub has no IPv4 yet.
   * - ``starting``
     - Connecting, registering, or reconnecting to the control plane.
   * - ``needs_login``
     - Interactive authorization required; response usually includes ``login_url``.
   * - ``connected``
     - Tunnel up; when ``ipv4`` is present, use it to reach the Hub.
   * - ``reauth_required``
     - Node auth expired; run interactive login again or configure a valid auth key.
   * - ``error``
     - MicroLink init or runtime failure; see ``error`` in the response and device logs.

The status response always includes ``enabled``, ``auth_key_set``, ``state``, and
``hostname``. ``ipv4``, ``login_url``, and ``error`` appear only when set.
``auth_key_set`` means a key exists in NVS, not that the control plane accepted it.

Save and logout
---------------

Runtime settings live in NVS namespace ``minihub_ts``:

* ``enabled`` — start automatically once IPv4 is available.
* ``hostname`` — node name in the control plane.
* ``auth_key`` — optional enrollment key; never returned in status or the Web UI.

Disabling **Enable Tailscale** and choosing **Apply** stops the tunnel but keeps
hostname and auth key. **Log out** clears the MicroLink node session, stops the tunnel,
and sets ``enabled`` to false. The auth key is kept by default; check **Clear saved
auth key** as well to delete it.

REST
----

These routes register only when Tailscale is compiled in and use Host API authentication:

.. list-table::
   :header-rows: 1
   :widths: 30 30 40

   * - Route
     - Request
     - Result
   * - ``GET /api/tailscale/status``
     - No body
     - Status fields above.
   * - ``POST /api/tailscale/config``
     - Required boolean ``enabled``; optional ``hostname``, ``auth_key``, or
       ``clear_auth_key: true``
     - Save NVS; start, restart, or stop the tunnel.
   * - ``POST /api/tailscale/login``
     - Body ignored
     - Enable service, clear old node session, start interactive login; returns current
       status.
   * - ``POST /api/tailscale/logout``
     - Optional ``clear_auth_key: true``
     - Clear node session and disable service; optionally delete auth key.

* ``config`` body limit 512 bytes. HTTP 400 when ``enabled`` is missing or not boolean,
  JSON is invalid, or the body is too large. Omitting ``auth_key`` or sending an empty
  string keeps the previous key. ``clear_auth_key: true`` wins over a new key in the
  same request.
* ``logout`` parses at most 256 bytes. Invalid or oversized body still logs out but
  keeps the key. To confirm deletion, check ``auth_key_set`` is ``false`` on status.
* ``tailscale_enabled`` on ``GET /api/`` only means the firmware includes the feature.
  ``result: "ok"`` on config or login does not mean the tunnel is connected; check
  ``state`` and ``ipv4``.

Security boundary
-----------------

Tailscale protects transport on the tunnel; it does not change how the Hub serves its
own console on the device (HTTP by default, HTTPS only with a provisioned certificate).
Keep Host login enabled, restrict visitors with tailnet
ACLs, and avoid exposing management on ``100.x`` to accounts or tags that do not need
Hub control. See :doc:`/products_and_field/security_model`.

Auth keys are stored in plain text in device NVS and are not returned by status APIs.
Issue least-privilege keys for automation and set expiry and tags in the control plane.
Do not put keys in public product defaults, documentation, or logs.

License and naming
------------------

MicroLink is MIT-licensed and bundles notices such as WireGuard. Ship copyright and
LICENSE text with firmware or source that includes the component. MicroLink is an
independent implementation, **not affiliated with or endorsed by Tailscale Inc.**;
Tailscale and WireGuard are trademarks of their owners. Confirm permission before using
Tailscale names or logos on a product; hosted control plane use is also subject to
Tailscale account and service terms.
