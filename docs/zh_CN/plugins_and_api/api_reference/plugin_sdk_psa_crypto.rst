Plugin SDK — PSA Crypto
=======================

:link_to_translation:`en:[English]`

概述
----

``minihub_plugin_sdk/psa.h`` 提供 PSA Crypto 的部分接口，包括 AEAD、对称加解密、
密钥派生和 ECDH。``psa_key_attributes_t`` 的布局须与 Host 一致。
``psa_cipher_operation_t`` 和 ``psa_key_derivation_operation_t`` 分别使用 2048 字节的
不透明缓冲区。分配任务栈时应计入这些缓冲区的大小。

.. include-build-file:: inc/psa.inc

另见：:doc:`/plugins_and_api/api_reference/plugin_sdk_mbed_tls`、:doc:`/plugins_and_api/api_reference/elf_host_export_sdk`。
