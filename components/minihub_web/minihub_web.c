/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "minihub_web.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <stdint.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <dirent.h>
#include "sdkconfig.h"
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_http_client.h"
#include "minihub_https.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "minihub_net.h"
#if CONFIG_MINIHUB_TAILSCALE
#include "minihub_tailscale.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "minihub_provision.h"
#include "minihub_net_cfg.h"
#include "minihub_core.h"
#include "minihub_http_nb.h"
#include "minihub_tz.h"
#include "minihub_http_worker.h"
#include "minihub_config.h"
#include "minihub_device_widget.h"
#include "minihub_pack.h"
#include "minihub_module.h"
#include "minihub_js.h"
#include "minihub_store.h"
#include "minihub_hub.h"
#include "minihub_rules.h"
#include "minihub_auth.h"
#include "minihub_scenes.h"
#include "minihub_ota.h"
#include "minihub_update.h"
#if CONFIG_MINIHUB_MATTER_ADAPTER
#include "minihub_matter.h"
#endif
#if CONFIG_MINIHUB_THREAD_ADAPTER
#include "minihub_thread.h"
#endif
#include "minihub_weather.h"
#include "minihub_paths.h"
#if CONFIG_MINIHUB_ZIGBEE_SDK
#include "minihub_zigbee.h"
#endif
#if CONFIG_MINIHUB_BLE_MESH_SDK
#include "minihub_ble_mesh.h"
#endif
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_littlefs.h"
#include "esp_app_desc.h"

static const char *TAG = "minihub_web";

/* Device version shown in the sidebar / system page (not git describe).
 * Kconfig string (MINIHUB_VERSION, shared with the firmware/OTA version);
 * quoted by sdkconfig.h. Fallback keeps host builds that have not
 * regenerated sdkconfig.h on the same default. */
#ifndef CONFIG_MINIHUB_VERSION
#define CONFIG_MINIHUB_VERSION "0.1.0"
#endif

__attribute__((weak)) void minihub_lcd_request_refresh(void)
{
}

#if CONFIG_MINIHUB_WEB_UI
extern const char MINIHUB_INDEX_HTML_FALLBACK_ZH[];
extern const char MINIHUB_INDEX_HTML_FALLBACK_EN[];
#endif

static httpd_handle_t s_server;
/** Optional extra index.html (attach config); NULL = preinstall path only. */
static const char *s_index_override;
/** Console mount path (e.g. /minihub); used for login link web_base. */
static const char *s_index_uri = "/";

static esp_err_t read_http_body(httpd_req_t *req, char **out_buf, size_t *out_len, size_t max_bytes);
static esp_err_t send_json(httpd_req_t *req, cJSON *json);

#if CONFIG_MINIHUB_WEB_UI
static const char *content_type_for_path(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) {
        return "application/octet-stream";
    }
    if (strcmp(dot, ".html") == 0) {
        return "text/html; charset=utf-8";
    }
    if (strcmp(dot, ".js") == 0) {
        return "application/javascript; charset=utf-8";
    }
    if (strcmp(dot, ".css") == 0) {
        return "text/css; charset=utf-8";
    }
    if (strcmp(dot, ".json") == 0) {
        return "application/json";
    }
    if (strcmp(dot, ".svg") == 0) {
        return "image/svg+xml";
    }
    if (strcmp(dot, ".png") == 0) {
        return "image/png";
    }
    if (strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0) {
        return "image/jpeg";
    }
    if (strcmp(dot, ".ico") == 0) {
        return "image/x-icon";
    }
    return "application/octet-stream";
}

static bool web_path_safe(const char *rel)
{
    if (!rel || !rel[0] || rel[0] == '/' || strstr(rel, "..") != NULL) {
        return false;
    }
    for (const char *p = rel; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == '\\') {
            return false;
        }
    }
    return true;
}

/* littlefs reports no usable mtime here (st_mtime comes back 0xffffffff), so a
 * size+mtime tag would degrade to size-only and 304 a same-length edit. Fold a
 * CRC32 over the bytes instead; the extra read pass is cheap next to the send. */
static bool file_etag(const char *path, off_t size, char *out, size_t out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    uint8_t buf[512];
    uint32_t crc = 0;
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        crc = esp_rom_crc32_le(crc, buf, n);
    }
    fclose(f);
    snprintf(out, out_len, "\"%lx-%lx\"", (unsigned long)size, (unsigned long)crc);
    return true;
}

/* Only text assets compress well; images are already compressed and would just
 * waste CPU/flash on a near-no-op .gz sibling. */
static bool path_is_gzip_compressible(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) {
        return false;
    }
    if (strcasecmp(dot, ".js") == 0) {
        return true;
    }
    if (strcasecmp(dot, ".css") == 0) {
        return true;
    }
    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) {
        return true;
    }
    if (strcasecmp(dot, ".json") == 0) {
        return true;
    }
    if (strcasecmp(dot, ".svg") == 0) {
        return true;
    }
    return false;
}

#if CONFIG_MINIHUB_WEB_UI
/** True if the logical path exists as plain, or (gzip-only) as a .gz sibling. */
static bool host_web_asset_stat(const char *logical_path, struct stat *st)
{
    if (stat(logical_path, st) == 0 && S_ISREG(st->st_mode)) {
        return true;
    }
#ifdef CONFIG_MINIHUB_WEB_ASSET_GZIP
    if (path_is_gzip_compressible(logical_path)) {
        char gz_path[MINIHUB_PATH_MAX];
        int m = snprintf(gz_path, sizeof(gz_path), "%s.gz", logical_path);
        if (m > 0 && (size_t)m < sizeof(gz_path) &&
            stat(gz_path, st) == 0 && S_ISREG(st->st_mode)) {
            return true;
        }
    }
#endif
    return false;
}

/** Prefer /data/web; fall back to legacy /store/preinstall/web for unflashed storage. */
static bool resolve_host_web_file(const char *rel_or_null, char *out, size_t out_len, struct stat *st)
{
    static const char *const roots[] = {
        MINIHUB_WEB_DIR,
        MINIHUB_PREINSTALL_WEB_DIR,
    };
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        int n;
        if (rel_or_null && rel_or_null[0]) {
            n = snprintf(out, out_len, "%s/%s", roots[i], rel_or_null);
        } else {
            n = snprintf(out, out_len, "%s", roots[i]);
        }
        if (n < 0 || (size_t)n >= out_len) {
            continue;
        }
        if (host_web_asset_stat(out, st)) {
            return true;
        }
    }
    return false;
}
#endif

static esp_err_t send_file_chunked(httpd_req_t *req, const char *path)
{
    struct stat st;
    const char *orig_path = path;
    char gz_path[MINIHUB_PATH_MAX];
    bool use_gz = false;

#ifdef CONFIG_MINIHUB_WEB_ASSET_PLAIN
    /* Plain-only build: never prefer a .gz sibling even if one is left over. */
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }
#elif defined(CONFIG_MINIHUB_WEB_ASSET_GZIP)
    /* Gzip-only: compressible assets live as path.gz (login.html stays plain). */
    if (path_is_gzip_compressible(orig_path)) {
        int m = snprintf(gz_path, sizeof(gz_path), "%s.gz", orig_path);
        if (m > 0 && (size_t)m < sizeof(gz_path) &&
            stat(gz_path, &st) == 0 && S_ISREG(st.st_mode)) {
            char ae[64];
            if (httpd_req_get_hdr_value_str(req, "Accept-Encoding", ae, sizeof(ae)) != ESP_OK ||
                strstr(ae, "gzip") == NULL) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            path = gz_path;
            use_gz = true;
        } else if (stat(orig_path, &st) != 0 || !S_ISREG(st.st_mode)) {
            return ESP_ERR_NOT_FOUND;
        }
    } else if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }
#else
    /* Both (default): plain on disk, prefer .gz sibling when client accepts gzip. */
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }
    char ae[64];
    if (path_is_gzip_compressible(orig_path) &&
        httpd_req_get_hdr_value_str(req, "Accept-Encoding", ae, sizeof(ae)) == ESP_OK &&
        strstr(ae, "gzip") != NULL) {
        int m = snprintf(gz_path, sizeof(gz_path), "%s.gz", orig_path);
        if (m > 0 && (size_t)m < sizeof(gz_path) &&
            stat(gz_path, &st) == 0 && S_ISREG(st.st_mode)) {
            path = gz_path;
            use_gz = true;
        } else if (stat(orig_path, &st) != 0 || !S_ISREG(st.st_mode)) {
            return ESP_ERR_NOT_FOUND;
        }
    }
#endif

    /* Console JS/CSS is ~300 KB and no-cache means the browser revalidates every
     * load; without an ETag that revalidation re-sends the whole body. */
    char etag[32];
    if (!file_etag(path, st.st_size, etag, sizeof(etag))) {
        return ESP_ERR_NOT_FOUND;
    }
    char inm[64];
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", inm, sizeof(inm)) == ESP_OK &&
        strcmp(inm, etag) == 0) {
        httpd_resp_set_status(req, "304 Not Modified");
        httpd_resp_set_hdr(req, "ETag", etag);
        httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
        return httpd_resp_send(req, NULL, 0);
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }

    /* 16KB PSRAM chunk, and do not shrink this without re-measuring: a 4 KB
     * chunk costs ~1 s per chunk here (4 KB splits into 3 MSS segments and each
     * write waits on the peer's delayed ACK), so the console's ~300 KB of
     * JS/CSS took 30 s+ to load. At 16 KB the same assets run 50-100x faster.
     * PSRAM keeps the console HTML off the internal heap. */
    const size_t cap = 16384;
    char *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = malloc(cap);
    }
    if (!buf) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }

    httpd_resp_set_type(req, content_type_for_path(orig_path));
    if (use_gz) {
        httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    }
#ifndef CONFIG_MINIHUB_WEB_ASSET_PLAIN
    /* Plain+gzip or gzip-only: body may depend on Accept-Encoding. */
    httpd_resp_set_hdr(req, "Vary", "Accept-Encoding");
#endif
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "ETag", etag);
    size_t n;
    bool sent_any = false;
    while ((n = fread(buf, 1, cap, f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, n) != ESP_OK) {
            int e = errno;
            free(buf);
            fclose(f);
            /* A client that navigated away or let the link go idle makes the
             * send buffer fill until SO_SNDTIMEO (EAGAIN/11), or tears the
             * socket down (ECONNRESET/104, EPIPE/32). That is expected during a
             * session-expiry redirect and must not look like a server failure,
             * so report success instead of tripping "uri handler execution
             * failed". Any other errno is a genuine error worth surfacing. No
             * empty trailer is sent on the aborted path. */
            if (e == EAGAIN || e == ECONNRESET || e == EPIPE) {
                return ESP_OK;
            }
            return sent_any ? ESP_ERR_INVALID_STATE : ESP_FAIL;
        }
        sent_any = true;
    }
    free(buf);
    fclose(f);
    esp_err_t term = httpd_resp_send_chunk(req, NULL, 0);
    /* Same client-gone handling for the terminating chunk. */
    if (term != ESP_OK) {
        int e = errno;
        if (e == EAGAIN || e == ECONNRESET || e == EPIPE) {
            return ESP_OK;
        }
    }
    return term;
}

static bool http_want_zh(httpd_req_t *req)
{
    char lang[96] = {0};
    if (httpd_req_get_hdr_value_str(req, "Accept-Language", lang, sizeof(lang)) != ESP_OK) {
        return false;
    }
    return strcasestr(lang, "zh") != NULL;
}

/* Human-readable API text follows the client's language. Browsers send
 * Accept-Language on every fetch; a client that sends none (a script, an MCP
 * bridge) gets English, which is the machine-readable default. */
static const char *api_msg(httpd_req_t *req, const char *zh, const char *en)
{
    return http_want_zh(req) ? zh : en;
}

static esp_err_t send_preinstall_index_or_fallback(httpd_req_t *req)
{
    const char *index_paths[] = {
        MINIHUB_WEB_INDEX,
        MINIHUB_PREINSTALL_WEB_INDEX,
        s_index_override,
    };
    struct stat st;

    for (size_t i = 0; i < sizeof(index_paths) / sizeof(index_paths[0]); i++) {
        if (!index_paths[i] || !index_paths[i][0]) {
            continue;
        }
        if (!host_web_asset_stat(index_paths[i], &st)) {
            continue;
        }
        esp_err_t err = send_file_chunked(req, index_paths[i]);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        if (err == ESP_ERR_NOT_SUPPORTED) {
            httpd_resp_set_status(req, "406 Not Acceptable");
            httpd_resp_set_type(req, "text/plain; charset=utf-8");
            return httpd_resp_sendstr(req, "gzip required");
        }
        ESP_LOGW(TAG, "web index send failed (%s) path=%s size=%ld",
                 esp_err_to_name(err), index_paths[i], (long)st.st_size);
        return err;
    }
    ESP_LOGW(TAG, "missing %s (legacy %s)%s%s — serving ROM fallback",
             MINIHUB_WEB_INDEX, MINIHUB_PREINSTALL_WEB_INDEX,
             s_index_override ? " and " : "",
             s_index_override ? s_index_override : "");
    const char *html = http_want_zh(req) ? MINIHUB_INDEX_HTML_FALLBACK_ZH : MINIHUB_INDEX_HTML_FALLBACK_EN;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}
#endif

static esp_err_t send_login_redirect(httpd_req_t *req)
{
    minihub_auth_clear_session_cookie(req);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/login");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

#if CONFIG_MINIHUB_WEB_UI
/* Send login.html with an inline auth-state block so the page never has to
 * fetch a JSON endpoint. Browser JSON-viewer extensions replace the current
 * document when they see a JSON fetch response, which breaks the login form.
 * Uses the same chunked send as send_file_chunked() to avoid a second big
 * heap allocation (a single httpd_resp_send() of a freshly malloc'd buffer
 * was triggering ECONNRESET/uri-handler-failed under memory pressure). */
static esp_err_t send_login_page_injected(httpd_req_t *req, const char *path, bool expired)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }

    /* login.html is a few KB. If something huge/garbled was uploaded to
     * /data/web/login.html, skip injection and just stream it. */
    if (st.st_size > 256 * 1024) {
        return send_file_chunked(req, path);
    }

    char *file_buf = (char *)malloc((size_t)st.st_size + 1);
    if (!file_buf) {
        return ESP_ERR_NO_MEM;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        free(file_buf);
        return ESP_ERR_NOT_FOUND;
    }
    size_t file_len = fread(file_buf, 1, (size_t)st.st_size, f);
    fclose(f);
    if (file_len == 0) {
        free(file_buf);
        return ESP_ERR_NOT_FOUND;
    }
    file_buf[file_len] = '\0';

    const char *inject_marker = "</head>";
    char *inject_pos = strcasestr(file_buf, inject_marker);
    /* With no </head> (hand-edited or hot-updated login.html) there is no
     * injection point: append the script after the document. Do not send a
     * zero-length leading chunk — httpd_resp_send_chunk() treats a 0-length
     * chunk as the end of a chunked response, which would blank the page. */
    size_t prefix_len = inject_pos ? (size_t)(inject_pos - file_buf) : file_len;

    char script[256];
    int script_len = snprintf(script, sizeof(script),
                              "<script>window.__mhAuth={login_auth:%s,password_set:%s,"
                              "logged_in:%s,expired:%s};</script>",
                              minihub_auth_web_login_enabled() ? "true" : "false",
                              minihub_auth_password_set() ? "true" : "false",
                              minihub_auth_check(req) == ESP_OK ? "true" : "false",
                              expired ? "true" : "false");
    if (script_len < 0 || script_len >= (int)sizeof(script)) {
        free(file_buf);
        return ESP_ERR_NO_MEM;
    }

    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    esp_err_t err = ESP_OK;
    if (httpd_resp_send_chunk(req, file_buf, prefix_len) != ESP_OK) {
        err = ESP_FAIL;
    } else if (httpd_resp_send_chunk(req, script, (size_t)script_len) != ESP_OK) {
        err = ESP_FAIL;
    } else if (httpd_resp_send_chunk(req, file_buf + prefix_len, file_len - prefix_len) != ESP_OK) {
        err = ESP_FAIL;
    } else if (httpd_resp_send_chunk(req, NULL, 0) != ESP_OK) {
        err = ESP_FAIL;
    }

    free(file_buf);
    return err;
}
#endif

static esp_err_t handle_login_page(httpd_req_t *req)
{
#if CONFIG_MINIHUB_WEB_UI
    /* reason=expired is the console's "session is over" hop (idle timeout or
     * another browser took the single Hub session). Clear only THIS client's
     * cookie. Do not call minihub_auth_logout(): that wipes the one RAM
     * session and would kick a newer login, unlock the LCD web-guard, and
     * leave the new browser's console on a dead cookie. Idle expiry already
     * clears the Hub session in minihub_auth_check() when the matching cookie
     * hits an API; a kicked browser's cookie simply no longer matches. */
    char query[64];
    char reason[16];
    bool expired = false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "reason", reason, sizeof(reason)) == ESP_OK &&
        strcmp(reason, "expired") == 0) {
        expired = true;
        minihub_auth_clear_session_cookie(req);
    }
    char path[MINIHUB_PATH_MAX];
    struct stat st;
    if (resolve_host_web_file("login.html", path, sizeof(path), &st)) {
        return send_login_page_injected(req, path, expired);
    }
    ESP_LOGW(TAG, "missing %s (legacy %s)", MINIHUB_WEB_LOGIN, MINIHUB_PREINSTALL_WEB_LOGIN);
    httpd_resp_set_status(req, "404 Not Found");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_send(req,
                           http_want_zh(req) ? "登录页未安装" : "login page not installed",
                           HTTPD_RESP_USE_STRLEN);
#else
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
#endif
}

static esp_err_t handle_api_auth_status(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "username", MINIHUB_WEB_USERNAME);
    cJSON_AddBoolToObject(root, "login_auth", minihub_auth_web_login_enabled());
    cJSON_AddBoolToObject(root, "password_set", minihub_auth_password_set());
    cJSON_AddBoolToObject(root, "logged_in", minihub_auth_check(req) == ESP_OK);
    esp_err_t err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_auth_setup(httpd_req_t *req)
{
    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *user = cJSON_GetObjectItem(root, "username");
    const cJSON *pw = cJSON_GetObjectItem(root, "password");
    char u[16] = {0};
    char p[80] = {0};
    if (cJSON_IsString(user) && user->valuestring) {
        strncpy(u, user->valuestring, sizeof(u) - 1);
    }
    if (cJSON_IsString(pw) && pw->valuestring) {
        strncpy(p, pw->valuestring, sizeof(p) - 1);
    }
    cJSON_Delete(root);
    esp_err_t err = minihub_auth_setup_password(u, p);
    if (err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_set_type(req, "text/plain");
        return httpd_resp_send(req, "password already set", HTTPD_RESP_USE_STRLEN);
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "username must be admin; password 6-64 chars");
    }
    char sess[MINIHUB_AUTH_SESS_HEX_LEN + 1];
    err = minihub_auth_login(u, p, sess);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "login after setup failed");
    }
    minihub_auth_set_session_cookie(req, sess);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_auth_login(httpd_req_t *req)
{
    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *user = cJSON_GetObjectItem(root, "username");
    const cJSON *pw = cJSON_GetObjectItem(root, "password");
    char u[16] = {0};
    char p[80] = {0};
    if (cJSON_IsString(user) && user->valuestring) {
        strncpy(u, user->valuestring, sizeof(u) - 1);
    }
    if (cJSON_IsString(pw) && pw->valuestring) {
        strncpy(p, pw->valuestring, sizeof(p) - 1);
    }
    cJSON_Delete(root);
    char sess[MINIHUB_AUTH_SESS_HEX_LEN + 1];
    esp_err_t err = minihub_auth_login(u, p, sess);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "unauthorized");
    }
    minihub_auth_set_session_cookie(req, sess);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_auth_logout(httpd_req_t *req)
{
    minihub_auth_logout();
    minihub_auth_clear_session_cookie(req);
    /* Plain text so that browser JSON-viewer extensions cannot replace the
     * login page with this response when the page sends a best-effort logout. */
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_send(req, "ok", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t api_auth(httpd_req_t *req);

static esp_err_t handle_api_auth_change(httpd_req_t *req)
{
    esp_err_t auth_err = api_auth(req);
    if (auth_err != ESP_OK) {
        return auth_err;
    }
    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *user = cJSON_GetObjectItem(root, "username");
    const cJSON *old = cJSON_GetObjectItem(root, "old_password");
    const cJSON *nw = cJSON_GetObjectItem(root, "new_password");
    char u[16] = {0};
    char o[80] = {0};
    char n[80] = {0};
    if (cJSON_IsString(user) && user->valuestring) {
        strncpy(u, user->valuestring, sizeof(u) - 1);
    }
    if (cJSON_IsString(old) && old->valuestring) {
        strncpy(o, old->valuestring, sizeof(o) - 1);
    }
    if (cJSON_IsString(nw) && nw->valuestring) {
        strncpy(n, nw->valuestring, sizeof(n) - 1);
    }
    cJSON_Delete(root);

    esp_err_t err = minihub_auth_change_password(u, o, n);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "login auth disabled");
    }
    if (err == ESP_ERR_INVALID_STATE) {
        httpd_resp_set_status(req, "401 Unauthorized");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        return httpd_resp_send(req, "wrong old password", HTTPD_RESP_USE_STRLEN);
    }
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                   "username must be admin; new password 6-64 chars");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "change failed");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t api_auth(httpd_req_t *req)
{
    if (minihub_auth_check(req) != ESP_OK) {
        /* Drop stale cookie so the SPA cannot keep acting on a cached UI. */
        minihub_auth_clear_session_cookie(req);
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "unauthorized");
        /* httpd_resp_send_err() returns ESP_OK once the 401 is on the wire, and
         * every caller gates on `err != ESP_OK` — returning it would let the
         * handler run anyway and append a second, unauthenticated JSON block to
         * the same connection (device list, adapter config, location). ESP_FAIL
         * makes httpd close the socket instead. */
        return ESP_FAIL;
    }
    /* Writes are deliberate user actions, so they count as presence; the GET
     * polls the console runs every second deliberately do not. */
    switch (req->method) {
    case HTTP_POST:
    case HTTP_PUT:
    case HTTP_PATCH:
    case HTTP_DELETE:
        minihub_auth_touch(req);
        break;
    default:
        break;
    }
    return ESP_OK;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *json)
{
    char *body = cJSON_PrintUnformatted(json);
    if (!body) {
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
    free(body);
    if (err != ESP_OK) {
        /* If the client went away (expiry redirect cancels in-flight API
         * fetches), don't surface it as a handler failure. */
        int e = errno;
        if (e == EAGAIN || e == ECONNRESET || e == EPIPE) {
            return ESP_OK;
        }
    }
    return err;
}

static bool module_id_from_rpc_uri(const char *uri, char *id_out, size_t id_len)
{
    const char *prefix = "/api/modules/";
    if (!uri || strncmp(uri, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *p = uri + strlen(prefix);
    const char *suffix = "/rpc";
    const char *end = strstr(p, suffix);
    if (!end || end[4] != '\0') {
        return false;
    }
    size_t len = (size_t)(end - p);
    if (len == 0 || len >= id_len) {
        return false;
    }
    memcpy(id_out, p, len);
    id_out[len] = '\0';
    return true;
}

#if CONFIG_MINIHUB_JS_PLUGINS
/* Async module RPC: the JS worker runs the RPC and this callback sends the
 * response, so the httpd task is never blocked by a long RPC (e.g. miot_js
 * sync). See Athena issue 22x6Aswm. */
typedef struct {
    httpd_req_t *req;
    char *module_id;
    char *method;
    cJSON *root;         /* owns params; freed by the worker */
    const cJSON *params; /* child of root (may be NULL) */
} rpc_async_ctx_t;
#endif

/* Build and send the JSON error/result body for a module RPC. Shared by the
 * legacy blocking fallback and the async worker. Does not free `result` (the
 * caller owns it). */
static esp_err_t send_module_rpc_response(httpd_req_t *req, const char *module_id,
                                          const char *method, esp_err_t err, cJSON *result)
{
    if (err == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "module RPC '%s' not ready (not loaded or no rpc)", module_id);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "result", "fail");
        cJSON_AddStringToObject(resp, "error", "module_not_ready");
        cJSON_AddStringToObject(resp, "message", api_msg(req, "模块未安装或未加载",
                                                          "module not installed or loaded"));
        esp_err_t e = send_json(req, resp);
        cJSON_Delete(resp);
        return e;
    }
    if (err == ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "module RPC '%s' method not found: %s", module_id,
                 method && method[0] ? method : "?");
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "result", "fail");
        cJSON_AddStringToObject(resp, "error", "method_not_found");
        cJSON_AddStringToObject(resp, "message", api_msg(req, "方法不存在", "method not found"));
        esp_err_t e = send_json(req, resp);
        cJSON_Delete(resp);
        return e;
    }
    if (err != ESP_OK || !result) {
        cJSON *resp = cJSON_CreateObject();
        if (!resp) {
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
        }
        cJSON_AddStringToObject(resp, "result", "fail");
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err != ESP_OK ? err : ESP_FAIL));
        esp_err_t e = send_json(req, resp);
        cJSON_Delete(resp);
        return e;
    }
    return send_json(req, result);
}

