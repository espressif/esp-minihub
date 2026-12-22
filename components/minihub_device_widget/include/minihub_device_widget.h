/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * minihub_device_widget - device UI control descriptor registry (runtime-loaded).
 *
 * The build stages the source tables model/devices.csv and model/parameters.csv
 * into the storage image at /data/config/{devices,parameters}.csv. load() joins
 * those two files into the in-memory flat registry. The joined result is not
 * written back. Optional CONFIG_MINIHUB_DW_EMBEDDED_CSV also compiles the
 * joined catalog into the app as a fallback when the source join fails.
 * REST PUT merges an uploaded source table by primary key. A leftover flat
 * registry from older firmware (header `device,parameter,style,...`) still
 * loads until a source-table upload replaces it.
 *
 * Data flow:
 *   - Device reports / transport use the technical `parameter` id
 *     (e.g. "on_off" -> thread.light.on_off).
 *   - A report/control message envelope carries `seq` (message sequence / dedup
 *     id) as its FIRST field; the address is the path thread.<device>.<parameter>.
 *   - UI display and rule-editor parameter pickers use the human `label`
 *     (e.g. "电源"). The catalog offers EVERY parameter of the type - whether a
 *     control is actually shown is a property of the registered point
 *     (props.visible), so the UI intersects this catalog with the live points.
 *   - Device-class icons are NOT in the firmware: they live in storage under
 *     /data/images/devices and are resolved at render time by
 *     minihub_device_widget_image_name(). Parameter controls are CSS (Web) and
 *     LVGL widgets (LCD), not per-parameter icon files.
 *
 * Generated outputs under build/ are never edited by hand. Edit the model CSVs
 * and rebuild for a factory image, or PUT the source tables on a running device.
 */
#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <esp_err.h>
#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Icon directory on the `storage` LittleFS partition.
 *
 * SVGs are staged at build time and are not linked into the firmware.
 * Overridable for host builds and tests.
 */
#ifndef MINIHUB_DW_IMAGES_DIR
#define MINIHUB_DW_IMAGES_DIR "/data/images"
#endif

/**
 * @brief Subdirectory of device-class icons, `<device>.svg`.
 */
#define MINIHUB_DW_IMAGES_DEVICES_SUBDIR    "devices"

/**
 * @brief Device-type source table staged into the storage image.
 *
 * Older firmware stored the joined flat registry at this path. load() still
 * accepts that leftover file when the source-table join fails.
 */
#ifndef MINIHUB_DW_CSV_PATH
#define MINIHUB_DW_CSV_PATH "/data/config/devices.csv"
#endif

/**
 * @brief Path of the global parameter catalog source table (source format).
 */
#ifndef MINIHUB_DW_PARAMETERS_PATH
#define MINIHUB_DW_PARAMETERS_PATH "/data/config/parameters.csv"
#endif

/**
 * @brief Staging file for a `PUT /api/dev/catalog/devices.csv` upload.
 */
#ifndef MINIHUB_DW_CSV_TEMP_PATH
#define MINIHUB_DW_CSV_TEMP_PATH "/data/config/devices_temp.csv"
#endif

/**
 * @brief Staging file for a `PUT /api/dev/catalog/parameters.csv` upload.
 */
#ifndef MINIHUB_DW_PARAMETERS_TEMP_PATH
#define MINIHUB_DW_PARAMETERS_TEMP_PATH "/data/config/parameters_temp.csv"
#endif

/**
 * @brief Landing directory for OTA assets published under `model/`.
 *
 * OTA stages an incoming `model/devices.csv` or `model/parameters.csv` here,
 * then merges that source table into `/data/config/{devices,parameters}.csv`.
 */
#ifndef MINIHUB_DW_MODEL_DIR
#define MINIHUB_DW_MODEL_DIR "/data/config/model"
#endif

/**
 * @brief Stored `devices.csv` model file.
 */
#define MINIHUB_DW_MODEL_DEVICES_PATH    MINIHUB_DW_MODEL_DIR "/devices.csv"

/**
 * @brief Stored `parameters.csv` model file.
 */
#define MINIHUB_DW_MODEL_PARAMETERS_PATH MINIHUB_DW_MODEL_DIR "/parameters.csv"

/**
 * @brief Capacity of a model-path buffer, including the NUL.
 */
#define MINIHUB_DW_MODEL_PATH_MAX        128

/**
 * @brief Smallest buffer that holds a resolved icon path, including the NUL.
 *
 * The path is `<subdir>/<name>` relative to `MINIHUB_DW_IMAGES_DIR`.
 */
#define MINIHUB_DW_IMAGE_PATH_MAX 96

/**
 * @brief Alias of `MINIHUB_DW_IMAGES_DIR`.
 */
