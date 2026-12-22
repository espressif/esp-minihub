/*
 * SPDX-FileCopyrightText: 2026 MiniHub Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Join the staged source tables devices.csv + parameters.csv into the in-memory
 * flat registry. The joined text is not written back to storage.
 * Mirrors tools/gen_device_widget.py build_runtime_entries / emit_csv (no services).
 */
#include "minihub_device_widget.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_log.h"

#include "dw_internal.h"


#define DW_MODEL_MAX_BYTES (128 * 1024)
#define DW_CSV_MAX_ROWS 256


typedef struct {
    char **fields;
    int ncols;
} dw_csv_row_t;

typedef struct {
    dw_csv_row_t *rows;
    int nrows;
    char **header;
    int ncols;
} dw_csv_table_t;

static void dw_err(char *errbuf, size_t errbuf_len, const char *msg)
{
    if (errbuf && errbuf_len) {
        snprintf(errbuf, errbuf_len, "%s", msg ? msg : "error");
    }
}


static void dw_csv_row_free(dw_csv_row_t *r)
{
    if (!r || !r->fields) {
        return;
    }
    for (int i = 0; i < r->ncols; i++) {
        free(r->fields[i]);
    }
    free(r->fields);
    r->fields = NULL;
    r->ncols = 0;
}

static void dw_csv_table_free(dw_csv_table_t *t)
{
    if (!t) {
        return;
    }
    if (t->header) {
        for (int i = 0; i < t->ncols; i++) {
            free(t->header[i]);
        }
        free(t->header);
    }
    if (t->rows) {
        for (int i = 0; i < t->nrows; i++) {
            dw_csv_row_free(&t->rows[i]);
        }
        free(t->rows);
    }
    memset(t, 0, sizeof(*t));
}

/* Parse one RFC4180-ish row; returns field count, -1 EOF, -2 OOM/error. */
static int dw_csv_parse_row(const char **cursor, char ***out_fields, int *out_n)
{
    const char *p = *cursor;
    *out_fields = NULL;
    *out_n = 0;
    if (*p == '\0') {
        return -1;
    }

    char **fields = NULL;
    int n = 0, cap = 0;
    char *fb = malloc(128);
    size_t fcap = 128, flen = 0;
    if (!fb) {
        return -2;
    }
    bool inq = false;

    for (;;) {
        char c = *p;
        if (c == '\0' || (!inq && (c == '\n' || c == '\r'))) {
            /* emit last field */
            char *cell = malloc(flen + 1);
            if (!cell) {
                goto oom;
            }
            memcpy(cell, fb, flen);
            cell[flen] = '\0';
            if (n == cap) {
                int nc = cap ? cap * 2 : 8;
                char **nf = realloc(fields, (size_t)nc * sizeof(*nf));
                if (!nf) {
                    free(cell);
                    goto oom;
                }
                fields = nf;
                cap = nc;
            }
            fields[n++] = cell;
            if (c == '\r' && p[1] == '\n') {
                p += 2;
            } else if (c != '\0') {
                p++;
            }
            free(fb);
            *cursor = p;
            *out_fields = fields;
            *out_n = n;
            return n;
        }
        if (c == '"') {
            if (inq && p[1] == '"') {
                if (flen + 1 >= fcap) {
                    char *nb = realloc(fb, fcap * 2);
                    if (!nb) {
                        goto oom;
                    }
                    fb = nb;
                    fcap *= 2;
                }
                fb[flen++] = '"';
                p += 2;
                continue;
            }
            inq = !inq;
            p++;
            continue;
        }
        if (!inq && c == ',') {
            char *cell = malloc(flen + 1);
            if (!cell) {
                goto oom;
            }
            memcpy(cell, fb, flen);
            cell[flen] = '\0';
            if (n == cap) {
                int nc = cap ? cap * 2 : 8;
                char **nf = realloc(fields, (size_t)nc * sizeof(*nf));
                if (!nf) {
                    free(cell);
                    goto oom;
                }
                fields = nf;
                cap = nc;
            }
            fields[n++] = cell;
            flen = 0;
            p++;
            continue;
        }
        if (flen + 1 >= fcap) {
            char *nb = realloc(fb, fcap * 2);
            if (!nb) {
                goto oom;
            }
            fb = nb;
            fcap *= 2;
        }
        fb[flen++] = c;
        p++;
    }

oom:
    free(fb);
    if (fields) {
        for (int i = 0; i < n; i++) {
            free(fields[i]);
        }
        free(fields);
    }
    return -2;
}