#if CONFIG_MINIHUB_JS_PLUGINS
static esp_err_t rpc_async_worker(void *arg)
{
    rpc_async_ctx_t *ctx = (rpc_async_ctx_t *)arg;
    cJSON *result = NULL;
    esp_err_t err = minihub_module_invoke_rpc(ctx->module_id, ctx->method, ctx->params, &result);
    httpd_req_t *req = ctx->req;
    send_module_rpc_response(req, ctx->module_id, ctx->method, err, result);
    if (result) {
        cJSON_Delete(result);
    }
    free(ctx->module_id);
    free(ctx->method);
    cJSON_Delete(ctx->root);
    free(ctx);
    httpd_req_async_handler_complete(req);
    return ESP_OK;
}
#endif

static esp_err_t handle_api_module_rpc(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char module_id[32];
    if (!module_id_from_rpc_uri(req->uri, module_id, sizeof(module_id))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad module rpc uri");
    }

    /* Wyze session import carries two long tokens; 768 was truncating → invalid json. */
    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 16 * 1024);
    if (body_err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *method = cJSON_GetObjectItem(root, "method");
    if (!cJSON_IsString(method) || !method->valuestring[0]) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing method");
    }
    const cJSON *params = cJSON_GetObjectItem(root, "params");
    if (params && !cJSON_IsObject(params)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "params must be object");
    }

    /* Dialog open/close. Not a plugin RPC: must not take the JS worker or the
     * lifecycle lock, or the LCD "web is signing in" notice could not appear
     * while login itself is still running. */
    if (strcmp(method->valuestring, "cloud_login_ui") == 0) {
        const cJSON *open = params ? cJSON_GetObjectItem(params, "open") : NULL;
        minihub_module_set_cloud_login_busy(cJSON_IsTrue(open));
        cJSON *resp = cJSON_CreateObject();
        if (!resp) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        }
        cJSON_AddStringToObject(resp, "result", "ok");
        esp_err_t sent = send_json(req, resp);
        cJSON_Delete(resp);
        cJSON_Delete(root);
        return sent;
    }
    if (strcmp(method->valuestring, "login") == 0 ||
        strcmp(method->valuestring, "verify") == 0 ||
        strcmp(method->valuestring, "verify_send") == 0) {
        minihub_module_set_cloud_login_busy(true);
    }

    /* With JS plugins, run the RPC on the JS worker so a long RPC (miot_js sync)
     * never stalls this single httpd task. Otherwise invoke on this task. */
#if CONFIG_MINIHUB_JS_PLUGINS
    httpd_req_t *areq = NULL;
    esp_err_t begin = httpd_req_async_handler_begin(req, &areq);
    if (begin == ESP_OK) {
        rpc_async_ctx_t *ctx = calloc(1, sizeof(*ctx));
        if (!ctx) {
            cJSON_Delete(root);
            httpd_resp_send_err(areq, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
            httpd_req_async_handler_complete(areq);
            return ESP_OK;
        }
        ctx->req = areq;
        ctx->module_id = strdup(module_id);
        ctx->method = strdup(method->valuestring);
        ctx->root = root;     /* owns params; freed by the worker */
        ctx->params = params; /* child of root (may be NULL) */
        if (!ctx->module_id || !ctx->method) {
            free(ctx->module_id);
            free(ctx->method);
            cJSON_Delete(root);
            free(ctx);
            httpd_resp_send_err(areq, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
            httpd_req_async_handler_complete(areq);
            return ESP_OK;
        }

        esp_err_t aerr = minihub_js_run_on_worker_async(rpc_async_worker, ctx);
        if (aerr != ESP_OK) {
            free(ctx->module_id);
            free(ctx->method);
            cJSON_Delete(root);
            free(ctx);
            httpd_resp_send_err(areq, HTTPD_500_INTERNAL_SERVER_ERROR, "worker busy");
            httpd_req_async_handler_complete(areq);
            return ESP_OK;
        }
        /* Handler returns immediately; the worker sends the response later. */
        return ESP_OK;
    }
#endif
    cJSON *result = NULL;
    err = minihub_module_invoke_rpc(module_id, method->valuestring, params, &result);
    esp_err_t sent = send_module_rpc_response(req, module_id, method->valuestring, err, result);
    cJSON_Delete(root);
    if (result) {
        cJSON_Delete(result);
    }
    return sent;
}

#define MODULE_CAM_PREVIEW_FMT "/data/tmp/%s_cam_preview.jpg"

static bool module_id_from_preview_uri(const char *uri, char *id_out, size_t id_len)
{
    const char *prefix = "/api/modules/";
    if (!uri || strncmp(uri, prefix, strlen(prefix)) != 0) {
        return false;
    }
    const char *p = uri + strlen(prefix);
    const char *suffix = "/preview";
    const char *end = strstr(p, suffix);
    if (!end || strcmp(end, suffix) != 0) {
        return false;
    }
    size_t len = (size_t)(end - p);
    if (len == 0 || len >= id_len) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    memcpy(id_out, p, len);
    id_out[len] = '\0';
    return true;
}

/* Camera preview: runs the camera_preview RPC on the JS worker without blocking
 * the httpd task, then streams the JPEG. `async` distinguishes the async path
 * (worker completes the async request) from the legacy fallback (handler sends
 * synchronously on the original req). */
typedef struct {
    httpd_req_t *req;
    char *module_id;
    char *point_id;
    bool async;
} preview_async_ctx_t;

static esp_err_t preview_async_worker(void *arg)
{
    preview_async_ctx_t *ctx = (preview_async_ctx_t *)arg;
    httpd_req_t *req = ctx->req;

    cJSON *params = cJSON_CreateObject();
    if (!params) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        goto done;
    }
    cJSON_AddStringToObject(params, "point_id", ctx->point_id);
    cJSON *result = NULL;
    esp_err_t err = minihub_module_invoke_rpc(ctx->module_id, "camera_preview", params, &result);
    cJSON_Delete(params);
    if (err == ESP_ERR_INVALID_STATE) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "module_not_ready");
        cJSON_Delete(result);
        goto done;
    }
    if (err != ESP_OK || !result) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            esp_err_to_name(err != ESP_OK ? err : ESP_FAIL));
        cJSON_Delete(result);
        goto done;
    }
    const cJSON *empty = cJSON_GetObjectItem(result, "empty");
    const cJSON *ok = cJSON_GetObjectItem(result, "ok");
    if (cJSON_IsTrue(empty)) {
        cJSON_Delete(result);
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no snapshot");
        goto done;
    }
    if (!cJSON_IsTrue(ok)) {
        cJSON_Delete(result);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "preview failed");
        goto done;
    }

    char preview_path[96];
    const cJSON *file = cJSON_GetObjectItem(result, "file");
    if (cJSON_IsString(file) && file->valuestring[0]) {
        strncpy(preview_path, file->valuestring, sizeof(preview_path) - 1);
        preview_path[sizeof(preview_path) - 1] = '\0';
    } else {
        snprintf(preview_path, sizeof(preview_path), MODULE_CAM_PREVIEW_FMT, ctx->module_id);
    }
    cJSON_Delete(result);

    FILE *f = fopen(preview_path, "rb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "no snapshot");
        goto done;
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    char buf[2048];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, n) != ESP_OK) {
            fclose(f);
            unlink(preview_path);
            goto done;
        }
    }
    fclose(f);
    unlink(preview_path);
    httpd_resp_send_chunk(req, NULL, 0);
done:
    free(ctx->module_id);
    free(ctx->point_id);
    bool async = ctx->async;
    free(ctx);
    if (async) {
        httpd_req_async_handler_complete(req);
    }
    return ESP_OK;
}

static esp_err_t handle_api_module_preview(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char module_id[32];
    if (!module_id_from_preview_uri(req->uri, module_id, sizeof(module_id))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad module preview uri");
    }

    char query[192];
    char point_id[MINIHUB_POINT_ID_MAX] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "point_id", point_id, sizeof(point_id)) != ESP_OK ||
        !point_id[0]) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing point_id");
    }

    preview_async_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    ctx->module_id = strdup(module_id);
    ctx->point_id = strdup(point_id);
    if (!ctx->module_id || !ctx->point_id) {
        free(ctx->module_id);
        free(ctx->point_id);
        free(ctx);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }

#if CONFIG_MINIHUB_JS_PLUGINS
    /* Capture the snapshot on the JS worker so this httpd task stays free. */
    httpd_req_t *areq = NULL;
    if (httpd_req_async_handler_begin(req, &areq) == ESP_OK) {
        ctx->req = areq;
        ctx->async = true;
        esp_err_t aerr = minihub_js_run_on_worker_async(preview_async_worker, ctx);
        if (aerr != ESP_OK) {
            free(ctx->module_id);
            free(ctx->point_id);
            free(ctx);
            httpd_resp_send_err(areq, HTTPD_500_INTERNAL_SERVER_ERROR, "worker busy");
            httpd_req_async_handler_complete(areq);
            return ESP_OK;
        }
        /* Handler returns immediately; the worker streams + completes. */
        return ESP_OK;
    }
#endif
    /* No JS worker, or async handling unavailable: run on this request. */
    ctx->req = req;
    ctx->async = false;
    preview_async_worker(ctx);
    return ESP_OK;
}

static esp_err_t handle_root(httpd_req_t *req)
{
#if CONFIG_MINIHUB_WEB_UI
    if (minihub_auth_web_login_enabled() && minihub_auth_check(req) != ESP_OK) {
        return send_login_redirect(req);
    }
    /* Document load = the user is here. Only navigations reset the idle timer;
     * API polls and static asset GETs deliberately do not. */
    minihub_auth_touch(req);
    return send_preinstall_index_or_fallback(req);
#else
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_send(req, "Web UI disabled", HTTPD_RESP_USE_STRLEN);
#endif
}

#if CONFIG_MINIHUB_WEB_UI
static esp_err_t handle_web_asset(httpd_req_t *req)
{
    /* Static assets contain no credentials or device data, so the whole /web/
     * tree is public. Keeping JS/CSS/HTML/i18n JSON public means a session that
     * expires while the console is still loading assets will not accidentally
     * serve the login HTML into a <script>/<link> tag (causing syntax errors and
     * partial/aborted responses). The API endpoints remain the real gate. */
    const char *prefix = "/web/";
    if (strncmp(req->uri, prefix, strlen(prefix)) != 0) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    const char *rel = req->uri + strlen(prefix);
    if (!web_path_safe(rel)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }
    char path[MINIHUB_PATH_MAX];
    struct stat st;
    if (!resolve_host_web_file(rel, path, sizeof(path), &st)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    esp_err_t err = send_file_chunked(req, path);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    if (err == ESP_ERR_NOT_SUPPORTED) {
        httpd_resp_set_status(req, "406 Not Acceptable");
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        return httpd_resp_sendstr(req, "gzip required");
    }
    return err;
}

/* GET /img/<subdir>/<file> → <storage>/images/<subdir>/<file>
 *
 * Device-class icons live in storage (/data/images/devices, see minihub_paths.h
 * and the images/ staging in application/minihub/main/CMakeLists.txt) so they
 * can be added or replaced at runtime next to devices.csv, without a firmware
 * rebuild. The relative path is resolved from the device attributes by
 * minihub_device_widget_image_name() when /api/device_widgets is served, so this
 * handler only maps a URI to a file inside the icon directory: the path is
 * confined there (no leading "/", no "..") and the extension is limited to the
 * image types we ship. */
static esp_err_t handle_device_image(httpd_req_t *req)
{
    /* Device icons are static artwork with no credentials or device data, so
     * they are served without a session gate, just like /web/ assets.
     * A session that expires while the console is open must not 302 its <img>
     * tags to the login page. Path confinement (no leading "/", no "..",
     * svg/png only) still applies below. */
    const char *prefix = MINIHUB_IMAGES_URI_PREFIX;
    if (strncmp(req->uri, prefix, strlen(prefix)) != 0) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    const char *rel = req->uri + strlen(prefix);
    const char *dot = strrchr(rel, '.');
    if (!web_path_safe(rel) || rel[0] == '.' || !dot ||
        (strcasecmp(dot, ".svg") != 0 && strcasecmp(dot, ".png") != 0)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    char path[MINIHUB_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", MINIHUB_IMAGES_DIR, rel) >= (int)sizeof(path)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "path too long");
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    esp_err_t err = send_file_chunked(req, path);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    return err;
}
#endif

#if CONFIG_MINIHUB_MODULE_THIRD_PARTY_UI_WEB
static bool module_web_id_ok(const char *id)
{
    if (!id || !id[0]) {
        return false;
    }
    size_t n = 0;
    for (const char *p = id; *p; p++, n++) {
        if (n >= MINIHUB_MODULE_ID_MAX - 1) {
            return false;
        }
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

/**
 * GET /modules/<id>/web[/<rel>] → /store/modules/<id>/web/<rel>
 * Empty rel or trailing slash → index.html.
 *
 * Module web assets are static JS/CSS/HTML and are served without a session
 * gate, just like /web/ assets. The module's API endpoints enforce auth.
 */
static esp_err_t handle_module_web_asset(httpd_req_t *req)
{
    const char *prefix = "/modules/";
    if (strncmp(req->uri, prefix, strlen(prefix)) != 0) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    const char *p = req->uri + strlen(prefix);
    const char *slash = strchr(p, '/');
    if (!slash || slash == p) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }

    char id[MINIHUB_MODULE_ID_MAX];
    size_t id_len = (size_t)(slash - p);
    if (id_len == 0 || id_len >= sizeof(id)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad module id");
    }
    memcpy(id, p, id_len);
    id[id_len] = '\0';
    if (!module_web_id_ok(id)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad module id");
    }

    /* Expect "/web" or "/web/..." */
    if (strncmp(slash, "/" MINIHUB_MODULE_WEB_SUBDIR, strlen("/" MINIHUB_MODULE_WEB_SUBDIR)) != 0) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    const char *after_web = slash + strlen("/" MINIHUB_MODULE_WEB_SUBDIR);
    if (after_web[0] != '\0' && after_web[0] != '/') {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }

    const char *rel = (after_web[0] == '/') ? (after_web + 1) : "";
    char rel_buf[192];
    if (rel[0] == '\0' || rel[strlen(rel) - 1] == '/') {
        if (snprintf(rel_buf, sizeof(rel_buf), "%sindex.html", rel) >= (int)sizeof(rel_buf)) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "path too long");
        }
        rel = rel_buf;
    }
    if (!web_path_safe(rel)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }

    char path[MINIHUB_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s/%s/%s", MINIHUB_MODULES_DIR, id,
                 MINIHUB_MODULE_WEB_SUBDIR, rel) >= (int)sizeof(path)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "path too long");
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    esp_err_t err = send_file_chunked(req, path);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    return err;
}
#endif

static esp_err_t handle_favicon(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t handle_api_info(httpd_req_t *req)
{
    const int64_t uptime_ms = esp_timer_get_time() / 1000;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "name", "MiniHub");
    cJSON_AddStringToObject(root, "version", CONFIG_MINIHUB_VERSION);
    cJSON_AddNumberToObject(root, "api_version", MINIHUB_CORE_API_VERSION);
    cJSON_AddBoolToObject(root, "auth_required", minihub_auth_enabled());
    cJSON_AddBoolToObject(root, "password_set", minihub_auth_password_set());
#if CONFIG_MINIHUB_TAILSCALE
    cJSON_AddBoolToObject(root, "tailscale_enabled", true);
#else
    cJSON_AddBoolToObject(root, "tailscale_enabled", false);
#endif
    cJSON_AddNumberToObject(root, "uptime_ms", (double)uptime_ms);
    cJSON_AddNumberToObject(root, "uptime_s", (double)(uptime_ms / 1000));
    esp_err_t err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static cJSON *lfs_usage_json(const char *label)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        return NULL;
    }
    size_t total = 0, used = 0;
    esp_err_t err = minihub_store_partition_usage(label, &total, &used);
    if (err != ESP_OK) {
        cJSON_AddBoolToObject(o, "ok", false);
        cJSON_AddStringToObject(o, "error", esp_err_to_name(err));
        return o;
    }
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddNumberToObject(o, "total", (double)total);
    cJSON_AddNumberToObject(o, "used", (double)used);
    cJSON_AddNumberToObject(o, "free", (double)(total > used ? total - used : 0));
    return o;
}

static cJSON *iface_status_json(minihub_net_iface_t iface)
{
    minihub_net_iface_status_t st = {0};
    (void)minihub_net_get_iface_status(iface, &st);
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        return NULL;
    }
    cJSON_AddBoolToObject(o, "present", st.present);
    cJSON_AddBoolToObject(o, "link", st.link);
    cJSON_AddBoolToObject(o, "up", st.up);
    cJSON_AddBoolToObject(o, "dhcp", st.dhcp);
    cJSON_AddStringToObject(o, "ip", st.ip);
    cJSON_AddStringToObject(o, "netmask", st.netmask);
    cJSON_AddStringToObject(o, "gw", st.gw);
    cJSON *dns = cJSON_CreateArray();
    if (dns) {
        if (st.dns_main[0]) {
            cJSON_AddItemToArray(dns, cJSON_CreateString(st.dns_main));
        }
        if (st.dns_backup[0]) {
            cJSON_AddItemToArray(dns, cJSON_CreateString(st.dns_backup));
        }
        cJSON_AddItemToObject(o, "dns", dns);
    }
    cJSON *dns_custom = cJSON_CreateArray();
    if (dns_custom) {
        if (st.dns_cfg_main[0]) {
            cJSON_AddItemToArray(dns_custom, cJSON_CreateString(st.dns_cfg_main));
        }
        if (st.dns_cfg_backup[0]) {
            cJSON_AddItemToArray(dns_custom, cJSON_CreateString(st.dns_cfg_backup));
        }
        cJSON_AddItemToObject(o, "dns_custom", dns_custom);
    }
    return o;
}

static esp_err_t handle_api_system(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    const int64_t uptime_ms = esp_timer_get_time() / 1000;
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }

    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(root, "name", "MiniHub");
    /* Device version shown in sidebar (hub-ver); keep stable across git builds. */
    cJSON_AddStringToObject(root, "version", CONFIG_MINIHUB_VERSION);
    cJSON_AddStringToObject(root, "idf_version", esp_get_idf_version());
    if (app && app->version[0]) {
        cJSON_AddStringToObject(root, "commit", app->version);
    } else {
        cJSON_AddStringToObject(root, "commit", "");
    }
    cJSON_AddNumberToObject(root, "uptime_s", (double)(uptime_ms / 1000));

    esp_chip_info_t chip = {0};
    esp_chip_info(&chip);
    cJSON_AddStringToObject(root, "chip", CONFIG_IDF_TARGET);
    cJSON_AddNumberToObject(root, "chip_cores", chip.cores);
    cJSON_AddNumberToObject(root, "chip_revision", chip.revision);

    uint32_t flash_size = 0;
    if (esp_flash_get_size(NULL, &flash_size) == ESP_OK) {
        cJSON_AddNumberToObject(root, "flash_size", (double)flash_size);
    }

    cJSON *ram = cJSON_CreateObject();
    if (ram) {
        cJSON_AddNumberToObject(ram, "internal_free",
                                (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        cJSON_AddNumberToObject(ram, "internal_total",
                                (double)heap_caps_get_total_size(MALLOC_CAP_INTERNAL));
        cJSON_AddNumberToObject(ram, "psram_free",
                                (double)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        cJSON_AddNumberToObject(ram, "psram_total",
                                (double)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
        cJSON_AddItemToObject(root, "ram", ram);
    }

    cJSON_AddItemToObject(root, "storage", lfs_usage_json("storage"));
    cJSON_AddItemToObject(root, "modstore", lfs_usage_json("modstore"));

    {
        char local_ip[16] = {0};
        if (minihub_net_get_ip(local_ip, sizeof(local_ip)) && local_ip[0]) {
            cJSON_AddStringToObject(root, "local_ip", local_ip);
        }
        if (s_index_uri && strcmp(s_index_uri, "/") != 0) {
            cJSON_AddStringToObject(root, "web_base", s_index_uri);
        } else {
            cJSON_AddStringToObject(root, "web_base", "");
        }
    }

    cJSON *net = cJSON_CreateObject();
    if (net) {
        cJSON_AddItemToObject(net, "eth", iface_status_json(MINIHUB_NET_IF_ETH));
        cJSON *wifi = iface_status_json(MINIHUB_NET_IF_WIFI);
        if (wifi) {
            char ssid[33] = {0};
            char password[65] = {0};
            if (minihub_net_get_wifi_credentials(ssid, sizeof(ssid), password, sizeof(password)) == ESP_OK) {
                cJSON_AddStringToObject(wifi, "ssid", ssid);
                cJSON_AddStringToObject(wifi, "password", password);
                cJSON_AddBoolToObject(wifi, "has_password", password[0] != '\0');
            }
        }
        if (wifi) {
            char country[3] = {0};
            uint8_t schan = 0;
            uint8_t nchan = 0;
            if (minihub_net_get_wifi_country(country, sizeof(country), &schan, &nchan) == ESP_OK) {
                cJSON_AddStringToObject(wifi, "country", country);
                cJSON_AddNumberToObject(wifi, "schan", schan);
                cJSON_AddNumberToObject(wifi, "nchan", nchan);
            }
        }
        cJSON_AddItemToObject(net, "wifi", wifi);
        cJSON_AddItemToObject(root, "net", net);
    }

    cJSON *tz = minihub_tz_status_json();
    if (tz) {
        cJSON_AddItemToObject(root, "timezone", tz);
    }

    {
        char display_name[MINIHUB_DISPLAY_NAME_MAX + 1] = {0};
        if (minihub_display_name_get(display_name, sizeof(display_name)) == ESP_OK) {
            cJSON_AddStringToObject(root, "display_name", display_name);
        } else {
            cJSON_AddStringToObject(root, "display_name", "");
        }
    }

    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_system_display_name_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char display_name[MINIHUB_DISPLAY_NAME_MAX + 1] = {0};
    if (minihub_display_name_get(display_name, sizeof(display_name)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(root, "display_name", display_name);
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_system_display_name_post(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    if (read_http_body(req, &buf, &buflen, 256) != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *body = cJSON_Parse(buf);
    free(buf);
    const cJSON *name = body ? cJSON_GetObjectItem(body, "display_name") : NULL;
    if (!cJSON_IsString(name) || minihub_display_name_set(name->valuestring) != ESP_OK) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad display_name");
    }
    cJSON_Delete(body);

    char display_name[MINIHUB_DISPLAY_NAME_MAX + 1] = {0};
    (void)minihub_display_name_get(display_name, sizeof(display_name));
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(root, "display_name", display_name);
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_system_timezone_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *root = minihub_tz_status_json();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_system_timezone_post(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    if (read_http_body(req, &buf, &buflen, 256) != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *body = cJSON_Parse(buf);
    free(buf);
    const cJSON *id = body ? cJSON_GetObjectItem(body, "id") : NULL;
    if (!cJSON_IsString(id) || minihub_tz_set(id->valuestring) != ESP_OK) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unknown timezone");
    }
    cJSON_Delete(body);

    cJSON *root = minihub_tz_status_json();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

#define MINIHUB_TIME_MIN_EPOCH_SEC 1704067200LL /* 2024-01-01T00:00:00Z */
#define MINIHUB_TIME_MAX_EPOCH_SEC 4102444800LL /* 2100-01-01T00:00:00Z */

static esp_err_t handle_api_system_time_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    struct timeval tv = {0};
    gettimeofday(&tv, NULL);
    const double epoch_ms = (double)tv.tv_sec * 1000.0 + (double)(tv.tv_usec / 1000);
    const bool synced = (tv.tv_sec >= MINIHUB_TIME_MIN_EPOCH_SEC);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "epoch_ms", epoch_ms);
    cJSON_AddBoolToObject(root, "synced", synced);
    cJSON_AddStringToObject(root, "timezone", minihub_tz_id());
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_system_time_post(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    if (read_http_body(req, &buf, &buflen, 256) != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *body = cJSON_Parse(buf);
    free(buf);
    if (!cJSON_IsObject(body)) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
    }

    const cJSON *epoch_item = cJSON_GetObjectItem(body, "epoch_ms");
    const cJSON *tz_item = cJSON_GetObjectItem(body, "timezone");
    const bool has_epoch = cJSON_IsNumber(epoch_item);
    const bool has_tz = cJSON_IsString(tz_item) && tz_item->valuestring && tz_item->valuestring[0] != '\0';
    if (!has_epoch && !has_tz) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "epoch_ms or timezone required");
    }

    if (has_epoch) {
        const double ms = epoch_item->valuedouble;
        if (!isfinite(ms) ||
            ms < (double)MINIHUB_TIME_MIN_EPOCH_SEC * 1000.0 ||
            ms > (double)MINIHUB_TIME_MAX_EPOCH_SEC * 1000.0) {
            cJSON_Delete(body);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid epoch_ms");
        }
        struct timeval tv = {0};
        tv.tv_sec = (time_t)(ms / 1000.0);
        tv.tv_usec = (suseconds_t)(fmod(ms, 1000.0) * 1000.0);
        if (tv.tv_usec < 0) {
            tv.tv_usec = 0;
        }
        if (settimeofday(&tv, NULL) != 0) {
            cJSON_Delete(body);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "settimeofday failed");
        }
        ESP_LOGI(TAG, "system clock synced from web: %lld", (long long)tv.tv_sec);
    }

    if (has_tz) {
        if (minihub_tz_set(tz_item->valuestring) != ESP_OK) {
            cJSON_Delete(body);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unknown timezone");
        }
    }

    cJSON_Delete(body);

    struct timeval now_tv = {0};
    gettimeofday(&now_tv, NULL);
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "epoch_ms", (double)now_tv.tv_sec * 1000.0 + (double)(now_tv.tv_usec / 1000));
    cJSON_AddBoolToObject(root, "synced", now_tv.tv_sec >= MINIHUB_TIME_MIN_EPOCH_SEC);
    cJSON_AddStringToObject(root, "timezone", minihub_tz_id());
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static void reboot_deferred(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

static esp_err_t handle_api_system_reboot(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 128);
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "confirm required");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root || !cJSON_IsTrue(cJSON_GetObjectItem(root, "confirm"))) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "confirm required");
    }
    cJSON_Delete(root);

    if (xTaskCreate(reboot_deferred, "web_reboot", 2048, NULL, 5, NULL) != pdPASS) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
    }

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_system_reset(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 128);
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "confirm required");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root || !cJSON_IsTrue(cJSON_GetObjectItem(root, "confirm"))) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "confirm required");
    }
    cJSON_Delete(root);

    err = minihub_factory_reset_schedule();
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static void copy_json_str(const cJSON *obj, const char *key, char *dst, size_t dst_len)
{
    if (!dst || dst_len == 0) {
        return;
    }
    dst[0] = '\0';
    const cJSON *v = cJSON_GetObjectItem(obj, key);
    if (cJSON_IsString(v) && v->valuestring) {
        strncpy(dst, v->valuestring, dst_len - 1);
        dst[dst_len - 1] = '\0';
    }
}

