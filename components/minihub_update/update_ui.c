/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "minihub_net.h"
#include "minihub_paths.h"
#include "minihub_store.h"
#include "minihub_task.h"
#include "minihub_vibe.h"
#include "sdkconfig.h"
#include "update_internal.h"

static const char *TAG = "minihub_update";

#define UI_STAGE_DIR   MINIHUB_VIBE_MOUNT_PATH "/LCD_UI"
#define UI_MANIFEST    UI_STAGE_DIR "/manifest.json"
#define UI_COPY_MARGIN 65536u
#define UI_PATH_MAX    640

#ifndef CONFIG_MINIHUB_STORAGE_MIN_FREE_BYTES
#define CONFIG_MINIHUB_STORAGE_MIN_FREE_BYTES 262144
#endif

static char s_ui_error[160];

static void set_ui_error(const char *text)
{
    snprintf(s_ui_error, sizeof(s_ui_error), "%s", text ? text : "");
}

static void set_corrupt_error(const char *rel)
{
    char clipped[96];
    snprintf(clipped, sizeof(clipped), "%s", rel ? rel : "");
    snprintf(s_ui_error, sizeof(s_ui_error), "UI 升级失败，文件损坏：%s", clipped);
}

static esp_err_t join2(char *out, size_t n, const char *a, const char *b)
{
    int wrote = snprintf(out, n, "%s/%s", a, b);
    if (wrote < 0 || (size_t)wrote >= n) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

void mh_update_ui_copy_error(char *out, size_t n)
{
    if (!out || n == 0) {
        return;
    }
    snprintf(out, n, "%s", s_ui_error);
}

void mh_update_ui_set_error(const char *text)
{
    set_ui_error(text);
}

static const char *ver_norm_local(const char *v)
{
    if (v && (v[0] == 'v' || v[0] == 'V') && v[1] >= '0' && v[1] <= '9') {
        return v + 1;
    }
    return v ? v : "";
}

static bool style_id_ok(const char *id)
{
    if (!id || !id[0]) {
        return false;
    }
    for (size_t i = 0; id[i]; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
        if (i >= 31) {
            return false;
        }
    }
    return true;
}

static bool version_dir_name(const char *name)
{
    const char *p = ver_norm_local(name);
    return p[0] >= '0' && p[0] <= '9';
}

static esp_err_t mkdir_p(const char *file_path)
{
    char dir[MH_UPDATE_URL_MAX];
    size_t n = strlen(file_path);
    if (n == 0 || n >= sizeof(dir)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(dir, file_path, n + 1);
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

static esp_err_t write_text_sync(const char *path, const char *text)
{
    if (mkdir_p(path) != ESP_OK) {
        return ESP_FAIL;
    }
    FILE *file = fopen(path, "wb");
    if (!file) {
        return ESP_FAIL;
    }
    size_t n = strlen(text);
    esp_err_t err = (fwrite(text, 1, n, file) == n) ? ESP_OK : ESP_FAIL;
    if (fflush(file) != 0) {
        err = ESP_FAIL;
    }
    if (fsync(fileno(file)) != 0) {
        err = ESP_FAIL;
    }
    if (fclose(file) != 0) {
        err = ESP_FAIL;
    }
    return err;
}

static char *read_small(const char *path, size_t cap)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return NULL;
    }
    char *buf = malloc(cap);
    if (!buf) {
        fclose(file);
        return NULL;
    }
    size_t n = fread(buf, 1, cap - 1, file);
    fclose(file);
    buf[n] = '\0';
    return buf;
}

static void read_active_style(char *out, size_t n)
{
    out[0] = '\0';
    char *raw = read_small(MINIHUB_UI_DIR "/active.json", 256);
    if (!raw) {
        return;
    }
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root) {
        return;
    }
    const cJSON *style = cJSON_GetObjectItemCaseSensitive(root, "style");
    if (cJSON_IsString(style) && style_id_ok(style->valuestring)) {
        snprintf(out, n, "%s", style->valuestring);
    }
    cJSON_Delete(root);
}

void mh_update_ui_active_style(char *out, size_t n)
{
    if (!out || n == 0) {
        return;
    }
    read_active_style(out, n);
}

/* True when [text, text+n) is a panel directory token "<digits>x<digits>". */
static bool panel_token(const char *text, size_t n)
{
    size_t i = 0;
    size_t digits = 0;
    if (!text || n == 0) {
        return false;
    }
    while (i < n && text[i] >= '0' && text[i] <= '9') {
        i++;
        digits++;
    }
    if (digits == 0 || i >= n || text[i] != 'x') {
        return false;
    }
    i++;
    digits = 0;
    while (i < n && text[i] >= '0' && text[i] <= '9') {
        i++;
        digits++;
    }
    return digits > 0 && i == n;
}

/* Skip a leading "<W>x<H>/" segment when present, else return rest unchanged. */
static const char *skip_panel_dir(const char *rest)
{
    const char *slash = strchr(rest, '/');
    if (!slash) {
        return rest;
    }
    return panel_token(rest, (size_t)(slash - rest)) ? slash + 1 : rest;
}

/* Locate an optional panel directory inside a mapped device path:
 * styles/<style>/<W>x<H>/..., shared/<W>x<H>/..., or <W>x<H>/... (legacy flat).
 * Returns the offset after the panel segment, or 0 when there is none. */
static size_t panel_dir_offset(const char *rel)
{
    const char *rest = NULL;
    if (strncmp(rel, "styles/", 7) == 0) {
        const char *style_end = strchr(rel + 7, '/');
        if (!style_end) {
            return 0;
        }
        rest = style_end + 1;
    } else if (strncmp(rel, "shared/", 7) == 0) {
        rest = rel + 7;
    } else {
        rest = rel;
    }
    const char *skip = skip_panel_dir(rest);
    return skip == rest ? 0 : (size_t)(skip - rel);
}