static esp_err_t dw_csv_parse_table(const char *text, size_t len, dw_csv_table_t *out,
                                    char *errbuf, size_t errbuf_len)
{
    memset(out, 0, sizeof(*out));
    if (!text || len == 0) {
        dw_err(errbuf, errbuf_len, "empty csv");
        return ESP_ERR_INVALID_ARG;
    }
    /* Ensure NUL-terminated working copy */
    char *buf = malloc(len + 1);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(buf, text, len);
    buf[len] = '\0';

    const char *cur = buf;
    char **hdr = NULL;
    int nh = 0;
    int rc = dw_csv_parse_row(&cur, &hdr, &nh);
    if (rc < 0) {
        free(buf);
        dw_err(errbuf, errbuf_len, rc == -2 ? "oom" : "missing header");
        return rc == -2 ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG;
    }
    if (nh > DW_CSV_MAX_COLS) {
        for (int i = 0; i < nh; i++) {
            free(hdr[i]);
        }
        free(hdr);
        free(buf);
        dw_err(errbuf, errbuf_len, "too many columns");
        return ESP_ERR_INVALID_ARG;
    }
    out->header = hdr;
    out->ncols = nh;

    dw_csv_row_t *rows = NULL;
    int nrows = 0, rcap = 0;
    while (*cur) {
        char **fields = NULL;
        int nf = 0;
        rc = dw_csv_parse_row(&cur, &fields, &nf);
        if (rc == -1) {
            break;
        }
        if (rc == -2) {
            for (int i = 0; i < nrows; i++) {
                dw_csv_row_free(&rows[i]);
            }
            free(rows);
            dw_csv_table_free(out);
            free(buf);
            return ESP_ERR_NO_MEM;
        }
        /* skip blank lines */
        if (nf == 1 && fields[0] && fields[0][0] == '\0') {
            free(fields[0]);
            free(fields);
            continue;
        }
        if (nrows >= DW_CSV_MAX_ROWS) {
            for (int i = 0; i < nf; i++) {
                free(fields[i]);
            }
            free(fields);
            for (int i = 0; i < nrows; i++) {
                dw_csv_row_free(&rows[i]);
            }
            free(rows);
            dw_csv_table_free(out);
            free(buf);
            dw_err(errbuf, errbuf_len, "too many rows");
            return ESP_ERR_INVALID_ARG;
        }
        if (nrows == rcap) {
            int nc = rcap ? rcap * 2 : 8;
            dw_csv_row_t *nr = realloc(rows, (size_t)nc * sizeof(*nr));
            if (!nr) {
                for (int i = 0; i < nf; i++) {
                    free(fields[i]);
                }
                free(fields);
                for (int i = 0; i < nrows; i++) {
                    dw_csv_row_free(&rows[i]);
                }
                free(rows);
                dw_csv_table_free(out);
                free(buf);
                return ESP_ERR_NO_MEM;
            }
            rows = nr;
            rcap = nc;
        }
        rows[nrows].fields = fields;
        rows[nrows].ncols = nf;
        nrows++;
    }
    out->rows = rows;
    out->nrows = nrows;
    free(buf);
    return ESP_OK;
}

