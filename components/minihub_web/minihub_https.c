/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_https.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "minihub_paths.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"

static const char *TAG = "minihub_https";

/* Room for leaf + intermediate CA chain PEM and RSA/ECDSA private key PEM. */
#define HTTPS_CERT_PEM_MAX 8192
#define HTTPS_KEY_PEM_MAX  4096

static unsigned char s_cert_pem[HTTPS_CERT_PEM_MAX];
static unsigned char s_key_pem[HTTPS_KEY_PEM_MAX];
static size_t s_cert_len;
static size_t s_key_len;

static esp_err_t read_pem_file(const char *path, unsigned char *buf, size_t buf_sz, size_t *out_len)
{
    struct stat st;
    if (!path || stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return ESP_ERR_NOT_FOUND;
    }
    if ((size_t)st.st_size >= buf_sz) {
        ESP_LOGE(TAG, "%s too large (%ld >= %u)", path, (long)st.st_size, (unsigned)buf_sz);
        return ESP_ERR_INVALID_SIZE;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t n = fread(buf, 1, buf_sz - 1, fp);
    fclose(fp);
    if (n == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    buf[n] = '\0';
    *out_len = n + 1;
    return ESP_OK;
}

esp_err_t minihub_https_load_provisioned(const unsigned char **cert_pem, size_t *cert_len,
                                         const unsigned char **key_pem, size_t *key_len)
{
    if (!cert_pem || !cert_len || !key_pem || !key_len) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = read_pem_file(MINIHUB_HTTPS_CERT_PEM, s_cert_pem, sizeof(s_cert_pem), &s_cert_len);
    if (err != ESP_OK) {
        return err;
    }
    err = read_pem_file(MINIHUB_HTTPS_KEY_PEM, s_key_pem, sizeof(s_key_pem), &s_key_len);
    if (err != ESP_OK) {
        return err;
    }

    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int rc = mbedtls_x509_crt_parse(&crt, s_cert_pem, s_cert_len);
    mbedtls_x509_crt_free(&crt);
    if (rc != 0) {
        ESP_LOGE(TAG, "invalid provisioned certificate %s (-0x%04x)", MINIHUB_HTTPS_CERT_PEM, -rc);
        return ESP_ERR_INVALID_ARG;
    }

    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    rc = mbedtls_pk_parse_key(&pk, s_key_pem, s_key_len, NULL, 0);
    mbedtls_pk_free(&pk);
    if (rc != 0) {
        ESP_LOGE(TAG, "invalid provisioned private key %s (-0x%04x)", MINIHUB_HTTPS_KEY_PEM, -rc);
        return ESP_ERR_INVALID_ARG;
    }

    *cert_pem = s_cert_pem;
    *cert_len = s_cert_len;
    *key_pem = s_key_pem;
    *key_len = s_key_len;
    return ESP_OK;
}