/* Strip all leading "<style>/vX/" or "_shared/vX/" down to the on-device
 * relative path, then drop an optional "<W>x<H>/" panel directory. Panel
 * variants are published as <style>/v<ver>/<W>x<H>/<file> but the device
 * always stores the flat styles/<style>/<file> layout. */
esp_err_t mh_update_ui_device_rel(const mh_update_item_t *item, char *out, size_t n)
{
    if (!item || !item->url || !out || n == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *rel = item->url;
    if (item->version && item->version[0]) {
        size_t vl = strlen(item->version);
        if (strncmp(rel, item->version, vl) == 0 && rel[vl] == '/') {
            rel += vl + 1;
        } else if ((rel[0] == 'v' || rel[0] == 'V') &&
                   strncmp(rel + 1, item->version, vl) == 0 && rel[vl + 1] == '/') {
            rel += vl + 2;
        }
    }
    char mapped[MH_UPDATE_URL_MAX];
    mapped[0] = '\0';
    if (strncmp(rel, "_shared/", 8) == 0) {
        const char *rest = rel + 8;
        const char *slash = strchr(rest, '/');
        if (slash && version_dir_name(rest) && (size_t)(slash - rest) < 24) {
            char ver[24];
            size_t vn = (size_t)(slash - rest);
            memcpy(ver, rest, vn);
            ver[vn] = '\0';
            if (strcmp(ver_norm_local(ver), ver_norm_local(item->version ? item->version : ver)) == 0 ||
                version_dir_name(ver)) {
                rest = slash + 1;
            }
        }
        snprintf(mapped, sizeof(mapped), "shared/%s", rest);
        rel = mapped;
    } else {
        const char *slash = strchr(rel, '/');
        if (slash && slash != rel) {
            char style[32];
            size_t sn = (size_t)(slash - rel);
            if (sn < sizeof(style)) {
                memcpy(style, rel, sn);
                style[sn] = '\0';
                const char *rest = slash + 1;
                const char *slash2 = strchr(rest, '/');
                if (style_id_ok(style) && slash2 && version_dir_name(rest) &&
                    strncmp(rel, "styles/", 7) != 0 && strncmp(rel, "shared/", 7) != 0) {
                    snprintf(mapped, sizeof(mapped), "styles/%s/%s", style, slash2 + 1);
                    rel = mapped;
                }
            }
        }
    }
    size_t skip = panel_dir_offset(rel);
    int wrote = skip > 0
                    ? snprintf(out, n, "%.*s%s", (int)skip, rel, rel + skip)
                    : snprintf(out, n, "%s", rel);
    if (wrote < 0 || (size_t)wrote >= n) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!mh_update_rel_ok(out)) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static bool ui_rel_is_shared(const char *rel)
{
    return rel && strncmp(rel, "shared/", 7) == 0;
}

static bool ui_rel_style(const char *rel, char *style, size_t n)
{
    if (!rel || strncmp(rel, "styles/", 7) != 0) {
        return false;
    }
    const char *rest = rel + 7;
    const char *slash = strchr(rest, '/');
    if (!slash || slash == rest || (size_t)(slash - rest) >= n) {
        return false;
    }
    memcpy(style, rest, (size_t)(slash - rest));
    style[slash - rest] = '\0';
    return style_id_ok(style);
}

static const char *newest_ui_version(const mh_update_index_t *idx, const char *chip, const char *style_or_null)
{
    const char *best = NULL;
    for (size_t i = 0; i < idx->nitems; i++) {
        const mh_update_item_t *item = &idx->items[i];
        if (!item->url || !mh_update_target_match(item, chip) || !item->version) {
            continue;
        }
        char rel[MH_UPDATE_URL_MAX];
        if (mh_update_ui_device_rel(item, rel, sizeof(rel)) != ESP_OK) {
            continue;
        }
        if (style_or_null) {
            char style[32];
            if (!ui_rel_style(rel, style, sizeof(style)) || strcmp(style, style_or_null) != 0) {
                continue;
            }
        } else if (!ui_rel_is_shared(rel) && strncmp(rel, "shared/", 7) != 0) {
            /* Legacy flat packs have no shared/ prefix; treat every legacy file
             * as part of the versioned bundle. */
            if (strncmp(item->url, "_shared/", 8) == 0) {
                continue;
            }
            char style[32];
            if (ui_rel_style(rel, style, sizeof(style))) {
                continue;
            }
        }
        if (!best || mh_update_version_cmp(item->version, best) > 0) {
            best = item->version;
        }
    }
    return best;
}

bool mh_update_ui_item_wanted(const mh_update_index_t *idx, const mh_update_item_t *item, const char *chip)
{
    if (!idx || !item || !item->url || !mh_update_target_match(item, chip)) {
        return false;
    }
    char rel[MH_UPDATE_URL_MAX];
    if (mh_update_ui_device_rel(item, rel, sizeof(rel)) != ESP_OK) {
        return false;
    }
    char active[32];
    read_active_style(active, sizeof(active));
    char style[32];
    if (ui_rel_style(rel, style, sizeof(style))) {
        if (active[0] && strcmp(style, active) != 0) {
            return false;
        }
        const char *want = newest_ui_version(idx, chip, style);
        return want && item->version && strcmp(item->version, want) == 0;
    }
    if (ui_rel_is_shared(rel) || strncmp(item->url, "_shared/", 8) == 0) {
        const char *want = newest_ui_version(idx, chip, NULL);
        /* newest_ui_version(NULL) currently skips style files and keeps shared
         * plus legacy. If the pack is only style files, fall through. */
        if (!want) {
            want = item->version;
        }
        return want && item->version && strcmp(item->version, want) == 0;
    }
    const char *want = newest_ui_version(idx, chip, NULL);
    return want && item->version && strcmp(item->version, want) == 0;
}

static size_t tree_bytes(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return 0;
    }
    if (S_ISREG(st.st_mode)) {
        return (size_t)st.st_size;
    }
    if (!S_ISDIR(st.st_mode)) {
        return 0;
    }
    DIR *dir = opendir(path);
    if (!dir) {
        return 0;
    }
    size_t sum = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char child[UI_PATH_MAX];
        if (join2(child, sizeof(child), path, ent->d_name) != ESP_OK) {
            continue;
        }
        sum += tree_bytes(child);
    }
    closedir(dir);
    return sum;
}