static esp_err_t handle_api_net_config(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 2048);
    if (body_err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *iface_j = cJSON_GetObjectItem(root, "iface");
    const cJSON *dhcp_j = cJSON_GetObjectItem(root, "dhcp");
    if (!cJSON_IsString(iface_j) || !iface_j->valuestring[0] || !cJSON_IsBool(dhcp_j)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "iface and dhcp required");
    }

    minihub_net_iface_t iface;
    if (strcmp(iface_j->valuestring, "eth") == 0) {
        iface = MINIHUB_NET_IF_ETH;
    } else if (strcmp(iface_j->valuestring, "wifi") == 0) {
        iface = MINIHUB_NET_IF_WIFI;
    } else {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "iface must be eth or wifi");
    }

    minihub_net_iface_config_t cfg = {0};
    cfg.dhcp = cJSON_IsTrue(dhcp_j);
    copy_json_str(root, "ip", cfg.ip, sizeof(cfg.ip));
    copy_json_str(root, "netmask", cfg.netmask, sizeof(cfg.netmask));
    copy_json_str(root, "gw", cfg.gw, sizeof(cfg.gw));

    const cJSON *dns = cJSON_GetObjectItem(root, "dns");
    if (cJSON_IsArray(dns)) {
        const cJSON *d0 = cJSON_GetArrayItem(dns, 0);
        const cJSON *d1 = cJSON_GetArrayItem(dns, 1);
        if (cJSON_IsString(d0) && d0->valuestring) {
            strncpy(cfg.dns_main, d0->valuestring, sizeof(cfg.dns_main) - 1);
        }
        if (cJSON_IsString(d1) && d1->valuestring) {
            strncpy(cfg.dns_backup, d1->valuestring, sizeof(cfg.dns_backup) - 1);
        }
    } else {
        copy_json_str(root, "dns_main", cfg.dns_main, sizeof(cfg.dns_main));
        copy_json_str(root, "dns_backup", cfg.dns_backup, sizeof(cfg.dns_backup));
    }
    cJSON_Delete(root);

    err = minihub_net_set_iface_config(iface, &cfg);
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_net_wifi(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *ssid_j = cJSON_GetObjectItem(root, "ssid");
    if (!cJSON_IsString(ssid_j)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid must be a string");
    }
    const char *ssid_val = ssid_j->valuestring ? ssid_j->valuestring : "";
    if (strlen(ssid_val) > 32) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid too long");
    }

    const cJSON *pass_j = cJSON_GetObjectItem(root, "password");
    const char *password = (cJSON_IsString(pass_j) && pass_j->valuestring) ? pass_j->valuestring : "";
    if (strlen(password) > 64) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "password too long");
    }
    bool open_network = cJSON_IsTrue(cJSON_GetObjectItem(root, "open"));

    char ssid[33];
    char pass_buf[65];
    strncpy(ssid, ssid_val, sizeof(ssid) - 1);
    ssid[sizeof(ssid) - 1] = '\0';
    strncpy(pass_buf, password, sizeof(pass_buf) - 1);
    pass_buf[sizeof(pass_buf) - 1] = '\0';
    cJSON_Delete(root);

    err = minihub_net_set_wifi_sta(ssid, pass_buf, open_network);
    memset(pass_buf, 0, sizeof(pass_buf));

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_net_country(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *country_j = cJSON_GetObjectItem(root, "country");
    if (!cJSON_IsString(country_j) || !country_j->valuestring) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "country must be a string");
    }
    char country[3] = {0};
    strncpy(country, country_j->valuestring, sizeof(country) - 1);
    cJSON_Delete(root);

    err = minihub_net_set_wifi_country(country);
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

#if CONFIG_MINIHUB_TAILSCALE
static const char *ts_state_str(minihub_ts_state_t st)
{
    switch (st) {
    case MINIHUB_TS_DISABLED:
        return "disabled";
    case MINIHUB_TS_WAITING_NET:
        return "waiting_net";
    case MINIHUB_TS_STARTING:
        return "starting";
    case MINIHUB_TS_NEEDS_LOGIN:
        return "needs_login";
    case MINIHUB_TS_CONNECTED:
        return "connected";
    case MINIHUB_TS_REAUTH_REQUIRED:
        return "reauth_required";
    case MINIHUB_TS_ERROR:
    default:
        return "error";
    }
}

static cJSON *ts_status_json(void)
{
    minihub_ts_status_t st;
    if (minihub_tailscale_get_status(&st) != ESP_OK) {
        return NULL;
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return NULL;
    }
    cJSON_AddBoolToObject(root, "enabled", st.enabled);
    cJSON_AddBoolToObject(root, "auth_key_set", st.auth_key_set);
    cJSON_AddStringToObject(root, "state", ts_state_str(st.state));
    cJSON_AddStringToObject(root, "hostname", st.hostname);
    if (st.ipv4[0]) {
        cJSON_AddStringToObject(root, "ipv4", st.ipv4);
    }
    if (st.login_url[0]) {
        cJSON_AddStringToObject(root, "login_url", st.login_url);
    }
    if (st.error[0]) {
        cJSON_AddStringToObject(root, "error", st.error);
    }
    return root;
}

static esp_err_t handle_api_tailscale_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *root = ts_status_json();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_tailscale_config(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    minihub_ts_config_t cfg = {0};
    const cJSON *en = cJSON_GetObjectItem(root, "enabled");
    if (!cJSON_IsBool(en)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "enabled required");
    }
    cfg.enabled = cJSON_IsTrue(en);

    const cJSON *host = cJSON_GetObjectItem(root, "hostname");
    if (cJSON_IsString(host) && host->valuestring) {
        cfg.have_hostname = true;
        strncpy(cfg.hostname, host->valuestring, sizeof(cfg.hostname) - 1);
    }
    if (cJSON_IsTrue(cJSON_GetObjectItem(root, "clear_auth_key"))) {
        cfg.clear_auth_key = true;
    } else {
        const cJSON *key = cJSON_GetObjectItem(root, "auth_key");
        if (cJSON_IsString(key) && key->valuestring && key->valuestring[0]) {
            cfg.have_auth_key = true;
            strncpy(cfg.auth_key, key->valuestring, sizeof(cfg.auth_key) - 1);
        }
    }
    cJSON_Delete(root);

    err = minihub_tailscale_set_config(&cfg);
    memset(cfg.auth_key, 0, sizeof(cfg.auth_key));
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_tailscale_login(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    err = minihub_tailscale_begin_login();
    cJSON *resp = ts_status_json();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_tailscale_logout(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    bool clear_key = false;
    char *buf = NULL;
    size_t buflen = 0;
    if (read_http_body(req, &buf, &buflen, 256) == ESP_OK && buf) {
        cJSON *root = cJSON_Parse(buf);
        free(buf);
        if (root) {
            clear_key = cJSON_IsTrue(cJSON_GetObjectItem(root, "clear_auth_key"));
            cJSON_Delete(root);
        }
    }
    err = minihub_tailscale_logout(clear_key);
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}
#endif /* CONFIG_MINIHUB_TAILSCALE */

static cJSON *adapters_enabled_json(void)
{
    return minihub_module_overview_adapters_json();
}

static esp_err_t handle_api_adapters(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *root = adapters_enabled_json();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "busy");
    }
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

bool minihub_web_sta_has_ip(void)
{
    return minihub_net_has_ip();
}

bool minihub_web_get_sta_ip(char *buf, size_t len)
{
    return minihub_net_get_ip(buf, len);
}

#define GEO_CACHE_TTL_US (3600LL * 1000000LL)
#define GEO_RETRY_BACKOFF_US (60LL * 1000000LL)
#define GEO_REV_API_FMT "https://api.bigdatacloud.net/data/reverse-geocode-client?latitude=%.5f&longitude=%.5f&localityLanguage=zh"
#define GEO_REV_HTTP_BUF_MAX 8192

typedef struct {
    bool valid;
    bool is_manual;
    int64_t fetched_us;
    double lat;
    double lon;
    char source[16];
    char city[64];
    char region[64];
    char country[64];
    char public_ip[48];
} geo_cache_t;

static SemaphoreHandle_t s_geo_mu;
static geo_cache_t s_geo_cache;
static bool s_geo_rev_inflight;
static int64_t s_geo_rev_last_fail_us;

static void geo_lock(void)
{
    if (!s_geo_mu) {
        s_geo_mu = xSemaphoreCreateMutex();
    }
    if (s_geo_mu) {
        xSemaphoreTake(s_geo_mu, portMAX_DELAY);
    }
}

static void geo_unlock(void)
{
    if (s_geo_mu) {
        xSemaphoreGive(s_geo_mu);
    }
}

static void local_ip_str(char *buf, size_t len)
{
    if (!buf || len == 0) {
        return;
    }
    if (!minihub_net_get_ip(buf, len)) {
        buf[0] = '\0';
    }
}

static esp_timer_handle_t s_geo_rev_retry_timer;

static bool geo_coords_valid(double lat, double lon)
{
    if (!isfinite(lat) || !isfinite(lon) ||
        lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
        return false;
    }
    return !(fabs(lat) < 1e-6 && fabs(lon) < 1e-6);
}

static void geo_reverse_geocode_async(double lat, double lon);

static void geo_rev_retry_timer_cb(void *arg)
{
    (void)arg;
    bool need_retry = false;
    double lat = 0.0, lon = 0.0;
    geo_lock();
    if (s_geo_cache.valid && !s_geo_cache.city[0] &&
        geo_coords_valid(s_geo_cache.lat, s_geo_cache.lon)) {
        need_retry = true;
        lat = s_geo_cache.lat;
        lon = s_geo_cache.lon;
    }
    geo_unlock();
    if (need_retry) {
        geo_reverse_geocode_async(lat, lon);
    }
}

static void geo_rev_schedule_retry(uint64_t delay_us)
{
    if (!s_geo_rev_retry_timer) {
        const esp_timer_create_args_t args = {
            .callback = geo_rev_retry_timer_cb,
            .name = "geo_rev_retry",
        };
        if (esp_timer_create(&args, &s_geo_rev_retry_timer) != ESP_OK) {
            return;
        }
    }
    (void)esp_timer_stop(s_geo_rev_retry_timer);
    (void)esp_timer_start_once(s_geo_rev_retry_timer, delay_us);
}

static void geo_rev_cancel_retry(void)
{
    if (s_geo_rev_retry_timer) {
        (void)esp_timer_stop(s_geo_rev_retry_timer);
    }
}

static esp_err_t geo_save_file_locked(const geo_cache_t *g)
{
    if (!g || !g->valid || !g->is_manual) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddNumberToObject(root, "lat", g->lat);
    cJSON_AddNumberToObject(root, "lon", g->lon);
    cJSON_AddStringToObject(root, "source", g->source[0] ? g->source : "manual");
    if (g->city[0]) {
        cJSON_AddStringToObject(root, "city", g->city);
    }
    if (g->region[0]) {
        cJSON_AddStringToObject(root, "region", g->region);
    }
    if (g->country[0]) {
        cJSON_AddStringToObject(root, "country", g->country);
    }
    char *printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) {
        return ESP_ERR_NO_MEM;
    }

    (void)mkdir(MINIHUB_CONFIG_DIR, 0755);
    const char *tmp_path = MINIHUB_LOCATION_JSON ".tmp";
    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        free(printed);
        return ESP_FAIL;
    }
    const size_t len = strlen(printed);
    const size_t written = fwrite(printed, 1, len, f);
    fclose(f);
    free(printed);
    if (written != len) {
        unlink(tmp_path);
        return ESP_FAIL;
    }
    if (rename(tmp_path, MINIHUB_LOCATION_JSON) != 0) {
        unlink(tmp_path);
        return ESP_FAIL;
    }
    return ESP_OK;
}

void minihub_web_load_saved_geo(void)
{
    FILE *f = fopen(MINIHUB_LOCATION_JSON, "rb");
    if (!f) {
        return;
    }
    char buf[512];
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) {
        return;
    }
    buf[n] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return;
    }
    const cJSON *lat = cJSON_GetObjectItem(root, "lat");
    const cJSON *lon = cJSON_GetObjectItem(root, "lon");
    if (!cJSON_IsNumber(lat) || !cJSON_IsNumber(lon) ||
        !isfinite(lat->valuedouble) || !isfinite(lon->valuedouble) ||
        lat->valuedouble < -90.0 || lat->valuedouble > 90.0 ||
        lon->valuedouble < -180.0 || lon->valuedouble > 180.0) {
        cJSON_Delete(root);
        return;
    }

    geo_cache_t loaded = {0};
    loaded.valid = true;
    loaded.is_manual = true;
    loaded.fetched_us = esp_timer_get_time();
    loaded.lat = lat->valuedouble;
    loaded.lon = lon->valuedouble;

    const cJSON *src = cJSON_GetObjectItem(root, "source");
    const cJSON *city = cJSON_GetObjectItem(root, "city");
    const cJSON *region = cJSON_GetObjectItem(root, "region");
    const cJSON *country = cJSON_GetObjectItem(root, "country");
    strncpy(loaded.source,
            (cJSON_IsString(src) && src->valuestring && src->valuestring[0]) ? src->valuestring : "manual",
            sizeof(loaded.source) - 1);
    if (cJSON_IsString(city) && city->valuestring) {
        strncpy(loaded.city, city->valuestring, sizeof(loaded.city) - 1);
    }
    if (cJSON_IsString(region) && region->valuestring) {
        strncpy(loaded.region, region->valuestring, sizeof(loaded.region) - 1);
    }
    if (cJSON_IsString(country) && country->valuestring) {
        strncpy(loaded.country, country->valuestring, sizeof(loaded.country) - 1);
    }
    cJSON_Delete(root);

    geo_lock();
    s_geo_cache = loaded;
    geo_unlock();
    ESP_LOGI(TAG, "loaded saved location: %s (%.4f, %.4f)", loaded.city, loaded.lat, loaded.lon);
    if (loaded.valid && !loaded.city[0] && geo_coords_valid(loaded.lat, loaded.lon)) {
        geo_rev_schedule_retry(5LL * 1000000LL);
    }
}

typedef struct {
    double lat;
    double lon;
    char city[64];
    char region[64];
    char country[64];
} geo_rev_ctx_t;

static esp_err_t geo_rev_worker_fn(void *arg)
{
    geo_rev_ctx_t *ctx = arg;
    if (!minihub_web_sta_has_ip()) {
        return ESP_ERR_INVALID_STATE;
    }
    char url[192];
    snprintf(url, sizeof(url), GEO_REV_API_FMT, ctx->lat, ctx->lon);
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 8000,
        .is_async = true,
        .buffer_size = 1024,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_FAIL;
    }
    esp_err_t err = minihub_http_open(client, 0, cfg.timeout_ms);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }
    (void)minihub_http_fetch_headers(client, cfg.timeout_ms);
    const int status = esp_http_client_get_status_code(client);

    char *body = calloc(1, GEO_REV_HTTP_BUF_MAX);
    if (!body) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }
    size_t total = 0;
    while (total < GEO_REV_HTTP_BUF_MAX - 1) {
        int r = minihub_http_read(client, body + total, GEO_REV_HTTP_BUF_MAX - 1 - total, cfg.timeout_ms);
        if (r < 0) {
            err = ESP_FAIL;
            break;
        }
        if (r == 0) {
            break;
        }
        total += (size_t)r;
    }
    body[total] = '\0';
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200 || total == 0) {
        ESP_LOGW(TAG, "reverse geocode HTTP status=%d bytes=%u err=%s",
                 status, (unsigned)total, esp_err_to_name(err));
        free(body);
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!cJSON_IsObject(root)) {
        ESP_LOGW(TAG, "reverse geocode JSON parse failed (bytes=%u)", (unsigned)total);
        cJSON_Delete(root);
        return ESP_FAIL;
    }
    const cJSON *city = cJSON_GetObjectItem(root, "city");
    const cJSON *locality = cJSON_GetObjectItem(root, "locality");
    const cJSON *subdiv = cJSON_GetObjectItem(root, "principalSubdivision");
    const cJSON *country = cJSON_GetObjectItem(root, "countryName");

    const char *city_str = (cJSON_IsString(city) && city->valuestring && city->valuestring[0])
                               ? city->valuestring
                               : ((cJSON_IsString(locality) && locality->valuestring) ? locality->valuestring : "");
    strncpy(ctx->city, city_str, sizeof(ctx->city) - 1);
    if (cJSON_IsString(subdiv) && subdiv->valuestring) {
        strncpy(ctx->region, subdiv->valuestring, sizeof(ctx->region) - 1);
    }
    if (cJSON_IsString(country) && country->valuestring) {
        strncpy(ctx->country, country->valuestring, sizeof(ctx->country) - 1);
    }
    cJSON_Delete(root);
    return (ctx->city[0] || ctx->region[0] || ctx->country[0]) ? ESP_OK : ESP_FAIL;
}

static void geo_rev_async_done(esp_err_t err, void *user_ctx)
{
    geo_rev_ctx_t *ctx = user_ctx;
    bool updated = false;
    bool still_need_city = false;
    geo_lock();
    s_geo_rev_inflight = false;
    if (err == ESP_OK && s_geo_cache.valid && s_geo_cache.is_manual &&
        fabs(s_geo_cache.lat - ctx->lat) < 0.001 && fabs(s_geo_cache.lon - ctx->lon) < 0.001) {
        if (ctx->city[0]) {
            strncpy(s_geo_cache.city, ctx->city, sizeof(s_geo_cache.city) - 1);
            s_geo_cache.city[sizeof(s_geo_cache.city) - 1] = '\0';
        }
        if (ctx->region[0]) {
            strncpy(s_geo_cache.region, ctx->region, sizeof(s_geo_cache.region) - 1);
            s_geo_cache.region[sizeof(s_geo_cache.region) - 1] = '\0';
        }
        if (ctx->country[0]) {
            strncpy(s_geo_cache.country, ctx->country, sizeof(s_geo_cache.country) - 1);
            s_geo_cache.country[sizeof(s_geo_cache.country) - 1] = '\0';
        }
        (void)geo_save_file_locked(&s_geo_cache);
        s_geo_rev_last_fail_us = 0;
        updated = true;
    } else if (err != ESP_OK) {
        s_geo_rev_last_fail_us = esp_timer_get_time();
        ESP_LOGW(TAG, "reverse geocode failed: %s", esp_err_to_name(err));
    }
    still_need_city = s_geo_cache.valid && !s_geo_cache.city[0] &&
                      geo_coords_valid(s_geo_cache.lat, s_geo_cache.lon);
    geo_unlock();
    if (updated) {
        ESP_LOGI(TAG, "reverse geocode updated: %s, %s, %s", ctx->city, ctx->region, ctx->country);
        minihub_lcd_request_refresh();
    }
    if (still_need_city) {
        geo_rev_schedule_retry(GEO_RETRY_BACKOFF_US);
    } else {
        geo_rev_cancel_retry();
    }
    free(ctx);
}

static void geo_reverse_geocode_async(double lat, double lon)
{
    if (!geo_coords_valid(lat, lon)) {
        geo_rev_cancel_retry();
        return;
    }
    if (!minihub_web_sta_has_ip()) {
        geo_rev_schedule_retry(10LL * 1000000LL);
        return;
    }
    const int64_t now = esp_timer_get_time();
    geo_lock();
    if (s_geo_rev_inflight) {
        geo_unlock();
        return;
    }
    if (s_geo_rev_last_fail_us != 0 && (now - s_geo_rev_last_fail_us) < GEO_RETRY_BACKOFF_US) {
        uint64_t wait_us = (uint64_t)(GEO_RETRY_BACKOFF_US - (now - s_geo_rev_last_fail_us));
        geo_unlock();
        geo_rev_schedule_retry(wait_us > 1000000ULL ? wait_us : 1000000ULL);
        return;
    }
    geo_rev_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        geo_unlock();
        geo_rev_schedule_retry(GEO_RETRY_BACKOFF_US);
        return;
    }
    ctx->lat = lat;
    ctx->lon = lon;
    s_geo_rev_inflight = true;
    geo_unlock();

    if (minihub_http_run_worker_async(geo_rev_worker_fn, ctx, geo_rev_async_done, ctx) != ESP_OK) {
        geo_lock();
        s_geo_rev_inflight = false;
        geo_unlock();
        free(ctx);
        geo_rev_schedule_retry(GEO_RETRY_BACKOFF_US);
    }
}

static esp_err_t geo_copy_cache(minihub_geo_t *out)
{
    geo_lock();
    if (!s_geo_cache.valid) {
        geo_unlock();
        return ESP_ERR_NOT_FOUND;
    }
    out->valid = true;
    out->is_manual = s_geo_cache.is_manual;
    out->lat = s_geo_cache.lat;
    out->lon = s_geo_cache.lon;
    strncpy(out->source, s_geo_cache.source, sizeof(out->source) - 1);
    strncpy(out->city, s_geo_cache.city, sizeof(out->city) - 1);
    strncpy(out->region, s_geo_cache.region, sizeof(out->region) - 1);
    strncpy(out->country, s_geo_cache.country, sizeof(out->country) - 1);
    strncpy(out->public_ip, s_geo_cache.public_ip, sizeof(out->public_ip) - 1);
    geo_unlock();
    return ESP_OK;
}

esp_err_t minihub_web_peek_geo(minihub_geo_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return geo_copy_cache(out);
}

esp_err_t minihub_web_set_geo(double lat, double lon, const char *source,
                              const char *city, const char *region, const char *country)
{
    if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
        return ESP_ERR_INVALID_ARG;
    }
    geo_cache_t next = {0};
    next.valid = true;
    next.is_manual = true;
    next.fetched_us = esp_timer_get_time();
    next.lat = lat;
    next.lon = lon;
    strncpy(next.source, (source && source[0]) ? source : "manual", sizeof(next.source) - 1);
    if (city && city[0]) {
        strncpy(next.city, city, sizeof(next.city) - 1);
    }
    if (region && region[0]) {
        strncpy(next.region, region, sizeof(next.region) - 1);
    }
    if (country && country[0]) {
        strncpy(next.country, country, sizeof(next.country) - 1);
    }

    geo_cache_t prev = {0};
    geo_lock();
    prev = s_geo_cache;
    s_geo_cache = next;
    s_geo_rev_last_fail_us = 0;
    esp_err_t save_err = geo_save_file_locked(&s_geo_cache);
    geo_unlock();

    if (save_err != ESP_OK) {
        ESP_LOGW(TAG, "failed to persist location.json: %s", esp_err_to_name(save_err));
    }
    if (!next.city[0]) {
        geo_reverse_geocode_async(lat, lon);
    } else {
        geo_rev_cancel_retry();
    }
    (void)minihub_weather_invalidate_if_moved(lat, lon);
    (void)minihub_weather_refresh_async();
    minihub_lcd_request_refresh();
    return ESP_OK;
}

esp_err_t minihub_web_clear_manual_geo(void)
{
    geo_rev_cancel_retry();
    unlink(MINIHUB_LOCATION_JSON);
    geo_lock();
    memset(&s_geo_cache, 0, sizeof(s_geo_cache));
    geo_unlock();
    (void)minihub_weather_invalidate_if_moved(999.0, 999.0);
    (void)minihub_web_refresh_geo_async();
    minihub_lcd_request_refresh();
    return ESP_OK;
}

static void geo_on_moved_hook(const geo_cache_t *prev, const geo_cache_t *next);

#define GEO_API_URL "http://ip-api.com/json/?fields=status,country,regionName,city,lat,lon,query"

static bool s_geo_refresh_inflight;
static int64_t s_geo_last_fail_us;