#define MINIHUB_IMAGES_DIR        MINIHUB_DW_IMAGES_DIR

/**
 * @brief Web console prefix mapped onto `MINIHUB_DW_IMAGES_DIR` by `GET /img/<name>`.
 */
#define MINIHUB_IMAGES_URI_PREFIX "/img/"

/**
 * @brief One `(device, parameter)` row from the flat registry.
 *
 * @note
 *     - The private `dw_entry_t` in `minihub_device_widget.c` must keep this
 *       field order and size. The loader reinterprets that type as this one.
 *     - There is no `visible` member. Whether a control is shown is
 *       `props.visible` on the registered point.
 *     - There is no protocol member. The transport prefix belongs to device
 *       registration, not to this catalog.
 */
typedef struct {
    const char *device;       /*!< Device type id, for example `light`. */
    const char *parameter;    /*!< Technical id, for example `on_off`. */
    const char *label;        /*!< Display name, for example "电源". */
    const char *style_json;   /*!< Widget descriptor and CSS JSON. */
    const char *device_image; /*!< Optional device-class icon override. */
                              /*!< Repeated on every row of the type. */
                              /*!< Prefer `minihub_device_widget_device_t.image`. */
    const char *primary_param; /*!< Parameter that summarises the type. */
                               /*!< Repeated on every row of the type. */
                               /*!< Prefer `minihub_device_widget_device_t.primary_param`. */
} minihub_device_widget_entry_t;

/**
 * @brief Every parameter that belongs to one device type.
 *
 * @note There is no protocol member. Resolve a control with
 *       `minihub_point_resolve_by_type_param()` instead of storing a transport
 *       prefix here.
 */
typedef struct {
    const char *device;                        /*!< Device type id. */
    const minihub_device_widget_entry_t *entries; /*!< Parameter rows for `device`. */
    size_t count;                              /*!< Number of `entries`. */
    const char *image;                         /*!< Device-class icon file name. */
                                               /*!< Overrides `devices/<device>.svg`. */
    const char *primary_param;                 /*!< Parameter that summarises the type. */
                                               /*!< `devices.csv` owns it; `entries` is */
                                               /*!< sorted by name, so position is not it. */
                                               /*!< Empty when the type declares none. */
} minihub_device_widget_device_t;

/**
 * @brief Load the registry from `MINIHUB_DW_CSV_PATH`.
 *
 * Call once after LittleFS is mounted. Joins the staged source tables. A
 * leftover flat registry still loads. With CONFIG_MINIHUB_DW_EMBEDDED_CSV, a
 * failed join falls back to the compiled-in copy and does not overwrite the
 * source tables. A later call without `minihub_device_widget_free()` does not
 * reload.
 *
 * @return
 *     - ESP_OK: The registry is loaded.
 *     - ESP_ERR_INVALID_ARG: The on-disk CSV and the embedded CSV are unusable
 *       or have no usable row.
 *     - ESP_ERR_NO_MEM: Neither table could be allocated.
 */
esp_err_t minihub_device_widget_init(void);

/**
 * @brief Replace the registry with the table parsed from `path`.
 *
 * @param path CSV file to load.
 *
 * @return
 *     - ESP_OK: The parsed table is now serving.
 *     - ESP_ERR_NOT_FOUND: `path` could not be read.
 *     - ESP_ERR_INVALID_ARG: The CSV text is unusable or has no usable row.
 *     - ESP_ERR_NO_MEM: The table could not be allocated.
 */
esp_err_t minihub_device_widget_load(const char *path);

/**
 * @brief Reload from `path`, or from `MINIHUB_DW_CSV_PATH` when `path` is NULL.
 *
 * The replacement is parsed before it is published, so a broken CSV does not
 * clear the table that concurrent readers are using. With the optional embedded
 * fallback enabled, a failed reload re-seeds from it; otherwise the previous
 * table stays up.
 *
 * @param path CSV file to load. NULL selects `MINIHUB_DW_CSV_PATH`.
 *
 * @return
 *     - ESP_OK: The replacement, the re-seeded file, or the embedded registry
 *       is now serving.
 *     - ESP_ERR_INVALID_ARG: The requested CSV and the embedded CSV have no
 *       usable row.
 *     - ESP_ERR_NO_MEM: Neither table could be allocated.
 */
esp_err_t minihub_device_widget_reload(const char *path);

/**
 * @brief Release the active and retired registry snapshots.
 */
void minihub_device_widget_free(void);


