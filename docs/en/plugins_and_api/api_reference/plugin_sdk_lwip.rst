Plugin SDK — lwIP
=================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

``minihub_plugin_sdk/lwip.h`` declares socket create/set, datagram send/receive, and address
conversion. When the toolchain provides ``sys/socket.h``, the SDK uses its address types;
otherwise it uses ``socklen_t`` and ``struct sockaddr`` from the header.

.. include-build-file:: inc/lwip.inc

See also: :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`.
