JS plugin network and crypto API
================================

:link_to_translation:`zh_CN:[中文]`

host.net
--------

``host.net`` provides IPv4 sockets. Binary payloads use Base64. Send and receive run
synchronously on the shared JS worker; use short timeouts and close sockets in ``finally``.
UDP and TCP each have four slots shared by all JS plugins.

host.net.udp.open(opts?)
~~~~~~~~~~~~~~~~~~~~~~~~

Opens a UDP socket bound to a system-assigned local port; returns an integer handle.
Set ``opts.broadcast`` to ``true`` for broadcast. Throws when no slot is free.

host.net.udp.sendto(fd, { ip, port, data_b64 })
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Decodes ``data_b64`` and sends to the given IPv4 address and port. Returns bytes sent.

host.net.udp.recvfrom(fd, { timeout_ms, max_len? })
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Returns ``{ ip, port, data_b64 }``. Returns ``null`` on timeout, receive error, or empty
datagram. ``timeout_ms`` defaults to 2000 ms; pass a positive value. ``max_len`` is raw
bytes received, 1–2048; default 2048 when omitted or out of range. Larger datagrams are
truncated.

host.net.udp.close(fd)
~~~~~~~~~~~~~~~~~~~~~~

Closes the UDP socket and releases the handle; returns ``undefined``.

host.net.tcp
~~~~~~~~~~~~

The repository Kconfig has no ``CONFIG_MINIHUB_JS_TCP`` option. Standard builds expose TCP
methods but calls throw ``host.net.tcp disabled``. The behavior below applies only to
custom Hosts built with TCP enabled.

* ``connect({host, port, timeout_ms})`` returns a socket slot; throws on failure.
  ``host`` is dotted IPv4 only (no DNS or IPv6). Default port 554. Timeout default 3000 ms,
  clamped 100–30000 ms, also used for initial send/receive timeout.
* ``send(fd, {data_b64})`` returns decoded bytes sent; may be less than payload length.
  Re-encode remainder in Base64 and send again, or fail. Socket send errors throw.
* ``recv(fd, {timeout_ms, max_len})`` reads up to ``max_len`` bytes (1–2048, default 2048).
  Positive timeout updates receive timeout; otherwise keeps current. Data returns
  ``{data_b64, len}``; peer close returns ``null``; timeout or error returns ``undefined``.
  TCP does not preserve message boundaries.
* ``close(fd)`` closes the socket and frees the slot.

Example exchanging one message with a LAN TCP echo service (replace the address):

.. code-block:: javascript

   function setup(host) {
     const tcp = host.net.tcp;
     const fd = tcp.connect({host: "192.0.2.10", port: 7000, timeout_ms: 500});
     try {
       if (tcp.send(fd, {data_b64: "aGk="}) !== 2) throw Error("short send");
       const chunk = tcp.recv(fd, {timeout_ms: 500, max_len: 64});
       if (chunk === null) host.log.info("peer closed");
       else if (chunk === undefined) host.log.warn("read timed out or failed");
       else host.log.info("read " + chunk.len + " bytes");
     } finally {
       tcp.close(fd);
     }
   }

host.crypto
-----------

Digest functions accept a string, ``{ data }``, or ``{ data_b64 }`` and return lowercase
hex. HMAC and AES options return Base64 strings. Fields with ``_b64`` are Base64-encoded.
AES-128-CBC uses PKCS#7 padding; key and IV decode to 16 bytes each.

* ``host.crypto.md5(input)``
* ``host.crypto.sha1(input)``
* ``host.crypto.sha256(input)``
* ``host.crypto.hmacSha256({ key_b64, data_b64 })``
* ``host.crypto.aes128CbcEncrypt({ key_b64, iv_b64, data_b64 })``
* ``host.crypto.aes128CbcDecrypt({ key_b64, iv_b64, data_b64 })``