static esp_err_t fetch_ip_geo(geo_cache_t *out)
{
    if (!minihub_web_sta_has_ip()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_http_client_config_t cfg = {
        .url = GEO_API_URL,
        .timeout_ms = 8000,
        .is_async = true,
        .buffer_size = 1024,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_FAIL;
    }

    esp_err_t err = minihub_http_open(client, 0, cfg.timeout_ms);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }

    (void)minihub_http_fetch_headers(client, cfg.timeout_ms);
    char body[512];
    int n = minihub_http_read_response(client, body, sizeof(body) - 1, cfg.timeout_ms);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (n <= 0) {
        return ESP_FAIL;
    }
    body[n] = '\0';

    cJSON *root = cJSON_Parse(body);
    if (!root) {
        return ESP_FAIL;
    }

    const cJSON *status = cJSON_GetObjectItem(root, "status");
    if (!cJSON_IsString(status) || strcmp(status->valuestring, "success") != 0) {
        cJSON_Delete(root);
        return ESP_FAIL;
    }

    const cJSON *lat = cJSON_GetObjectItem(root, "lat");
    const cJSON *lon = cJSON_GetObjectItem(root, "lon");
    if (!cJSON_IsNumber(lat) || !cJSON_IsNumber(lon)) {
        cJSON_Delete(root);
        return ESP_FAIL;
    }

    out->lat = lat->valuedouble;
    out->lon = lon->valuedouble;
    const cJSON *city = cJSON_GetObjectItem(root, "city");
    const cJSON *region = cJSON_GetObjectItem(root, "regionName");
    const cJSON *country = cJSON_GetObjectItem(root, "country");
    const cJSON *query = cJSON_GetObjectItem(root, "query");
    strncpy(out->city, cJSON_IsString(city) ? city->valuestring : "", sizeof(out->city) - 1);
    strncpy(out->region, cJSON_IsString(region) ? region->valuestring : "", sizeof(out->region) - 1);
    strncpy(out->country, cJSON_IsString(country) ? country->valuestring : "", sizeof(out->country) - 1);
    strncpy(out->public_ip, cJSON_IsString(query) ? query->valuestring : "", sizeof(out->public_ip) - 1);
    strncpy(out->source, "ip", sizeof(out->source) - 1);
    out->is_manual = false;
    out->valid = true;
    out->fetched_us = esp_timer_get_time();
    cJSON_Delete(root);
    return ESP_OK;
}

typedef struct {
    geo_cache_t *out;
} geo_worker_ctx_t;

static esp_err_t geo_worker_fn(void *arg)
{
    geo_worker_ctx_t *ctx = arg;
    return fetch_ip_geo(ctx->out);
}

static void geo_apply_cache(const geo_cache_t *fresh);

static void geo_note_fetch_failure(void)
{
    s_geo_last_fail_us = esp_timer_get_time();
}

static bool geo_retry_backoff_active(int64_t now)
{
    return s_geo_last_fail_us != 0 && (now - s_geo_last_fail_us) < GEO_RETRY_BACKOFF_US;
}

static void refresh_geo_cache_if_stale(void)
{
    if (!minihub_web_sta_has_ip()) {
        return;
    }
    int64_t now = esp_timer_get_time();
    geo_lock();
    const bool keep_current = s_geo_cache.valid &&
                              (s_geo_cache.is_manual || (now - s_geo_cache.fetched_us) <= GEO_CACHE_TTL_US);
    geo_unlock();
    if (keep_current) {
        return;
    }
    if (geo_retry_backoff_active(now)) {
        return;
    }
    geo_cache_t fresh = {0};
    geo_worker_ctx_t wctx = { .out = &fresh };
    if (minihub_http_run_worker(geo_worker_fn, &wctx) == ESP_OK && fresh.valid) {
        geo_apply_cache(&fresh);
        s_geo_last_fail_us = 0;
    } else {
        geo_note_fetch_failure();
    }
}

typedef struct {
    geo_cache_t result;
} geo_refresh_async_ctx_t;

static esp_err_t geo_refresh_async_worker_fn(void *arg)
{
    geo_refresh_async_ctx_t *ctx = arg;
    return fetch_ip_geo(&ctx->result);
}

static void geo_refresh_async_done(esp_err_t err, void *user_ctx)
{
    geo_refresh_async_ctx_t *ctx = user_ctx;
    s_geo_refresh_inflight = false;
    if (err == ESP_OK && ctx->result.valid) {
        geo_apply_cache(&ctx->result);
        s_geo_last_fail_us = 0;
        ESP_LOGI(TAG,
                 "geo refreshed: %s, %s (%.4f, %.4f)",
                 ctx->result.city,
                 ctx->result.public_ip,
                 ctx->result.lat,
                 ctx->result.lon);
        minihub_lcd_request_refresh();
        (void)minihub_weather_refresh_async();
    } else {
        geo_note_fetch_failure();
        ESP_LOGW(TAG, "geo refresh failed: %s", esp_err_to_name(err));
    }
    free(ctx);
}

esp_err_t minihub_web_refresh_geo_async(void)
{
    geo_lock();
    const bool manual = s_geo_cache.valid && s_geo_cache.is_manual;
    geo_unlock();
    if (manual) {
        return ESP_OK;
    }
    if (!minihub_web_sta_has_ip()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_geo_refresh_inflight) {
        return ESP_OK;
    }
    if (geo_retry_backoff_active(esp_timer_get_time())) {
        return ESP_OK;
    }
    geo_refresh_async_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return ESP_ERR_NO_MEM;
    }
    s_geo_refresh_inflight = true;
    esp_err_t err = minihub_http_run_worker_async(geo_refresh_async_worker_fn, ctx, geo_refresh_async_done, ctx);
    if (err != ESP_OK) {
        s_geo_refresh_inflight = false;
        free(ctx);
    }
    return err;
}

esp_err_t minihub_web_get_geo(minihub_geo_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    refresh_geo_cache_if_stale();
    return geo_copy_cache(out);
}

static void geo_apply_cache(const geo_cache_t *fresh)
{
    if (!fresh || !fresh->valid) {
        return;
    }
    geo_lock();
    if (s_geo_cache.valid && s_geo_cache.is_manual) {
        geo_unlock();
        return;
    }
    s_geo_cache = *fresh;
    geo_unlock();
}


static esp_err_t handle_api_location(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    minihub_geo_t geo = {0};
    const bool has_geo = (minihub_web_peek_geo(&geo) == ESP_OK && geo.valid);

    /* Never block httpd on outbound geo HTTP — return cache immediately and
     * kick async IP refresh when stale/forced (only when no manual coordinate). */
    const bool force_refresh = strstr(req->uri, "refresh=1") != NULL;
    if (!has_geo || !geo.is_manual) {
        int64_t now = esp_timer_get_time();
        geo_lock();
        const bool stale = !s_geo_cache.valid || (now - s_geo_cache.fetched_us) > GEO_CACHE_TTL_US;
        geo_unlock();
        if (force_refresh || stale) {
            (void)minihub_web_refresh_geo_async();
        }
    }

    char local_ip[16] = {0};
    local_ip_str(local_ip, sizeof(local_ip));

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddBoolToObject(root, "ok", has_geo);
    if (local_ip[0]) {
        cJSON_AddStringToObject(root, "local_ip", local_ip);
    }
    if (has_geo) {
        cJSON_AddStringToObject(root, "source", geo.source[0] ? geo.source : "ip");
        cJSON_AddNumberToObject(root, "lat", geo.lat);
        cJSON_AddNumberToObject(root, "lon", geo.lon);
        if (geo.city[0]) {
            cJSON_AddStringToObject(root, "city", geo.city);
        }
        if (geo.region[0]) {
            cJSON_AddStringToObject(root, "region", geo.region);
        }
        if (geo.country[0]) {
            cJSON_AddStringToObject(root, "country", geo.country);
        }
        if (geo.public_ip[0]) {
            cJSON_AddStringToObject(root, "public_ip", geo.public_ip);
        }
        char address[256];
        snprintf(address, sizeof(address), "%s%s%s%s%s",
                 geo.city,
                 (geo.city[0] && geo.region[0]) ? ", " : "",
                 geo.region,
                 ((geo.city[0] || geo.region[0]) && geo.country[0]) ? ", " : "",
                 geo.country);
        if (address[0]) {
            cJSON_AddStringToObject(root, "address", address);
        }
    }
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_location_post(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    if (read_http_body(req, &buf, &buflen, 512) != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *body = cJSON_Parse(buf);
    free(buf);
    if (!cJSON_IsObject(body)) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
    }

    const cJSON *lat = cJSON_GetObjectItem(body, "lat");
    const cJSON *lon = cJSON_GetObjectItem(body, "lon");
    if (!cJSON_IsNumber(lat) || !cJSON_IsNumber(lon) ||
        !isfinite(lat->valuedouble) || !isfinite(lon->valuedouble) ||
        lat->valuedouble < -90.0 || lat->valuedouble > 90.0 ||
        lon->valuedouble < -180.0 || lon->valuedouble > 180.0) {
        cJSON_Delete(body);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid lat/lon");
    }

    const cJSON *src = cJSON_GetObjectItem(body, "source");
    const cJSON *city = cJSON_GetObjectItem(body, "city");
    const cJSON *region = cJSON_GetObjectItem(body, "region");
    const cJSON *country = cJSON_GetObjectItem(body, "country");

    const char *src_str = (cJSON_IsString(src) && src->valuestring && src->valuestring[0]) ? src->valuestring : "manual";
    const char *city_str = (cJSON_IsString(city) && city->valuestring) ? city->valuestring : NULL;
    const char *region_str = (cJSON_IsString(region) && region->valuestring) ? region->valuestring : NULL;
    const char *country_str = (cJSON_IsString(country) && country->valuestring) ? country->valuestring : NULL;

    const double lat_v = lat->valuedouble;
    const double lon_v = lon->valuedouble;
    esp_err_t set_err = minihub_web_set_geo(lat_v, lon_v, src_str, city_str, region_str, country_str);
    cJSON_Delete(body);
    if (set_err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "set geo failed");
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "source", src_str);
    cJSON_AddNumberToObject(root, "lat", lat_v);
    cJSON_AddNumberToObject(root, "lon", lon_v);
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_location_delete(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    (void)minihub_web_clear_manual_geo();
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddBoolToObject(root, "ok", true);
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_weather(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    const bool force_refresh = strstr(req->uri, "refresh=1") != NULL;
    if (force_refresh || minihub_weather_is_stale()) {
        (void)minihub_weather_refresh_async();
    }

    cJSON *root = minihub_weather_to_json();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static esp_err_t handle_api_weather_refresh(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    esp_err_t r = minihub_weather_refresh_async();
    const char *result = "pending";
    if (r == ESP_ERR_NOT_FOUND) {
        result = "no_location";
    } else if (r == ESP_ERR_NOT_FINISHED) {
        result = "busy";
    } else if (r == ESP_ERR_INVALID_STATE) {
        result = "offline";
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(root, "result", result);
    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

static cJSON *point_to_json(const minihub_point_t *p)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj) {
        return NULL;
    }
    cJSON_AddStringToObject(obj, "point_id", p->point_id);
    cJSON_AddStringToObject(obj, "type", p->type);
    cJSON_AddStringToObject(obj, "value", p->value);
    cJSON_AddStringToObject(obj, "adapter", p->adapter);
    cJSON_AddBoolToObject(obj, "online", p->online);
    cJSON_AddNumberToObject(obj, "updated_ms", (double)p->updated_ms);
    if (p->props) {
        cJSON_AddItemToObject(obj, "props", cJSON_Duplicate(p->props, true));
    }
    return obj;
}

static esp_err_t handle_api_points_history(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char query[160];
    char point_id[MINIHUB_POINT_ID_MAX] = {0};
    char limit_buf[16] = {0};
    size_t limit = 48;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "point_id", point_id, sizeof(point_id)) != ESP_OK ||
        !point_id[0]) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing point_id");
    }
    if (httpd_query_key_value(query, "limit", limit_buf, sizeof(limit_buf)) == ESP_OK) {
        int lim = atoi(limit_buf);
        if (lim > 0 && lim <= 128) {
            limit = (size_t)lim;
        }
    }
    if (!minihub_point_get(point_id)) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    cJSON *obj = minihub_point_history_json(point_id, limit);
    if (!obj) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, obj);
    cJSON_Delete(obj);
    return err;
}

static esp_err_t handle_api_points(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char query[128];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char point_id[MINIHUB_POINT_ID_MAX];
        if (httpd_query_key_value(query, "point_id", point_id, sizeof(point_id)) == ESP_OK) {
            minihub_point_t snap = {0};
            err = minihub_point_get_snapshot(point_id, &snap);
            if (err != ESP_OK) {
                return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
            }
            cJSON *obj = point_to_json(&snap);
            if (snap.props) {
                cJSON_Delete(snap.props);
            }
            if (!obj) {
                return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
            }
            err = send_json(req, obj);
            cJSON_Delete(obj);
            return err;
        }
    }

    minihub_point_t *points = NULL;
    size_t count = 0;
    err = minihub_point_list(&points, &count);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "list failed");
    }

    cJSON *arr = cJSON_CreateArray();
    if (!arr) {
        minihub_point_list_free(points, count);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    for (size_t i = 0; i < count; i++) {
        cJSON *item = point_to_json(&points[i]);
        if (item) {
            cJSON_AddItemToArray(arr, item);
        }
    }
    minihub_point_list_free(points, count);

    err = send_json(req, arr);
    cJSON_Delete(arr);
    return err;
}

/* ---- device-widget registry bridge (data-driven device catalog) ---- */

/* Which language to serve catalog labels in: ?lang= wins, then Accept-Language,
 * then Chinese. Anything unrecognised is treated as "zh" — a usable catalog
 * beats a strict one, and the frontend always sends the short code. */
static const char *dw_request_lang(httpd_req_t *req)
{
    char query[160];
    char lang[8] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "lang", lang, sizeof(lang)) == ESP_OK &&
        lang[0]) {
        if (strcasecmp(lang, "en") == 0) {
            return "en";
        }
        return "zh";
    }
    return http_want_zh(req) ? "zh" : "en";
}

/* One parse per catalog entry: the widget id is needed for every response, and
 * `labels[lang]` is the display name for this one. style_json carries no flat
 * `label`, so a language the catalog does not provide falls back to zh and then
 * to the entry's default label (the parameter name when even zh is missing). */
static void dw_style_describe(const char *style_json, const char *lang,
                              char *widget, size_t widget_sz,
                              char *label, size_t label_sz)
{
    widget[0] = '\0';
    label[0] = '\0';
    if (!style_json) {
        return;
    }
    cJSON *root = cJSON_Parse(style_json);
    if (!root) {
        return;
    }
    cJSON *w = cJSON_GetObjectItemCaseSensitive(root, "widget");
    if (cJSON_IsString(w) && w->valuestring) {
        snprintf(widget, widget_sz, "%s", w->valuestring);
    }
    cJSON *labels = cJSON_GetObjectItemCaseSensitive(root, "labels");
    if (labels) {
        cJSON *l = cJSON_GetObjectItemCaseSensitive(labels, lang);
        if (!cJSON_IsString(l) || !l->valuestring[0]) {
            l = cJSON_GetObjectItemCaseSensitive(labels, "zh");
        }
        if (cJSON_IsString(l) && l->valuestring[0]) {
            snprintf(label, label_sz, "%s", l->valuestring);
        }
    }
    cJSON_Delete(root);
}

/* GET /api/device_widgets
 * Serves the loaded registry as JSON for the UI and the rules editor: every
 * parameter of the type is offered; hiding one is a property of the registered
 * POINT (props.params.<name>.visible), which the UI intersects with this catalog.
 * Each device carries its device-class `image` (avatar, /img/devices/...).
 * Parameters carry `label` (in the language asked for, from the entry's
 * style_json.labels map), `widget`, and `style` (min/max/unit/options);
 * interactive controls are CSS widgets — param `image` is always empty
 * (legacy field kept for clients). `style` is passed through verbatim, so its
 * `labels` map and the per-option `labels` reach the frontend.
 * See minihub_device_widget.h. */
static esp_err_t handle_api_device_widgets(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    const char *lang = dw_request_lang(req);

    cJSON *root = cJSON_CreateObject();
    cJSON *devs = cJSON_CreateArray();
    if (!root || !devs) {
        cJSON_Delete(root);
        cJSON_Delete(devs);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddItemToObject(root, "devices", devs);
    char ibuf[MINIHUB_DW_IMAGE_PATH_MAX];   /* resolved icon path (subdir/name) */
    size_t ndev = minihub_device_widget_device_count();
    for (size_t i = 0; i < ndev; i++) {
        const minihub_device_widget_device_t *d = minihub_device_widget_device_at(i);
        if (!d) {
            continue;
        }
        cJSON *dj = cJSON_CreateObject();
        cJSON_AddStringToObject(dj, "device", d->device);
        /* Device-class icon: resolved from the type against storage at render
         * time (never baked into the firmware), served by GET /img/ . Empty
         * when this device type has no icon (NULL parameter = device icon). */
        char dicon[MINIHUB_DW_IMAGE_PATH_MAX + 16] = "";
        if (minihub_device_widget_image_name(d->device, ibuf, sizeof(ibuf))) {
            snprintf(dicon, sizeof(dicon), "%s%s", MINIHUB_IMAGES_URI_PREFIX, ibuf);
        }
        cJSON_AddStringToObject(dj, "image", dicon);
        cJSON *params = cJSON_CreateArray();
        for (size_t j = 0; j < d->count; j++) {
            const minihub_device_widget_entry_t *e = &d->entries[j];
            cJSON *pj = cJSON_CreateObject();
            char wbuf[32];
            char lbuf[64];
            dw_style_describe(e->style_json, lang, wbuf, sizeof(wbuf), lbuf, sizeof(lbuf));
            cJSON_AddStringToObject(pj, "parameter", e->parameter);
            cJSON_AddStringToObject(pj, "label", lbuf[0] ? lbuf : e->label);
            cJSON_AddStringToObject(pj, "widget", wbuf);
            /* Controls are CSS widgets; do not resolve /img/parameters mockups. */
            cJSON_AddStringToObject(pj, "image", "");
            cJSON_AddStringToObject(pj, "style", e->style_json ? e->style_json : "{}");
            /* The concrete transport point for this (type, parameter) is decided
             * by the device REGISTRATION, not the protocol-agnostic catalog. Resolve
             * it so the rules editor can target the real device point_id
             * (e.g. ("light","power") -> "sim.js_kitchen"), which is
             * what the rules engine matches against. Absent when no device of this
             * type is registered yet. Parameter key stays on this catalog row. */
            char pid[MINIHUB_POINT_ID_MAX];
            if (minihub_point_resolve_by_type_param(d->device, e->parameter, pid, sizeof(pid)) == ESP_OK) {
                cJSON_AddStringToObject(pj, "point_id", pid);
            }
            cJSON_AddItemToArray(params, pj);
        }
        cJSON_AddItemToObject(dj, "params", params);
        cJSON_AddItemToArray(devs, dj);
    }

    /* Global parameter catalog: how a bare parameter NAME is rendered,
     * independent of any device type (auto-binding). Lets the UI style controls
     * for device types that are NOT in the local registry: when the type is
     * unknown the web falls back per-parameter to this map instead of showing
     * unlabeled raw values. Entries are keyed by parameter name; the first
     * occurrence wins (the model is global-by-name, so a parameter renders the
     * same everywhere it appears). */
    cJSON *params = cJSON_CreateObject();
    if (params) {
        for (size_t i = 0; i < ndev; i++) {
            const minihub_device_widget_device_t *d = minihub_device_widget_device_at(i);
            if (!d) {
                continue;
            }
            for (size_t j = 0; j < d->count; j++) {
                const minihub_device_widget_entry_t *e = &d->entries[j];
                if (!e->parameter || cJSON_GetObjectItem(params, e->parameter)) {
                    continue;
                }
                cJSON *pj = cJSON_CreateObject();
                if (!pj) {
                    continue;
                }
                char wbuf[32];
                char lbuf[64];
                dw_style_describe(e->style_json, lang, wbuf, sizeof(wbuf), lbuf, sizeof(lbuf));
                cJSON_AddStringToObject(pj, "parameter", e->parameter);
                cJSON_AddStringToObject(pj, "label", lbuf[0] ? lbuf : e->label);
                cJSON_AddStringToObject(pj, "widget", wbuf);
                /* Controls are CSS widgets; do not resolve /img/parameters mockups. */
                cJSON_AddStringToObject(pj, "image", "");
                cJSON_AddStringToObject(pj, "style", e->style_json ? e->style_json : "{}");
                cJSON_AddItemToObject(params, e->parameter, pj);
            }
        }
        /* Fold in parameters.csv so a type absent from devices.csv still
         * gets a label and widget. Device entries already present win. */
        cJSON *gp = minihub_device_widget_global_params_json(lang);
        if (gp) {
            const cJSON *p = gp->child;
            while (p) {
                const cJSON *next = p->next;
                if (!cJSON_GetObjectItem(params, p->string)) {
                    cJSON_AddItemToObject(params, p->string, cJSON_Duplicate(p, true));
                }
                p = next;
            }
            cJSON_Delete(gp);
        }
        cJSON_AddItemToObject(root, "parameters", params);
    }

    err = send_json(req, root);
    cJSON_Delete(root);
    return err;
}

/* POST /api/devices/control
 * Body: { "device": <type>, "parameter": <id>, "value": <json>,
 *         "point_id": <opt>, "seq": <u32 opt> }
 * `device` is the data-model TYPE (e.g. "light"). Optional `point_id` selects
 * a concrete instance when several points share that type (Devices UI sends
 * live.point_id). If present and the point exists with matching type, use it;
 * else fall back to minihub_point_resolve_by_type_param (first match). The
 * type catalog stays protocol-agnostic; transport prefix comes from registration.
 * Parameter name is passed in cmd.params so adapters update
 * props.params.<parameter> on that device point.
 *
 * Control bodies are tiny ({device, parameter, value, point_id?, seq}); the
 * read is capped so a bogus Content-Length cannot exhaust the HTTP task stack. */
#define MINIHUB_WEB_CONTROL_BODY_MAX 1024
static esp_err_t handle_api_devices_control(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    /* Drain the body instead of taking a single httpd_req_recv(): one call only
     * returns the bytes that already arrived, so a chunked/slow client used to
     * yield a truncated body and a confusing "invalid json" 400. */
    char buf[MINIHUB_WEB_CONTROL_BODY_MAX];
    size_t want = (req->content_len > 0) ? (size_t)req->content_len : 0;
    size_t total = 0;
    if (want > sizeof(buf) - 1) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    for (;;) {
        size_t room = want ? (want - total) : (sizeof(buf) - 1 - total);
        if (room == 0) {
            break;
        }
        int received = httpd_req_recv(req, buf + total, room);
        if (received < 0) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
        }
        if (received == 0) {
            break;   /* end of body (unknown length / chunked) */
        }
        total += (size_t)received;
    }
    if (total == 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[total] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *device = cJSON_GetObjectItem(root, "device");
    const cJSON *parameter = cJSON_GetObjectItem(root, "parameter");
    const cJSON *value = cJSON_GetObjectItem(root, "value");
    const cJSON *seqj = cJSON_GetObjectItem(root, "seq");
    const cJSON *point_id_j = cJSON_GetObjectItem(root, "point_id");
    if (!cJSON_IsString(device) || !cJSON_IsString(parameter) || !value ||
        !parameter->valuestring) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                    "missing device/parameter/value");
    }
    /* Copy before cJSON_Delete(root): the response still names this parameter. */
    char param_name[64];
    snprintf(param_name, sizeof(param_name), "%s", parameter->valuestring);
    /* Control authorization is derived from the registered device point and its
     * live props.params — NOT the static compiled device_widgets catalog. Plugins
     * (e.g. miot) expose valid parameters (indicator, power, …) the catalog may
     * not list, so gating on the catalog wrongly 404s legitimate controls. The
     * transport prefix comes from registration, not the type catalog.
     * minihub_point_resolve_by_type_param already guarantees the resolved point
     * carries the parameter; for an explicit point_id we require the same. */
    char path[MINIHUB_POINT_ID_MAX];
    path[0] = '\0';
    if (cJSON_IsString(point_id_j) && point_id_j->valuestring &&
        point_id_j->valuestring[0]) {
        const minihub_point_t *pt = minihub_point_get(point_id_j->valuestring);
        if (pt && pt->type[0] && strcmp(pt->type, device->valuestring) == 0 &&
            minihub_point_has_param(point_id_j->valuestring, parameter->valuestring)) {
            strncpy(path, point_id_j->valuestring, sizeof(path) - 1);
            path[sizeof(path) - 1] = '\0';
        }
    }
    if (path[0] == '\0') {
        esp_err_t rerr = minihub_point_resolve_by_type_param(device->valuestring,
                                                             parameter->valuestring,
                                                             path, sizeof(path));
        if (rerr != ESP_OK) {
            ESP_LOGW(TAG, "control 404: no registered point for type='%s' param='%s'",
                     device->valuestring, parameter->valuestring);
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "device not registered");
        }
    }
    uint32_t seq = cJSON_IsNumber(seqj) ? (uint32_t)seqj->valueint : 0;

    /* Serialise the value THROUGH cJSON instead of pasting the raw string: a
     * bare string used to be emitted without quotes at all, and any '"' or '\'
     * inside it silently produced an invalid report payload. */
    char value_json[256];
    cJSON *vitem = cJSON_IsString(value) ? cJSON_CreateString(value->valuestring)
                                         : cJSON_Duplicate(value, true);
    if (!vitem) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    char *vs = cJSON_PrintUnformatted(vitem);
    cJSON_Delete(vitem);
    if (!vs || strlen(vs) >= sizeof(value_json)) {
        free(vs);
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "value too long");
    }
    snprintf(value_json, sizeof(value_json), "%s", vs);
    free(vs);
    char payload[384];
    if (!minihub_device_widget_report_payload(seq, device->valuestring,
                                               param_name, value_json,
                                               payload, sizeof(payload))) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "payload too long");
    }

    minihub_command_t cmd = {0};
    strncpy(cmd.point_id, path, sizeof(cmd.point_id) - 1);
    strncpy(cmd.cmd, cJSON_IsBool(value) ? "toggle" : "set", sizeof(cmd.cmd) - 1);
    cJSON *params = cJSON_CreateObject();
    if (!params) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddNumberToObject(params, "seq", (double)seq);
    cJSON_AddStringToObject(params, "parameter", param_name);
    cJSON_AddItemToObject(params, "value", cJSON_Duplicate(value, true));
    cmd.params = params;
    err = minihub_command_invoke(&cmd);
    if (params) {
        cJSON_Delete(params);
    }
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req,
                                   err == ESP_ERR_NOT_FOUND ? HTTPD_404_NOT_FOUND
                                                            : HTTPD_500_INTERNAL_SERVER_ERROR,
                                   esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "path", path);
    cJSON_AddStringToObject(resp, "parameter", param_name);
    cJSON_AddStringToObject(resp, "payload", payload);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_command(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *point_id = cJSON_GetObjectItem(root, "point_id");
    const cJSON *cmd = cJSON_GetObjectItem(root, "cmd");
    if (!cJSON_IsString(point_id) || !cJSON_IsString(cmd)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing point_id/cmd");
    }

    minihub_command_t command = {0};
    strncpy(command.point_id, point_id->valuestring, sizeof(command.point_id) - 1);
    strncpy(command.cmd, cmd->valuestring, sizeof(command.cmd) - 1);
    const cJSON *params = cJSON_GetObjectItem(root, "params");
    if (cJSON_IsObject(params)) {
        command.params = cJSON_Duplicate(params, true);
    }

    err = minihub_command_invoke(&command);
    if (command.params) {
        cJSON_Delete(command.params);
    }
    cJSON_Delete(root);

    if (err != ESP_OK) {
        return httpd_resp_send_err(req,
                                   err == ESP_ERR_NOT_FOUND ? HTTPD_404_NOT_FOUND
                                                            : HTTPD_500_INTERNAL_SERVER_ERROR,
                                   esp_err_to_name(err));
    }

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

/* POST /api/devices/ota — end-device OTA (not Hub firmware /api/ota).
 * Body: { "point_id": "...", "path"|"url"|"file_path"?: "..." }
 * Routes to the point's adapter via minihub_command_invoke(cmd="ota").
 * Plugins publish availability on props.ota.available. */
static esp_err_t handle_api_devices_ota(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[512];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *point_id = cJSON_GetObjectItem(root, "point_id");
    if (!cJSON_IsString(point_id) || !point_id->valuestring || !point_id->valuestring[0]) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing point_id");
    }

    const minihub_point_t *pt = minihub_point_get(point_id->valuestring);
    if (!pt) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "point not found");
    }

    minihub_command_t command = {0};
    strncpy(command.point_id, point_id->valuestring, sizeof(command.point_id) - 1);
    strncpy(command.cmd, "ota", sizeof(command.cmd) - 1);

    cJSON *params = cJSON_CreateObject();
    if (!params) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    const char *path_keys[] = { "path", "file_path", "url", NULL };
    for (int i = 0; path_keys[i]; i++) {
        const cJSON *pj = cJSON_GetObjectItem(root, path_keys[i]);
        if (cJSON_IsString(pj) && pj->valuestring && pj->valuestring[0]) {
            cJSON_AddStringToObject(params, path_keys[i], pj->valuestring);
            break;
        }
    }
    /* Prefer plugin-published local file, then image URL, from props.ota. */
    if (!params->child && pt->props) {
        const cJSON *ota = cJSON_GetObjectItem(pt->props, "ota");
        if (cJSON_IsObject(ota)) {
            const cJSON *file = cJSON_GetObjectItem(ota, "file");
            if (cJSON_IsString(file) && file->valuestring && file->valuestring[0]) {
                cJSON_AddStringToObject(params, "path", file->valuestring);
            } else {
                const cJSON *url = cJSON_GetObjectItem(ota, "url");
                if (cJSON_IsString(url) && url->valuestring && url->valuestring[0]) {
                    cJSON_AddStringToObject(params, "url", url->valuestring);
                }
            }
            const cJSON *ver = cJSON_GetObjectItem(ota, "version");
            if (cJSON_IsString(ver) && ver->valuestring) {
                cJSON_AddStringToObject(params, "version", ver->valuestring);
            }
        }
    }
    command.params = params;

    err = minihub_command_invoke(&command);
    cJSON_Delete(params);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        httpd_err_code_t code = HTTPD_500_INTERNAL_SERVER_ERROR;
        if (err == ESP_ERR_NOT_FOUND) {
            code = HTTPD_404_NOT_FOUND;
        } else if (err == ESP_ERR_NOT_SUPPORTED) {
            code = HTTPD_400_BAD_REQUEST;
        }
        return httpd_resp_send_err(req, code, esp_err_to_name(err));
    }

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#define RULES_JSON_MAX_BYTES (128 * 1024)
#define RULES_IMPORT_URL_MAX 512

