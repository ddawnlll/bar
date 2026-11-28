/* See tests/README.md for the build command. */
#include "../c/wl_bridge.c"
#include <assert.h>
#include <inttypes.h>

static unsigned long loads, rasters;
FT_Error __real_FT_Load_Glyph(FT_Face, FT_UInt, FT_Int32);
FT_Error __wrap_FT_Load_Glyph(FT_Face face, FT_UInt glyph, FT_Int32 flags) {
    loads++;
    if (flags & FT_LOAD_RENDER) rasters++;
    return __real_FT_Load_Glyph(face, glyph, flags);
}

static double cpu_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(void) {
    enum { WIDTH = 2560, HEIGHT = 34, FRAMES = 3000 };
    static uint32_t pixels[WIDTH * HEIGHT];
    init_fonts();
    assert(g_ft && select_face(0, 10, false));
    g_pix = pixels;
    g_dw = g_cx1 = WIDTH;
    g_dh = g_cy1 = HEIGHT;
    const char *labels[] = {"Apps", "01", "02", "03", "Firefox – Documentation",
                            "Jcode – rendering optimization", "Files – Downloads",
                            "Mem 23%", "Vol 50%", "LAN", "12:34", "Settings", "Power"};
    uint64_t hash = 0;
    double start = cpu_seconds();
    for (int i = 0; i < FRAMES; i++) {
        wl_set_color(0x282520ff);
        wl_fill_rect(0, 0, WIDTH, HEIGHT);
        wl_set_color(0xe5dac2ff);
        int x = 8;
        for (unsigned j = 0; j < sizeof(labels) / sizeof(labels[0]); j++) {
            gs_str_t s = { (const uint8_t *)labels[j], strlen(labels[j]) };
            int width = wl_measure_text(s, j > 6, 10, j == 0 || j == 5);
            wl_draw_text(s, x, 8, width - (j == 5 ? 22 : 0), j > 6, 10, j == 0 || j == 5, j % 3);
            x += width + 18;
        }
        char title[64];
        int len = snprintf(title, sizeof(title), "Terminal: build %04d / café", i);
        wl_draw_text((gs_str_t){ (const uint8_t *)title, len }, x, 6, 180, 0, 9 + i % 4, i % 2, i % 3);
        if (i >= FRAMES - 12) {
            for (unsigned p = 0; p < WIDTH * HEIGHT; p++) hash = hash * 31 + pixels[p];
        }
    }
    printf("%d frames: %.3f s CPU, %lu glyph loads (%lu rasterized), checksum %016" PRIx64 "\n",
           FRAMES, cpu_seconds() - start, loads, rasters, hash);
    return 0;
}