static esp_err_t rm_tree(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        return (errno == ENOENT) ? ESP_OK : ESP_FAIL;
    }
    if (S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) {
        return unlink(path) == 0 ? ESP_OK : ESP_FAIL;
    }
    if (!S_ISDIR(st.st_mode)) {
        return ESP_OK;
    }
    DIR *dir = opendir(path);
    if (!dir) {
        return ESP_FAIL;
    }
    esp_err_t err = ESP_OK;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char child[UI_PATH_MAX];
        if (join2(child, sizeof(child), path, ent->d_name) != ESP_OK || rm_tree(child) != ESP_OK) {
            err = ESP_FAIL;
        }
    }
    closedir(dir);
    if (rmdir(path) != 0 && errno != ENOENT) {
        err = ESP_FAIL;
    }
    return err;
}

static bool file_matches_sha(const char *path, const char *sha, size_t expect)
{
    char hex[65];
    size_t size = 0;
    if (mh_update_sha256_file(path, hex, &size) != ESP_OK) {
        return false;
    }
    if (expect != 0 && size != expect) {
        return false;
    }
    if (sha && sha[0] && strcasecmp(hex, sha) != 0) {
        return false;
    }
    return true;
}

static minihub_vibe_device_t device_from_name(const char *name)
{
    if (name && strcmp(name, MINIHUB_VIBE_DEVICE_USB) == 0) {
        return MINIHUB_VIBE_DEVICE_USB_ID;
    }
    if (name && strcmp(name, MINIHUB_VIBE_DEVICE_SDMMC) == 0) {
        return MINIHUB_VIBE_DEVICE_SDMMC_ID;
    }
    return MINIHUB_VIBE_DEVICE_NONE;
}

static esp_err_t open_media(const char *want, char *opened, size_t opened_n)
{
    minihub_vibe_device_t dev = MINIHUB_VIBE_DEVICE_NONE;
    esp_err_t err;
    if (want && want[0]) {
        dev = device_from_name(want);
        err = minihub_vibe_media_open_device(dev);
    } else {
        err = minihub_vibe_media_open(&dev);
    }
    const char *name = (dev != MINIHUB_VIBE_DEVICE_NONE) ? minihub_vibe_device_str(dev)
                                                         : (want && want[0] ? want : "none");
    if (opened && opened_n) {
        snprintf(opened, opened_n, "%s", name);
    }
    if (err != ESP_OK) {
        char msg[96];
        snprintf(msg, sizeof(msg), "UI 升级失败，读取存储 %s 失败", want && want[0] ? want : name);
        set_ui_error(msg);
        ESP_LOGE(TAG, "%s (%s)", msg, esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

bool mh_update_ui_marker_media(char *out, size_t n)
{
    if (out && n) {
        out[0] = '\0';
    }
    char *raw = read_small(MINIHUB_UI_COPY_MARKER, 512);
    if (!raw) {
        return false;
    }
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root) {
        return false;
    }
    const cJSON *media = cJSON_GetObjectItemCaseSensitive(root, "media");
    bool ok = cJSON_IsString(media) && media->valuestring && media->valuestring[0];
    if (ok && out && n) {
        snprintf(out, n, "%s", media->valuestring);
    }
    cJSON_Delete(root);
    return ok;
}

static esp_err_t save_marker(const char *state, const char *media, const char *style, const char *version)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_AddStringToObject(root, "state", state);
    cJSON_AddStringToObject(root, "media", media ? media : "");
    cJSON_AddStringToObject(root, "style", style ? style : "");
    cJSON_AddStringToObject(root, "version", version ? version : "");
    if (s_ui_error[0]) {
        cJSON_AddStringToObject(root, "error", s_ui_error);
    }
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = write_text_sync(MINIHUB_UI_COPY_MARKER, text);
    free(text);
    return err;
}

static esp_err_t load_marker(char *state, size_t state_n, char *media, size_t media_n,
                             char *style, size_t style_n)
{
    char *raw = read_small(MINIHUB_UI_COPY_MARKER, 512);
    if (!raw) {
        return ESP_ERR_NOT_FOUND;
    }
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root) {
        return ESP_FAIL;
    }
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(root, "state");
    const cJSON *md = cJSON_GetObjectItemCaseSensitive(root, "media");
    const cJSON *sy = cJSON_GetObjectItemCaseSensitive(root, "style");
    const cJSON *er = cJSON_GetObjectItemCaseSensitive(root, "error");
    if (!cJSON_IsString(st) || !st->valuestring) {
        cJSON_Delete(root);
        return ESP_FAIL;
    }
    snprintf(state, state_n, "%s", st->valuestring);
    snprintf(media, media_n, "%s", (cJSON_IsString(md) && md->valuestring) ? md->valuestring : "");
    snprintf(style, style_n, "%s", (cJSON_IsString(sy) && sy->valuestring) ? sy->valuestring : "");
    if (cJSON_IsString(er) && er->valuestring) {
        set_ui_error(er->valuestring);
    }
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t copy_file_to(const char *src, const char *dst, bool unlink_on_fail)
{
    if (mkdir_p(dst) != ESP_OK) {
        return ESP_FAIL;
    }
    FILE *in = fopen(src, "rb");
    if (!in) {
        return ESP_FAIL;
    }
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return ESP_FAIL;
    }
    char buf[4096];
    esp_err_t err = ESP_OK;
    while (1) {
        size_t n = fread(buf, 1, sizeof(buf), in);
        if (n == 0) {
            break;
        }
        if (fwrite(buf, 1, n, out) != n) {
            err = ESP_FAIL;
            break;
        }
    }
    if (ferror(in)) {
        err = ESP_FAIL;
    }
    if (fflush(out) != 0 || fsync(fileno(out)) != 0) {
        err = ESP_FAIL;
    }
    fclose(in);
    if (fclose(out) != 0) {
        err = ESP_FAIL;
    }
    if (err != ESP_OK && unlink_on_fail) {
        unlink(dst);
    }
    return err;
}

