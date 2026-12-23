JS 插件网络与加密 API
=====================

:link_to_translation:`en:[English]`

host.net
--------

``host.net`` 提供 IPv4 套接字接口。二进制载荷使用 Base64 编码。
收发操作在共享的 JS 工作线程上同步执行，请设置较短的超时，并在 ``finally`` 中关闭套接字。
UDP 和 TCP 各有 4 个槽位，由所有 JS 插件共享。

host.net.udp.open(opts?)
~~~~~~~~~~~~~~~~~~~~~~~~

打开 UDP 套接字并绑定到系统分配的本地端口，返回整数句柄。将 ``opts.broadcast``
设为 ``true`` 可启用广播。没有空闲槽位时抛出异常。

host.net.udp.sendto(fd, { ip, port, data_b64 })
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

将 ``data_b64`` 解码后发送到指定的 IPv4 地址和端口。返回实际发送的字节数。

host.net.udp.recvfrom(fd, { timeout_ms, max_len? })
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

返回 ``{ ip, port, data_b64 }``。超时、接收失败或收到空数据报时返回 ``null``。
``timeout_ms`` 默认 2000 ms，建议传入正数。``max_len`` 指接收的原始字节数，
范围为 1–2048，省略或超出范围时使用 2048。超过此长度的数据报会被截断。

host.net.udp.close(fd)
~~~~~~~~~~~~~~~~~~~~~~

关闭 UDP 套接字并释放句柄，返回 ``undefined``。

host.net.tcp
~~~~~~~~~~~~

当前仓库的 Kconfig 未提供 ``CONFIG_MINIHUB_JS_TCP`` 选项。标准构建保留 TCP 方法，
但调用会抛出 ``host.net.tcp disabled`` 异常。以下行为仅适用于编入 TCP 实现的定制 Host。

* ``connect({host, port, timeout_ms})`` 返回套接字槽位；失败时抛异常。
  ``host`` 使用点分十进制 IPv4 地址，不接受域名或 IPv6。默认端口为 554。
  超时默认为 3000 ms，限制在 100–30000 ms，也用于初始收发超时。
* ``send(fd, {data_b64})`` 返回实际发送的解码字节数，可能小于载荷长度。
  将剩余字节重新编码为 Base64 后继续发送，或报告操作失败。套接字发送错误会抛异常。
* ``recv(fd, {timeout_ms, max_len})`` 每次最多读 ``max_len`` 字节（1–2048，
  默认 2048）。正数超时更新套接字的接收超时，否则沿用当前值。读到数据返回
  ``{data_b64, len}``，对端关闭返回 ``null``，超时或套接字错误返回 ``undefined``。
  TCP 不保留消息边界。
* ``close(fd)`` 关闭套接字并释放槽位。

以下示例与局域网 TCP 回显服务交换一次数据（请替换地址）：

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

摘要函数接受字符串、``{ data }`` 或 ``{ data_b64 }``，返回小写十六进制字符串。
HMAC 和 AES 函数接受以下选项对象，返回 Base64 字符串。带 ``_b64`` 后缀的字段均使用
Base64 编码。AES-128-CBC 使用 PKCS#7 填充，密钥和初始化向量解码后各为 16 字节。

* ``host.crypto.md5(input)``
* ``host.crypto.sha1(input)``
* ``host.crypto.sha256(input)``
* ``host.crypto.hmacSha256({ key_b64, data_b64 })``
* ``host.crypto.aes128CbcEncrypt({ key_b64, iv_b64, data_b64 })``
* ``host.crypto.aes128CbcDecrypt({ key_b64, iv_b64, data_b64 })``