static esp_err_t rules_http_get_body(const char *url, char **out_body, size_t *out_len)
{
    if (!url || !out_body) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_body = NULL;
    if (out_len) {
        *out_len = 0;
    }

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 8000,
        .is_async = true,
        .buffer_size = 4096,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = minihub_http_open(client, 0, cfg.timeout_ms);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }

    (void)minihub_http_fetch_headers(client, cfg.timeout_ms);
    if (esp_http_client_get_status_code(client) != 200) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    size_t cap = 4096;
    size_t total = 0;
    char *buf = malloc(cap);
    if (!buf) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_ERR_NO_MEM;
    }

    while (true) {
        if (total >= RULES_JSON_MAX_BYTES) {
            free(buf);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return ESP_ERR_INVALID_SIZE;
        }
        if (total + 512 > cap) {
            size_t ncap = cap * 2;
            if (ncap > RULES_JSON_MAX_BYTES + 1) {
                ncap = RULES_JSON_MAX_BYTES + 1;
            }
            char *nb = realloc(buf, ncap);
            if (!nb) {
                free(buf);
                esp_http_client_close(client);
                esp_http_client_cleanup(client);
                return ESP_ERR_NO_MEM;
            }
            buf = nb;
            cap = ncap;
        }
        size_t space = (cap > total + 1) ? (cap - total - 1) : 0;
        if (space == 0) {
            free(buf);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return ESP_ERR_INVALID_SIZE;
        }
        int n = minihub_http_read(client, buf + total, (int)space, cfg.timeout_ms);
        if (n < 0) {
            err = ESP_FAIL;
            break;
        }
        if (n == 0) {
            err = ESP_OK;
            break;
        }
        total += (size_t)n;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK) {
        free(buf);
        return err;
    }
    if (total > RULES_JSON_MAX_BYTES) {
        free(buf);
        return ESP_ERR_INVALID_SIZE;
    }
    buf[total] = '\0';
    *out_body = buf;
    if (out_len) {
        *out_len = total;
    }
    return ESP_OK;
}

static bool rules_url_allowed(const char *url)
{
    return url && (strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0);
}

static esp_err_t handle_api_rules(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *rules = minihub_config_get_rules();
    if (!rules) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no rules");
    }
    return send_json(req, rules);
}

static esp_err_t rules_import_apply_root(httpd_req_t *req, cJSON *root)
{
    const cJSON *rules = cJSON_GetObjectItem(root, "rules");
    if (!cJSON_IsArray(rules)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing rules array");
    }
    int count = cJSON_GetArraySize(rules);

    esp_err_t err = minihub_config_save_rules(root);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
    }

    err = minihub_rules_reload(minihub_config_get_rules());
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "reload failed");
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddNumberToObject(resp, "count", count);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_rules_import(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *body = NULL;
    size_t body_len = 0;
    /* Direct POST may send full rules.json (≤32 KiB); URL-only body is small. */
    err = read_http_body(req, &body, &body_len, RULES_JSON_MAX_BYTES);
    if (err != ESP_OK || !body) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }

    cJSON *req_json = cJSON_Parse(body);
    free(body);
    if (!req_json) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    /* Mode A: body is rules document {"rules":[...]} */
    const cJSON *inline_rules = cJSON_GetObjectItem(req_json, "rules");
    if (cJSON_IsArray(inline_rules)) {
        return rules_import_apply_root(req, req_json);
    }

    /* Mode B: {"url":"http(s)://..."} — Hub fetches remote file */
    const cJSON *url_item = cJSON_GetObjectItem(req_json, "url");
    if (!cJSON_IsString(url_item) || !url_item->valuestring || !url_item->valuestring[0]) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing url or rules");
    }
    if (!rules_url_allowed(url_item->valuestring) ||
        strlen(url_item->valuestring) >= RULES_IMPORT_URL_MAX) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad url");
    }

    char url[RULES_IMPORT_URL_MAX];
    strncpy(url, url_item->valuestring, sizeof(url) - 1);
    url[sizeof(url) - 1] = '\0';
    cJSON_Delete(req_json);

    char *remote = NULL;
    size_t remote_len = 0;
    err = rules_http_get_body(url, &remote, &remote_len);
    if (err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "rules too large");
    }
    if (err != ESP_OK || !remote) {
        /* esp_http_server has no 502 enum; use 500 for upstream fetch failure */
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "fetch failed");
    }

    cJSON *root = cJSON_Parse(remote);
    free(remote);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid rules json");
    }
    return rules_import_apply_root(req, root);
}

#define RULES_AI_REQ_MAX_BYTES  (16 * 1024)
#define RULES_AI_RESP_MAX_BYTES (24 * 1024)
#define RULES_AI_URL_MAX        640

/** Browser → Hub → OpenAI-compatible chat/completions (avoids CORS; key not stored). */
static esp_err_t handle_api_rules_ai_chat(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, RULES_AI_REQ_MAX_BYTES);
    if (err != ESP_OK || !body) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }

    cJSON *req_json = cJSON_Parse(body);
    free(body);
    body = NULL;
    if (!req_json) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *base_item = cJSON_GetObjectItem(req_json, "base_url");
    const cJSON *model_item = cJSON_GetObjectItem(req_json, "model");
    const cJSON *key_item = cJSON_GetObjectItem(req_json, "api_key");
    const cJSON *messages = cJSON_GetObjectItem(req_json, "messages");
    if (!cJSON_IsString(base_item) || !base_item->valuestring || !base_item->valuestring[0] ||
        !cJSON_IsString(model_item) || !model_item->valuestring || !model_item->valuestring[0] ||
        !cJSON_IsString(key_item) || !key_item->valuestring || !key_item->valuestring[0] ||
        !cJSON_IsArray(messages) || cJSON_GetArraySize(messages) < 1) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "need base_url model api_key messages");
    }

    const char *base = base_item->valuestring;
    if ((strncmp(base, "https://", 8) != 0 && strncmp(base, "http://", 7) != 0) ||
        strstr(base, "..") != NULL || strlen(base) >= 500) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad base_url");
    }

    char url[RULES_AI_URL_MAX];
    size_t blen = strlen(base);
    while (blen > 0 && base[blen - 1] == '/') {
        blen--;
    }
    if (snprintf(url, sizeof(url), "%.*s/chat/completions", (int)blen, base) >= (int)sizeof(url)) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "base_url too long");
    }

    cJSON *upstream = cJSON_CreateObject();
    if (!upstream) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(upstream, "model", model_item->valuestring);
    cJSON_AddNumberToObject(upstream, "temperature", 0.2);
    cJSON *msgs_copy = cJSON_Duplicate(messages, true);
    if (!msgs_copy) {
        cJSON_Delete(upstream);
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddItemToObject(upstream, "messages", msgs_copy);

    char *post_body = cJSON_PrintUnformatted(upstream);
    cJSON_Delete(upstream);
    if (!post_body) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }

    char auth_hdr[768];
    if (snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", key_item->valuestring) >= (int)sizeof(auth_hdr)) {
        free(post_body);
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "api_key too long");
    }
    /* Drop parsed request (includes key) before long network wait. */
    cJSON_Delete(req_json);
    req_json = NULL;

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 60000,
        .is_async = true,
        .keep_alive_enable = true,
        .buffer_size = 4096,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        free(post_body);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "http init");
    }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Authorization", auth_hdr);
    memset(auth_hdr, 0, sizeof(auth_hdr));

    const int post_len = (int)strlen(post_body);
    err = minihub_http_open(client, post_len, cfg.timeout_ms);
    if (err != ESP_OK) {
        free(post_body);
        esp_http_client_cleanup(client);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upstream open");
    }
    int w = minihub_http_write(client, post_body, post_len, cfg.timeout_ms);
    free(post_body);
    post_body = NULL;
    if (w < 0 || w != post_len) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upstream write");
    }

    (void)minihub_http_fetch_headers(client, cfg.timeout_ms);
    const int status = esp_http_client_get_status_code(client);

    char *resp = malloc(RULES_AI_RESP_MAX_BYTES + 1);
    if (!resp) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    int total = 0;
    while (total < RULES_AI_RESP_MAX_BYTES) {
        int n = minihub_http_read(client, resp + total, RULES_AI_RESP_MAX_BYTES - total, cfg.timeout_ms);
        if (n < 0) {
            free(resp);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upstream read");
        }
        if (n == 0) {
            break;
        }
        total += n;
    }
    if (status < 200 || status >= 300) {
        esp_http_client_close(client);
    }
    esp_http_client_cleanup(client);
    resp[total] = '\0';

    if (status < 200 || status >= 300) {
        cJSON *err_wrap = cJSON_CreateObject();
        if (err_wrap) {
            cJSON_AddNumberToObject(err_wrap, "upstream_status", status);
            cJSON_AddStringToObject(err_wrap, "upstream_body", resp);
            free(resp);
            httpd_resp_set_status(req, "502 Bad Gateway");
            httpd_resp_set_type(req, "application/json");
            char *ej = cJSON_PrintUnformatted(err_wrap);
            cJSON_Delete(err_wrap);
            if (!ej) {
                return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
            }
            err = httpd_resp_send(req, ej, HTTPD_RESP_USE_STRLEN);
            free(ej);
            return err;
        }
        free(resp);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upstream error");
    }

    httpd_resp_set_type(req, "application/json");
    err = httpd_resp_send(req, resp, total);
    free(resp);
    return err;
}

static esp_err_t handle_api_scenes(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    /* Full scenes.json document (same shape as rules GET) for Web CRUD. */
    cJSON *scenes = minihub_config_get_scenes();
    if (!scenes) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no scenes");
    }
    return send_json(req, scenes);
}

static esp_err_t scenes_import_apply_root(httpd_req_t *req, cJSON *root)
{
    const cJSON *scenes = cJSON_GetObjectItem(root, "scenes");
    if (!cJSON_IsArray(scenes)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing scenes array");
    }
    int count = cJSON_GetArraySize(scenes);
    esp_err_t err = minihub_config_save_scenes(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
    }
    err = minihub_scenes_reload(minihub_config_get_scenes());
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "reload failed");
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddNumberToObject(resp, "count", count);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_scenes_import(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, RULES_JSON_MAX_BYTES);
    if (err != ESP_OK || !body) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }
    cJSON *req_json = cJSON_Parse(body);
    free(body);
    if (!req_json) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *inline_scenes = cJSON_GetObjectItem(req_json, "scenes");
    if (!cJSON_IsArray(inline_scenes)) {
        cJSON_Delete(req_json);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing scenes");
    }
    err = scenes_import_apply_root(req, req_json);
    cJSON_Delete(req_json);
    return err;
}

static esp_err_t handle_api_scene_invoke(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[128];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *id = cJSON_GetObjectItem(root, "scene_id");
    if (!cJSON_IsString(id)) {
        id = cJSON_GetObjectItem(root, "id");
    }
    if (!cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing scene_id");
    }

    err = minihub_scenes_invoke(id->valuestring);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req,
                                   err == ESP_ERR_NOT_FOUND ? HTTPD_404_NOT_FOUND
                                                            : HTTPD_500_INTERNAL_SERVER_ERROR,
                                   esp_err_to_name(err));
    }

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_events(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *events = minihub_event_bus_recent_json();
    if (!events) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no events");
    }
    err = send_json(req, events);
    cJSON_Delete(events);
    return err;
}

static esp_err_t send_conflict(httpd_req_t *req, const char *msg)
{
    httpd_resp_set_status(req, "409 Conflict");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, msg ? msg : "busy", HTTPD_RESP_USE_STRLEN);
}

static cJSON *ota_targets_json(void)
{
    uint8_t mask = minihub_ota_target_mask();
    cJSON *arr = cJSON_CreateArray();
    if (mask & 0x1u) {
        cJSON_AddItemToArray(arr, cJSON_CreateString("sdmmc"));
    }
    if (mask & 0x2u) {
        cJSON_AddItemToArray(arr, cJSON_CreateString("usb"));
    }
    return arr;
}

static esp_err_t handle_api_ota_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "state", (double)minihub_ota_get_state());
    cJSON_AddStringToObject(resp, "error", minihub_ota_get_error());
    cJSON_AddNumberToObject(resp, "progress", (double)minihub_ota_get_progress());
    cJSON_AddNumberToObject(resp, "bytes_written", (double)minihub_ota_get_bytes_written());
    cJSON_AddStringToObject(resp, "source", minihub_ota_source_str(minihub_ota_get_source()));
    cJSON_AddStringToObject(resp, "ota_target", minihub_ota_target_str());
    cJSON_AddItemToObject(resp, "ota_targets", ota_targets_json());
    cJSON_AddStringToObject(resp, "needs_format", minihub_ota_get_format_target());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_ota_start(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *url = cJSON_GetObjectItem(root, "url");
    if (!cJSON_IsString(url)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing url");
    }

    err = minihub_ota_start_url(url->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_STATE) {
        return send_conflict(req, "busy");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "started");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_ota_target(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char buf[128];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *target = cJSON_GetObjectItem(root, "target");
    if (!cJSON_IsString(target)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing target");
    }
    err = minihub_ota_set_target(target->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid target");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "target", minihub_ota_target_str());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_ota_targets(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *targets = cJSON_GetObjectItem(root, "targets");
    if (!cJSON_IsArray(targets) || cJSON_GetArraySize(targets) == 0) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing targets");
    }
    size_t n = (size_t)cJSON_GetArraySize(targets);
    if (n > 8) {
        n = 8;
    }
    const char *list[8];
    for (size_t i = 0; i < n; ++i) {
        const cJSON *item = cJSON_GetArrayItem(targets, i);
        if (!cJSON_IsString(item)) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid targets");
        }
        list[i] = item->valuestring;
    }
    err = minihub_ota_set_targets(list, n);
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid target");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddItemToObject(resp, "targets", ota_targets_json());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_ota_format(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    if (minihub_ota_is_busy()) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ota busy");
    }
    char buf[128];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *target = cJSON_GetObjectItem(root, "target");
    if (!cJSON_IsString(target)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing target");
    }
    err = minihub_ota_format_target(target->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid target");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "target", target->valuestring);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_ota_abort(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    minihub_ota_abort();
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_update_hints(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *resp = minihub_update_hints_json();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_update_notes(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *resp = minihub_update_notes_json();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_update_check(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    /* Do not run the hint probe on the httpd task: it performs blocking network
     * I/O (firmware / catalog / web / asset checks) that, against an unreachable
     * deploy server, blocks the server for the full select() timeout and stalls
     * every other request (e.g. POST /api/system/reboot). Mirror the store
     * refresh: trigger an off-task check and return pending immediately. */
    err = minihub_update_hints_refresh_async();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
    }
    cJSON_AddStringToObject(resp, "result",
                            (err == ESP_ERR_INVALID_STATE) ? "unavailable" : "pending");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_update_check_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    bool busy = false;
    minihub_update_hints_refresh_status(&busy);
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
    }
    cJSON_AddStringToObject(resp, "result", busy ? "pending" : "idle");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_update_apply(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char buf[256];
    int len = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (len <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "no body");
    }
    buf[len] = '\0';
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    const cJSON *kind = cJSON_GetObjectItem(root, "type");
    const cJSON *force = cJSON_GetObjectItem(root, "force");
    bool force_b = (force && cJSON_IsBool(force)) ? cJSON_IsTrue(force) : false;
    minihub_update_kind_t k = MINIHUB_UPDATE_FIRMWARE;
    bool known = false;
    if (cJSON_IsString(kind)) {
        if (!strcmp(kind->valuestring, "firmware")) { k = MINIHUB_UPDATE_FIRMWARE; known = true; }
        else if (!strcmp(kind->valuestring, "asset")) { k = MINIHUB_UPDATE_ASSET; known = true; }
        else if (!strcmp(kind->valuestring, "web")) { k = MINIHUB_UPDATE_WEB; known = true; }
        else if (!strcmp(kind->valuestring, "ui")) { k = MINIHUB_UPDATE_UI; known = true; }
    }
    cJSON_Delete(root);
    if (!known) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unknown type");
    }
    char base[MINIHUB_STORE_BASE_URL_MAX];
    if (!minihub_store_copy_base_url(base, sizeof(base))) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no deploy url");
    }
    int rc = minihub_update_apply_force(k, base, force_b);
    if (rc < 0) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  esp_err_to_name((esp_err_t)(-rc)));
    }
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddNumberToObject(resp, "pending", rc);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_ota_upload(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    size_t expected = 0;
    if (req->content_len > 0) {
        expected = (size_t)req->content_len;
    }
    if (expected == 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing Content-Length");
    }

    err = minihub_ota_upload_begin(expected);
    if (err == ESP_ERR_INVALID_STATE) {
        return send_conflict(req, "busy");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    char buf[4096];
    size_t remaining = expected;
    while (remaining > 0) {
        int to_read = (remaining > sizeof(buf)) ? (int)sizeof(buf) : (int)remaining;
        int n = httpd_req_recv(req, buf, to_read);
        if (n <= 0) {
            minihub_ota_upload_abort("upload recv failed");
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "recv failed");
        }
        err = minihub_ota_upload_write(buf, (size_t)n);
        if (err != ESP_OK) {
            minihub_ota_upload_abort(minihub_ota_get_error());
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, minihub_ota_get_error());
        }
        remaining -= (size_t)n;
    }

    err = minihub_ota_upload_finish();
    if (err != ESP_OK) {
        minihub_ota_upload_abort(minihub_ota_get_error());
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, minihub_ota_get_error());
    }

    /* Device will reboot shortly; still return JSON if possible. */
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#if CONFIG_MINIHUB_ZIGBEE_SDK
static esp_err_t handle_api_zigbee_permit(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    int seconds = 60;
    char buf[64];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received > 0) {
        buf[received] = '\0';
        cJSON *root = cJSON_Parse(buf);
        if (root) {
            const cJSON *sec = cJSON_GetObjectItem(root, "seconds");
            if (cJSON_IsNumber(sec)) {
                seconds = sec->valueint;
            }
            cJSON_Delete(root);
        }
    }

    esp_err_t zb_err = minihub_zigbee_permit_join(seconds);
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", zb_err == ESP_OK ? "ok" : "fail");
    if (zb_err != ESP_OK) {
        minihub_zigbee_json_add_permit_join_error(resp, zb_err);
    }
    cJSON_AddBoolToObject(resp, "ready", minihub_zigbee_running());
    cJSON_AddBoolToObject(resp, "permit_join", minihub_zigbee_permit_join_active());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_zigbee_install_code(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';
    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
    }
    const cJSON *ieee_j = cJSON_GetObjectItem(root, "ieee");
    const cJSON *ic_j = cJSON_GetObjectItem(root, "install_code");
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    if (!cJSON_IsString(ieee_j) || !cJSON_IsString(ic_j)) {
        cJSON_Delete(root);
        cJSON_AddStringToObject(resp, "result", "fail");
        cJSON_AddStringToObject(resp, "error", "need ieee + install_code strings");
        err = send_json(req, resp);
        cJSON_Delete(resp);
        return err;
    }
    uint64_t ieee = 0;
    if (minihub_zb_parse_ieee(ieee_j->valuestring, &ieee) != 0) {
        cJSON_Delete(root);
        cJSON_AddStringToObject(resp, "result", "fail");
        cJSON_AddStringToObject(resp, "error", "ieee parse failed");
        err = send_json(req, resp);
        cJSON_Delete(resp);
        return err;
    }
    esp_err_t zb_err = minihub_zigbee_add_install_code(ieee, ic_j->valuestring);
    cJSON_Delete(root);
    cJSON_AddStringToObject(resp, "result", zb_err == ESP_OK ? "ok" : "fail");
    if (zb_err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(zb_err));
    }
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}
#endif /* CONFIG_MINIHUB_ZIGBEE_SDK */

#if CONFIG_MINIHUB_BLE_MESH_SDK
static esp_err_t handle_api_ble_mesh_permit(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    int seconds = 60;
    char buf[64];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received > 0) {
        buf[received] = '\0';
        cJSON *root = cJSON_Parse(buf);
        if (root) {
            const cJSON *sec = cJSON_GetObjectItem(root, "seconds");
            if (cJSON_IsNumber(sec)) {
                seconds = sec->valueint;
            }
            cJSON_Delete(root);
        }
    }

    esp_err_t bm_err = minihub_ble_mesh_permit_provision(seconds);
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", bm_err == ESP_OK ? "ok" : "fail");
    if (bm_err != ESP_OK) {
#if CONFIG_MINIHUB_ZIGBEE_SDK
        const bool zigbee_joining = minihub_zigbee_permit_join_active();
#else
        const bool zigbee_joining = false;
#endif
        const char *why = minihub_ble_mesh_permit_text(
            minihub_ble_mesh_permit_classify(bm_err, zigbee_joining), http_want_zh(req));
        cJSON_AddStringToObject(resp, "error", why ? why : esp_err_to_name(bm_err));
    }
    cJSON_AddBoolToObject(resp, "permit_provision", minihub_ble_mesh_permit_provision_active());
    cJSON_AddBoolToObject(resp, "ready", minihub_ble_mesh_running());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}
