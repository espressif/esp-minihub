Plugin SDK — PSA Crypto
=======================

:link_to_translation:`zh_CN:[中文]`

Overview
--------

``minihub_plugin_sdk/psa.h`` exposes a subset of PSA Crypto: AEAD, symmetric cipher,
key derivation, and ECDH. ``psa_key_attributes_t`` layout must match Host.
``psa_cipher_operation_t`` and ``psa_key_derivation_operation_t`` use opaque 2048-byte
buffers. Account for these when sizing task stacks.

.. include-build-file:: inc/psa.inc

See also: :doc:`/plugins_and_api/api_reference/plugin_sdk_mbed_tls`, :doc:`/plugins_and_api/api_reference/elf_host_export_sdk`.