static esp_err_t copy_file_once(const char *src, const char *dst)
{
    return copy_file_to(src, dst, true);
}

/* Source was SHA-verified by mh_update_ui_plan(); copy_file_to() already
 * checks read/write/flush errors, so a second full SHA of a copied 1.84 MB
 * font would be pure overhead. A size check catches truncation. */
static bool copy_file_once_local_ok(const char *root, const char *rel, const char *dest, size_t size)
{
    char src[UI_PATH_MAX];
    if (join2(src, sizeof(src), root, rel) != ESP_OK) {
        return false;
    }
    if (copy_file_once(src, dest) != ESP_OK) {
        return false;
    }
    struct stat st;
    return stat(dest, &st) == 0 && (size == 0 || st.st_size == (off_t)size);
}

static esp_err_t copy_verified_with_retry(const char *src, const char *dst, const char *sha, size_t size,
                                          const char *rel)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (copy_file_once(src, dst) == ESP_OK && file_matches_sha(dst, sha, size)) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "UI copy retry %s attempt %d", rel, attempt + 1);
    }
    set_corrupt_error(rel);
    return ESP_ERR_INVALID_CRC;
}

static esp_err_t write_active_json(const char *style, const char *version)
{
    char shared_ver[32] = "";
    char *sv = read_small(MINIHUB_UI_DIR "/shared/version.txt", 32);
    if (sv) {
        snprintf(shared_ver, sizeof(shared_ver), "%s", ver_norm_local(sv));
        size_t n = strlen(shared_ver);
        while (n > 0 && (shared_ver[n - 1] == '\n' || shared_ver[n - 1] == '\r')) {
            shared_ver[--n] = '\0';
        }
        free(sv);
    }
    char body[192];
    snprintf(body, sizeof(body),
             "{\"style\":\"%s\",\"version\":\"%s\",\"shared_version\":\"%s\"}\n",
             style && style[0] ? style : "",
             version ? version : "",
             shared_ver);
    esp_err_t err = write_text_sync(MINIHUB_UI_DIR "/active.json", body);
    if (err == ESP_OK && version && version[0]) {
        char line[40];
        snprintf(line, sizeof(line), "%s\n", version);
        (void)write_text_sync(MINIHUB_UI_VERSION_FILE, line);
    }
    return err;
}

static void trim_version_line(char *ver)
{
    if (!ver) {
        return;
    }
    size_t n = strlen(ver);
    while (n > 0 && (ver[n - 1] == '\n' || ver[n - 1] == '\r' || ver[n - 1] == ' ')) {
        ver[--n] = '\0';
    }
}

esp_err_t mh_update_ui_sync_active(void)
{
    char style[32];
    read_active_style(style, sizeof(style));
    char version[32] = "";
    if (style[0]) {
        char path[96];
        int wrote = snprintf(path, sizeof(path), MINIHUB_UI_DIR "/styles/%s/version.txt", style);
        if (wrote > 0 && (size_t)wrote < sizeof(path)) {
            char *raw = read_small(path, 32);
            if (raw) {
                snprintf(version, sizeof(version), "%s", ver_norm_local(raw));
                free(raw);
                trim_version_line(version);
            }
        }
    }
    if (!version[0]) {
        char *raw = read_small(MINIHUB_UI_VERSION_FILE, 32);
        if (raw) {
            snprintf(version, sizeof(version), "%s", ver_norm_local(raw));
            free(raw);
            trim_version_line(version);
        }
    }
    if (!style[0] && !version[0]) {
        return ESP_OK;
    }
    return write_active_json(style, version);
}

static esp_err_t verify_stage_manifest(cJSON **out_files)
{
    char *raw = read_small(UI_MANIFEST, 64 * 1024);
    if (!raw) {
        set_ui_error("UI 升级失败，文件损坏：manifest.json");
        return ESP_ERR_NOT_FOUND;
    }
    cJSON *root = cJSON_Parse(raw);
    free(raw);
    if (!root) {
        set_ui_error("UI 升级失败，文件损坏：manifest.json");
        return ESP_FAIL;
    }
    cJSON *files = cJSON_GetObjectItemCaseSensitive(root, "files");
    if (!cJSON_IsArray(files)) {
        cJSON_Delete(root);
        set_ui_error("UI 升级失败，文件损坏：manifest.json");
        return ESP_FAIL;
    }
    const cJSON *file = NULL;
    cJSON_ArrayForEach(file, files) {
        const cJSON *rel = cJSON_GetObjectItemCaseSensitive(file, "rel");
        const cJSON *sha = cJSON_GetObjectItemCaseSensitive(file, "sha256");
        const cJSON *size = cJSON_GetObjectItemCaseSensitive(file, "size");
        if (!cJSON_IsString(rel) || !mh_update_rel_ok(rel->valuestring)) {
            cJSON_Delete(root);
            set_ui_error("UI 升级失败，文件损坏：manifest.json");
            return ESP_FAIL;
        }
        char path[UI_PATH_MAX];
        if (join2(path, sizeof(path), UI_STAGE_DIR, rel->valuestring) != ESP_OK) {
            cJSON_Delete(root);
            set_corrupt_error(rel->valuestring);
            return ESP_ERR_INVALID_SIZE;
        }
        size_t expect = cJSON_IsNumber(size) ? (size_t)size->valuedouble : 0;
        const char *hex = (cJSON_IsString(sha) && sha->valuestring) ? sha->valuestring : "";
        if (!file_matches_sha(path, hex, expect)) {
            set_corrupt_error(rel->valuestring);
            cJSON_Delete(root);
            return ESP_ERR_INVALID_CRC;
        }
    }
    *out_files = root;
    return ESP_OK;
}

