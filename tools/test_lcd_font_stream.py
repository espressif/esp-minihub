#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Run the LCD stream against the product's FreeType and actual shared OTF."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
LCD = ROOT / "components/minihub_lcd"
FT = ROOT / "application/minihub_lcd/managed_components/espressif__freetype/freetype"


class FontStreamTest(unittest.TestCase):
    def test_stream_is_lcd_only_and_reports_io(self):
        cmake = (LCD / "CMakeLists.txt").read_text()
        self.assertIn("if(CONFIG_MINIHUB_LCD_FONT_PAGE_CACHE)", cmake)
        self.assertIn("--wrap=FT_New_Face", cmake)
        app = (LCD / "minihub_lcd_app.cpp").read_text()
        self.assertIn("font_io_ms=", app)
        self.assertIn("font_reads=", app)

    @unittest.skipUnless((FT / "CMakeLists.txt").exists(), "requires resolved LCD components")
    def test_bitmap_equivalence_and_stream_lifetime(self):
        self.assertTrue((LCD / "lcd_font_stream.c").is_file(), "missing LCD font stream")
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            subprocess.run(["cmake", "-S", str(FT), "-B", tmp, "-DBUILD_SHARED_LIBS=OFF",
                            *[f"-DFT_DISABLE_{name}=ON" for name in
                              ("HARFBUZZ", "PNG", "ZLIB", "BZIP2", "BROTLI", "HVF")]],
                           check=True, stdout=subprocess.DEVNULL)
            subprocess.run(["cmake", "--build", tmp, "--parallel", "4", "--target", "freetype"],
                           check=True, stdout=subprocess.DEVNULL)
            shutil.copyfile(LCD / "ui_styles/_shared/fonts/minihub_sc.otf", out / "sample.otf")
            (out / "sdkconfig.h").write_text("#define CONFIG_MINIHUB_LCD_FONT_PAGE_CACHE 1\n")
            (out / "esp_log.h").write_text("#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGD(...) ((void)0)\n")
            (out / "esp_timer.h").write_text("static int64_t esp_timer_get_time(void) { static int64_t t; return ++t; }\n")
            (out / "esp_heap_caps.h").write_text(r"""
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
static int fail_alloc, live;
static void *heap_caps_calloc(size_t n, size_t size, unsigned caps) {
    assert(caps & MALLOC_CAP_SPIRAM);
    assert(n * size < 136 * 1024);
    if (fail_alloc) return NULL;
    ++live;
    return calloc(n, size);
}
static void heap_caps_free(void *p) { if (p) --live; free(p); }
""")
            chars = "首页设备时间天气网络配置系统场景规则地图商店暂无线连接密码状态自动手动地址网关子网掩码服务器保存取消检查更新版本可用空间温度湿度开关亮度灯光1234567890:.-/ WiFiDHCPDNS"
            code = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "lcd_font_stream.h"
#undef LCD_SC_FONT_PATH
#define LCD_SC_FONT_PATH "sample.otf"
#define __real_FT_New_Face FT_New_Face
#include "lcd_font_stream.c"

int main(void) {
    FT_Library lib;
    FT_Face ref, face, second;
    assert(!FT_Init_FreeType(&lib));
    assert(!FT_New_Face(lib, LCD_SC_FONT_PATH, 0, &ref));
    fail_alloc = 1;
    assert(!__wrap_FT_New_Face(lib, LCD_SC_FONT_PATH, 0, &face) && !live);
    FT_Done_Face(face);
    fail_alloc = 0;
    assert(!__wrap_FT_New_Face(lib, "./sample.otf", 0, &face) && !live);
    FT_Done_Face(face);
    assert(!__wrap_FT_New_Face(lib, LCD_SC_FONT_PATH, 0, &face) && live == 1);
    assert(!__wrap_FT_New_Face(lib, LCD_SC_FONT_PATH, 0, &second) && live == 1);
    FT_Done_Face(second);
    const unsigned chars[] = { CHARS };
    for (int size = 14; size <= 22; size += 4) {
        assert(!FT_Set_Pixel_Sizes(ref, 0, size) && !FT_Set_Pixel_Sizes(face, 0, size));
        for (int pass = 0; pass < 2; ++pass) {
            int flags = FT_LOAD_NO_AUTOHINT | (pass ? FT_LOAD_COLOR | FT_LOAD_RENDER : FT_LOAD_COMPUTE_METRICS);
            for (size_t i = 0; i < sizeof(chars)/sizeof(chars[0]); ++i) {
                unsigned g = FT_Get_Char_Index(ref, chars[i]);
                assert(g && FT_Get_Char_Index(face, chars[i]) == g);
                assert(!FT_Load_Glyph(ref, g, flags) && !FT_Load_Glyph(face, g, flags));
                assert(ref->glyph->advance.x == face->glyph->advance.x);
                FT_Bitmap a = ref->glyph->bitmap, b = face->glyph->bitmap;
                assert(a.pitch == b.pitch && a.rows == b.rows && a.width == b.width);
                if (pass && a.rows && a.pitch) assert(!memcmp(a.buffer, b.buffer, a.rows * abs(a.pitch)));
            }
        }
    }
    lcd_font_io_stats_t stats = lcd_font_io_stats();
    printf("font requests=%u file_reads=%u\n", stats.requests, stats.reads);
    assert(stats.requests > 0 && stats.reads > 0 && stats.reads * 10 < stats.requests);
    FT_Stream s = face->stream;
    unsigned char buf[513], expected[513];
    FILE *f = fopen(LCD_SC_FONT_PATH, "rb");
    assert(f);
    for (unsigned long off = 255; off < s->size; off += 4096) {
        assert(fseek(f, off, SEEK_SET) == 0);
        size_t n = fread(expected, 1, sizeof(expected), f);
        assert(s->read(s, off, buf, sizeof(buf)) == n && !memcmp(buf, expected, n));
    }
    fclose(f);
    assert(s->read(s, s->size - 7, buf, sizeof(buf)) == 7);
    assert(!s->read(s, s->size, NULL, 0) && s->read(s, s->size + 1, NULL, 0));
    assert(!s->read(s, s->size + 1, buf, 1));
    FT_Done_Face(face);
    FT_Done_Face(ref);
    assert(!live);
    f = fopen(LCD_SC_FONT_PATH, "wb");
    assert(f && fputs("invalid", f) >= 0);
    fclose(f);
    assert(__wrap_FT_New_Face(lib, LCD_SC_FONT_PATH, 0, &face) != 0 && !live);
    FT_Done_FreeType(lib);
}
""".replace("CHARS", ",".join(str(ord(c)) for c in dict.fromkeys(chars)))
            subprocess.run(["cc", "-std=gnu11", "-I", tmp, "-I", str(LCD), "-I", str(out / "include"),
                            "-I", str(FT / "include"), "-x", "c", "-", "-x", "none",
                            str(out / "libfreetype.a"), "-lm", "-o", str(out / "test")],
                           input=code, text=True, check=True)
            subprocess.run([str(out / "test")], cwd=tmp, check=True)


if __name__ == "__main__":
    unittest.main()