#endif /* CONFIG_MINIHUB_BLE_MESH_SDK */

static esp_err_t handle_api_radio_provision_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
#if CONFIG_MINIHUB_ZIGBEE_SDK
    cJSON_AddBoolToObject(resp, "zigbee_available", true);
#else
    cJSON_AddBoolToObject(resp, "zigbee_available", false);
#endif
#if CONFIG_MINIHUB_BLE_MESH_SDK
    cJSON_AddBoolToObject(resp, "ble_mesh_available", true);
    cJSON_AddBoolToObject(resp, "ble_mesh_running", minihub_ble_mesh_running());
#else
    cJSON_AddBoolToObject(resp, "ble_mesh_available", false);
    cJSON_AddBoolToObject(resp, "ble_mesh_running", false);
#endif
#if CONFIG_MINIHUB_ZIGBEE_SDK
    const bool zb = minihub_zigbee_permit_join_active();
#else
    const bool zb = false;
#endif
#if CONFIG_MINIHUB_BLE_MESH_SDK
    const bool bm_permit = minihub_ble_mesh_permit_provision_active();
    const bool bm_busy = minihub_ble_mesh_provisioning_busy();
#else
    const bool bm_permit = false;
    const bool bm_busy = false;
#endif
#if CONFIG_MINIHUB_MATTER_ADAPTER
    cJSON_AddBoolToObject(resp, "matter_available", true);
    cJSON_AddBoolToObject(resp, "matter_ready", minihub_matter_ready());
#else
    cJSON_AddBoolToObject(resp, "matter_available", false);
    cJSON_AddBoolToObject(resp, "matter_ready", false);
#endif
    cJSON_AddBoolToObject(resp, "zigbee_permit_join", zb);
    cJSON_AddBoolToObject(resp, "ble_mesh_permit_provision", bm_permit);
    cJSON_AddBoolToObject(resp, "ble_mesh_provisioning", bm_busy);
    cJSON_AddBoolToObject(resp, "busy", zb || bm_busy);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t send_points_remove_response(httpd_req_t *req, cJSON *resp)
{
    const cJSON *ok = cJSON_GetObjectItem(resp, "ok");
    if (cJSON_IsFalse(ok)) {
        const cJSON *err_j = cJSON_GetObjectItem(resp, "error");
        const char *code = cJSON_IsString(err_j) ? err_j->valuestring : "fail";
        cJSON_Delete(resp);
        if (strcmp(code, "NOT_FOUND") == 0) {
            return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, code);
        }
        if (strcmp(code, "INVALID_ARG") == 0) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, code);
        }
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, code);
    }
    esp_err_t err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_points_remove_json(httpd_req_t *req, cJSON *body)
{
    cJSON *resp = NULL;
    esp_err_t err = minihub_hub_points_remove(body, &resp);
    cJSON_Delete(body);
    if (err == ESP_ERR_NO_MEM || !resp) {
        cJSON_Delete(resp);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    return send_points_remove_response(req, resp);
}

static esp_err_t handle_api_points_remove(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[384];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    return handle_points_remove_json(req, root);
}

static esp_err_t handle_api_points_rename(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 512);
    if (body_err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *id_j = cJSON_GetObjectItem(root, "point_id");
    const cJSON *name_j = cJSON_GetObjectItem(root, "name");
    if (!cJSON_IsString(id_j) || !id_j->valuestring || id_j->valuestring[0] == '\0' ||
        strlen(id_j->valuestring) >= MINIHUB_POINT_ID_MAX ||
        !cJSON_IsString(name_j) || !name_j->valuestring) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "point_id and name required");
    }

    char point_id[MINIHUB_POINT_ID_MAX];
    char name[49];
    strncpy(point_id, id_j->valuestring, sizeof(point_id) - 1);
    point_id[sizeof(point_id) - 1] = '\0';
    strncpy(name, name_j->valuestring, sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    cJSON_Delete(root);

    minihub_point_t snap = {0};
    err = minihub_point_get_snapshot(point_id, &snap);
    if (snap.props) {
        cJSON_Delete(snap.props);
    }
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    err = minihub_device_name_set(point_id, name);
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid name");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    cJSON *patch = cJSON_CreateObject();
    if (!patch) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(patch, "name", name);
    err = minihub_point_merge_props(point_id, NULL, patch);
    cJSON_Delete(patch);

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

#if CONFIG_MINIHUB_ZIGBEE_SDK || CONFIG_MINIHUB_BLE_MESH_SDK
static esp_err_t handle_legacy_adapter_devices_delete(httpd_req_t *req, const char *adapter)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[384];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }
    if (!cJSON_GetObjectItem(root, "adapter")) {
        cJSON_AddStringToObject(root, "adapter", adapter);
    }
    return handle_points_remove_json(req, root);
}
#endif

#if CONFIG_MINIHUB_ZIGBEE_SDK
static esp_err_t handle_api_zigbee_devices(httpd_req_t *req)
{
    return handle_legacy_adapter_devices_delete(req, "zigbee");
}
#endif

#if CONFIG_MINIHUB_BLE_MESH_SDK
static esp_err_t handle_api_ble_mesh_devices(httpd_req_t *req)
{
    return handle_legacy_adapter_devices_delete(req, "ble_mesh");
}
#endif

static esp_err_t handle_api_modules(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *modules = minihub_module_list_json();
    if (!modules) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no modules");
    }
    err = send_json(req, modules);
    cJSON_Delete(modules);
    return err;
}

static esp_err_t handle_api_modules_manage(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *del = cJSON_GetObjectItem(root, "delete");
    const cJSON *enabled = cJSON_GetObjectItem(root, "enabled");
    const cJSON *clear_guard = cJSON_GetObjectItem(root, "clear_load_guard");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);

    if (!cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing id");
    }

    char id_copy[64];
    strncpy(id_copy, id->valuestring, sizeof(id_copy) - 1);
    id_copy[sizeof(id_copy) - 1] = '\0';

    if (cJSON_IsTrue(del)) {
        err = minihub_module_delete(id_copy);
    } else if (cJSON_IsBool(enabled)) {
        err = minihub_module_set_enabled(id_copy, cJSON_IsTrue(enabled));
    } else if (cJSON_IsTrue(clear_guard)) {
        err = minihub_module_clear_load_guard(id_copy);
    } else {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing enabled/delete/clear_load_guard");
    }
    cJSON_Delete(root);

    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "id", id_copy);
    cJSON_AddBoolToObject(resp, "reloaded", do_reload);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_packs(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *packs = minihub_pack_list_json();
    if (!packs) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no packs");
    }
    err = send_json(req, packs);
    cJSON_Delete(packs);
    return err;
}

static esp_err_t handle_api_packs_manage(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *del = cJSON_GetObjectItem(root, "delete");
    const cJSON *enabled = cJSON_GetObjectItem(root, "enabled");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);

    if (!cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing id");
    }

    char id_copy[64];
    strncpy(id_copy, id->valuestring, sizeof(id_copy) - 1);
    id_copy[sizeof(id_copy) - 1] = '\0';

    if (cJSON_IsTrue(del)) {
        err = minihub_pack_delete(id_copy);
    } else if (cJSON_IsBool(enabled)) {
        err = minihub_pack_set_enabled(id_copy, cJSON_IsTrue(enabled));
    } else {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing enabled/delete");
    }
    cJSON_Delete(root);

    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "id", id_copy);
    cJSON_AddBoolToObject(resp, "reloaded", do_reload);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#if CONFIG_MINIHUB_STORE
static esp_err_t handle_api_store_catalog(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *catalog = minihub_store_catalog_merged();
    if (!catalog) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "catalog failed");
    }
    err = send_json(req, catalog);
    cJSON_Delete(catalog);
    return err;
}

static esp_err_t handle_api_store_refresh(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    /* Do not fetch the catalog on the httpd task. A bad store URL blocks that
     * task inside the HTTP client, so POST /api/store/config cannot be served
     * until the fetch times out. */
    err = minihub_store_refresh_catalog_async();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
    }
    cJSON_AddStringToObject(resp, "result", "pending");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_store_refresh_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    bool busy = false;
    bool finished = false;
    bool aborted = false;
    esp_err_t result = ESP_FAIL;
    minihub_store_refresh_catalog_status(&busy, &finished, &result, &aborted);

    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
    }
    if (busy) {
        cJSON_AddStringToObject(resp, "result", "pending");
    } else if (!finished) {
        cJSON_AddStringToObject(resp, "result", "idle");
    } else if (result == ESP_OK) {
        cJSON_AddStringToObject(resp, "result", "ok");
    } else if (aborted) {
        cJSON_AddStringToObject(resp, "result", "aborted");
    } else {
        cJSON_AddStringToObject(resp, "result", "error");
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(result));
    }
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#endif /* CONFIG_MINIHUB_STORE */

static esp_err_t handle_api_store_config_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char custom[MINIHUB_STORE_BASE_URL_MAX];
    char def_url[MINIHUB_STORE_BASE_URL_MAX];
    bool disable_default = false;
    err = minihub_store_get_config(custom, sizeof(custom), &disable_default, def_url, sizeof(def_url));
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    cJSON_AddStringToObject(resp, "custom_url", custom);
    cJSON_AddBoolToObject(resp, "disable_default", disable_default);
    cJSON_AddStringToObject(resp, "default_url", def_url);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_store_config_set(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[320];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *custom = cJSON_GetObjectItem(root, "custom_url");
    const cJSON *dis = cJSON_GetObjectItem(root, "disable_default");
    const char *custom_url = cJSON_IsString(custom) ? custom->valuestring : "";
    bool disable_default = false;
    if (cJSON_IsBool(dis)) {
        disable_default = cJSON_IsTrue(dis);
    } else {
        (void)minihub_store_get_config(NULL, 0, &disable_default, NULL, 0);
    }

    err = minihub_store_set_config(custom_url, disable_default);
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid config");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    char out_custom[MINIHUB_STORE_BASE_URL_MAX];
    char def_url[MINIHUB_STORE_BASE_URL_MAX];
    bool out_dis = false;
    (void)minihub_store_get_config(out_custom, sizeof(out_custom), &out_dis, def_url, sizeof(def_url));
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "custom_url", out_custom);
    cJSON_AddBoolToObject(resp, "disable_default", out_dis);
    cJSON_AddStringToObject(resp, "default_url", def_url);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#if CONFIG_MINIHUB_STORE
static esp_err_t handle_api_store_install(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *kind = cJSON_GetObjectItem(root, "type");
    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    const cJSON *upgrade = cJSON_GetObjectItem(root, "upgrade");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);
    bool do_upgrade = cJSON_IsBool(upgrade) && cJSON_IsTrue(upgrade);

    if (!cJSON_IsString(kind) || !cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing type/id");
    }

    err = do_upgrade ? minihub_store_upgrade(kind->valuestring, id->valuestring)
                     : minihub_store_install(kind->valuestring, id->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, esp_err_to_name(err));
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return httpd_resp_send_err(req, 409, esp_err_to_name(err));
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_store_upgrade(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *kind = cJSON_GetObjectItem(root, "type");
    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);

    if (!cJSON_IsString(kind) || !cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing type/id");
    }

    err = minihub_store_upgrade(kind->valuestring, id->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, esp_err_to_name(err));
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return httpd_resp_send_err(req, 409, esp_err_to_name(err));
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_store_reinstall(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *kind = cJSON_GetObjectItem(root, "type");
    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);

    if (!cJSON_IsString(kind) || !cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing type/id");
    }

    err = minihub_store_reinstall(kind->valuestring, id->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, esp_err_to_name(err));
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_store_uninstall(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[256];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *kind = cJSON_GetObjectItem(root, "type");
    const cJSON *id = cJSON_GetObjectItem(root, "id");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);

    if (!cJSON_IsString(kind) || !cJSON_IsString(id)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing type/id");
    }

    err = minihub_store_uninstall(kind->valuestring, id->valuestring);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}
#endif /* CONFIG_MINIHUB_STORE */

#if CONFIG_MINIHUB_MATTER_ADAPTER
/* pairing_code / QR + optional wifi_ssid/password for ble_wifi commission. */
#define MATTER_API_BODY_MAX 1460

static esp_err_t handle_api_matter_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *status = minihub_matter_status_json();
    if (!status) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no status");
    }
    err = send_json(req, status);
    cJSON_Delete(status);
    return err;
}

static esp_err_t handle_api_matter_fabric_reset(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *buf = NULL;
    size_t buflen = 0;
    esp_err_t body_err = read_http_body(req, &buf, &buflen, 128);
    if (body_err != ESP_OK || !buf) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "confirm required");
    }
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root || !cJSON_IsTrue(cJSON_GetObjectItem(root, "confirm"))) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "confirm required");
    }
    cJSON_Delete(root);

    err = minihub_matter_fabric_reset();
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "result", "error");
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
        if (minihub_matter_last_error()) {
            cJSON_AddStringToObject(resp, "message", minihub_matter_last_error());
        }
        esp_err_t send_err = send_json(req, resp);
        cJSON_Delete(resp);
        return send_err;
    }
    cJSON_AddStringToObject(resp, "result", "ok");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_matter_commissioning_window(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    const bool closing = (req->method == HTTP_DELETE);
    err = closing ? minihub_matter_close_commissioning_window() : minihub_matter_open_commissioning_window();
    cJSON *resp = cJSON_CreateObject();
    if (!resp) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    /* NOT_FINISHED = ChipStack busy; Hub queued open for the next status poll. */
    if (err != ESP_OK && err != ESP_ERR_NOT_FINISHED) {
        cJSON_AddStringToObject(resp, "result", "error");
        cJSON_AddStringToObject(resp, "error", esp_err_to_name(err));
        if (minihub_matter_last_error()) {
            cJSON_AddStringToObject(resp, "message", minihub_matter_last_error());
        }
        esp_err_t send_err = send_json(req, resp);
        cJSON_Delete(resp);
        return send_err;
    }
    cJSON_AddStringToObject(resp, "result", err == ESP_ERR_NOT_FINISHED ? "pending" : "ok");
    /* Attach live onboarding payload so the Web UI can show QR without a second round-trip. */
    if (!closing) {
        cJSON *st = minihub_matter_status_json();
        if (st) {
            const cJSON *qr = cJSON_GetObjectItem(st, "qr_code");
            const cJSON *manual = cJSON_GetObjectItem(st, "manual_pairing_code");
            if (cJSON_IsString(qr) && qr->valuestring) {
                cJSON_AddStringToObject(resp, "qr_code", qr->valuestring);
            }
            if (cJSON_IsString(manual) && manual->valuestring) {
                cJSON_AddStringToObject(resp, "manual_pairing_code", manual->valuestring);
            }
            cJSON_Delete(st);
        }
    }
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_matter_commission(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[MATTER_API_BODY_MAX];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *node = cJSON_GetObjectItem(root, "node_id");
    const cJSON *code = cJSON_GetObjectItem(root, "pairing_code");
    const cJSON *pin = cJSON_GetObjectItem(root, "setup_pin");
    const cJSON *disc = cJSON_GetObjectItem(root, "discovery");
    const cJSON *ssid = cJSON_GetObjectItem(root, "wifi_ssid");
    const cJSON *wpass = cJSON_GetObjectItem(root, "wifi_password");

    uint64_t node_id = 2;
    if (cJSON_IsString(node)) {
        node_id = strtoull(node->valuestring, NULL, 0);
    } else if (cJSON_IsNumber(node)) {
        node_id = (uint64_t)node->valuedouble;
    }

    minihub_matter_discovery_t discovery = MINIHUB_MATTER_DISCOVERY_NETWORK;
    if (cJSON_IsString(disc) && disc->valuestring) {
        if (strcmp(disc->valuestring, "ble_wifi") == 0 ||
            strcmp(disc->valuestring, "ble-wifi") == 0 ||
            strcmp(disc->valuestring, "first_time") == 0) {
            discovery = MINIHUB_MATTER_DISCOVERY_BLE_WIFI;
        } else if (strcmp(disc->valuestring, "ble_thread") == 0 ||
                   strcmp(disc->valuestring, "ble-thread") == 0) {
            discovery = MINIHUB_MATTER_DISCOVERY_BLE_THREAD;
        } else if (strcmp(disc->valuestring, "ble_ethernet") == 0 ||
                   strcmp(disc->valuestring, "ble-ethernet") == 0 ||
                   strcmp(disc->valuestring, "ethernet") == 0) {
            discovery = MINIHUB_MATTER_DISCOVERY_BLE_ETHERNET;
        }
    }

    const char *ssid_s = cJSON_IsString(ssid) ? ssid->valuestring : NULL;
    const char *pass_s = cJSON_IsString(wpass) ? wpass->valuestring : NULL;

    /* Cancel an in-flight commission. The backend already implements
     * minihub_matter_commission_cancel(); expose it so the web UI can show a
     * "取消配网" button that matches BLE Mesh's "停止配网" / Zigbee's "停止入网". */
    const cJSON *cancel = cJSON_GetObjectItem(root, "cancel");
    if (cJSON_IsBool(cancel) && cJSON_IsTrue(cancel)) {
        /* all:true is the section header (every waiting node). A node_id
         * without all is the card button and must not end the whole session. */
        const cJSON *all = cJSON_GetObjectItem(root, "all");
        esp_err_t cerr = (cJSON_IsBool(all) && cJSON_IsTrue(all))
                             ? minihub_matter_commission_cancel_all()
                             : minihub_matter_commission_cancel(node_id);
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddStringToObject(resp, "status", cerr == ESP_OK ? "cancelled" : esp_err_to_name(cerr));
        if (cerr != ESP_OK && minihub_matter_last_error()) {
            cJSON_AddStringToObject(resp, "message", minihub_matter_last_error());
        }
        cJSON_Delete(root);
        err = send_json(req, resp);
        cJSON_Delete(resp);
        return err;
    }

    if (cJSON_IsString(code)) {
        err = minihub_matter_commission_code_ex(node_id, code->valuestring, discovery, ssid_s, pass_s);
    } else if (cJSON_IsNumber(pin)) {
        if (discovery == MINIHUB_MATTER_DISCOVERY_BLE_WIFI ||
            discovery == MINIHUB_MATTER_DISCOVERY_BLE_THREAD ||
            discovery == MINIHUB_MATTER_DISCOVERY_BLE_ETHERNET) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                       "BLE discovery requires pairing_code (not setup_pin)");
        }
        err = minihub_matter_commission_pin(node_id, (uint32_t)pin->valueint);
    } else {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "need pairing_code or setup_pin");
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "status", err == ESP_OK ? "started" : esp_err_to_name(err));
    if (err != ESP_OK && minihub_matter_last_error()) {
        cJSON_AddStringToObject(resp, "message", minihub_matter_last_error());
    }
    cJSON_Delete(root);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t parse_matter_endpoints(const cJSON *root, uint16_t *out, size_t max_out, size_t *out_count)
{
    if (!out || !out_count || max_out == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_count = 0;

    const cJSON *eps = cJSON_GetObjectItem(root, "endpoints");
    if (cJSON_IsArray(eps)) {
        cJSON *item = NULL;
        cJSON_ArrayForEach(item, eps) {
            if (*out_count >= max_out) {
                break;
            }
            if (cJSON_IsNumber(item)) {
                out[(*out_count)++] = (uint16_t)item->valueint;
            }
        }
        if (*out_count > 0) {
            return ESP_OK;
        }
    }

    if (cJSON_IsString(eps) && eps->valuestring[0]) {
        char buf[64];
        strncpy(buf, eps->valuestring, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        char *save = NULL;
        for (char *tok = strtok_r(buf, ",", &save); tok != NULL; tok = strtok_r(NULL, ",", &save)) {
            if (*out_count >= max_out) {
                break;
            }
            while (*tok == ' ') {
                tok++;
            }
            if (!tok[0]) {
                continue;
            }
            unsigned long v = strtoul(tok, NULL, 10);
            if (v > 0 && v < 65536) {
                out[(*out_count)++] = (uint16_t)v;
            }
        }
        if (*out_count > 0) {
            return ESP_OK;
        }
    }

    out[0] = 1;
    *out_count = 1;
    return ESP_OK;
}

static esp_err_t handle_api_matter_devices(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char buf[MATTER_API_BODY_MAX];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received <= 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty body");
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    const cJSON *del = cJSON_GetObjectItem(root, "delete");
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    bool do_reload = !cJSON_IsBool(reload) || cJSON_IsTrue(reload);

    if (cJSON_IsTrue(del)) {
        const cJSON *point_id = cJSON_GetObjectItem(root, "point_id");
        if (!cJSON_IsString(point_id)) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing point_id");
        }
        if (!cJSON_GetObjectItem(root, "adapter")) {
            cJSON_AddStringToObject(root, "adapter", "matter");
        }
        return handle_points_remove_json(req, root);
    }

    const cJSON *code = cJSON_GetObjectItem(root, "pairing_code");
    const cJSON *node = cJSON_GetObjectItem(root, "node_id");
    const cJSON *merge = cJSON_GetObjectItem(root, "merge");
    const cJSON *disc = cJSON_GetObjectItem(root, "discovery");
    const cJSON *ssid = cJSON_GetObjectItem(root, "wifi_ssid");
    const cJSON *wpass = cJSON_GetObjectItem(root, "wifi_password");
    const cJSON *name_j = cJSON_GetObjectItem(root, "name");
    char name_buf[49] = {0};
    if (cJSON_IsString(name_j) && name_j->valuestring && name_j->valuestring[0]) {
        strncpy(name_buf, name_j->valuestring, sizeof(name_buf) - 1);
    }
    bool merge_existing = !cJSON_IsBool(merge) || cJSON_IsTrue(merge);

    uint64_t node_id = 0;
    if (cJSON_IsString(node)) {
        node_id = strtoull(node->valuestring, NULL, 0);
    } else if (cJSON_IsNumber(node)) {
        node_id = (uint64_t)node->valuedouble;
    }
    if (node_id < 2) {
        err = minihub_matter_next_node_id(&node_id);
        if (err != ESP_OK) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
        }
    }

    uint16_t endpoints[16];
    size_t ep_count = 0;
    err = parse_matter_endpoints(root, endpoints, sizeof(endpoints) / sizeof(endpoints[0]), &ep_count);
    if (err != ESP_OK) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid endpoints");
    }

    minihub_matter_discovery_t discovery = MINIHUB_MATTER_DISCOVERY_NETWORK;
    if (cJSON_IsString(disc) && disc->valuestring) {
        if (strcmp(disc->valuestring, "ble_wifi") == 0 ||
            strcmp(disc->valuestring, "ble-wifi") == 0 ||
            strcmp(disc->valuestring, "first_time") == 0) {
            discovery = MINIHUB_MATTER_DISCOVERY_BLE_WIFI;
        } else if (strcmp(disc->valuestring, "ble_thread") == 0 ||
                   strcmp(disc->valuestring, "ble-thread") == 0) {
            discovery = MINIHUB_MATTER_DISCOVERY_BLE_THREAD;
        } else if (strcmp(disc->valuestring, "ble_ethernet") == 0 ||
                   strcmp(disc->valuestring, "ble-ethernet") == 0 ||
                   strcmp(disc->valuestring, "ethernet") == 0) {
            discovery = MINIHUB_MATTER_DISCOVERY_BLE_ETHERNET;
        }
    }
    const char *ssid_s = cJSON_IsString(ssid) ? ssid->valuestring : NULL;
    const char *pass_s = cJSON_IsString(wpass) ? wpass->valuestring : NULL;
    const cJSON *tr = cJSON_GetObjectItem(root, "transport");
    const char *transport = cJSON_IsString(tr) ? tr->valuestring : NULL;
    if (!transport) {
        if (discovery == MINIHUB_MATTER_DISCOVERY_BLE_WIFI) {
            transport = "wifi";
        } else if (discovery == MINIHUB_MATTER_DISCOVERY_BLE_THREAD) {
            transport = "thread";
        } else if (discovery == MINIHUB_MATTER_DISCOVERY_BLE_ETHERNET) {
            transport = "ethernet";
        }
    }

    const bool want_commission = cJSON_IsString(code) && code->valuestring[0];
    if (want_commission) {
        /* Refuse before writing anything: commission_code_ex only reports
         * ESP_ERR_INVALID_STATE afterwards, so upserting first would leave a
         * permanent commission_phase:"failed" row — a card for a device that was
         * never attempted (typical when the Thread BR is off and the commissioner
         * cannot init). */
        /* Refuse before writing anything: commission_code_ex only reports failure
         * afterwards, so upserting first would leave a permanent
         * commission_phase:"failed" row — a card for a device that was never
         * attempted. The preflight mirrors the kickoff's own conditions (readiness
         * alone is not enough: the commissioner stays up while the Thread BR is off). */
        esp_err_t preflight = minihub_matter_commission_preflight(discovery, ssid_s);
        if (preflight != ESP_OK) {
            const char *why = minihub_matter_last_error();
            cJSON_Delete(root);
            cJSON *busy = cJSON_CreateObject();
            if (!busy) {
                return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
            }
            cJSON_AddStringToObject(busy, "result", "error");
            cJSON_AddNumberToObject(busy, "node_id", (double)node_id);
            cJSON_AddStringToObject(busy, "commission", esp_err_to_name(preflight));
            cJSON_AddStringToObject(busy, "message", why ? why : esp_err_to_name(preflight));
            cJSON_AddBoolToObject(busy, "matter_ready", minihub_matter_ready());
            err = send_json(req, busy);
            cJSON_Delete(busy);
            return err;
        }
        /* Eager card: upsert as waiting, start commission, return immediately.
         * Never block httpd on commission_wait — that stalls /api/points. */
        size_t synced = 0;
        esp_err_t commission_err = minihub_matter_devices_upsert(node_id, endpoints, ep_count, merge_existing,
                                                                 &synced, transport);
        if (commission_err == ESP_OK && name_buf[0]) {
            /* Apply the user-supplied name to every endpoint's point_id. The
             * name overlay wins over the adapter's default at display time, so
             * the custom name shows immediately and survives commissioning. */
            for (size_t ei = 0; ei < ep_count; ei++) {
                char pid[64];
                minihub_matter_point_id(node_id, endpoints[ei], transport, pid, sizeof(pid));
                (void)minihub_device_name_set(pid, name_buf);
            }
        }
        if (commission_err == ESP_OK) {
            commission_err = minihub_matter_devices_set_commission_phase(node_id, "waiting", NULL);
        }
        if (commission_err == ESP_OK && do_reload) {
            /* Republish in place. A full hub reload unregisters every adapter's
             * points and they only come back when start_all() finishes ~1.7 s
             * later, which reads as the card vanishing mid-commissioning. */
            (void)minihub_hub_resync_adapter_async("matter");
        }
        if (commission_err == ESP_OK) {
            commission_err = minihub_matter_commission_code_ex(node_id, code->valuestring, discovery,
                                                               ssid_s, pass_s);
        }
        if (commission_err == ESP_OK) {
            commission_err = minihub_matter_set_pending_device(node_id, endpoints, ep_count, merge_existing,
                                                              do_reload, transport);
        }
        if (commission_err != ESP_OK) {
            (void)minihub_matter_devices_set_commission_phase(node_id, "failed",
                                                              minihub_matter_last_error()
                                                                  ? minihub_matter_last_error()
                                                                  : esp_err_to_name(commission_err));
            if (do_reload) {
                (void)minihub_hub_resync_adapter_async("matter");
            }
        }
        cJSON_Delete(root);
        cJSON *resp = cJSON_CreateObject();
        if (!resp) {
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        }
        if (commission_err != ESP_OK) {
            cJSON_AddStringToObject(resp, "result", "error");
            cJSON_AddNumberToObject(resp, "node_id", (double)node_id);
            cJSON_AddNumberToObject(resp, "synced", (double)synced);
            cJSON_AddStringToObject(resp, "commission", esp_err_to_name(commission_err));
            if (minihub_matter_last_error()) {
                cJSON_AddStringToObject(resp, "message", minihub_matter_last_error());
            } else {
                cJSON_AddStringToObject(resp, "message", esp_err_to_name(commission_err));
            }
        } else {
            cJSON_AddStringToObject(resp, "result", "ok");
            cJSON_AddNumberToObject(resp, "node_id", (double)node_id);
            cJSON_AddStringToObject(resp, "commission", "started");
            cJSON_AddBoolToObject(resp, "reloaded", do_reload);
            cJSON_AddNumberToObject(resp, "synced", (double)synced);
        }
        err = send_json(req, resp);
        cJSON_Delete(resp);
        return err;
    }

    /* No pairing_code: upsert only (no commission). */
    size_t synced = 0;
    err = minihub_matter_devices_upsert(node_id, endpoints, ep_count, merge_existing, &synced, transport);
    if (err == ESP_OK && name_buf[0]) {
        for (size_t ei = 0; ei < ep_count; ei++) {
            char pid[64];
            minihub_matter_point_id(node_id, endpoints[ei], transport, pid, sizeof(pid));
            (void)minihub_device_name_set(pid, name_buf);
        }
    }
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
    }

    if (do_reload) {
        (void)minihub_hub_resync_adapter_async("matter");
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddNumberToObject(resp, "node_id", (double)node_id);
    cJSON_AddNumberToObject(resp, "synced", (double)synced);
    cJSON_AddBoolToObject(resp, "reloaded", do_reload);
    cJSON_AddStringToObject(resp, "commission", "skipped");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#endif /* CONFIG_MINIHUB_MATTER_ADAPTER */

#if CONFIG_MINIHUB_THREAD_ADAPTER

static esp_err_t handle_api_thread_status(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    cJSON *status = minihub_thread_status_json();
    if (!status) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no status");
    }
    err = send_json(req, status);
    cJSON_Delete(status);
    return err;
}