static esp_err_t copy_stage_to_ui(cJSON *manifest, const char *style)
{
    const cJSON *version = cJSON_GetObjectItemCaseSensitive(manifest, "version");
    cJSON *files = cJSON_GetObjectItemCaseSensitive(manifest, "files");
    if (rm_tree(MINIHUB_UI_DIR) != ESP_OK) {
        set_ui_error("UI 升级失败，文件损坏：/data/ui");
        return ESP_FAIL;
    }
    if (mkdir(MINIHUB_UI_DIR, 0755) != 0 && errno != EEXIST) {
        return ESP_FAIL;
    }
    const cJSON *file = NULL;
    cJSON_ArrayForEach(file, files) {
        const cJSON *rel = cJSON_GetObjectItemCaseSensitive(file, "rel");
        const cJSON *sha = cJSON_GetObjectItemCaseSensitive(file, "sha256");
        const cJSON *size = cJSON_GetObjectItemCaseSensitive(file, "size");
        char src[UI_PATH_MAX];
        char dst[UI_PATH_MAX];
        if (join2(src, sizeof(src), UI_STAGE_DIR, rel->valuestring) != ESP_OK ||
            join2(dst, sizeof(dst), MINIHUB_UI_DIR, rel->valuestring) != ESP_OK) {
            set_corrupt_error(rel->valuestring);
            return ESP_ERR_INVALID_SIZE;
        }
        size_t expect = cJSON_IsNumber(size) ? (size_t)size->valuedouble : 0;
        const char *hex = (cJSON_IsString(sha) && sha->valuestring) ? sha->valuestring : "";
        esp_err_t err = copy_verified_with_retry(src, dst, hex, expect, rel->valuestring);
        if (err != ESP_OK) {
            return err;
        }
    }
    const char *ver = (cJSON_IsString(version) && version->valuestring) ? version->valuestring : "";
    return write_active_json(style, ver);
}

esp_err_t mh_update_ui_recover(void)
{
    char state[16] = "";
    char media[8] = "";
    char style[32] = "";
    esp_err_t err = load_marker(state, sizeof(state), media, sizeof(media), style, sizeof(style));
    if (err == ESP_ERR_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        set_ui_error("UI 升级失败，文件损坏：ui_copy.json");
        return err;
    }
    char opened[8];
    err = open_media(media, opened, sizeof(opened));
    if (err != ESP_OK) {
        (void)save_marker(state, media, style, "");
        return err;
    }
    cJSON *manifest = NULL;
    err = verify_stage_manifest(&manifest);
    if (err != ESP_OK) {
        (void)save_marker(state[0] ? state : "copying", media, style, "");
        return err;
    }
    err = save_marker("copying", media, style, "");
    if (err != ESP_OK) {
        cJSON_Delete(manifest);
        return err;
    }
    err = copy_stage_to_ui(manifest, style);
    cJSON_Delete(manifest);
    if (err != ESP_OK) {
        (void)save_marker("copying", media, style, "");
        return err;
    }
    unlink(MINIHUB_UI_COPY_MARKER);
    set_ui_error("");
    ESP_LOGI(TAG, "LCD UI copy from %s finished", media);
    return ESP_OK;
}

bool mh_update_ui_is_font(const char *rel)
{
    if (!rel || !rel[0]) {
        return false;
    }
    static const char *exts[] = {".otf", ".ttf", ".woff", ".woff2"};
    size_t len = strlen(rel);
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        size_t elen = strlen(exts[i]);
        if (len >= elen && strcasecmp(rel + len - elen, exts[i]) == 0) {
            return true;
        }
    }
    return strstr(rel, "/fonts/") != NULL || strncmp(rel, "fonts/", 6) == 0;
}

static bool ui_file_match_at(const char *root, const char *rel, const char *sha, size_t size)
{
    char path[UI_PATH_MAX];
    if (join2(path, sizeof(path), root, rel) != ESP_OK) {
        return false;
    }
    return file_matches_sha(path, sha, size);
}

