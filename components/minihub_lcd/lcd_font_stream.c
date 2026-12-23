// SPDX-FileCopyrightText: 2026 MiniHub Contributors
// SPDX-License-Identifier: Apache-2.0

#include "lcd_font_stream.h"
#include <fcntl.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

/* The LVGL bitmap face is shared across sizes. Bound the cache to one face,
 * even if another style or a replacement document opens the same path. */
enum { PAGE_BYTES = 256, SETS = 64, WAYS = 8, DIRECT_BYTES = 2048 };
typedef struct {
    FT_StreamRec stream;
    int fd;
    uint32_t tags[SETS][WAYS];  // page number + 1; zero is invalid
    uint8_t next[SETS];
    uint8_t data[SETS][WAYS][PAGE_BYTES];
} font_stream_t;

static atomic_flag s_in_use = ATOMIC_FLAG_INIT;
static atomic_uint s_requests, s_reads, s_io_us;

lcd_font_io_stats_t lcd_font_io_stats(void)
{
    return (lcd_font_io_stats_t){
        .requests = atomic_load_explicit(&s_requests, memory_order_relaxed),
        .reads = atomic_load_explicit(&s_reads, memory_order_relaxed),
        .io_us = atomic_load_explicit(&s_io_us, memory_order_relaxed),
    };
}

/* This fd belongs to the face. LittleFS pread would also seek back after
 * each read. LVGL serializes glyph access with the face lock. */
static size_t read_at(int fd, unsigned long offset, uint8_t *dst, size_t len)
{
    int64_t start = esp_timer_get_time();
    ssize_t n = 0;
    if (lseek(fd, (off_t)offset, SEEK_SET) == (off_t)offset) {
        n = read(fd, dst, len);
    }
    atomic_fetch_add_explicit(&s_io_us, (uint32_t)(esp_timer_get_time() - start), memory_order_relaxed);
    atomic_fetch_add_explicit(&s_reads, 1, memory_order_relaxed);
    return n > 0 ? (size_t)n : 0;
}

static unsigned long font_read(FT_Stream stream, unsigned long offset,
                               unsigned char *dst, unsigned long count)
{
    if (!count) {
        return offset > stream->size;  // FreeType seek probe
    }
    if (offset >= stream->size) {
        return 0;
    }
    font_stream_t *file = stream->descriptor.pointer;
    atomic_fetch_add_explicit(&s_requests, 1, memory_order_relaxed);
    if (count > stream->size - offset) {
        count = stream->size - offset;
    }
    /* One-off reads of whole OTF tables must not evict the glyph working set. */
    if (count >= DIRECT_BYTES) {
        return read_at(file->fd, offset, dst, count);
    }
    size_t done = 0;
    while (done < count) {
        const uint32_t page = offset / PAGE_BYTES;
        const unsigned set = page % SETS;
        const unsigned within = offset % PAGE_BYTES;
        unsigned way = 0;
        while (way < WAYS && file->tags[set][way] != page + 1) {
            ++way;
        }
        if (way == WAYS) {
            way = file->next[set];
            file->next[set] = (way + 1) % WAYS;
            file->tags[set][way] = 0;
            const unsigned long base = offset - within;
            size_t len = stream->size - base;
            if (len > PAGE_BYTES) {
                len = PAGE_BYTES;
            }
            if (read_at(file->fd, base, file->data[set][way], len) != len) {
                return done;
            }
            file->tags[set][way] = page + 1;
        }
        size_t len = PAGE_BYTES - within;
        if (len > count - done) {
            len = count - done;
        }
        memcpy(dst + done, file->data[set][way] + within, len);
        done += len;
        offset += len;
    }
    return done;
}

static void font_close(FT_Stream stream)
{
    font_stream_t *file = stream->descriptor.pointer;
    close(file->fd);
    heap_caps_free(file);
    atomic_flag_clear(&s_in_use);
}

FT_Error __real_FT_New_Face(FT_Library library, const char *path, FT_Long index, FT_Face *face);

FT_Error __wrap_FT_New_Face(FT_Library library, const char *path, FT_Long index, FT_Face *face)
{
    if (!library || !face || index != 0 || !path || strcmp(path, LCD_SC_FONT_PATH) != 0 ||
        atomic_flag_test_and_set(&s_in_use)) {
        return __real_FT_New_Face(library, path, index, face);
    }
    int fd = open(path, O_RDONLY);
    off_t size = fd >= 0 ? lseek(fd, 0, SEEK_END) : -1;
    font_stream_t *file = size > 0 ? heap_caps_calloc(1, sizeof(*file), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (!file) {
        if (fd >= 0) {
            close(fd);
        }
        atomic_flag_clear(&s_in_use);
        ESP_LOGW("minihub_lcd", "font cache unavailable; using regular FreeType file");
        return __real_FT_New_Face(library, path, index, face);
    }
    file->fd = fd;
    file->stream.descriptor.pointer = file;
    file->stream.size = size;
    file->stream.read = font_read;
    file->stream.close = font_close;
    FT_Open_Args args = {.flags = FT_OPEN_STREAM, .stream = &file->stream};
    /* FT_Open_Face closes an external stream on failure as well as on teardown. */
    FT_Error error = FT_Open_Face(library, &args, index, face);
    if (!error) {
        ESP_LOGD("minihub_lcd", "font cache active bytes=%u page=%u", (unsigned)sizeof(*file), PAGE_BYTES);
    }
    return error;
}