/**
 * @brief Join the two source tables into flat registry CSV text.
 *
 * Reads the device table and the parameter table (source format), validates
 * both, and produces the flat `device,parameter,style,...` CSV text that
 * `minihub_device_widget_load()` parses. Pass NULL paths for the runtime
 * defaults; host tests may pass fixture paths.
 *
 * @param dev_path Device table path, or NULL for MINIHUB_DW_CSV_PATH.
 * @param par_path Parameter table path, or NULL for MINIHUB_DW_PARAMETERS_PATH.
 * @param out_text Receives the flat CSV text; caller frees it.
 * @param errbuf Optional failure message.
 * @param errbuf_len Size of `errbuf`.
 * @return ESP_OK, ESP_ERR_NOT_FOUND, ESP_ERR_INVALID_ARG, ESP_ERR_NO_MEM, or ESP_FAIL.
 */
esp_err_t minihub_device_widget_join_model(const char *dev_path, const char *par_path,
                                           char **out_text, char *errbuf, size_t errbuf_len);

/**
 * @brief Read one source table (`devices.csv` or `parameters.csv`).
 *
 * @param parameters false = devices.csv, true = parameters.csv.
 * @param out Receives the file text; caller frees it.
 * @param out_len Receives the byte length (excluding NUL).
 * @return ESP_OK, ESP_ERR_NOT_FOUND, ESP_ERR_NO_MEM, or ESP_FAIL.
 */
esp_err_t minihub_device_widget_get_source(bool parameters, char **out, size_t *out_len);

/**
 * @brief Merge an uploaded source table by its primary key.
 *
 * The upload is written to the matching temp file, validated, then merged into
 * the source table keyed by `device_id` (devices.csv) or `parameter`
 * (parameters.csv). Rows with an empty key are skipped; a key that already
 * exists replaces that row, otherwise the row is appended. Rows not in the
 * upload are kept. Written via `.tmp` + rename; the caller should reload().
 *
 * @param parameters false = devices.csv, true = parameters.csv.
 * @param data CSV body (RFC4180, source columns).
 * @param len Size of `data` (max 128 KiB).
 * @param added Optional count of appended rows.
 * @param updated Optional count of replaced rows.
 * @param skipped Optional count of skipped rows.
 * @param errbuf Optional failure message.
 * @param errbuf_len Size of `errbuf`.
 * @return ESP_OK, ESP_ERR_INVALID_ARG/SIZE, ESP_ERR_NO_MEM, or ESP_FAIL.
 */
esp_err_t minihub_device_widget_merge_source(bool parameters, const void *data, size_t len,
                                             size_t *added, size_t *updated, size_t *skipped,
                                             char *errbuf, size_t errbuf_len);

/**
 * @brief Delete one source table and its temp file.
 *
 * Does not reload; the caller decides. With the embedded fallback enabled a
 * later load() recovers from the compiled-in flat registry.
 *
 * @param parameters false = devices.csv, true = parameters.csv.
 * @return ESP_OK, or ESP_ERR_INVALID_STATE if unlink failed for a reason other
 *         than ENOENT.
 */
esp_err_t minihub_device_widget_delete_source(bool parameters);

/**
 * @brief Look up one device type in the loaded registry.
 *
 * The pointer refers into the registry. A reload keeps the superseded
 * snapshot alive, so the pointer stays valid at least until the next
 * successful reload. Do not cache it across a reload.
 *
 * @param device Device type id.
 *
 * @return The device, or NULL when `device` is NULL or unknown.
 */
const minihub_device_widget_device_t *
minihub_device_widget_get(const char *device);

/**
 * @brief Fetch the device-class icon for one device type.
 *
 * Weak symbol. `minihub_update` writes `devices/<device_id>.svg` under
 * `MINIHUB_DW_IMAGES_DIR`. The stub is used when that component is not linked.
 * A file that is already present is left in place.
 *
 * @param base_url Deploy root. NULL or empty uses the configured store URL.
 * @param device_id Device type id. Letters, digits, `_`, and `-`, shorter
 *                  than 64 characters.
 *
 * @return
 *     - ESP_OK: The icon is already present or was downloaded.
 *     - ESP_ERR_INVALID_STATE: `base_url` is empty and no store URL is set.
 *     - ESP_ERR_INVALID_ARG: `device_id` is missing or not a type token.
 *     - ESP_ERR_INVALID_SIZE: The request or destination path does not fit.
 *     - ESP_ERR_NO_MEM: The download could not allocate.
 *     - ESP_FAIL: The server response was not HTTP 200, including a missing
 *       icon.
 *     - ESP_ERR_NOT_SUPPORTED: No fetcher is linked.
 */
esp_err_t minihub_dw_cloud_fetch_default(const char *base_url, const char *device_id);

