/* From the repository root:
 * cc -ffunction-sections -fdata-sections $(pkg-config --cflags freetype2 libpng) \
 *   tests/wl_redraw.c -Wl,--gc-sections -o /tmp/bar-wl-redraw && /tmp/bar-wl-redraw
 */
#include "../c/wl_bridge.c"
#include <assert.h>

int main(void) {
    uint32_t old_pixels[20] = {0}, pixels[20] = {0};
    shm_buf_t old = { .pixels = old_pixels, .width = 5, .height = 4 };
    shm_buf_t next = { .pixels = pixels, .width = 5, .height = 4 };
    int x, y, w, h;
    assert(!buffer_damage(&next, &old, 0, 0, 5, 4, &x, &y, &w, &h));
    assert(buffer_damage(&next, NULL, 0, 0, 5, 4, &x, &y, &w, &h));
    assert(x == 0 && y == 0 && w == 5 && h == 4);
    pixels[8] = 1;
    old_pixels[16] = 1; // Removing a pixel must also damage its position.
    assert(buffer_damage(&next, &old, 0, 0, 5, 4, &x, &y, &w, &h));
    assert(x == 1 && y == 1 && w == 3 && h == 3);
    next.width = 4;
    assert(buffer_damage(&next, &old, 0, 0, 4, 4, &x, &y, &w, &h));
    assert(x == 0 && y == 0 && w == 4 && h == 4);

    ui_surface_t *s = &g_surfs[SURF_BAR];
    *s = (ui_surface_t){ .active = true, .configured = true, .last_buf = 0 };
    toplevel_t window = {0};
    wl_event_t ev;
    tl_done(&window, NULL);
    tl_done(&window, NULL);
    assert(pop_redraw(&ev) && ev.kind == EV_REDRAW && ev.surface == SURF_BAR);
    assert(!pop_redraw(&ev));
    window.pending_state = 4;
    tl_done(&window, NULL);
    assert(window.state == 4 && !pop_redraw(&ev));
    window.pending_state |= 1;
    tl_done(&window, NULL);
    for (int i = 0; i < 3; i++) s->bufs[i].busy = true;
    assert(!pop_redraw(&ev));
    shm_buf_release(&s->bufs[1], NULL);
    assert(available_buffer(s) == 1 && pop_redraw(&ev) && !pop_redraw(&ev));

    s->last_draw_ms = monotonic_ms() + 1000;
    strcpy(window.pending_title, "new title");
    tl_done(&window, NULL);
    assert(s->title_redraw_pending && !pop_redraw(&ev));
    s->last_draw_ms = monotonic_ms() - TITLE_REDRAW_INTERVAL_MS;
    assert(pop_redraw(&ev) && !pop_redraw(&ev));
}