esp_err_t mh_update_ui_plan(const mh_update_index_t *idx, const char *chip, mh_ui_plan_t *out)
{
    if (!idx || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->all_match = true;
    size_t all_bytes = 0, all_files = 0;
    for (size_t i = 0; i < idx->nitems; i++) {
        const mh_update_item_t *item = &idx->items[i];
        if (!mh_update_ui_item_wanted(idx, item, chip)) {
            continue;
        }
        char rel[MH_UPDATE_URL_MAX];
        esp_err_t err = mh_update_ui_device_rel(item, rel, sizeof(rel));
        if (err != ESP_OK) {
            return err;
        }
        bool font = mh_update_ui_is_font(rel);
        all_bytes += item->size;
        all_files++;
        if (font) {
            out->phase2_bytes += item->size;
            out->phase2_files++;
        } else {
            out->phase1_bytes += item->size;
            out->phase1_files++;
        }
        /* Only /data/ui decides whether an update is needed; a file already
         * staged on external media still has to be copied into the manifest
         * and then into /data/ui. */
        bool match = ui_file_match_at(MINIHUB_UI_DIR, rel, item->sha256, item->size);
        if (i < MH_UPDATE_ITEM_MAX) {
            out->local_match[i] = match;
        }
        if (!match) {
            out->all_match = false;
            if (font) {
                out->font_changed = true;
            }
        }
    }
    if (out->font_changed) {
        out->phase_total = 2;
    } else {
        /* One step: even matching fonts are copied into the stage manifest. */
        out->phase_total = 1;
        out->phase1_bytes = all_bytes;
        out->phase1_files = all_files;
        out->phase2_bytes = 0;
        out->phase2_files = 0;
    }
    return ESP_OK;
}

/* Overwrite dst directly: internal storage is tight, so a .tmp sibling would
 * double the peak footprint for the largest phase 1 file. `src` was already
 * SHA/size verified in the stage tree before this call. */
static esp_err_t apply_verified_file_to_ui(const char *src, const char *rel, size_t size)
{
    char dst[UI_PATH_MAX];
    if (join2(dst, sizeof(dst), MINIHUB_UI_DIR, rel) != ESP_OK) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (copy_file_to(src, dst, false) != ESP_OK) {
        return ESP_FAIL;
    }
    struct stat st;
    return (stat(dst, &st) == 0 && (size == 0 || st.st_size == (off_t)size))
               ? ESP_OK : ESP_FAIL;
}

/* Phase 1 non-font files are small enough to land in /data/ui immediately,
 * before the 1.84 MB font finishes. active.json is left to the final staged
 * copy so the version string never claims new fonts that are not there yet. */
static esp_err_t apply_phase1_to_ui(const mh_update_index_t *idx, const char *chip,
                                    const mh_ui_plan_t *plan)
{
    for (size_t i = 0; i < idx->nitems; i++) {
        const mh_update_item_t *item = &idx->items[i];
        if (!mh_update_ui_item_wanted(idx, item, chip)) {
            continue;
        }
        char rel[MH_UPDATE_URL_MAX];
        esp_err_t err = mh_update_ui_device_rel(item, rel, sizeof(rel));
        if (err != ESP_OK) {
            return err;
        }
        if (mh_update_ui_is_font(rel) || strcmp(rel, "active.json") == 0) {
            continue;
        }
        if (i < MH_UPDATE_ITEM_MAX && plan->local_match[i]) {
            continue;
        }
        char src[UI_PATH_MAX];
        if (join2(src, sizeof(src), UI_STAGE_DIR, rel) != ESP_OK) {
            return ESP_ERR_INVALID_SIZE;
        }
        err = apply_verified_file_to_ui(src, rel, item->size);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "LCD UI step 1/2 apply failed: %s", rel);
            return err;
        }
        ESP_LOGI(TAG, "LCD UI step 1/2 applied: %s (%u B)", rel, (unsigned)item->size);
    }
    return ESP_OK;
}

/* Phase 2 font download runs concurrently with apply_phase1_to_ui(). It only
 * touches /vibe/LCD_UI and appends its rows to `files` after phase 1 rows are
 * complete; the caller joins before printing the manifest. */
typedef struct {
    const char *base;
    const mh_update_index_t *idx;
    const char *chip;
    const mh_ui_plan_t *plan;
    cJSON *files;
    esp_err_t err;
    SemaphoreHandle_t done;
} mh_ui_font_task_t;

static void mh_ui_font_task(void *arg)
{
    mh_ui_font_task_t *t = (mh_ui_font_task_t *)arg;
    t->err = ESP_OK;
    for (size_t i = 0; i < t->idx->nitems; i++) {
        const mh_update_item_t *item = &t->idx->items[i];
        if (!mh_update_ui_item_wanted(t->idx, item, t->chip)) {
            continue;
        }
        char rel[MH_UPDATE_URL_MAX];
        t->err = mh_update_ui_device_rel(item, rel, sizeof(rel));
        if (t->err != ESP_OK) {
            break;
        }
        if (!mh_update_ui_is_font(rel)) {
            continue;
        }
        char dest[UI_PATH_MAX];
        if (join2(dest, sizeof(dest), UI_STAGE_DIR, rel) != ESP_OK) {
            t->err = ESP_ERR_INVALID_SIZE;
            break;
        }
        bool need_download = true;
        if (i < MH_UPDATE_ITEM_MAX && t->plan->local_match[i]) {
            if (copy_file_once_local_ok(MINIHUB_UI_DIR, rel, dest, item->size)) {
                ESP_LOGI(TAG, "LCD UI step 2/2 file reused local: %s", rel);
                need_download = false;
            } else {
                ESP_LOGW(TAG, "LCD UI local reuse failed %s, falling back to download", rel);
            }
        } else if (file_matches_sha(dest, item->sha256, item->size)) {
            ESP_LOGI(TAG, "LCD UI step 2/2 file reused stage: %s", rel);
            need_download = false;
        }
        if (need_download) {
            char url[MH_UPDATE_URL_MAX];
            t->err = mh_update_join_url(url, sizeof(url), t->base, t->idx->base_url, item->url);
            if (t->err != ESP_OK) {
                break;
            }
            char *full = minihub_net_url_with_device_queries(url, "");
            if (!full) {
                t->err = ESP_ERR_NO_MEM;
                break;
            }
            ESP_LOGI(TAG, "LCD UI step 2/2 file: %s -> %s (%u B)",
                     item->url, dest, (unsigned)item->size);
            t->err = mh_update_download_verified(full, dest, item->sha256, item->size,
                                                 mh_update_ui_progress_cb());
            free(full);
            if (t->err != ESP_OK) {
                ESP_LOGE(TAG, "LCD UI step 2/2 file failed: %s", esp_err_to_name(t->err));
                if (t->err == ESP_ERR_INVALID_CRC || t->err == ESP_ERR_INVALID_SIZE) {
                    set_corrupt_error(rel);
                }
                break;
            }
        }
        mh_update_ui_progress_file_done(item->size);
        cJSON *row = cJSON_CreateObject();
        cJSON_AddStringToObject(row, "rel", rel);
        cJSON_AddStringToObject(row, "sha256", item->sha256 ? item->sha256 : "");
        cJSON_AddNumberToObject(row, "size", (double)item->size);
        cJSON_AddItemToArray(t->files, row);
    }
    xSemaphoreGive(t->done);
    vTaskDelete(NULL);
}

