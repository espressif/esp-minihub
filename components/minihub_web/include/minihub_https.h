/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stddef.h>
#include "esp_err.h"

/**
 * @brief Load a provisioned (flashed) HTTPS certificate chain and private key.
 *
 * Reads `/data/config/web_https_cert.pem` and `/data/config/web_https_key.pem`
 * and validates them with mbedTLS. Never generates a self-signed certificate.
 * Returns ESP_ERR_NOT_FOUND when either file is absent.
 * PEM buffers include the terminating NUL; lengths include that byte.
 */
esp_err_t minihub_https_load_provisioned(const unsigned char **cert_pem, size_t *cert_len,
                                         const unsigned char **key_pem, size_t *key_len);