static esp_err_t handle_api_thread_start(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    err = minihub_thread_start();
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "status", err == ESP_OK ? "ok" : esp_err_to_name(err));
    if (err != ESP_OK && minihub_thread_last_error() && minihub_thread_last_error()[0]) {
        cJSON_AddStringToObject(resp, "message", minihub_thread_last_error());
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_thread_stop(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    err = minihub_thread_stop();
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "status", err == ESP_OK ? "ok" : esp_err_to_name(err));
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_thread_dataset_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t *tlvs = NULL;
    size_t len = 0;
    err = minihub_thread_dataset_get(&tlvs, &len);
    cJSON *resp = cJSON_CreateObject();
    if (err != ESP_OK) {
        cJSON_AddStringToObject(resp, "status", esp_err_to_name(err));
        if (minihub_thread_last_error() && minihub_thread_last_error()[0]) {
            cJSON_AddStringToObject(resp, "message", minihub_thread_last_error());
        }
    } else {
        char *hex = calloc(1, len * 2 + 1);
        if (!hex) {
            free(tlvs);
            cJSON_Delete(resp);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        }
        static const char *h = "0123456789abcdef";
        for (size_t i = 0; i < len; i++) {
            hex[i * 2] = h[(tlvs[i] >> 4) & 0xf];
            hex[i * 2 + 1] = h[tlvs[i] & 0xf];
        }
        cJSON_AddStringToObject(resp, "dataset", hex);
        cJSON_AddNumberToObject(resp, "length", (double)len);
        free(hex);
        free(tlvs);
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

static esp_err_t handle_api_thread_dataset_post(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char buf[1024];
    int received = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (received < 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "recv failed");
    }
    buf[received >= 0 ? received : 0] = '\0';

    uint8_t raw[256];
    size_t raw_len = 0;
    if (received > 0) {
        cJSON *root = cJSON_Parse(buf);
        if (!root) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
        }
        const cJSON *ds = cJSON_GetObjectItem(root, "dataset");
        if (cJSON_IsString(ds) && ds->valuestring && ds->valuestring[0]) {
            size_t n = strlen(ds->valuestring);
            if (n % 2 != 0 || n / 2 > sizeof(raw)) {
                cJSON_Delete(root);
                return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad dataset hex");
            }
            for (size_t i = 0; i < n / 2; i++) {
                unsigned int v = 0;
                if (sscanf(ds->valuestring + i * 2, "%2x", &v) != 1) {
                    cJSON_Delete(root);
                    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad dataset hex");
                }
                raw[i] = (uint8_t)v;
            }
            raw_len = n / 2;
        }
        cJSON_Delete(root);
    }

    err = minihub_thread_dataset_set(raw_len ? raw : NULL, raw_len);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "status", err == ESP_OK ? "ok" : esp_err_to_name(err));
    if (err != ESP_OK && minihub_thread_last_error() && minihub_thread_last_error()[0]) {
        cJSON_AddStringToObject(resp, "message", minihub_thread_last_error());
    }
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}
#endif /* CONFIG_MINIHUB_THREAD_ADAPTER */

static esp_err_t handle_reload(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    err = minihub_hub_reload();
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    esp_err_t send_err = send_json(req, resp);
    cJSON_Delete(resp);
    return send_err;
}

#define ADAPTERS_JSON_MAX_BYTES (512 * 1024)

static esp_err_t read_http_body(httpd_req_t *req, char **out_buf, size_t *out_len, size_t max_bytes)
{
    const size_t total = req->content_len;
    if (total == 0 || total > max_bytes) {
        ESP_LOGW(TAG, "request body size %u exceeds max %u", (unsigned)total, (unsigned)max_bytes);
        return ESP_ERR_INVALID_SIZE;
    }

    char *buf = malloc(total + 1);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }

    size_t received = 0;
    while (received < total) {
        const int chunk = httpd_req_recv(req, buf + received, total - received);
        if (chunk <= 0) {
            free(buf);
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    buf[received] = '\0';
    *out_buf = buf;
    *out_len = received;
    return ESP_OK;
}

static esp_err_t handle_api_config_adapters_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    /* minihub_config_reload() (run under this same lock during hub_reload)
     * frees and replaces s_adapters_cfg. Snapshot a private copy under the lock
     * so a concurrent reload cannot free the tree while we serialize it. */
    cJSON *cfg = NULL;
    if (minihub_adapter_lifecycle_lock(1000) == ESP_OK) {
        cJSON *live = minihub_config_get_adapters();
        if (live) {
            cfg = cJSON_Duplicate(live, 1);
        }
        minihub_adapter_lifecycle_unlock();
    }
    if (!cfg) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no config");
    }
    esp_err_t r = send_json(req, cfg);
    cJSON_Delete(cfg);
    return r;
}

static esp_err_t handle_api_config_adapters_put(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, ADAPTERS_JSON_MAX_BYTES);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }

    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid json");
    }

    bool do_reload = true;
    const cJSON *reload = cJSON_GetObjectItem(root, "reload");
    if (cJSON_IsBool(reload)) {
        do_reload = cJSON_IsTrue(reload);
        cJSON_DeleteItemFromObject(root, "reload");
    }

    const cJSON *adapters = cJSON_GetObjectItem(root, "adapters");
    if (!cJSON_IsObject(adapters)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing adapters object");
    }

    err = minihub_config_save_adapters(root);
    if (err != ESP_OK) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
    }
    cJSON_Delete(root);

    if (do_reload) {
        err = minihub_hub_reload_async();
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", err == ESP_OK ? "ok" : "fail");
    cJSON_AddBoolToObject(resp, "reloaded", do_reload);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

#if CONFIG_MINIHUB_DEV_FS_UPLOAD
/* minihub_sc.otf (full GB2312 level-1 + UI) is ~1.5–2 MiB; JSON UI files stay under 256 KiB. */
#define DEV_FS_UPLOAD_MAX_BYTES (2 * 1024 * 1024)

static esp_err_t handle_api_dev_fs_put(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    static const char prefix[] = "/api/dev/fs/";
    const char *uri = req->uri;
    if (strncmp(uri, prefix, sizeof(prefix) - 1) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }
    const char *rel = uri + sizeof(prefix) - 1;
    if (strncmp(rel, "ui/", 3) != 0) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "only ui/ paths allowed");
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, DEV_FS_UPLOAD_MAX_BYTES);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }

    err = minihub_fs_write_file(rel, body, body_len);
    free(body);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "path", rel);
    cJSON_AddNumberToObject(resp, "bytes", (double)body_len);
    cJSON_AddStringToObject(resp, "hint", "reboot device to reload LCD UI");
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}
#endif

#if CONFIG_MINIHUB_WEB_UI
/* Host console HTML/CSS/JS under /data/web/ — curl without reflashing storage. */
#define DEV_WEB_UPLOAD_MAX_BYTES (512 * 1024)

static esp_err_t mkdir_web_parents(const char *full_path)
{
    char dir[MINIHUB_PATH_MAX];
    size_t n = strnlen(full_path, sizeof(dir) - 1);
    if (n == 0 || n >= sizeof(dir)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(dir, full_path, n);
    dir[n] = '\0';
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) {
        return ESP_OK;
    }
    *slash = '\0';
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
            struct stat st;
            if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
                *p = '/';
                return ESP_FAIL;
            }
        }
        *p = '/';
    }
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        struct stat st;
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static esp_err_t handle_api_dev_web_put(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    static const char prefix[] = "/api/dev/web/";
    if (strncmp(req->uri, prefix, sizeof(prefix) - 1) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }
    const char *rel = req->uri + sizeof(prefix) - 1;
    if (!web_path_safe(rel)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }

    char path[MINIHUB_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", MINIHUB_WEB_DIR, rel) >= (int)sizeof(path)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "path too long");
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, DEV_WEB_UPLOAD_MAX_BYTES);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }

    err = mkdir_web_parents(path);
    if (err != ESP_OK) {
        free(body);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "mkdir failed");
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(body);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "open failed");
    }
    if (body_len > 0 && fwrite(body, 1, body_len, f) != body_len) {
        fclose(f);
        free(body);
        unlink(path);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
    }
    fclose(f);
    free(body);

    /* Drop a stale sibling <path>.gz so gzip clients never serve an out-of-date
     * compressed copy of the file we just wrote. Skip when the upload itself is
     * a .gz (dev_sync PUTs the plain file first, then the matching .gz). */
    const size_t rel_len = strlen(rel);
    if (rel_len < 3 || strcmp(rel + rel_len - 3, ".gz") != 0) {
        char path_gz[sizeof(path) + 4];
        if (snprintf(path_gz, sizeof(path_gz), "%s.gz", path) < (int)sizeof(path_gz)) {
            if (unlink(path_gz) == 0) {
                ESP_LOGI(TAG, "dev web put removed stale %s", path_gz);
            }
        }
    }

    ESP_LOGI(TAG, "dev web put %s (%u bytes)", path, (unsigned)body_len);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "path", path);
    cJSON_AddNumberToObject(resp, "bytes", (double)body_len);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

/* DELETE /api/dev/web/<rel> — remove one console file from /data/web/. Lets the
 * deploy path be tested for real (the Hub re-pulls it from GET /api/web) instead
 * of reflashing storage. An empty directory is removed too. */
static esp_err_t handle_api_dev_web_delete(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    static const char prefix[] = "/api/dev/web/";
    if (strncmp(req->uri, prefix, sizeof(prefix) - 1) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }
    const char *rel = req->uri + sizeof(prefix) - 1;
    if (!web_path_safe(rel)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad path");
    }

    char path[MINIHUB_PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", MINIHUB_WEB_DIR, rel) >= (int)sizeof(path)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "path too long");
    }

    if (unlink(path) != 0) {
        /* unlink() refuses directories; drop it only when it is empty. */
        if (errno != EISDIR || rmdir(path) != 0) {
            return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
        }
    }
    ESP_LOGI(TAG, "dev web delete %s", path);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "path", path);
    cJSON_AddBoolToObject(resp, "removed", true);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

/* PUT/DELETE /api/dev/assets/<rel> — device icons (images/devices/) and
 * per-parameter styles (styles/). Only those prefixes are reachable, so this
 * can never write outside the asset tree (the generic /api/dev/fs/ route stays
 * ui/-only). The Web console reads them via GET /img/... and its style loader, so
 * no reload is needed after a write. */
#define DEV_ASSET_UPLOAD_MAX_BYTES (256 * 1024)

static bool dev_asset_rel_ok(const char *rel)
{
    if (!web_path_safe(rel)) {
        return false;
    }
    return strncmp(rel, "images/devices/", 15) == 0 ||
           strncmp(rel, "styles/", 7) == 0;
}

static esp_err_t dev_asset_local_path(const char *uri, char *out, size_t n)
{
    static const char prefix[] = "/api/dev/assets/";
    if (strncmp(uri, prefix, sizeof(prefix) - 1) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *rel = uri + sizeof(prefix) - 1;
    if (!dev_asset_rel_ok(rel)) {
        return ESP_ERR_INVALID_ARG;
    }
    int wrote = snprintf(out, n, "/data/%s", rel);
    if (wrote < 0 || (size_t)wrote >= n) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

static esp_err_t handle_api_dev_assets_put(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char path[MINIHUB_PATH_MAX];
    if (dev_asset_local_path(req->uri, path, sizeof(path)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                                   "only images/devices and styles are writable");
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, DEV_ASSET_UPLOAD_MAX_BYTES);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }
    err = mkdir_web_parents(path);
    if (err != ESP_OK) {
        free(body);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "mkdir failed");
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(body);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "open failed");
    }
    if (body_len > 0 && fwrite(body, 1, body_len, f) != body_len) {
        fclose(f);
        free(body);
        unlink(path);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
    }
    fclose(f);
    free(body);
    ESP_LOGI(TAG, "dev asset put %s (%u bytes)", path, (unsigned)body_len);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "path", path);
    cJSON_AddNumberToObject(resp, "bytes", (double)body_len);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

static esp_err_t handle_api_dev_assets_delete(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char path[MINIHUB_PATH_MAX];
    if (dev_asset_local_path(req->uri, path, sizeof(path)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                                   "only images/devices and styles are deletable");
    }
    if (unlink(path) != 0) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    ESP_LOGI(TAG, "dev asset delete %s", path);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "path", path);
    cJSON_AddBoolToObject(resp, "removed", true);
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

/* GET /api/dev/assets/list — the asset files currently stored on the device.
 * The dev panel needs this to show (and delete) icons one by one or in bulk;
 * there is no directory listing anywhere else. */
static esp_err_t handle_api_dev_assets_list(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }

    static const char *const roots[] = {"images/devices", "styles"};
    cJSON *items = cJSON_CreateArray();
    if (!items) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    for (size_t r = 0; r < sizeof(roots) / sizeof(roots[0]); r++) {
        char dir[MINIHUB_PATH_MAX];
        if (snprintf(dir, sizeof(dir), "/data/%s", roots[r]) >= (int)sizeof(dir)) {
            continue;
        }
        DIR *d = opendir(dir);
        if (!d) {
            continue;
        }
        struct dirent *e = NULL;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') {
                continue;
            }
            char full[MINIHUB_PATH_MAX];
            struct stat st;
            if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full)) {
                continue;
            }
            if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
                continue;
            }
            cJSON *it = cJSON_CreateObject();
            if (!it) {
                continue;
            }
            /* root + "/" + d_name (up to NAME_MAX). */
            char rel[320];
            snprintf(rel, sizeof(rel), "%s/%s", roots[r], e->d_name);
            cJSON_AddStringToObject(it, "path", rel);
            cJSON_AddNumberToObject(it, "size", (double)st.st_size);
            cJSON_AddItemToArray(items, it);
        }
        closedir(d);
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddItemToObject(resp, "items", items);
    cJSON_AddNumberToObject(resp, "count", (double)cJSON_GetArraySize(items));
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

/* GET/PUT/DELETE /api/dev/catalog/{devices.csv|parameters.csv}
 * The two source tables are the source of truth: GET returns one, PUT merges
 * an uploaded source CSV into it (by primary key), DELETE removes it. The
 * runtime joins them into the flat registry on load/reload. Same auth gate. */
#define DEV_CATALOG_UPLOAD_MAX_BYTES (128 * 1024)

static bool catalog_name_from_uri(const char *uri, bool *parameters, char *name_out, size_t name_len)
{
    static const char prefix[] = "/api/dev/catalog/";
    if (!uri || strncmp(uri, prefix, sizeof(prefix) - 1) != 0) {
        return false;
    }
    const char *rel = uri + sizeof(prefix) - 1;
    if (strcmp(rel, "devices.csv") != 0 && strcmp(rel, "parameters.csv") != 0) {
        return false;
    }
    *parameters = (strcmp(rel, "parameters.csv") == 0);
    if (strlen(rel) + 1 > name_len) {
        return false;
    }
    memcpy(name_out, rel, strlen(rel) + 1);
    return true;
}

static esp_err_t handle_api_dev_catalog_get(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char name[32];
    bool parameters = false;
    if (!catalog_name_from_uri(req->uri, &parameters, name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "use devices.csv or parameters.csv");
    }
    char *body = NULL;
    size_t body_len = 0;
    err = minihub_device_widget_get_source(parameters, &body, &body_len);
    if (err == ESP_ERR_NOT_FOUND) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "source table missing");
    }
    if (err != ESP_OK || !body) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "read failed");
    }
    httpd_resp_set_type(req, "text/csv; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    err = httpd_resp_send(req, body, body_len);
    free(body);
    return err;
}

static esp_err_t handle_api_dev_catalog_put(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char name[32];
    bool parameters = false;
    if (!catalog_name_from_uri(req->uri, &parameters, name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "use devices.csv or parameters.csv");
    }

    char *body = NULL;
    size_t body_len = 0;
    err = read_http_body(req, &body, &body_len, DEV_CATALOG_UPLOAD_MAX_BYTES);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid body");
    }

    size_t added = 0, updated = 0, skipped = 0;
    char errbuf[192];
    errbuf[0] = '\0';
    err = minihub_device_widget_merge_source(parameters, body, body_len,
                                             &added, &updated, &skipped,
                                             errbuf, sizeof(errbuf));
    free(body);
    if (err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_SIZE) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                   errbuf[0] ? errbuf : "invalid source csv");
    }
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   errbuf[0] ? errbuf : "source merge failed");
    }
    err = minihub_device_widget_reload(MINIHUB_DW_CSV_PATH);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "merged but reload failed");
    }

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "file", name);
    cJSON_AddNumberToObject(resp, "bytes", (double)body_len);
    cJSON_AddNumberToObject(resp, "added", (double)added);
    cJSON_AddNumberToObject(resp, "updated", (double)updated);
    cJSON_AddNumberToObject(resp, "skipped", (double)skipped);
    cJSON_AddNumberToObject(resp, "devices",
                            (double)minihub_device_widget_device_count());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}

/* DELETE /api/dev/catalog/{devices.csv|parameters.csv}
 * Remove one source table. With CONFIG_MINIHUB_DW_EMBEDDED_CSV enabled a later
 * load() recovers from the compiled-in copy; otherwise the registry stays
 * unchanged until a working pair of source tables is uploaded again. */
static esp_err_t handle_api_dev_catalog_delete(httpd_req_t *req)
{
    esp_err_t err = api_auth(req);
    if (err != ESP_OK) {
        return err;
    }
    char name[32];
    bool parameters = false;
    if (!catalog_name_from_uri(req->uri, &parameters, name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "use devices.csv or parameters.csv");
    }

    err = minihub_device_widget_delete_source(parameters);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "source delete failed");
    }
    err = minihub_device_widget_reload(MINIHUB_DW_CSV_PATH);
    ESP_LOGI(TAG, "dev catalog source deleted (reload %s)", esp_err_to_name(err));

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "result", "ok");
    cJSON_AddStringToObject(resp, "file", name);
    cJSON_AddBoolToObject(resp, "removed", true);
    cJSON_AddBoolToObject(resp, "reloaded", err == ESP_OK);
    cJSON_AddNumberToObject(resp, "devices", (double)minihub_device_widget_device_count());
    err = send_json(req, resp);
    cJSON_Delete(resp);
    return err;
}
#endif /* CONFIG_MINIHUB_WEB_UI */

static esp_err_t minihub_web_add_uri(httpd_handle_t server, const httpd_uri_t *uri)
{
    esp_err_t err = httpd_register_uri_handler(server, uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register %s failed: %s", uri->uri, esp_err_to_name(err));
    }
    return err;
}

esp_err_t minihub_web_attach(void *httpd, const minihub_web_attach_config_t *cfg)
{
    httpd_handle_t server = (httpd_handle_t)httpd;
    minihub_web_attach_config_t local = {
        .index_uri = "/",
        .index_path = NULL,
        .register_favicon = true,
        .start_websocket = true,
    };
    const char *index_uri;
    esp_err_t err;

    if (!server) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg) {
        local = *cfg;
    }
    index_uri = (local.index_uri && local.index_uri[0]) ? local.index_uri : "/";
    s_index_uri = index_uri;
    s_index_override = (local.index_path && local.index_path[0]) ? local.index_path : NULL;
    s_server = server;

    httpd_uri_t root = { .uri = index_uri, .method = HTTP_GET, .handler = handle_root };
#if CONFIG_MINIHUB_WEB_UI
    httpd_uri_t login_page = { .uri = "/login", .method = HTTP_GET, .handler = handle_login_page };
    httpd_uri_t web_assets = { .uri = "/web/*", .method = HTTP_GET, .handler = handle_web_asset };
    httpd_uri_t device_images = { .uri = MINIHUB_IMAGES_URI_PREFIX "*", .method = HTTP_GET,
                                  .handler = handle_device_image };
#endif
#if CONFIG_MINIHUB_MODULE_THIRD_PARTY_UI_WEB
    httpd_uri_t module_web = { .uri = "/modules/*", .method = HTTP_GET,
                               .handler = handle_module_web_asset };