esp_err_t mh_update_ui_apply(const char *base, const mh_update_index_t *idx, const char *chip,
                             bool force, const mh_ui_plan_t *plan)
{
    const int64_t t0 = esp_timer_get_time();
    mh_ui_plan_t local_plan;
    if (!plan) {
        esp_err_t err = mh_update_ui_plan(idx, chip, &local_plan);
        if (err != ESP_OK) {
            return err;
        }
        plan = &local_plan;
    }
    set_ui_error("");
    ESP_LOGI(TAG, "LCD UI apply start (steps=%d, all_match=%d, force=%d)",
             plan->phase_total, plan->all_match ? 1 : 0, force ? 1 : 0);
    if (!force && plan->all_match) {
        ESP_LOGI(TAG, "LCD UI local files already match (%d ms)",
                 (int)((esp_timer_get_time() - t0) / 1000));
        (void)mh_update_ui_sync_active();
        return ESP_OK;
    }

    size_t new_bytes = 0;
    size_t largest = 0;
    int selected = 0;
    for (size_t i = 0; i < idx->nitems; i++) {
        const mh_update_item_t *item = &idx->items[i];
        if (!mh_update_ui_item_wanted(idx, item, chip)) {
            continue;
        }
        selected++;
        new_bytes += item->size;
        if (item->size > largest) {
            largest = item->size;
        }
    }
    if (selected == 0) {
        return ESP_OK;
    }

    const int64_t t_store = esp_timer_get_time();
    size_t total = 0, used = 0;
    esp_err_t err = minihub_store_partition_usage("storage", &total, &used);
    if (err != ESP_OK) {
        set_ui_error("UI 升级失败，读取存储 storage 失败");
        return err;
    }
    size_t free_bytes = total > used ? total - used : 0;
    size_t ui_bytes = tree_bytes(MINIHUB_UI_DIR);
    ESP_LOGI(TAG, "LCD UI storage probe done (%d ms: total=%u used=%u /data/ui=%u B)",
             (int)((esp_timer_get_time() - t_store) / 1000),
             (unsigned)total, (unsigned)used, (unsigned)ui_bytes);
    size_t floor = (size_t)CONFIG_MINIHUB_STORAGE_MIN_FREE_BYTES;
    if (free_bytes + ui_bytes < new_bytes + floor + UI_COPY_MARGIN) {
        set_ui_error("UI 升级失败，内部存储空间不足");
        ESP_LOGE(TAG, "UI needs %u B, have free %u + ui %u",
                 (unsigned)new_bytes, (unsigned)free_bytes, (unsigned)ui_bytes);
        return ESP_ERR_NO_MEM;
    }

    bool inplace = free_bytes >= largest + floor;
    ESP_LOGI(TAG, "LCD UI path: %s (free=%u B, ui=%u B, need=%u B, largest=%u B, "
             "floor=%u B, elapsed=%d ms)",
             inplace ? "in-place" : "staged", (unsigned)free_bytes, (unsigned)ui_bytes,
             (unsigned)new_bytes, (unsigned)largest, (unsigned)floor,
             (int)((esp_timer_get_time() - t0) / 1000));
    if (inplace) {
        return ESP_ERR_NOT_FINISHED; /* caller keeps the existing in-place writer */
    }

    char media[8] = "";
    err = open_media(NULL, media, sizeof(media));
    if (err != ESP_OK) {
        /* Reclaim fits, but an in-place .part does not. Without a readable
         * LittleFS medium the upgrade cannot start. */
        minihub_vibe_device_t need = minihub_vibe_media_needs_format();
        if (need != MINIHUB_VIBE_DEVICE_NONE) {
            char msg[96];
            snprintf(msg, sizeof(msg), "UI 升级失败，读取存储 %s 失败",
                     minihub_vibe_device_str(need));
            set_ui_error(msg);
            return err;
        }
        if (media[0] == '\0' || strcmp(media, "none") == 0) {
            set_ui_error("UI 升级失败，内部存储空间不足");
            return ESP_ERR_NO_MEM;
        }
        return err;
    }
    /* Keep already-verified files in the stage tree across retries: a failed
     * font download must not force a re-download of phase 1 files. Stale files
     * are ignored because verify_stage_manifest()/copy_stage_to_ui() only walk
     * the manifest written below. */
    if (mkdir(UI_STAGE_DIR, 0755) != 0 && errno != EEXIST) {
        set_ui_error("UI 升级失败，读取存储失败");
        return ESP_FAIL;
    }

    cJSON *manifest = cJSON_CreateObject();
    cJSON *files = cJSON_CreateArray();
    if (!manifest || !files) {
        cJSON_Delete(manifest);
        cJSON_Delete(files);
        return ESP_ERR_NO_MEM;
    }
    char style[32];
    read_active_style(style, sizeof(style));
    const char *version = "";
    cJSON_AddItemToObject(manifest, "files", files);

    /* Step 1: non-font files (plus all files when font is unchanged). */
    mh_update_ui_phase_begin(1, plan->phase_total, plan->phase1_bytes, plan->phase1_files);
    size_t stage_idx = 0;
    for (size_t i = 0; i < idx->nitems; i++) {
        const mh_update_item_t *item = &idx->items[i];
        if (!mh_update_ui_item_wanted(idx, item, chip)) {
            continue;
        }
        char rel[MH_UPDATE_URL_MAX];
        err = mh_update_ui_device_rel(item, rel, sizeof(rel));
        if (err != ESP_OK) {
            cJSON_Delete(manifest);
            return err;
        }
        if (plan->phase_total == 2 && mh_update_ui_is_font(rel)) {
            continue;
        }
        stage_idx++;
        if (item->version && item->version[0]) {
            version = item->version;
        }
        char dest[UI_PATH_MAX];
        if (join2(dest, sizeof(dest), UI_STAGE_DIR, rel) != ESP_OK) {
            cJSON_Delete(manifest);
            return ESP_ERR_INVALID_SIZE;
        }
        bool need_download = true;
        if (i < MH_UPDATE_ITEM_MAX && plan->local_match[i]) {
            /* Local file already matches (cached from plan): copy it into the
             * stage tree instead of downloading. */
            if (copy_file_once_local_ok(MINIHUB_UI_DIR, rel, dest, item->size)) {
                ESP_LOGI(TAG, "LCD UI step 1/%d file %u reused local: %s",
                         plan->phase_total, (unsigned)stage_idx, rel);
                need_download = false;
            } else {
                ESP_LOGW(TAG, "LCD UI local reuse failed %s, falling back to download", rel);
            }
        } else if (file_matches_sha(dest, item->sha256, item->size)) {
            /* Already downloaded to stage on a previous attempt. */
            ESP_LOGI(TAG, "LCD UI step 1/%d file %u reused stage: %s",
                     plan->phase_total, (unsigned)stage_idx, rel);
            need_download = false;
        }
        if (need_download) {
            char url[MH_UPDATE_URL_MAX];
            err = mh_update_join_url(url, sizeof(url), base, idx->base_url, item->url);
            if (err != ESP_OK) {
                cJSON_Delete(manifest);
                return err;
            }
            char *full = minihub_net_url_with_device_queries(url, "");
            if (!full) {
                cJSON_Delete(manifest);
                return ESP_ERR_NO_MEM;
            }
            ESP_LOGI(TAG, "LCD UI step 1/%d file %u: %s -> %s (%u B)",
                     plan->phase_total, (unsigned)stage_idx,
                     item->url, dest, (unsigned)item->size);
            err = mh_update_download_verified(full, dest, item->sha256, item->size,
                                              mh_update_ui_progress_cb());
            free(full);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "LCD UI step 1/%d file %u failed: %s",
                         plan->phase_total, (unsigned)stage_idx, esp_err_to_name(err));
                if (err == ESP_ERR_INVALID_CRC || err == ESP_ERR_INVALID_SIZE) {
                    set_corrupt_error(rel);
                }
                cJSON_Delete(manifest);
                return err;
            }
        }
        mh_update_ui_progress_file_done(item->size);
        cJSON *row = cJSON_CreateObject();
        cJSON_AddStringToObject(row, "rel", rel);
        cJSON_AddStringToObject(row, "sha256", item->sha256 ? item->sha256 : "");
        cJSON_AddNumberToObject(row, "size", (double)item->size);
        cJSON_AddItemToArray(files, row);
    }

    /* Step 1's non-font files land in /data/ui while the font downloads in
     * parallel. The final staged marker still triggers one whole-tree swap on
     * reboot, so the large font never has to fit into internal free space
     * alongside the old tree. */
    /* Direct overwrite needs no .tmp peak; leave 64 KiB for LittleFS block
     * rounding/metadata and keep the configured free-space floor untouched. */
    const size_t phase1_need = plan->phase1_bytes + 65536 + floor;
    const bool space_ok = free_bytes >= phase1_need;
    if (plan->phase_total == 2) {
        mh_update_ui_phase_begin(2, 2, plan->phase2_bytes, plan->phase2_files);
        mh_ui_font_task_t ft = {
            .base = base,
            .idx = idx,
            .chip = chip,
            .plan = plan,
            .files = files,
            .done = xSemaphoreCreateBinary(),
        };
        if (!ft.done) {
            cJSON_Delete(manifest);
            return ESP_ERR_NO_MEM;
        }
        if (minihub_task_create_psram(mh_ui_font_task, "lcd_ui_font", 12288, &ft, 5, nullptr)
            != pdPASS) {
            vSemaphoreDelete(ft.done);
            cJSON_Delete(manifest);
            return ESP_ERR_NO_MEM;
        }
        esp_err_t apply_err = ESP_OK;
        if (space_ok) {
            apply_err = apply_phase1_to_ui(idx, chip, plan);
        } else {
            ESP_LOGW(TAG, "LCD UI skip step 1/2 in-place apply (free=%u B < need=%u B)",
                     (unsigned)free_bytes, (unsigned)phase1_need);
        }
        xSemaphoreTake(ft.done, portMAX_DELAY);
        vSemaphoreDelete(ft.done);
        if (apply_err != ESP_OK) {
            cJSON_Delete(manifest);
            return apply_err;
        }
        if (ft.err != ESP_OK) {
            cJSON_Delete(manifest);
            return ft.err;
        }
    } else if (space_ok) {
        err = apply_phase1_to_ui(idx, chip, plan);
        if (err != ESP_OK) {
            cJSON_Delete(manifest);
            return err;
        }
    }

    const cJSON *first_ver = NULL;
    for (size_t i = 0; i < idx->nitems; i++) {
        if (mh_update_ui_item_wanted(idx, &idx->items[i], chip) && idx->items[i].version) {
            first_ver = NULL;
            version = idx->items[i].version;
            break;
        }
    }
    (void)first_ver;
    cJSON_AddStringToObject(manifest, "version", ver_norm_local(version));
    cJSON_AddStringToObject(manifest, "style", style);
    char *text = cJSON_PrintUnformatted(manifest);
    cJSON_Delete(manifest);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    err = write_text_sync(UI_MANIFEST, text);
    free(text);
    if (err != ESP_OK) {
        return err;
    }
    err = save_marker("staged", media, style, ver_norm_local(version));
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "LCD UI staged on %s — reboot to copy into %s", media, MINIHUB_UI_DIR);
    return ESP_OK;
}