/**
 * @brief Look up a device type, fetching its icon when the local table misses.
 *
 * A previous `ESP_ERR_NOT_FOUND` from the fetcher is not requested again.
 * Other fetch errors are not cached. The icon fetch does not insert the type
 * into the registry.
 *
 * @param base_url Deploy root passed to `minihub_dw_cloud_fetch_default()`.
 *                 NULL or empty uses the configured store URL.
 * @param device Device type id.
 *
 * @return The registry entry when the type is known locally, otherwise NULL.
 */
const minihub_device_widget_device_t *
minihub_device_widget_get_or_fetch(const char *base_url, const char *device);

/**
 * @brief Return one loaded device type by index.
 *
 * The pointer lifetime matches `minihub_device_widget_get()`.
 *
 * @param index Index in the loaded device list.
 *
 * @return The device at `index`, or NULL when `index` is out of range.
 */
const minihub_device_widget_device_t *
minihub_device_widget_device_at(size_t index);

/**
 * @brief Look up one `(device, parameter)` row.
 *
 * The pointer lifetime matches `minihub_device_widget_get()`.
 *
 * @param device Device type id.
 * @param parameter Technical parameter id.
 *
 * @return The row, or NULL when either argument is NULL or the row is absent.
 */
const minihub_device_widget_entry_t *
minihub_device_widget_find(const char *device, const char *parameter);

/**
 * @brief Count the device types in the loaded table.
 *
 * @return Device type count.
 */
size_t minihub_device_widget_device_count(void);

/**
 * @brief Count the parameter rows in the loaded table.
 *
 * @return Parameter row count.
 */
size_t minihub_device_widget_entry_count(void);

/**
 * @brief Build a caller-owned object of every parameter in `parameters.csv`.
 *
 * The Web console and LCD use this map when a device type is absent from
 * `devices.csv`, so the control still has a label and widget. A missing
 * `lang` key uses `zh`.
 *
 * @param lang Language key in each parameter's `labels` object.
 *
 * @return
 *     - cJSON object: Caller-owned map keyed by parameter name. Empty when
 *       `parameters.csv` is missing, unreadable, or not a CSV.
 *     - NULL: The object could not be created.
 */
cJSON *minihub_device_widget_global_params_json(const char *lang);

/**
 * @brief Write the transport key for one `(device, parameter)` pair.
 *
 * The catalog has no protocol. Pass the transport as `prefix`. A control
 * command resolves the registered point with
 * `minihub_point_resolve_by_type_param()` rather than with this key.
 *
 * @param prefix Transport prefix. NULL or empty writes `device.parameter`.
 * @param device Device type id.
 * @param parameter Technical parameter id.
 * @param buf Destination.
 * @param size Size of `buf`, including the NUL.
 *
 * @return `buf`, or NULL when an argument is missing or the key does not fit.
 */
char *minihub_device_widget_path(const char *prefix,
                                 const char *device,
                                 const char *parameter,
                                 char *buf, size_t size);

/**
 * @brief Write a report or control payload for one `(device, parameter)` pair.
 *
 * `seq` is the first key, then `device`, `parameter`, and `value`. Example:
 * `{"seq":12,"device":"light","parameter":"on_off","value":true}`.
 * The transport address is not part of the payload. The caller resolves
 * `<protocol>.<device>` and applies `parameter` inside that point's
 * `props.params`.
 *
 * @param seq Message sequence used for deduplication.
 * @param device Device type id.
 * @param parameter Technical parameter id.
 * @param value_json JSON text placed at `value`. NULL or empty is inserted as
 *                   an empty string.
 * @param buf Destination.
 * @param size Size of `buf`, including the NUL.
 *
 * @return `buf`, or NULL when a required argument is missing or the payload
 *         does not fit.
 */
char *minihub_device_widget_report_payload(uint32_t seq,
                                           const char *device,
                                           const char *parameter,
                                           const char *value_json,
                                           char *buf, size_t size);

/**
 * @brief Resolve a device-class icon path relative to `MINIHUB_DW_IMAGES_DIR`.
 *
 * Under `devices/`, the first existing candidate wins:
 *     1. The device `image` column, reduced to its basename.
 *     2. `<device>.svg`.
 *
 * A candidate is used only when that file exists; there is no compiled-in
 * fallback. A `-` in the device id maps to `_` in the file name. Parameter
 * controls are CSS (Web) / LVGL (LCD) widgets, not icon files.
 *
 * @param device Device type id.
 * @param buf Destination. Use at least `MINIHUB_DW_IMAGE_PATH_MAX` bytes.
 * @param size Size of `buf`, including the NUL.
 *
 * @return `buf`, or NULL when `device` or `buf` is missing, no candidate
 *         exists, or the path does not fit.
 */
char *minihub_device_widget_image_name(const char *device,
                                       char *buf, size_t size);

#ifdef __cplusplus
}
#endif
