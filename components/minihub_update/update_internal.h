/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "minihub_update.h"

#define MH_UPDATE_ITEM_MAX  192
#define MH_UPDATE_INDEX_MAX (256 * 1024)
#define MH_UPDATE_URL_MAX   512
/** Overall budget for one minihub_update_apply() / apply_force() run. */
#define MH_UPDATE_TOTAL_TIMEOUT_MS (5 * 60 * 1000)
/** Fresh TCP/TLS connections attempted per file before giving up. */
#define MH_UPDATE_DL_ATTEMPTS      3
/** Per-operation idle timeout; clamped to the remaining overall budget. */
#define MH_UPDATE_HTTP_IDLE_MS     30000

typedef struct {
    char *id;
    char *name;
    char *version;
    char *url;
    char *sha256;
    char *type;
    char *release_note;
    char **targets;
    size_t ntargets;
    char **boards;
    size_t nboards;
    size_t size;
} mh_update_item_t;

typedef struct {
    char *schema;
    char *kind;
    char *base_url;
    mh_update_item_t *items;
    size_t nitems;
} mh_update_index_t;

void mh_update_index_free(mh_update_index_t *idx);
esp_err_t mh_update_parse_document(const char *json, size_t len, bool firmware_array,
                                   mh_update_index_t *out);

esp_err_t mh_update_http_get(const char *url, char **body, size_t *len, size_t max_len);
/** Arm / clear the overall deadline for an apply run (0 = no deadline). */
void mh_update_deadline_begin(void);
void mh_update_deadline_end(void);
/** Clamp a per-operation timeout to the remaining budget; 0 means expired. */
int mh_update_deadline_clamp(int timeout_ms);
/** Remaining budget in ms, or -1 when no deadline is armed. */
int mh_update_deadline_remain_ms(void);
/** Optional byte-level progress hook for one file download. */
typedef void (*mh_update_download_progress_fn)(size_t file_done, size_t file_total);
esp_err_t mh_update_download_verified(const char *url, const char *dest,
                                      const char *expect_sha, size_t expect_size,
                                      mh_update_download_progress_fn progress);
/** Progress hook used only by an active LCD UI apply, NULL otherwise. */
mh_update_download_progress_fn mh_update_ui_progress_cb(void);
esp_err_t mh_update_sha256_file(const char *path, char hex[65], size_t *size_out);
bool mh_update_target_match(const mh_update_item_t *item, const char *chip);
/** True when item has no boards list, or lists board / * / ALL. */
bool mh_update_board_match(const mh_update_item_t *item, const char *board);
int mh_update_version_cmp(const char *a, const char *b);
esp_err_t mh_update_join_url(char *out, size_t out_len, const char *origin,
                             const char *index_base, const char *rel);
bool mh_update_rel_ok(const char *rel);

/** Map a GET /api/ui item onto a path relative to /data/ui. */
esp_err_t mh_update_ui_device_rel(const mh_update_item_t *item, char *out, size_t n);
/** Active UI style from /data/ui/active.json; empty string when unknown. */
void mh_update_ui_active_style(char *out, size_t n);
bool mh_update_ui_item_wanted(const mh_update_index_t *idx, const mh_update_item_t *item,
                              const char *chip);
/** True for font assets (shared/fonts path or .otf/.ttf/.woff extension), phase 2. */
bool mh_update_ui_is_font(const char *rel);

/** Upgrade plan computed once right after fetching /api/ui. */
typedef struct {
    bool all_match;       /* every wanted file already matches /data/ui */
    bool font_changed;    /* at least one wanted font differs from local */
    int phase_total;      /* 1 (non-font only) or 2 (non-font + font) */
    size_t phase1_bytes;  /* all wanted non-font bytes */
    size_t phase1_files;
    size_t phase2_bytes;  /* all wanted font bytes */
    size_t phase2_files;
    /** Cached /data/ui match per idx->items[i], so the 1.84 MB font is
     *  hashed once per upgrade instead of once per pass. */
    bool local_match[MH_UPDATE_ITEM_MAX];
} mh_ui_plan_t;

esp_err_t mh_update_ui_plan(const mh_update_index_t *idx, const char *chip, mh_ui_plan_t *out);
/** Install UI progress state for the plan; step 1 becomes active. */
void mh_update_ui_progress_init(const mh_ui_plan_t *plan);
/** Switch to phase `phase` (1 or 2) and reset per-phase byte accounting. */
void mh_update_ui_phase_begin(int phase, int total, size_t bytes, size_t files);
esp_err_t mh_update_ui_apply(const char *base, const mh_update_index_t *idx, const char *chip,
                             bool force, const mh_ui_plan_t *plan);
/** Set the human-readable UI error surfaced by minihub_update_copy_ui_error(). */
void mh_update_ui_set_error(const char *text);
/** After an in-place write, stamp active.json from the files now on /data/ui. */
esp_err_t mh_update_ui_sync_active(void);
/** Finish a staged UI copy. Safe to call when no marker exists. */
esp_err_t mh_update_ui_recover(void);
void mh_update_ui_copy_error(char *out, size_t n);
bool mh_update_ui_marker_media(char *out, size_t n);
/** Percentage: 0..99 while downloading, 100 when installing, -1 when idle. */
int minihub_update_ui_progress(void);
/** Advance the UI download accounting by the last verified/renamed file. */
void mh_update_ui_progress_file_done(size_t file_size);