static int dw_col_index(const dw_csv_table_t *t, const char *name)
{
    for (int i = 0; i < t->ncols; i++) {
        if (t->header[i] && strcasecmp(t->header[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

static const char *dw_cell(const dw_csv_table_t *t, int row, int col)
{
    if (row < 0 || row >= t->nrows || col < 0) {
        return "";
    }
    const dw_csv_row_t *r = &t->rows[row];
    if (col >= r->ncols || !r->fields[col]) {
        return "";
    }
    return r->fields[col];
}


static esp_err_t dw_mkdir_p(const char *dir)
{
    char tmp[MINIHUB_DW_MODEL_PATH_MAX];
    size_t n = strnlen(dir, sizeof(tmp) - 1);
    if (n == 0 || n >= sizeof(tmp)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(tmp, dir, n);
    tmp[n] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
            struct stat st;
            if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
                return ESP_FAIL;
            }
        }
        *p = '/';
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        struct stat st;
        if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static esp_err_t dw_write_file(const char *path, const void *data, size_t len)
{
    char dir[MINIHUB_DW_MODEL_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        if (dw_mkdir_p(dir) != ESP_OK) {
            return ESP_FAIL;
        }
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        unlink(path);
        return ESP_FAIL;
    }
    fclose(f);
    return ESP_OK;
}

static esp_err_t dw_read_file(const char *path, char **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return ESP_FAIL;
    }
    long sz = ftell(f);
    if (sz < 0 || (size_t)sz > DW_MODEL_MAX_BYTES) {
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return ESP_FAIL;
    }
    fclose(f);
    buf[sz] = '\0';
    *out = buf;
    *out_len = (size_t)sz;
    return ESP_OK;
}

static void dw_csv_write_field(FILE *f, const char *s, bool force_quote)
{
    if (!s) {
        s = "";
    }
    bool need = force_quote;
    if (!need) {
        for (const char *p = s; *p; p++) {
            if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r') {
                need = true;
                break;
            }
        }
    }
    if (!need) {
        fputs(s, f);
        return;
    }
    fputc('"', f);
    for (const char *p = s; *p; p++) {
        if (*p == '"') {
            fputc('"', f);
        }
        fputc(*p, f);
    }
    fputc('"', f);
}

/* parameters.csv columns the flattener reads, resolved by header name once per
 * load. Named fields on purpose: the previous int p_cols[14] + slot magic in
 * dw_build_style meant adding a column shifted every index and silently read
 * the neighbouring cell instead of failing. */
/* ---- model CSV validation + flattener (runtime join) ---- */

static const char *const CLOSED_UI[] = {
    "ui.toggle", "ui.slider", "ui.dropdown", "ui.text", "ui.hidden", "ui.button",
};
/* Deprecated aliases still accepted (same as gen_device_widget.py). */
static const char *const UI_ALIAS[] = {
    "ui.hue-slider", "ui.hue-circle",
};

/* Only columns the runtime cannot work without are required. Everything else
 * is looked up by name at use time (dw_col_index) and an absent column simply
 * reads as empty (dw_cell), so new/removed columns need no change here. */
static const char *const DEVICE_REQ_COLS[] = {
    "device_id", "parameters",
};
static const char *const PARAM_REQ_COLS[] = {
    "parameter", "label_zh",
};

static void dw_errf(char *errbuf, size_t errbuf_len, const char *fmt, ...)
{
    if (!errbuf || !errbuf_len) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(errbuf, errbuf_len, fmt, ap);
    va_end(ap);
}

static bool dw_ui_ok(const char *ui)
{
    if (!ui || !ui[0]) {
        return true; /* empty allowed; widget falls back to text */
    }
    for (size_t i = 0; i < sizeof(CLOSED_UI) / sizeof(CLOSED_UI[0]); i++) {
        if (strcmp(ui, CLOSED_UI[i]) == 0) {
            return true;
        }
    }
    for (size_t i = 0; i < sizeof(UI_ALIAS) / sizeof(UI_ALIAS[0]); i++) {
        if (strcmp(ui, UI_ALIAS[i]) == 0) {
            return true;
        }
    }
    return false;
}

static const char *dw_ui_to_widget(const char *ui)
{
    if (!ui || !ui[0]) {
        return "text";
    }
    if (strcmp(ui, "ui.toggle") == 0) {
        return "toggle";
    }
    if (strcmp(ui, "ui.slider") == 0 || strcmp(ui, "ui.hue-slider") == 0 ||
        strcmp(ui, "ui.hue-circle") == 0) {
        return "slider";
    }
    if (strcmp(ui, "ui.dropdown") == 0) {
        return "dropdown";
    }
    if (strcmp(ui, "ui.text") == 0) {
        return "text";
    }
    if (strcmp(ui, "ui.hidden") == 0) {
        return "hidden";
    }
    if (strncmp(ui, "ui.", 3) == 0) {
        return ui + 3; /* best-effort */
    }
    return "text";
}


static esp_err_t dw_require_cols(const dw_csv_table_t *t, const char *const *cols, size_t n,
                                 const char *where, char *errbuf, size_t errbuf_len)
{
    for (size_t i = 0; i < n; i++) {
        if (dw_col_index(t, cols[i]) < 0) {
            dw_errf(errbuf, errbuf_len, "%s: missing column '%s'", where, cols[i]);
            return ESP_ERR_INVALID_ARG;
        }
    }
    return ESP_OK;
}

static void dw_trim_inplace(char *s)
{
    if (!s) {
        return;
    }
    char *start = s;
    while (*start == ' ' || *start == '\t') {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}


/* parameters.csv columns the flattener reads, resolved by header name once per
 * load. Named fields on purpose: the previous int p_cols[14] + slot magic in
 * dw_build_style meant adding a column shifted every index and silently read
 * the neighbouring cell instead of failing. */
typedef struct {
    int parameter;
    int label_zh;
    int label_en;
    int properties;
    int min;
    int max;
    int step;
    int unit;
    int ui_element;
    int options;
    int css;
} dw_param_cols_t;

static void dw_param_cols_resolve(const dw_csv_table_t *par, dw_param_cols_t *c)
{
    c->parameter   = dw_col_index(par, "parameter");
    c->label_zh    = dw_col_index(par, "label_zh");
    c->label_en    = dw_col_index(par, "label_en");
    c->properties  = dw_col_index(par, "properties");
    c->min         = dw_col_index(par, "min");
    c->max         = dw_col_index(par, "max");
    c->step        = dw_col_index(par, "step");
    c->unit        = dw_col_index(par, "unit");
    c->ui_element  = dw_col_index(par, "ui_element");
    c->options     = dw_col_index(par, "options");
    c->css         = dw_col_index(par, "css");
}

static cJSON *dw_build_style(const dw_csv_table_t *params, int row, const dw_param_cols_t *c)
{
    const char *ui = dw_cell(params, row, c->ui_element);
    cJSON *style = cJSON_CreateObject();
    if (!style) {
        return NULL;
    }
    cJSON_AddStringToObject(style, "widget", dw_ui_to_widget(ui));
    /* Both languages travel in the entry's style_json.labels map; there is no
     * flat `label` key, because the card renderer prefers style_json.label over
     * the per-request label the API picks, which would pin every language to
     * Chinese. Empty cell = that language is not provided (the API falls back
     * to zh, then to the parameter name). */
    cJSON *labels = cJSON_CreateObject();
    if (!labels) {
        cJSON_Delete(style);
        return NULL;
    }
    /* The "zh" / "en" codes below are the Python side's LABEL_COLS in
     * tools/gen_device_widget.py, restated here because C cannot import it.
     * A new language means both places plus PARAM_REQ_COLS and dw_param_cols_t. */
    const char *zh = dw_cell(params, row, c->label_zh);
    const char *en = dw_cell(params, row, c->label_en);
    if (zh && zh[0]) {
        cJSON_AddStringToObject(labels, "zh", zh);
    }
    if (en && en[0]) {
        cJSON_AddStringToObject(labels, "en", en);
    }
    cJSON_AddItemToObject(style, "labels", labels);
    const char *const keys[] = { "min", "max", "step" };
    const int bounds[] = { c->min, c->max, c->step };
    for (int k = 0; k < 3; k++) {
        const char *v = dw_cell(params, row, bounds[k]);
        if (v && v[0]) {
            char *end = NULL;
            double d = strtod(v, &end);
            if (end != v) {
                cJSON_AddNumberToObject(style, keys[k], d);
            }
        }
    }
    const char *unit = dw_cell(params, row, c->unit);
    if (unit && unit[0]) {
        cJSON_AddStringToObject(style, "unit", unit);
    }
    /* properties "Read" → access R; "Read/Write" → RW (UI defaults when
     * instance props omit access). */
    const char *props = dw_cell(params, row, c->properties);
    if (props && props[0]) {
        char lower[64];
        size_t n = 0;
        for (; props[n] && n + 1 < sizeof(lower); n++) {
            char c = props[n];
            lower[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        }
        lower[n] = '\0';
        if (strstr(lower, "write") != NULL) {
            cJSON_AddStringToObject(style, "access", "RW");
        } else if (strstr(lower, "read") != NULL) {
            cJSON_AddStringToObject(style, "access", "R");
        }
    }
    const char *opts = dw_cell(params, row, c->options);
    if (opts && opts[0]) {
        cJSON *o = cJSON_Parse(opts);
        if (o) {
            cJSON_AddItemToObject(style, "options", o);
        }
    }
    const char *css = dw_cell(params, row, c->css);
    if (css && css[0]) {
        cJSON_AddStringToObject(style, "css", css);
    }
    if (ui && ui[0]) {
        cJSON_AddStringToObject(style, "ui_element", ui);
    }
    /* Optional. Empty = no precondition. A name is {"all":[name]}.
     * {"all":[...]} AND, {"any":[...]} OR, {"not":[...]} disables while any
     * listed name is on. `not` may accompany all or any. Missing column is fine. */
    {
        int c_req = dw_col_index(params, "requires");
        const char *req = dw_cell(params, row, c_req);
        while (req && (*req == ' ' || *req == '\t')) {
            req++;
        }
        if (req && req[0] == '{') {
            cJSON *obj = cJSON_Parse(req);
            if (obj) {
                cJSON_AddItemToObject(style, "requires", obj);
            }
        } else if (req && req[0]) {
            cJSON_AddStringToObject(style, "requires", req);
        }
    }
    return style;
}

/* Global parameter catalog from parameters.csv, keyed by parameter name.
 * Covers parameters reported by types that are absent from devices.csv. */
cJSON *minihub_device_widget_global_params_json(const char *lang)
{
    cJSON *out = cJSON_CreateObject();
    if (!out) {
        return NULL;
    }
    if (!lang || !lang[0]) {
        lang = "zh";
    }
    char *par_buf = NULL;
    size_t par_len = 0;
    if (dw_read_file(MINIHUB_DW_PARAMETERS_PATH, &par_buf, &par_len) != ESP_OK) {
        free(par_buf);
        return out;
    }
    dw_csv_table_t par_t = {0};
    dw_param_cols_t pc;
    char errbuf[128];
    if (dw_csv_parse_table(par_buf, par_len, &par_t, errbuf, sizeof(errbuf)) != ESP_OK) {
        dw_csv_table_free(&par_t);
        free(par_buf);
        return out;
    }
    dw_param_cols_resolve(&par_t, &pc);
    for (int r = 0; r < par_t.nrows; r++) {
        const char *pname = dw_cell(&par_t, r, pc.parameter);
        if (!pname || !pname[0]) {
            continue;
        }
        cJSON *style = dw_build_style(&par_t, r, &pc);
        if (!style) {
            continue;
        }
        char wbuf[32];
        char lbuf[64];
        wbuf[0] = '\0';
        lbuf[0] = '\0';
        cJSON *w = cJSON_GetObjectItemCaseSensitive(style, "widget");
        if (cJSON_IsString(w) && w->valuestring) {
            snprintf(wbuf, sizeof(wbuf), "%s", w->valuestring);
        }
        cJSON *labels = cJSON_GetObjectItemCaseSensitive(style, "labels");
        if (labels) {
            cJSON *l = cJSON_GetObjectItemCaseSensitive(labels, lang);
            if (!cJSON_IsString(l) || !l->valuestring || !l->valuestring[0]) {
                l = cJSON_GetObjectItemCaseSensitive(labels, "zh");
            }
            if (cJSON_IsString(l) && l->valuestring && l->valuestring[0]) {
                snprintf(lbuf, sizeof(lbuf), "%s", l->valuestring);
            }
        }
        cJSON *pj = cJSON_CreateObject();
        if (!pj) {
            cJSON_Delete(style);
            break;
        }
        cJSON_AddStringToObject(pj, "parameter", pname);
        cJSON_AddStringToObject(pj, "label", lbuf[0] ? lbuf : pname);
        cJSON_AddStringToObject(pj, "widget", wbuf);
        cJSON_AddStringToObject(pj, "image", "");
        char *style_s = cJSON_PrintUnformatted(style);
        cJSON_AddStringToObject(pj, "style", style_s ? style_s : "{}");
        free(style_s);
        cJSON_AddItemToObject(out, pname, pj);
        cJSON_Delete(style);
    }
    dw_csv_table_free(&par_t);
    free(par_buf);
    return out;
}

static int dw_find_param_row(const dw_csv_table_t *params, int pcol, const char *name);

static esp_err_t dw_check_requires_name(const dw_csv_table_t *par, int c_p, const char *key,
                                        const char *name, char *errbuf, size_t errbuf_len)
{
    if (!name || !name[0] || strcmp(name, key) == 0 || dw_find_param_row(par, c_p, name) < 0) {
        dw_errf(errbuf, errbuf_len,
                "parameters.csv: '%s' requires unknown parameter '%s'", key, name ? name : "");
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

/* A name, {"all":[...]} (AND), {"any":[...]} (OR), and/or {"not":[...]}.
 * A name means all-of that one. `not` may accompany all or any, not both. */
static esp_err_t dw_check_requires_list(const dw_csv_table_t *par, int c_p, const char *key,
                                        const cJSON *arr, const char **seen, int *seen_n, int seen_max,
                                        char *errbuf, size_t errbuf_len)
{
    if (!cJSON_IsArray(arr) || cJSON_GetArraySize(arr) < 1) {
        dw_errf(errbuf, errbuf_len,
                "parameters.csv: '%s' requires must be a name or {all|any|not} list", key);
        return ESP_ERR_INVALID_ARG;
    }
    int n = cJSON_GetArraySize(arr);
    for (int i = 0; i < n; i++) {
        const cJSON *item = cJSON_GetArrayItem(arr, i);
        const char *name = (cJSON_IsString(item) && item->valuestring) ? item->valuestring : "";
        if (dw_check_requires_name(par, c_p, key, name, errbuf, errbuf_len) != ESP_OK) {
            return ESP_ERR_INVALID_ARG;
        }
        for (int j = 0; j < *seen_n; j++) {
            if (strcmp(seen[j], name) == 0) {
                dw_errf(errbuf, errbuf_len,
                        "parameters.csv: '%s' requires lists '%s' more than once", key, name);
                return ESP_ERR_INVALID_ARG;
            }
        }
        if (*seen_n >= seen_max) {
            dw_errf(errbuf, errbuf_len, "parameters.csv: '%s' requires list is too long", key);
            return ESP_ERR_INVALID_ARG;
        }
        seen[(*seen_n)++] = name;
    }
    return ESP_OK;
}

static esp_err_t dw_check_requires_cell(const dw_csv_table_t *par, int c_p, const char *key,
                                        const char *req, char *errbuf, size_t errbuf_len)
{
    while (req && (*req == ' ' || *req == '\t')) {
        req++;
    }
    if (!req || !req[0]) {
        return ESP_OK;
    }
    if (req[0] != '{') {
        return dw_check_requires_name(par, c_p, key, req, errbuf, errbuf_len);
    }
    cJSON *obj = cJSON_Parse(req);
    if (!cJSON_IsObject(obj) || !obj->child) {
        cJSON_Delete(obj);
        dw_errf(errbuf, errbuf_len,
                "parameters.csv: '%s' requires must be a name or {all|any|not} list", key);
        return ESP_ERR_INVALID_ARG;
    }
    bool has_all = false;
    bool has_any = false;
    bool has_not = false;
    const char *seen[32];
    int seen_n = 0;
    for (const cJSON *ch = obj->child; ch; ch = ch->next) {
        const char *op = ch->string ? ch->string : "";
        if (strcmp(op, "all") == 0) {
            has_all = true;
        } else if (strcmp(op, "any") == 0) {
            has_any = true;
        } else if (strcmp(op, "not") == 0) {
            has_not = true;
        } else {
            cJSON_Delete(obj);
            dw_errf(errbuf, errbuf_len,
                    "parameters.csv: '%s' requires must be a name or {all|any|not} list", key);
            return ESP_ERR_INVALID_ARG;
        }
        if (dw_check_requires_list(par, c_p, key, ch, seen, &seen_n, 32, errbuf, errbuf_len) != ESP_OK) {
            cJSON_Delete(obj);
            return ESP_ERR_INVALID_ARG;
        }
    }
    cJSON_Delete(obj);
    if (has_all && has_any) {
        dw_errf(errbuf, errbuf_len,
                "parameters.csv: '%s' requires cannot set both all and any", key);
        return ESP_ERR_INVALID_ARG;
    }
    if (!has_all && !has_any && !has_not) {
        dw_errf(errbuf, errbuf_len,
                "parameters.csv: '%s' requires must be a name or {all|any|not} list", key);
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static int dw_find_param_row(const dw_csv_table_t *params, int pcol, const char *name)
{
    for (int i = 0; i < params->nrows; i++) {
        if (strcmp(dw_cell(params, i, pcol), name) == 0) {
            return i;
        }
    }
    return -1;
}

static esp_err_t dw_validate_devices(const dw_csv_table_t *dev, char *errbuf, size_t errbuf_len)
{
    esp_err_t err = dw_require_cols(dev, DEVICE_REQ_COLS,
                                    sizeof(DEVICE_REQ_COLS) / sizeof(DEVICE_REQ_COLS[0]),
                                    "devices.csv", errbuf, errbuf_len);
    if (err != ESP_OK) {
        return err;
    }
    int c_id = dw_col_index(dev, "device_id");
    int c_par = dw_col_index(dev, "parameters");
    int c_primary = dw_col_index(dev, "primary_param");
    for (int i = 0; i < dev->nrows; i++) {
        const char *id = dw_cell(dev, i, c_id);
        if (!id || !id[0]) {
            dw_err(errbuf, errbuf_len, "devices.csv: empty device_id");
            return ESP_ERR_INVALID_ARG;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(dw_cell(dev, j, c_id), id) == 0) {
                dw_errf(errbuf, errbuf_len, "devices.csv: duplicate device_id '%s'", id);
                return ESP_ERR_INVALID_ARG;
            }
        }
        const char *plist = dw_cell(dev, i, c_par);
        bool any = false;
        char *tmp = strdup(plist ? plist : "");
        if (!tmp) {
            return ESP_ERR_NO_MEM;
        }
        char *prim = strdup(dw_cell(dev, i, c_primary));
        if (!prim) {
            free(tmp);
            return ESP_ERR_NO_MEM;
        }
        dw_trim_inplace(prim);
        bool primary_listed = false;
        for (char *tok = strtok(tmp, ","); tok; tok = strtok(NULL, ",")) {
            dw_trim_inplace(tok);
            if (!tok[0]) {
                continue;
            }
            any = true;
            if (prim[0] && strcmp(tok, prim) == 0) {
                primary_listed = true;
            }
        }
        free(tmp);
        if (!any) {
            free(prim);
            dw_errf(errbuf, errbuf_len, "devices.csv: device '%s' lists no parameters", id);
            return ESP_ERR_INVALID_ARG;
        }
        if (prim[0] && !primary_listed) {
            dw_errf(errbuf, errbuf_len,
                    "devices.csv: device '%s' primary_param '%s' is not one of its parameters",
                    id, prim);
            free(prim);
            return ESP_ERR_INVALID_ARG;
        }
        free(prim);
    }
    return ESP_OK;
}

static esp_err_t dw_validate_parameters(const dw_csv_table_t *par, char *errbuf, size_t errbuf_len)
{
    esp_err_t err = dw_require_cols(par, PARAM_REQ_COLS,
                                    sizeof(PARAM_REQ_COLS) / sizeof(PARAM_REQ_COLS[0]),
                                    "parameters.csv", errbuf, errbuf_len);
    if (err != ESP_OK) {
        return err;
    }
    int c_p = dw_col_index(par, "parameter");
    int c_ui = dw_col_index(par, "ui_element");
    for (int i = 0; i < par->nrows; i++) {
        const char *key = dw_cell(par, i, c_p);
        if (!key || !key[0]) {
            dw_err(errbuf, errbuf_len, "parameters.csv: empty parameter");
            return ESP_ERR_INVALID_ARG;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(dw_cell(par, j, c_p), key) == 0) {
                dw_errf(errbuf, errbuf_len, "parameters.csv: duplicate '%s'", key);
                return ESP_ERR_INVALID_ARG;
            }
        }
        const char *ui = dw_cell(par, i, c_ui);
        if (!dw_ui_ok(ui)) {
            dw_errf(errbuf, errbuf_len,
                    "parameters.csv: '%s' ui_element '%s' not in closed set", key, ui);
            return ESP_ERR_INVALID_ARG;
        }
    }
    int c_req = dw_col_index(par, "requires");
    if (c_req >= 0) {
        for (int i = 0; i < par->nrows; i++) {
            const char *key = dw_cell(par, i, c_p);
            const char *req = dw_cell(par, i, c_req);
            if (!req || !req[0]) {
                continue;
            }
            if (dw_check_requires_cell(par, c_p, key, req, errbuf, errbuf_len) != ESP_OK) {
                return ESP_ERR_INVALID_ARG;
            }
        }
    }
    return ESP_OK;
}

/* Growable in-memory buffer: the flattener builds the flat registry CSV text
 * here, which dw_build() then parses. No intermediate file is needed. */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} dw_sbuf_t;

static esp_err_t dw_sbuf_reserve(dw_sbuf_t *b, size_t extra)
{
    if (b->len + extra + 1 <= b->cap) {
        return ESP_OK;
    }
    size_t need = (b->len + extra + 1) * 2;
    if (need < 256) {
        need = 256;
    }
    char *p = realloc(b->buf, need);
    if (!p) {
        return ESP_ERR_NO_MEM;
    }
    b->buf = p;
    b->cap = need;
    return ESP_OK;
}

static esp_err_t dw_sbuf_add(dw_sbuf_t *b, const char *s)
{
    size_t n = strlen(s);
    esp_err_t err = dw_sbuf_reserve(b, n);
    if (err != ESP_OK) {
        return err;
    }
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
    return ESP_OK;
}

static esp_err_t dw_sbuf_field(dw_sbuf_t *b, const char *s)
{
    bool quote = strpbrk(s, ",\"\n\r") != NULL;
    if (quote) {
        esp_err_t err = dw_sbuf_add(b, "\"");
        if (err != ESP_OK) {
            return err;
        }
        for (const char *p = s; *p; p++) {
            char tmp[2] = {*p, '\0'};
            if (*p == '"') {
                err = dw_sbuf_add(b, "\"");
                if (err != ESP_OK) {
                    return err;
                }
            }
            err = dw_sbuf_add(b, tmp);
            if (err != ESP_OK) {
                return err;
            }
        }
        return dw_sbuf_add(b, "\"");
    }
    return dw_sbuf_add(b, s);
}

/* Join the two source CSV tables into flat registry CSV text:
 *   device,parameter,style,device_image,primary_param
 * This is the runtime equivalent of gen_device_widget.py's flattener. */
static esp_err_t dw_flatten_model(const dw_csv_table_t *dev, const dw_csv_table_t *par,
                                  char **out_text, char *errbuf, size_t errbuf_len)
{
    int d_id = dw_col_index(dev, "device_id");
    int d_par = dw_col_index(dev, "parameters");
    int d_img = dw_col_index(dev, "image");
    int d_primary = dw_col_index(dev, "primary_param");
    dw_param_cols_t pc;
    dw_param_cols_resolve(par, &pc);
    int c_p = pc.parameter;

    dw_sbuf_t b = {0};
    esp_err_t err = dw_sbuf_add(&b, "device,parameter,style,device_image,primary_param\n");
    if (err != ESP_OK) {
        free(b.buf);
        return err;
    }

    for (int di = 0; di < dev->nrows; di++) {
        const char *dev_id = dw_cell(dev, di, d_id);
        const char *dev_img = dw_cell(dev, di, d_img);
        char *plist = strdup(dw_cell(dev, di, d_par));
        if (!plist) {
            free(b.buf);
            return ESP_ERR_NO_MEM;
        }
        char *primary = strdup(dw_cell(dev, di, d_primary));
        if (!primary) {
            free(plist);
            free(b.buf);
            return ESP_ERR_NO_MEM;
        }
        dw_trim_inplace(primary);
        for (char *tok = strtok(plist, ","); tok; tok = strtok(NULL, ",")) {
            dw_trim_inplace(tok);
            if (!tok[0]) {
                continue;
            }
            int pr = dw_find_param_row(par, c_p, tok);
            if (pr < 0) {
                dw_errf(errbuf, errbuf_len,
                        "parameters.csv: no catalog entry for '%s' (device '%s')",
                        tok, dev_id);
                free(primary);
                free(plist);
                free(b.buf);
                return ESP_ERR_INVALID_ARG;
            }
            cJSON *style = dw_build_style(par, pr, &pc);
            if (!style) {
                free(primary);
                free(plist);
                free(b.buf);
                return ESP_ERR_NO_MEM;
            }
            char *style_s = cJSON_PrintUnformatted(style);
            cJSON_Delete(style);
            if (!style_s) {
                free(primary);
                free(plist);
                free(b.buf);
                return ESP_ERR_NO_MEM;
            }
            const char *cols[5] = {dev_id, tok, style_s, dev_img, primary};
            for (int c = 0; c < 5; c++) {
                if (c) {
                    err = dw_sbuf_add(&b, ",");
                    if (err != ESP_OK) {
                        break;
                    }
                }
                err = dw_sbuf_field(&b, cols[c]);
                if (err != ESP_OK) {
                    break;
                }
            }
            free(style_s);
            if (err != ESP_OK) {
                free(primary);
                free(plist);
                free(b.buf);
                return err;
            }
            err = dw_sbuf_add(&b, "\n");
            if (err != ESP_OK) {
                free(primary);
                free(plist);
                free(b.buf);
                return err;
            }
        }
        free(primary);
        free(plist);
    }
    *out_text = b.buf;
    return ESP_OK;
}


/* ---- runtime catalog file: GET / PUT(merge) / DELETE ---- */


/* Read both source tables, validate, and join them into flat registry CSV text.
 * The caller feeds the text to dw_build(). `dev_path`/`par_path` let host tests
 * point at fixture files; pass NULL for the runtime defaults. */
esp_err_t minihub_device_widget_join_model(const char *dev_path, const char *par_path,
                                           char **out_text, char *errbuf, size_t errbuf_len)
{
    if (!out_text) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_text = NULL;
    if (!dev_path) {
        dev_path = MINIHUB_DW_CSV_PATH;
    }
    if (!par_path) {
        par_path = MINIHUB_DW_PARAMETERS_PATH;
    }
    char *dev_buf = NULL, *par_buf = NULL;
    size_t dev_len = 0, par_len = 0;
    esp_err_t err = dw_read_file(dev_path, &dev_buf, &dev_len);
    if (err != ESP_OK) {
        dw_errf(errbuf, errbuf_len, "cannot read %s", dev_path);
        return err;
    }
    err = dw_read_file(par_path, &par_buf, &par_len);
    if (err != ESP_OK) {
        free(dev_buf);
        dw_errf(errbuf, errbuf_len, "cannot read %s", par_path);
        return err;
    }
    dw_csv_table_t dev = {0}, par = {0};
    err = dw_csv_parse_table(dev_buf, dev_len, &dev, errbuf, errbuf_len);
    if (err == ESP_OK) {
        err = dw_validate_devices(&dev, errbuf, errbuf_len);
    }
    if (err == ESP_OK) {
        err = dw_csv_parse_table(par_buf, par_len, &par, errbuf, errbuf_len);
    }
    if (err == ESP_OK) {
        err = dw_validate_parameters(&par, errbuf, errbuf_len);
    }
    if (err == ESP_OK) {
        err = dw_flatten_model(&dev, &par, out_text, errbuf, errbuf_len);
    }
    dw_csv_table_free(&dev);
    dw_csv_table_free(&par);
    free(dev_buf);
    free(par_buf);
    return err;
}

/* Which source table a catalog REST call targets. */
typedef enum {
    DW_SRC_DEVICES = 0,
    DW_SRC_PARAMETERS,
} dw_source_t;

static const char *dw_source_path(dw_source_t src)
{
    return src == DW_SRC_PARAMETERS ? MINIHUB_DW_PARAMETERS_PATH : MINIHUB_DW_CSV_PATH;
}

static const char *dw_source_temp_path(dw_source_t src)
{
    return src == DW_SRC_PARAMETERS ? MINIHUB_DW_PARAMETERS_TEMP_PATH : MINIHUB_DW_CSV_TEMP_PATH;
}

static const char *dw_source_key(dw_source_t src)
{
    return src == DW_SRC_PARAMETERS ? "parameter" : "device_id";
}

esp_err_t minihub_device_widget_get_source(bool parameters, char **out, size_t *out_len)
{
    if (!out || !out_len) {
        return ESP_ERR_INVALID_ARG;
    }
    return dw_read_file(dw_source_path(parameters ? DW_SRC_PARAMETERS : DW_SRC_DEVICES),
                        out, out_len);
}

esp_err_t minihub_device_widget_delete_source(bool parameters)
{
    dw_source_t src = parameters ? DW_SRC_PARAMETERS : DW_SRC_DEVICES;
    if (unlink(dw_source_path(src)) != 0 && errno != ENOENT) {
        return ESP_ERR_INVALID_STATE;
    }
    (void)unlink(dw_source_temp_path(src));
    return ESP_OK;
}

/* Merge an uploaded source table into the current one, keyed by a single
 * column (`device_id` or `parameter`). Rows not in the upload are kept. */
static esp_err_t dw_merge_source(dw_source_t src, const void *data, size_t len,
                                 size_t *added, size_t *updated, size_t *skipped,
                                 char *errbuf, size_t errbuf_len)
{
    if (errbuf && errbuf_len) {
        errbuf[0] = '\0';
    }
    if (added) {
        *added = 0;
    }
    if (updated) {
        *updated = 0;
    }
    if (skipped) {
        *skipped = 0;
    }
    if (!data || len == 0) {
        dw_err(errbuf, errbuf_len, "empty body");
        return ESP_ERR_INVALID_ARG;
    }
    if (len > DW_MODEL_MAX_BYTES) {
        dw_err(errbuf, errbuf_len, "body too large");
        return ESP_ERR_INVALID_SIZE;
    }

    /* Save the upload to its temp file (kept on failure for inspection). */
    esp_err_t err = dw_write_file(dw_source_temp_path(src), data, len);
    if (err != ESP_OK) {
        dw_err(errbuf, errbuf_len, "cannot write temp file");
        return err;
    }
    const char *key = dw_source_key(src);
    dw_csv_table_t incoming = {0}, current = {0};
    err = dw_csv_parse_table((const char *)data, len, &incoming, errbuf, errbuf_len);
    if (err != ESP_OK) {
        return err;
    }
    int key_in = dw_col_index(&incoming, key);
    if (key_in < 0) {
        dw_errf(errbuf, errbuf_len, "missing key column '%s'", key);
        dw_csv_table_free(&incoming);
        return ESP_ERR_INVALID_ARG;
    }
    /* Validate required columns for the target source table. */
    if (src == DW_SRC_DEVICES) {
        err = dw_validate_devices(&incoming, errbuf, errbuf_len);
    } else {
        err = dw_validate_parameters(&incoming, errbuf, errbuf_len);
    }
    if (err != ESP_OK) {
        dw_csv_table_free(&incoming);
        return err;
    }

    char *cur_buf = NULL;
    size_t cur_len = 0;
    err = dw_read_file(dw_source_path(src), &cur_buf, &cur_len);
    if (err == ESP_OK) {
        err = dw_csv_parse_table(cur_buf, cur_len, &current, errbuf, errbuf_len);
        free(cur_buf);
        if (err != ESP_OK) {
            dw_csv_table_free(&incoming);
            return err;
        }
    } else if (err != ESP_ERR_NOT_FOUND) {
        dw_csv_table_free(&incoming);
        return err;
    }
    int key_cur = current.ncols ? dw_col_index(&current, key) : -1;
    /* A leftover flat registry has no source-table key. Replace it with the
     * uploaded source table instead of appending source rows under the old
     * header. */
    if (current.ncols > 0 && key_cur < 0) {
        dw_csv_table_free(&current);
        current = (dw_csv_table_t){0};
        key_cur = -1;
    }
    /* First upload with no existing file: use the incoming header so the
     * merged table is a valid source table. */
    if (current.ncols == 0 && incoming.ncols > 0) {
        current.header = calloc((size_t)incoming.ncols, sizeof(char *));
        if (!current.header) {
            dw_csv_table_free(&incoming);
            return ESP_ERR_NO_MEM;
        }
        for (int c = 0; c < incoming.ncols; c++) {
            current.header[c] = strdup(incoming.header[c]);
            if (!current.header[c]) {
                dw_csv_table_free(&incoming);
                dw_csv_table_free(&current);
                return ESP_ERR_NO_MEM;
            }
        }
        current.ncols = incoming.ncols;
        key_cur = dw_col_index(&current, key);
    } else if (current.ncols > 0) {
        /* Column order is free: keep the stored header, then append any
         * columns the upload introduced. */
        for (int c = 0; c < incoming.ncols; c++) {
            if (dw_col_index(&current, incoming.header[c]) >= 0) {
                continue;
            }
            char **nh = realloc(current.header, (size_t)(current.ncols + 1) * sizeof(char *));
            if (!nh) {
                dw_csv_table_free(&incoming);
                dw_csv_table_free(&current);
                return ESP_ERR_NO_MEM;
            }
            current.header = nh;
            current.header[current.ncols] = strdup(incoming.header[c]);
            if (!current.header[current.ncols]) {
                dw_csv_table_free(&incoming);
                dw_csv_table_free(&current);
                return ESP_ERR_NO_MEM;
            }
            for (int r = 0; r < current.nrows; r++) {
                char **nf = realloc(current.rows[r].fields,
                                    (size_t)(current.rows[r].ncols + 1) * sizeof(char *));
                if (!nf) {
                    dw_csv_table_free(&incoming);
                    dw_csv_table_free(&current);
                    return ESP_ERR_NO_MEM;
                }
                current.rows[r].fields = nf;
                current.rows[r].fields[current.rows[r].ncols] = strdup("");
                if (!current.rows[r].fields[current.rows[r].ncols]) {
                    dw_csv_table_free(&incoming);
                    dw_csv_table_free(&current);
                    return ESP_ERR_NO_MEM;
                }
                current.rows[r].ncols++;
            }
            current.ncols++;
        }
        key_cur = dw_col_index(&current, key);
    }

    for (int i = 0; i < incoming.nrows; i++) {
        const char *kval = dw_cell(&incoming, i, key_in);
        if (!kval[0]) {
            if (skipped) {
                (*skipped)++;
            }
            continue;
        }
        int found = -1;
        if (key_cur >= 0) {
            for (int j = 0; j < current.nrows; j++) {
                if (strcasecmp(dw_cell(&current, j, key_cur), kval) == 0) {
                    found = j;
                    break;
                }
            }
        }
        dw_csv_row_t copy = {0};
        copy.ncols = current.ncols;
        copy.fields = calloc((size_t)copy.ncols, sizeof(char *));
        if (!copy.fields) {
            err = ESP_ERR_NO_MEM;
            break;
        }
        for (int c = 0; c < copy.ncols; c++) {
            int src_col = dw_col_index(&incoming, current.header[c]);
            copy.fields[c] = strdup(src_col >= 0 ? dw_cell(&incoming, i, src_col) : "");
            if (!copy.fields[c]) {
                dw_csv_row_free(&copy);
                err = ESP_ERR_NO_MEM;
                break;
            }
        }
        if (err != ESP_OK) {
            break;
        }
        if (found >= 0) {
            dw_csv_row_free(&current.rows[found]);
            current.rows[found] = copy;
            if (updated) {
                (*updated)++;
            }
        } else {
            dw_csv_row_t *rows = realloc(current.rows,
                                         (size_t)(current.nrows + 1) * sizeof(dw_csv_row_t));
            if (!rows) {
                dw_csv_row_free(&copy);
                err = ESP_ERR_NO_MEM;
                break;
            }
            current.rows = rows;
            current.rows[current.nrows++] = copy;
            if (added) {
                (*added)++;
            }
        }
    }
    dw_csv_table_free(&incoming);
    if (err != ESP_OK) {
        dw_csv_table_free(&current);
        return err;
    }

    /* Write merged table to .tmp then rename, so a partial write never replaces
     * a served source table. */
    const char *path = dw_source_path(src);
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        dw_err(errbuf, errbuf_len, "cannot open tmp for write");
        dw_csv_table_free(&current);
        return ESP_FAIL;
    }
    for (int c = 0; c < current.ncols; c++) {
        if (c) {
            fputc(',', f);
        }
        dw_csv_write_field(f, current.header[c], false);
    }
    fputc('\n', f);
    for (int r = 0; r < current.nrows; r++) {
        for (int c = 0; c < current.ncols; c++) {
            if (c) {
                fputc(',', f);
            }
            dw_csv_write_field(f, dw_cell(&current, r, c), false);
        }
        fputc('\n', f);
    }
    if (fclose(f) != 0) {
        dw_err(errbuf, errbuf_len, "tmp write failed");
        unlink(tmp);
        dw_csv_table_free(&current);
        return ESP_FAIL;
    }
    if (current.ncols == 0) {
        unlink(tmp);
        dw_csv_table_free(&current);
        dw_err(errbuf, errbuf_len, "no header in merged table");
        return ESP_ERR_INVALID_ARG;
    }
    if (rename(tmp, path) != 0) {
        char *merged = NULL;
        size_t merged_len = 0;
        err = dw_read_file(tmp, &merged, &merged_len);
        unlink(tmp);
        if (err != ESP_OK) {
            dw_csv_table_free(&current);
            return err;
        }
        err = dw_write_file(path, merged, merged_len);
        free(merged);
        if (err != ESP_OK) {
            dw_csv_table_free(&current);
            return err;
        }
    }
    dw_csv_table_free(&current);
    return ESP_OK;
}

esp_err_t minihub_device_widget_merge_source(bool parameters, const void *data, size_t len,
                                             size_t *added, size_t *updated, size_t *skipped,
                                             char *errbuf, size_t errbuf_len)
{
    return dw_merge_source(parameters ? DW_SRC_PARAMETERS : DW_SRC_DEVICES,
                           data, len, added, updated, skipped, errbuf, errbuf_len);
}