#endif
    httpd_uri_t favicon = { .uri = "/favicon.ico", .method = HTTP_GET, .handler = handle_favicon };
    httpd_uri_t api = { .uri = "/api/", .method = HTTP_GET, .handler = handle_api_info };
    httpd_uri_t api_auth_status = { .uri = "/api/auth/status", .method = HTTP_GET,
                                    .handler = handle_api_auth_status };
    httpd_uri_t api_auth_setup = { .uri = "/api/auth/setup", .method = HTTP_POST,
                                   .handler = handle_api_auth_setup };
    httpd_uri_t api_auth_login = { .uri = "/api/auth/login", .method = HTTP_POST,
                                   .handler = handle_api_auth_login };
    httpd_uri_t api_auth_logout = { .uri = "/api/auth/logout", .method = HTTP_POST,
                                    .handler = handle_api_auth_logout };
    httpd_uri_t api_auth_change = { .uri = "/api/auth/change", .method = HTTP_POST,
                                    .handler = handle_api_auth_change };
    httpd_uri_t api_system = { .uri = "/api/system", .method = HTTP_GET, .handler = handle_api_system };
    httpd_uri_t api_system_reboot = { .uri = "/api/system/reboot", .method = HTTP_POST,
                                      .handler = handle_api_system_reboot };
    httpd_uri_t api_system_reset = { .uri = "/api/system/reset", .method = HTTP_POST,
                                     .handler = handle_api_system_reset };
    httpd_uri_t api_system_tz_get = { .uri = "/api/system/timezone", .method = HTTP_GET,
                                      .handler = handle_api_system_timezone_get };
    httpd_uri_t api_system_tz_post = { .uri = "/api/system/timezone", .method = HTTP_POST,
                                       .handler = handle_api_system_timezone_post };
    httpd_uri_t api_system_time_get = { .uri = "/api/system/time", .method = HTTP_GET,
                                        .handler = handle_api_system_time_get };
    httpd_uri_t api_system_time_post = { .uri = "/api/system/time", .method = HTTP_POST,
                                         .handler = handle_api_system_time_post };
    httpd_uri_t api_system_display_name_get = { .uri = "/api/system/display_name", .method = HTTP_GET,
                                                .handler = handle_api_system_display_name_get };
    httpd_uri_t api_system_display_name_post = { .uri = "/api/system/display_name", .method = HTTP_POST,
                                                 .handler = handle_api_system_display_name_post };
    httpd_uri_t api_net_cfg = { .uri = "/api/net/config", .method = HTTP_POST, .handler = handle_api_net_config };
    httpd_uri_t api_net_wifi = { .uri = "/api/net/wifi", .method = HTTP_POST, .handler = handle_api_net_wifi };
    httpd_uri_t api_net_country = { .uri = "/api/net/country", .method = HTTP_POST,
                                    .handler = handle_api_net_country };
#if CONFIG_MINIHUB_TAILSCALE
    httpd_uri_t api_ts_status = { .uri = "/api/tailscale/status", .method = HTTP_GET,
                                  .handler = handle_api_tailscale_status };
    httpd_uri_t api_ts_config = { .uri = "/api/tailscale/config", .method = HTTP_POST,
                                  .handler = handle_api_tailscale_config };
    httpd_uri_t api_ts_login = { .uri = "/api/tailscale/login", .method = HTTP_POST,
                                 .handler = handle_api_tailscale_login };
    httpd_uri_t api_ts_logout = { .uri = "/api/tailscale/logout", .method = HTTP_POST,
                                  .handler = handle_api_tailscale_logout };
#endif
    httpd_uri_t adapters_api = { .uri = "/api/adapters", .method = HTTP_GET, .handler = handle_api_adapters };
    httpd_uri_t config_adapters_get = { .uri = "/api/config/adapters", .method = HTTP_GET,
                                        .handler = handle_api_config_adapters_get };
    httpd_uri_t config_adapters_put = { .uri = "/api/config/adapters", .method = HTTP_PUT,
                                        .handler = handle_api_config_adapters_put };
    httpd_uri_t location_api = { .uri = "/api/location", .method = HTTP_GET, .handler = handle_api_location };
    httpd_uri_t location_post = { .uri = "/api/location", .method = HTTP_POST, .handler = handle_api_location_post };
    httpd_uri_t location_del = { .uri = "/api/location", .method = HTTP_DELETE, .handler = handle_api_location_delete };
    httpd_uri_t weather_api = { .uri = "/api/weather", .method = HTTP_GET, .handler = handle_api_weather };
    httpd_uri_t weather_refresh = { .uri = "/api/weather/refresh", .method = HTTP_POST,
                                    .handler = handle_api_weather_refresh };
    httpd_uri_t points = { .uri = "/api/points", .method = HTTP_GET, .handler = handle_api_points };
    httpd_uri_t points_history = { .uri = "/api/points/history", .method = HTTP_GET,
                                   .handler = handle_api_points_history };
    httpd_uri_t points_remove = { .uri = "/api/points/remove", .method = HTTP_POST,
                                  .handler = handle_api_points_remove };
    httpd_uri_t points_rename = { .uri = "/api/points/rename", .method = HTTP_POST,
                                  .handler = handle_api_points_rename };
    httpd_uri_t command = { .uri = "/api/command", .method = HTTP_POST, .handler = handle_api_command };
    httpd_uri_t device_widgets = { .uri = "/api/device_widgets", .method = HTTP_GET, .handler = handle_api_device_widgets };
    httpd_uri_t devices_control = { .uri = "/api/devices/control", .method = HTTP_POST, .handler = handle_api_devices_control };
    httpd_uri_t devices_ota = { .uri = "/api/devices/ota", .method = HTTP_POST, .handler = handle_api_devices_ota };
    httpd_uri_t rules = { .uri = "/api/rules", .method = HTTP_GET, .handler = handle_api_rules };
    httpd_uri_t rules_import = { .uri = "/api/rules/import", .method = HTTP_POST,
                                 .handler = handle_api_rules_import };
    httpd_uri_t rules_ai_chat = { .uri = "/api/rules/ai/chat", .method = HTTP_POST,
                                  .handler = handle_api_rules_ai_chat };
    httpd_uri_t packs = { .uri = "/api/packs", .method = HTTP_GET, .handler = handle_api_packs };
    httpd_uri_t packs_manage = { .uri = "/api/packs", .method = HTTP_POST, .handler = handle_api_packs_manage };
    httpd_uri_t modules = { .uri = "/api/modules", .method = HTTP_GET, .handler = handle_api_modules };
    httpd_uri_t modules_manage = { .uri = "/api/modules", .method = HTTP_POST, .handler = handle_api_modules_manage };
    httpd_uri_t scenes = { .uri = "/api/scenes", .method = HTTP_GET, .handler = handle_api_scenes };
    httpd_uri_t scenes_import = { .uri = "/api/scenes/import", .method = HTTP_POST,
                                  .handler = handle_api_scenes_import };
    httpd_uri_t scene_invoke = { .uri = "/api/scenes/invoke", .method = HTTP_POST, .handler = handle_api_scene_invoke };
    httpd_uri_t events = { .uri = "/api/events", .method = HTTP_GET, .handler = handle_api_events };
    httpd_uri_t update_hints = { .uri = "/api/update/hints", .method = HTTP_GET,
                                 .handler = handle_api_update_hints };
    httpd_uri_t update_notes = { .uri = "/api/update/notes", .method = HTTP_GET,
                                 .handler = handle_api_update_notes };
    httpd_uri_t update_check = { .uri = "/api/update/check", .method = HTTP_POST,
                                 .handler = handle_api_update_check };
    httpd_uri_t update_check_status = { .uri = "/api/update/check", .method = HTTP_GET,
                                        .handler = handle_api_update_check_status };
    httpd_uri_t update_apply = { .uri = "/api/update/apply", .method = HTTP_POST,
                                 .handler = handle_api_update_apply };
    httpd_uri_t ota_status = { .uri = "/api/ota", .method = HTTP_GET, .handler = handle_api_ota_status };
    httpd_uri_t ota_start = { .uri = "/api/ota", .method = HTTP_POST, .handler = handle_api_ota_start };
    httpd_uri_t ota_target = { .uri = "/api/ota/target", .method = HTTP_POST, .handler = handle_api_ota_target };
    httpd_uri_t ota_targets = { .uri = "/api/ota/targets", .method = HTTP_POST, .handler = handle_api_ota_targets };
    httpd_uri_t ota_format = { .uri = "/api/ota/format", .method = HTTP_POST, .handler = handle_api_ota_format };
    httpd_uri_t ota_abort = { .uri = "/api/ota/abort", .method = HTTP_POST, .handler = handle_api_ota_abort };
    httpd_uri_t ota_upload = { .uri = "/api/ota/upload", .method = HTTP_POST, .handler = handle_api_ota_upload };
#if CONFIG_MINIHUB_ZIGBEE_SDK
    httpd_uri_t zb_permit = { .uri = "/api/zigbee/permit_join", .method = HTTP_POST, .handler = handle_api_zigbee_permit };
    httpd_uri_t zb_install_code = { .uri = "/api/zigbee/install_code", .method = HTTP_POST,
                                    .handler = handle_api_zigbee_install_code };
    httpd_uri_t zb_devices = { .uri = "/api/zigbee/devices", .method = HTTP_POST, .handler = handle_api_zigbee_devices };
#endif
#if CONFIG_MINIHUB_BLE_MESH_SDK
    httpd_uri_t ble_mesh_permit = { .uri = "/api/ble_mesh/permit_provision", .method = HTTP_POST,
                                    .handler = handle_api_ble_mesh_permit };
    httpd_uri_t ble_mesh_devices = { .uri = "/api/ble_mesh/devices", .method = HTTP_POST,
                                     .handler = handle_api_ble_mesh_devices };
#endif
    httpd_uri_t radio_prov = { .uri = "/api/radio/provision", .method = HTTP_GET,
                               .handler = handle_api_radio_provision_status };
    httpd_uri_t reload = { .uri = "/api/hub/reload", .method = HTTP_POST, .handler = handle_reload };
    httpd_uri_t module_rpc = { .uri = "/api/modules/*", .method = HTTP_POST,
                               .handler = handle_api_module_rpc };
    httpd_uri_t module_preview = { .uri = "/api/modules/*/preview", .method = HTTP_GET,
                                   .handler = handle_api_module_preview };
#if CONFIG_MINIHUB_MATTER_ADAPTER
    httpd_uri_t matter_status = { .uri = "/api/matter/status", .method = HTTP_GET, .handler = handle_api_matter_status };
    httpd_uri_t matter_fabric_reset = { .uri = "/api/matter/fabric_reset", .method = HTTP_POST,
                                        .handler = handle_api_matter_fabric_reset };
    httpd_uri_t matter_comm_window = { .uri = "/api/matter/commissioning_window", .method = HTTP_POST,
                                       .handler = handle_api_matter_commissioning_window };
    httpd_uri_t matter_comm_window_del = { .uri = "/api/matter/commissioning_window", .method = HTTP_DELETE,
                                           .handler = handle_api_matter_commissioning_window };
    httpd_uri_t matter_commission = { .uri = "/api/matter/commission", .method = HTTP_POST,
                                      .handler = handle_api_matter_commission };
    httpd_uri_t matter_devices = { .uri = "/api/matter/devices", .method = HTTP_POST,
                                   .handler = handle_api_matter_devices };
#endif
#if CONFIG_MINIHUB_THREAD_ADAPTER
    httpd_uri_t thread_status = { .uri = "/api/thread/status", .method = HTTP_GET,
                                  .handler = handle_api_thread_status };
    httpd_uri_t thread_start = { .uri = "/api/thread/start", .method = HTTP_POST,
                                 .handler = handle_api_thread_start };
    httpd_uri_t thread_stop = { .uri = "/api/thread/stop", .method = HTTP_POST,
                                .handler = handle_api_thread_stop };
    httpd_uri_t thread_dataset_get = { .uri = "/api/thread/dataset", .method = HTTP_GET,
                                       .handler = handle_api_thread_dataset_get };
    httpd_uri_t thread_dataset_post = { .uri = "/api/thread/dataset", .method = HTTP_POST,
                                        .handler = handle_api_thread_dataset_post };
#endif

    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &root), TAG, "index %s", index_uri);
#if CONFIG_MINIHUB_WEB_UI
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &login_page), TAG, "/login");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &web_assets), TAG, "/web/*");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &device_images), TAG, MINIHUB_IMAGES_URI_PREFIX "*");
#endif
#if CONFIG_MINIHUB_MODULE_THIRD_PARTY_UI_WEB
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &module_web), TAG, "/modules/*");
#endif
    if (local.register_favicon) {
        ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &favicon), TAG, "/favicon.ico");
    }
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api), TAG, "/api/");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_auth_status), TAG, "/api/auth/status");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_auth_setup), TAG, "/api/auth/setup");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_auth_login), TAG, "/api/auth/login");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_auth_logout), TAG, "/api/auth/logout");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_auth_change), TAG, "/api/auth/change");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system), TAG, "/api/system");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_reboot), TAG, "/api/system/reboot");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_reset), TAG, "/api/system/reset");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_tz_get), TAG, "/api/system/timezone GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_tz_post), TAG, "/api/system/timezone POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_time_get), TAG, "/api/system/time GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_time_post), TAG, "/api/system/time POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_display_name_get), TAG,
                        "/api/system/display_name GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_system_display_name_post), TAG,
                        "/api/system/display_name POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_net_cfg), TAG, "/api/net/config");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_net_wifi), TAG, "/api/net/wifi");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_net_country), TAG, "/api/net/country");
#if CONFIG_MINIHUB_TAILSCALE
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_ts_status), TAG, "/api/tailscale/status");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_ts_config), TAG, "/api/tailscale/config");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_ts_login), TAG, "/api/tailscale/login");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &api_ts_logout), TAG, "/api/tailscale/logout");
#endif
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &adapters_api), TAG, "/api/adapters");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &config_adapters_get), TAG, "/api/config/adapters GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &config_adapters_put), TAG, "/api/config/adapters PUT");
    minihub_web_load_saved_geo();
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &location_api), TAG, "/api/location");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &location_post), TAG, "/api/location POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &location_del), TAG, "/api/location DELETE");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &weather_api), TAG, "/api/weather");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &weather_refresh), TAG, "/api/weather/refresh");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &points), TAG, "/api/points");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &points_history), TAG, "/api/points/history");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &points_remove), TAG, "/api/points/remove");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &points_rename), TAG, "/api/points/rename");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &command), TAG, "/api/command");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &device_widgets), TAG, "/api/device_widgets");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &devices_control), TAG, "/api/devices/control");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &devices_ota), TAG, "/api/devices/ota");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &rules), TAG, "/api/rules");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &rules_import), TAG, "/api/rules/import");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &rules_ai_chat), TAG, "/api/rules/ai/chat");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &packs), TAG, "/api/packs");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &packs_manage), TAG, "/api/packs POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &modules), TAG, "/api/modules");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &modules_manage), TAG, "/api/modules POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &scenes), TAG, "/api/scenes");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &scenes_import), TAG, "/api/scenes/import");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &scene_invoke), TAG, "/api/scenes/invoke");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &events), TAG, "/api/events");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &update_hints), TAG, "/api/update/hints");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &update_notes), TAG, "/api/update/notes");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &update_check), TAG, "/api/update/check");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &update_check_status), TAG, "/api/update/check GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &update_apply), TAG, "/api/update/apply");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_status), TAG, "/api/ota");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_start), TAG, "/api/ota POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_target), TAG, "/api/ota/target POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_targets), TAG, "/api/ota/targets POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_format), TAG, "/api/ota/format POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_abort), TAG, "/api/ota/abort POST");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ota_upload), TAG, "/api/ota/upload");
#if CONFIG_MINIHUB_ZIGBEE_SDK
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &zb_permit), TAG, "/api/zigbee/permit_join");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &zb_install_code), TAG, "/api/zigbee/install_code");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &zb_devices), TAG, "/api/zigbee/devices");
#endif
#if CONFIG_MINIHUB_BLE_MESH_SDK
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ble_mesh_permit), TAG, "/api/ble_mesh/permit_provision");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &ble_mesh_devices), TAG, "/api/ble_mesh/devices");
#endif
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &radio_prov), TAG, "/api/radio/provision");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &reload), TAG, "/api/hub/reload");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &module_rpc), TAG, "/api/modules/*");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &module_preview), TAG, "/api/modules/*/preview");
#if CONFIG_MINIHUB_MATTER_ADAPTER
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &matter_status), TAG, "/api/matter/status");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &matter_fabric_reset), TAG, "/api/matter/fabric_reset");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &matter_comm_window), TAG,
                        "/api/matter/commissioning_window");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &matter_comm_window_del), TAG,
                        "/api/matter/commissioning_window DELETE");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &matter_commission), TAG, "/api/matter/commission");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &matter_devices), TAG, "/api/matter/devices");
#endif
#if CONFIG_MINIHUB_THREAD_ADAPTER
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &thread_status), TAG, "/api/thread/status");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &thread_start), TAG, "/api/thread/start");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &thread_stop), TAG, "/api/thread/stop");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &thread_dataset_get), TAG, "/api/thread/dataset GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &thread_dataset_post), TAG, "/api/thread/dataset POST");
#endif

#if CONFIG_MINIHUB_STORE
    httpd_uri_t store_catalog = { .uri = "/api/store/catalog", .method = HTTP_GET,
                                  .handler = handle_api_store_catalog };
    httpd_uri_t store_refresh = { .uri = "/api/store/refresh", .method = HTTP_POST,
                                  .handler = handle_api_store_refresh };
    httpd_uri_t store_refresh_status = { .uri = "/api/store/refresh", .method = HTTP_GET,
                                         .handler = handle_api_store_refresh_status };
    httpd_uri_t store_install = { .uri = "/api/store/install", .method = HTTP_POST,
                                  .handler = handle_api_store_install };
    httpd_uri_t store_upgrade = { .uri = "/api/store/upgrade", .method = HTTP_POST,
                                  .handler = handle_api_store_upgrade };
    httpd_uri_t store_reinstall = { .uri = "/api/store/reinstall", .method = HTTP_POST,
                                    .handler = handle_api_store_reinstall };
    httpd_uri_t store_uninstall = { .uri = "/api/store/uninstall", .method = HTTP_POST,
                                    .handler = handle_api_store_uninstall };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_catalog), TAG, "/api/store/catalog");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_refresh), TAG, "/api/store/refresh");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_refresh_status), TAG, "/api/store/refresh GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_install), TAG, "/api/store/install");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_upgrade), TAG, "/api/store/upgrade");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_reinstall), TAG, "/api/store/reinstall");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_uninstall), TAG, "/api/store/uninstall");
#endif
    httpd_uri_t store_config_get = { .uri = "/api/store/config", .method = HTTP_GET,
                                     .handler = handle_api_store_config_get };
    httpd_uri_t store_config_set = { .uri = "/api/store/config", .method = HTTP_POST,
                                     .handler = handle_api_store_config_set };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_config_get), TAG, "/api/store/config GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &store_config_set), TAG, "/api/store/config POST");

#if CONFIG_MINIHUB_DEV_FS_UPLOAD
    httpd_uri_t dev_fs_put = {
        .uri = "/api/dev/fs/*",
        .method = HTTP_PUT,
        .handler = handle_api_dev_fs_put,
    };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_fs_put), TAG, "/api/dev/fs/*");
#endif

#if CONFIG_MINIHUB_WEB_UI
    httpd_uri_t dev_web_put = {
        .uri = "/api/dev/web/*",
        .method = HTTP_PUT,
        .handler = handle_api_dev_web_put,
    };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_web_put), TAG, "/api/dev/web/*");
    httpd_uri_t dev_web_delete = {
        .uri = "/api/dev/web/*",
        .method = HTTP_DELETE,
        .handler = handle_api_dev_web_delete,
    };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_web_delete), TAG, "/api/dev/web/* DELETE");
    httpd_uri_t dev_assets_put = {
        .uri = "/api/dev/assets/*",
        .method = HTTP_PUT,
        .handler = handle_api_dev_assets_put,
    };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_assets_put), TAG, "/api/dev/assets/*");
    httpd_uri_t dev_assets_delete = {
        .uri = "/api/dev/assets/*",
        .method = HTTP_DELETE,
        .handler = handle_api_dev_assets_delete,
    };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_assets_delete), TAG, "/api/dev/assets/* DELETE");
    httpd_uri_t dev_catalog_get = {
        .uri = "/api/dev/catalog/*",
        .method = HTTP_GET,
        .handler = handle_api_dev_catalog_get,
    };
    httpd_uri_t dev_catalog_put = {
        .uri = "/api/dev/catalog/*",
        .method = HTTP_PUT,
        .handler = handle_api_dev_catalog_put,
    };
    httpd_uri_t dev_catalog_delete = {
        .uri = "/api/dev/catalog/*",
        .method = HTTP_DELETE,
        .handler = handle_api_dev_catalog_delete,
    };
    httpd_uri_t dev_assets_list = {
        .uri = "/api/dev/assets/list",
        .method = HTTP_GET,
        .handler = handle_api_dev_assets_list,
    };
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_catalog_get), TAG, "/api/dev/catalog GET");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_catalog_put), TAG, "/api/dev/catalog PUT");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_catalog_delete), TAG, "/api/dev/catalog DELETE");
    ESP_RETURN_ON_ERROR(minihub_web_add_uri(server, &dev_assets_list), TAG, "/api/dev/assets/list");
#endif

    if (local.start_websocket) {
        err = minihub_web_ws_start(server);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "WebSocket init failed: %s", esp_err_to_name(err));
        }
    }

    {
        const char *web_ui_state = "off";
        const char *index_state = "n/a";
#if defined(CONFIG_MINIHUB_WEB_UI) && CONFIG_MINIHUB_WEB_UI
        struct stat st;
        web_ui_state = "on";
        if (stat(MINIHUB_WEB_INDEX, &st) == 0 && S_ISREG(st.st_mode)) {
            index_state = "storage";
        } else if (stat(MINIHUB_PREINSTALL_WEB_INDEX, &st) == 0 && S_ISREG(st.st_mode)) {
            index_state = "legacy";
        } else if (s_index_override &&
                   stat(s_index_override, &st) == 0 && S_ISREG(st.st_mode)) {
            index_state = "override";
        } else {
            index_state = "fallback";
        }
#endif
        ESP_LOGI(TAG, "MiniHub routes attached index=%s web_ui=%s console=%s ws=%d",
                 index_uri, web_ui_state, index_state, (int)local.start_websocket);
    }
    return ESP_OK;
}

static bool s_https_active;

static esp_err_t start_https_server(uint16_t port,
                                    const unsigned char *cert_pem, size_t cert_len,
                                    const unsigned char *key_pem, size_t key_len)
{
#if !defined(CONFIG_ESP_HTTPS_SERVER_ENABLE) || !CONFIG_ESP_HTTPS_SERVER_ENABLE
    (void)port;
    (void)cert_pem;
    (void)cert_len;
    (void)key_pem;
    (void)key_len;
    return ESP_ERR_NOT_SUPPORTED;
#else
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    /* Default ctrl_port (32768) collides with RainMaker protocomm_httpd
     * (on-network chal_resp). Keep the existing +1 offset. */
    config.httpd.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 1;
    config.httpd.max_uri_handlers = 104;
    /* Each TLS socket costs tens of KB; keep LRU so the pool cannot stall. */
    config.httpd.max_open_sockets = 8;
    /* Store install/upgrade may HTTP-download .mhub on this task (esp_http_client
     * + local buffers). 8K overflows; 16K matches typical IDF httpd+client use. */
    config.httpd.stack_size = 16384;
    config.httpd.lru_purge_enable = true;
    config.httpd.uri_match_fn = httpd_uri_match_wildcard;
    config.servercert = cert_pem;
    config.servercert_len = cert_len;
    config.prvtkey_pem = key_pem;
    config.prvtkey_len = key_len;
    config.transport_mode = HTTPD_SSL_TRANSPORT_SECURE;
    config.port_secure = port;

    esp_err_t err = httpd_ssl_start(&s_server, &config);
    if (err != ESP_OK) {
        return err;
    }

    err = minihub_web_attach(s_server, NULL);
    if (err != ESP_OK) {
        httpd_ssl_stop(s_server);
        s_server = NULL;
        return err;
    }
    return ESP_OK;
#endif
}

static esp_err_t start_http_server(uint16_t port)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;
    /* Default ctrl_port (32768) collides with RainMaker protocomm_httpd
     * (on-network chal_resp) which also uses HTTPD_DEFAULT_CONFIG. */
    config.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 1;
    config.max_uri_handlers = 104;
    config.max_open_sockets = 20;
    /* Store install/upgrade may HTTP-download .mhub on this task (esp_http_client
     * + local buffers). 8K overflows; 16K matches typical IDF httpd+client use. */
    config.stack_size = 16384;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;

    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        return err;
    }

    err = minihub_web_attach(s_server, NULL);
    if (err != ESP_OK) {
        httpd_stop(s_server);
        s_server = NULL;
        return err;
    }
    return ESP_OK;
}

esp_err_t minihub_web_start(uint16_t port)
{
    const unsigned char *cert_pem = NULL;
    const unsigned char *key_pem = NULL;
    size_t cert_len = 0;
    size_t key_len = 0;
    esp_err_t cert_err = minihub_https_load_provisioned(&cert_pem, &cert_len, &key_pem, &key_len);
    if (cert_err == ESP_OK) {
        esp_err_t err = start_https_server(443, cert_pem, cert_len, key_pem, key_len);
        if (err == ESP_OK) {
            s_https_active = true;
            minihub_auth_set_https_enabled(true);
            ESP_LOGI(TAG, "HTTPS server on port 443 (provisioned certificate)");
            minihub_update_hint_start();
            return ESP_OK;
        }
        ESP_LOGW(TAG, "HTTPS start failed (%s); falling back to HTTP", esp_err_to_name(err));
    } else if (cert_err != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "provisioned HTTPS cert invalid (%s); starting HTTP", esp_err_to_name(cert_err));
    } else {
        ESP_LOGI(TAG, "no provisioned HTTPS certificate; starting HTTP");
    }

    uint16_t http_port = port ? port : 80;
    esp_err_t err = start_http_server(http_port);
    if (err != ESP_OK) {
        return err;
    }
    s_https_active = false;
    minihub_auth_set_https_enabled(false);
    ESP_LOGI(TAG, "HTTP server on port %u", (unsigned)http_port);
    minihub_update_hint_start();
    return ESP_OK;
}

void *minihub_web_httpd(void)
{
    return s_server;
}

bool minihub_web_https_active(void)
{
    return s_https_active;
}
