#define _GNU_SOURCE
#include "wl_bridge.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <cairo/cairo.h>
#include <pango/pangocairo.h>

#include "proto/xdg-shell-client-protocol.h"
#include "proto/xdg-decoration-unstable-v1-client-protocol.h"
#include "proto/wlr-layer-shell-unstable-v1-client-protocol.h"
#include "proto/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "proto/ext-workspace-v1-client-protocol.h"
#include "proto/wlr-output-management-unstable-v1-client-protocol.h"

/* ---- Event ring queue ---- */
#define EV_Q_CAP 128
static wl_event_t g_evq[EV_Q_CAP];
static int g_evq_head = 0;
static int g_evq_tail = 0;

static void push_event(wl_event_t ev) {
    int next = (g_evq_tail + 1) % EV_Q_CAP;
    if (next == g_evq_head) return;
    g_evq[g_evq_tail] = ev;
    g_evq_tail = next;
}

static bool pop_event(wl_event_t *out) {
    if (g_evq_head == g_evq_tail) return false;
    *out = g_evq[g_evq_head];
    g_evq_head = (g_evq_head + 1) % EV_Q_CAP;
    return true;
}

/* ---- Signal handling ---- */
static volatile sig_atomic_t g_sig_reload = 0;
static volatile sig_atomic_t g_sig_quit = 0;

static void handle_sigusr1(int sig) { (void)sig; g_sig_reload = 1; }
static void handle_sigterm(int sig) { (void)sig; g_sig_quit = 1; }

/* ---- SHM Buffer ---- */
typedef struct {
    struct wl_buffer *buffer;
    void *data;
    size_t size;
    int32_t width;
    int32_t height;
    int32_t stride;
    bool busy;
    cairo_surface_t *cairo_surf;
    cairo_t *cr;
} shm_buf_t;

static void shm_buf_release(void *data, struct wl_buffer *wl_buffer) {
    (void)wl_buffer;
    shm_buf_t *b = (shm_buf_t *)data;
    b->busy = false;
}

static const struct wl_buffer_listener g_buf_listener = {
    .release = shm_buf_release,
};

static void shm_buf_destroy(shm_buf_t *b) {
    if (b->cr) { cairo_destroy(b->cr); b->cr = NULL; }
    if (b->cairo_surf) { cairo_surface_destroy(b->cairo_surf); b->cairo_surf = NULL; }
    if (b->buffer) { wl_buffer_destroy(b->buffer); b->buffer = NULL; }
    if (b->data && b->data != MAP_FAILED) { munmap(b->data, b->size); b->data = NULL; }
    b->size = 0; b->width = 0; b->height = 0; b->busy = false;
}

static int create_shm_file(size_t size) {
    int fd = memfd_create("bar-shm", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* ---- Surface container ---- */
typedef struct {
    bool active;
    bool configured;
    bool needs_redraw;
    int32_t width;
    int32_t height;
    struct wl_surface *wl_surf;
    struct zwlr_layer_surface_v1 *layer_surf;
    struct xdg_surface *xdg_surf;
    struct xdg_toplevel *xdg_top;
    struct zxdg_toplevel_decoration_v1 *xdg_deco;
    shm_buf_t bufs[2];
    int cur_buf;
} ui_surface_t;

/* ---- Global Wayland state ---- */
static struct wl_display *g_display = NULL;
static struct wl_registry *g_registry = NULL;
static struct wl_compositor *g_compositor = NULL;
static struct wl_shm *g_shm = NULL;
static struct wl_seat *g_seat = NULL;
static struct wl_pointer *g_pointer = NULL;
static struct wl_keyboard *g_keyboard = NULL;
static struct wl_output *g_output = NULL;
static struct zwlr_layer_shell_v1 *g_layer_shell = NULL;
static struct xdg_wm_base *g_xdg_wm = NULL;
static struct zxdg_decoration_manager_v1 *g_deco_mgr = NULL;

static int32_t g_output_w = 1920;
static int32_t g_output_h = 1080;

static ui_surface_t g_surfs[3];
static int g_pointer_surf = -1;
static int32_t g_pointer_x = 0;
static int32_t g_pointer_y = 0;
static uint32_t g_last_serial = 0;

/* XKB */
static struct xkb_context *g_xkb_ctx = NULL;
static struct xkb_keymap *g_xkb_keymap = NULL;
static struct xkb_state *g_xkb_state = NULL;
static int32_t g_key_mods = 0;

/* Cairo / Pango cached font descriptions */
static cairo_t *g_draw_cr = NULL;
static PangoLayout *g_measure_layout = NULL;
static cairo_surface_t *g_measure_surf = NULL;
static cairo_t *g_measure_cr = NULL;

static bool shm_buf_ensure(shm_buf_t *b, int32_t w, int32_t h) {
    if (b->buffer && b->width == w && b->height == h) return true;
    shm_buf_destroy(b);
    if (w <= 0 || h <= 0) return false;
    int32_t stride = w * 4;
    size_t size = (size_t)stride * (size_t)h;
    int fd = create_shm_file(size);
    if (fd < 0) return false;
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) { close(fd); return false; }
    struct wl_shm_pool *pool = wl_shm_create_pool(g_shm, fd, (int32_t)size);
    close(fd);
    if (!pool) { munmap(data, size); return false; }
    b->buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!b->buffer) { munmap(data, size); return false; }
    wl_buffer_add_listener(b->buffer, &g_buf_listener, b);
    b->data = data;
    b->size = size;
    b->width = w;
    b->height = h;
    b->stride = stride;
    b->busy = false;
    b->cairo_surf = cairo_image_surface_create_for_data(
        (unsigned char *)data, CAIRO_FORMAT_ARGB32, w, h, stride);
    b->cr = cairo_create(b->cairo_surf);
    return true;
}

static int find_surface_idx(struct wl_surface *s) {
    for (int i = 0; i < 3; i++) {
        if (g_surfs[i].active && g_surfs[i].wl_surf == s) return i;
    }
    return -1;
}

/* ---- wl_output ---- */
static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                         int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    (void)d; (void)o; (void)r;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        g_output_w = w;
        g_output_h = h;
    }
}
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static void out_name(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }
static void out_desc(void *d, struct wl_output *o, const char *desc) { (void)d; (void)o; (void)desc; }
static const struct wl_output_listener g_out_listener = {
    .geometry = out_geometry, .mode = out_mode, .done = out_done,
    .scale = out_scale, .name = out_name, .description = out_desc,
};

/* ---- wl_pointer ---- */
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
                      wl_fixed_t sx, wl_fixed_t sy) {
    (void)d; (void)p;
    g_last_serial = serial;
    g_pointer_surf = find_surface_idx(s);
    g_pointer_x = wl_fixed_to_int(sx);
    g_pointer_y = wl_fixed_to_int(sy);
    if (g_pointer_surf >= 0) {
        wl_event_t ev = { .kind = EV_POINTER_MOVE, .surface = g_pointer_surf, .x = g_pointer_x, .y = g_pointer_y };
        push_event(ev);
    }
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)p; (void)serial;
    int idx = find_surface_idx(s);
    if (idx >= 0) {
        wl_event_t ev = { .kind = EV_POINTER_LEAVE, .surface = idx, .x = -1, .y = -1 };
        push_event(ev);
    }
    if (g_pointer_surf == idx) g_pointer_surf = -1;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    (void)d; (void)p; (void)time;
    g_pointer_x = wl_fixed_to_int(sx);
    g_pointer_y = wl_fixed_to_int(sy);
    if (g_pointer_surf >= 0) {
        wl_event_t ev = { .kind = EV_POINTER_MOVE, .surface = g_pointer_surf, .x = g_pointer_x, .y = g_pointer_y };
        push_event(ev);
    }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t btn, uint32_t state) {
    (void)d; (void)p; (void)time;
    g_last_serial = serial;
    if (g_pointer_surf >= 0) {
        wl_event_t ev = {
            .kind = (state == WL_POINTER_BUTTON_STATE_PRESSED) ? EV_POINTER_DOWN : EV_POINTER_UP,
            .surface = g_pointer_surf, .x = g_pointer_x, .y = g_pointer_y, .button = (int32_t)btn
        };
        push_event(ev);
    }
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)d; (void)p; (void)time;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && g_pointer_surf >= 0) {
        int32_t delta = (wl_fixed_to_double(value) > 0) ? 1 : -1;
        wl_event_t ev = {
            .kind = EV_SCROLL, .surface = g_pointer_surf,
            .x = g_pointer_x, .y = g_pointer_y, .delta = delta
        };
        push_event(ev);
    }
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_rel_dir(void *d, struct wl_pointer *p, uint32_t a, uint32_t dir) { (void)d; (void)p; (void)a; (void)dir; }

static const struct wl_pointer_listener g_ptr_listener = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion,
    .button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
    .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete, .axis_value120 = ptr_axis_value120,
    .axis_relative_direction = ptr_axis_rel_dir,
};

/* ---- wl_keyboard ---- */
static void kb_keymap(void *d, struct wl_keyboard *kb, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)d; (void)kb;
    if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { close(fd); return; }
    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return;
    if (!g_xkb_ctx) g_xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (g_xkb_keymap) xkb_keymap_unref(g_xkb_keymap);
    if (g_xkb_state) xkb_state_unref(g_xkb_state);
    g_xkb_keymap = xkb_keymap_new_from_string(g_xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    if (g_xkb_keymap) g_xkb_state = xkb_state_new(g_xkb_keymap);
}
static void kb_enter(void *d, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {
    (void)d; (void)kb; (void)serial; (void)s; (void)keys;
}
static void kb_leave(void *d, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)kb; (void)serial; (void)s;
}
static void kb_key(void *d, struct wl_keyboard *kb, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)kb; (void)time;
    g_last_serial = serial;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !g_xkb_state) return;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(g_xkb_state, key + 8);
    uint32_t uni = xkb_state_key_get_utf32(g_xkb_state, key + 8);
    int32_t k = 0;
    switch (sym) {
        case XKB_KEY_BackSpace: k = KEY_BACKSPACE; uni = 0; break;
        case XKB_KEY_Return: case XKB_KEY_KP_Enter: k = KEY_ENTER; uni = 0; break;
        case XKB_KEY_Escape: k = KEY_ESCAPE; uni = 0; break;
        case XKB_KEY_Tab: k = KEY_TAB; uni = 0; break;
        case XKB_KEY_Up: k = KEY_UP; uni = 0; break;
        case XKB_KEY_Down: k = KEY_DOWN; uni = 0; break;
        case XKB_KEY_Left: k = KEY_LEFT; uni = 0; break;
        case XKB_KEY_Right: k = KEY_RIGHT; uni = 0; break;
        case XKB_KEY_Delete: k = KEY_DELETE; uni = 0; break;
        case XKB_KEY_Home: k = KEY_HOME; uni = 0; break;
        case XKB_KEY_End: k = KEY_END; uni = 0; break;
        case XKB_KEY_Page_Up: k = KEY_PGUP; uni = 0; break;
        case XKB_KEY_Page_Down: k = KEY_PGDN; uni = 0; break;
        default: break;
    }
    if (uni < 32) uni = 0;
    if (k != 0 || uni != 0) {
        wl_event_t ev = { .kind = EV_KEY, .key = k, .mods = g_key_mods, .unicode = uni };
        push_event(ev);
    }
}
static void kb_modifiers(void *d, struct wl_keyboard *kb, uint32_t serial,
                         uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
    (void)d; (void)kb; (void)serial;
    if (g_xkb_state) {
        xkb_state_update_mask(g_xkb_state, dep, lat, lock, 0, 0, grp);
        g_key_mods = 0;
        if (xkb_state_mod_name_is_active(g_xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) g_key_mods |= 1;
        if (xkb_state_mod_name_is_active(g_xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) g_key_mods |= 2;
        if (xkb_state_mod_name_is_active(g_xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) g_key_mods |= 4;
    }
}
static void kb_repeat(void *d, struct wl_keyboard *kb, int32_t rate, int32_t delay) {
    (void)d; (void)kb; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener g_kb_listener = {
    .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave,
    .key = kb_key, .modifiers = kb_modifiers, .repeat_info = kb_repeat,
};

/* ---- wl_seat ---- */
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
    (void)d;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !g_pointer) {
        g_pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(g_pointer, &g_ptr_listener, NULL);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !g_keyboard) {
        g_keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(g_keyboard, &g_kb_listener, NULL);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener g_seat_listener = { .capabilities = seat_caps, .name = seat_name };

/* ---- xdg_wm_base ---- */
static void xdg_wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) {
    (void)d; xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener g_xdg_wm_listener = { .ping = xdg_wm_ping };

/* ---- wl_registry ---- */
static void reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    (void)d;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        g_compositor = wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4 ? ver : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        g_shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        g_seat = wl_registry_bind(reg, name, &wl_seat_interface, ver < 7 ? ver : 7);
        wl_seat_add_listener(g_seat, &g_seat_listener, NULL);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && !g_output) {
        g_output = wl_registry_bind(reg, name, &wl_output_interface, ver < 4 ? ver : 4);
        wl_output_add_listener(g_output, &g_out_listener, NULL);
    } else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        g_layer_shell = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        g_xdg_wm = wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 2 ? ver : 2);
        xdg_wm_base_add_listener(g_xdg_wm, &g_xdg_wm_listener, NULL);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        g_deco_mgr = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener g_reg_listener = { .global = reg_global, .global_remove = reg_remove };

/* ---- Layer surface listener ---- */
static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
    int idx = (int)(intptr_t)data;
    ui_surface_t *s = &g_surfs[idx];
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (w > 0) s->width = (int32_t)w;
    if (h > 0) s->height = (int32_t)h;
    s->configured = true;
    s->needs_redraw = true;
    wl_event_t ev = { .kind = EV_REDRAW, .surface = idx };
    push_event(ev);
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    (void)ls;
    int idx = (int)(intptr_t)data;
    wl_event_t ev = { .kind = EV_CLOSE, .surface = idx };
    push_event(ev);
}
static const struct zwlr_layer_surface_v1_listener g_layer_listener = {
    .configure = layer_configure, .closed = layer_closed,
};

/* ---- XDG surface listener ---- */
static void xdg_surf_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    int idx = (int)(intptr_t)data;
    ui_surface_t *s = &g_surfs[idx];
    xdg_surface_ack_configure(xs, serial);
    s->configured = true;
    s->needs_redraw = true;
    wl_event_t ev = { .kind = EV_REDRAW, .surface = idx };
    push_event(ev);
}
static const struct xdg_surface_listener g_xdg_surf_listener = { .configure = xdg_surf_configure };

static void xdg_top_configure(void *data, struct xdg_toplevel *xt, int32_t w, int32_t h, struct wl_array *states) {
    (void)xt; (void)states;
    int idx = (int)(intptr_t)data;
    ui_surface_t *s = &g_surfs[idx];
    if (w > 0) s->width = w;
    if (h > 0) s->height = h;
}
static void xdg_top_close(void *data, struct xdg_toplevel *xt) {
    (void)xt;
    int idx = (int)(intptr_t)data;
    wl_event_t ev = { .kind = EV_CLOSE, .surface = idx };
    push_event(ev);
}
static const struct xdg_toplevel_listener g_xdg_top_listener = {
    .configure = xdg_top_configure, .close = xdg_top_close,
};

/* ---- Public API ---- */
bool wl_init(bool need_toplevel, bool need_workspace, bool need_output) {
    (void)need_toplevel; (void)need_workspace; (void)need_output;
    memset(g_surfs, 0, sizeof(g_surfs));
    signal(SIGUSR1, handle_sigusr1);
    signal(SIGTERM, handle_sigterm);
    signal(SIGINT, handle_sigterm);
    signal(SIGCHLD, SIG_IGN);

    g_display = wl_display_connect(NULL);
    if (!g_display) return false;
    g_registry = wl_display_get_registry(g_display);
    wl_registry_add_listener(g_registry, &g_reg_listener, NULL);
    wl_display_roundtrip(g_display);
    wl_display_roundtrip(g_display);

    g_measure_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    g_measure_cr = cairo_create(g_measure_surf);
    g_measure_layout = pango_cairo_create_layout(g_measure_cr);
    return (g_compositor != NULL && g_shm != NULL);
}

void wl_shutdown(void) {
    wl_close_popup();
    for (int i = 0; i < 3; i++) {
        if (!g_surfs[i].active) continue;
        shm_buf_destroy(&g_surfs[i].bufs[0]);
        shm_buf_destroy(&g_surfs[i].bufs[1]);
        if (g_surfs[i].xdg_deco) zxdg_toplevel_decoration_v1_destroy(g_surfs[i].xdg_deco);
        if (g_surfs[i].xdg_top) xdg_toplevel_destroy(g_surfs[i].xdg_top);
        if (g_surfs[i].xdg_surf) xdg_surface_destroy(g_surfs[i].xdg_surf);
        if (g_surfs[i].layer_surf) zwlr_layer_surface_v1_destroy(g_surfs[i].layer_surf);
        if (g_surfs[i].wl_surf) wl_surface_destroy(g_surfs[i].wl_surf);
        g_surfs[i].active = false;
    }
    if (g_measure_layout) { g_object_unref(g_measure_layout); g_measure_layout = NULL; }
    if (g_measure_cr) { cairo_destroy(g_measure_cr); g_measure_cr = NULL; }
    if (g_measure_surf) { cairo_surface_destroy(g_measure_surf); g_measure_surf = NULL; }
    if (g_xkb_state) { xkb_state_unref(g_xkb_state); g_xkb_state = NULL; }
    if (g_xkb_keymap) { xkb_keymap_unref(g_xkb_keymap); g_xkb_keymap = NULL; }
    if (g_xkb_ctx) { xkb_context_unref(g_xkb_ctx); g_xkb_ctx = NULL; }
    if (g_display) { wl_display_disconnect(g_display); g_display = NULL; }
}

bool wl_create_bar(int32_t height, int32_t edge_top) {
    if (!g_layer_shell || !g_compositor) return false;
    ui_surface_t *s = &g_surfs[SURF_BAR];
    s->active = true;
    s->width = g_output_w;
    s->height = height;
    s->wl_surf = wl_compositor_create_surface(g_compositor);
    s->layer_surf = zwlr_layer_shell_v1_get_layer_surface(
        g_layer_shell, s->wl_surf, NULL, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "bar");
    uint32_t anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                      (edge_top ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP : ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_anchor(s->layer_surf, anchor);
    zwlr_layer_surface_v1_set_size(s->layer_surf, 0, (uint32_t)height);
    zwlr_layer_surface_v1_set_exclusive_zone(s->layer_surf, height);
    zwlr_layer_surface_v1_set_keyboard_interactivity(s->layer_surf, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_add_listener(s->layer_surf, &g_layer_listener, (void *)(intptr_t)SURF_BAR);
    wl_surface_commit(s->wl_surf);
    wl_display_roundtrip(g_display);
    return true;
}

bool wl_open_popup(int32_t x, int32_t y, int32_t w, int32_t h, bool anchor_right, bool keyboard) {
    wl_close_popup();
    if (!g_layer_shell || !g_compositor) return false;
    ui_surface_t *s = &g_surfs[SURF_POPUP];
    s->active = true;
    s->width = w;
    s->height = h;
    s->wl_surf = wl_compositor_create_surface(g_compositor);
    s->layer_surf = zwlr_layer_shell_v1_get_layer_surface(
        g_layer_shell, s->wl_surf, NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "bar-popup");
    uint32_t anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                      (anchor_right ? ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT : ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
    zwlr_layer_surface_v1_set_anchor(s->layer_surf, anchor);
    zwlr_layer_surface_v1_set_size(s->layer_surf, (uint32_t)w, (uint32_t)h);
    zwlr_layer_surface_v1_set_margin(s->layer_surf, 0, anchor_right ? x : 0, y, anchor_right ? 0 : x);
    zwlr_layer_surface_v1_set_exclusive_zone(s->layer_surf, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        s->layer_surf, keyboard ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND
                                : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_add_listener(s->layer_surf, &g_layer_listener, (void *)(intptr_t)SURF_POPUP);
    wl_surface_commit(s->wl_surf);
    wl_display_flush(g_display);
    return true;
}

void wl_close_popup(void) {
    ui_surface_t *s = &g_surfs[SURF_POPUP];
    if (!s->active) return;
    shm_buf_destroy(&s->bufs[0]);
    shm_buf_destroy(&s->bufs[1]);
    if (s->layer_surf) { zwlr_layer_surface_v1_destroy(s->layer_surf); s->layer_surf = NULL; }
    if (s->wl_surf) { wl_surface_destroy(s->wl_surf); s->wl_surf = NULL; }
    s->active = false;
    s->configured = false;
    if (g_pointer_surf == SURF_POPUP) g_pointer_surf = -1;
    wl_display_flush(g_display);
}

bool wl_popup_is_open(void) { return g_surfs[SURF_POPUP].active; }

bool wl_create_window(gs_str_t title, gs_str_t app_id, int32_t w, int32_t h) {
    if (!g_xdg_wm || !g_compositor) return false;
    ui_surface_t *s = &g_surfs[SURF_WINDOW];
    s->active = true;
    s->width = w;
    s->height = h;
    s->wl_surf = wl_compositor_create_surface(g_compositor);
    s->xdg_surf = xdg_wm_base_get_xdg_surface(g_xdg_wm, s->wl_surf);
    xdg_surface_add_listener(s->xdg_surf, &g_xdg_surf_listener, (void *)(intptr_t)SURF_WINDOW);
    s->xdg_top = xdg_surface_get_toplevel(s->xdg_surf);
    xdg_toplevel_add_listener(s->xdg_top, &g_xdg_top_listener, (void *)(intptr_t)SURF_WINDOW);

    char tbuf[128], abuf[128];
    int tl = title.len < 127 ? (int)title.len : 127;
    int al = app_id.len < 127 ? (int)app_id.len : 127;
    memcpy(tbuf, title.data, (size_t)tl); tbuf[tl] = '\0';
    memcpy(abuf, app_id.data, (size_t)al); abuf[al] = '\0';
    xdg_toplevel_set_title(s->xdg_top, tbuf);
    xdg_toplevel_set_app_id(s->xdg_top, abuf);
    if (g_deco_mgr) {
        s->xdg_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(g_deco_mgr, s->xdg_top);
        zxdg_toplevel_decoration_v1_set_mode(s->xdg_deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    wl_surface_commit(s->wl_surf);
    wl_display_roundtrip(g_display);
    return true;
}

int32_t wl_poll_event(wl_event_t *ev, int32_t timeout_ms) {
    if (g_sig_quit) {
        ev->kind = EV_CLOSE; ev->surface = -1;
        return 1;
    }
    if (g_sig_reload) {
        g_sig_reload = 0;
        ev->kind = EV_SIGNAL; ev->surface = -1;
        return 1;
    }
    if (pop_event(ev)) return 1;

    while (wl_display_prepare_read(g_display) != 0) {
        wl_display_dispatch_pending(g_display);
        if (pop_event(ev)) return 1;
    }
    wl_display_flush(g_display);

    struct pollfd pfd = { .fd = wl_display_get_fd(g_display), .events = POLLIN };
    int r = poll(&pfd, 1, timeout_ms);
    if (r > 0 && (pfd.revents & POLLIN)) {
        wl_display_read_events(g_display);
        wl_display_dispatch_pending(g_display);
    } else {
        wl_display_cancel_read(g_display);
    }

    if (g_sig_quit) { ev->kind = EV_CLOSE; ev->surface = -1; return 1; }
    if (g_sig_reload) { g_sig_reload = 0; ev->kind = EV_SIGNAL; ev->surface = -1; return 1; }
    if (pop_event(ev)) return 1;
    if (r == 0) { ev->kind = EV_TIMER; ev->surface = -1; return 1; }
    return 0;
}

void wl_request_redraw(int32_t surface) {
    if (surface < 0 || surface >= 3 || !g_surfs[surface].active) return;
    g_surfs[surface].needs_redraw = true;
    wl_event_t ev = { .kind = EV_REDRAW, .surface = surface };
    push_event(ev);
}

int32_t wl_get_width(int32_t surface) { return (surface >= 0 && surface < 3) ? g_surfs[surface].width : 0; }
int32_t wl_get_height(int32_t surface) { return (surface >= 0 && surface < 3) ? g_surfs[surface].height : 0; }
int32_t wl_get_output_width(void) { return g_output_w; }
int32_t wl_get_output_height(void) { return g_output_h; }

/* ---- Drawing ---- */
bool wl_begin_draw(int32_t surface) {
    if (surface < 0 || surface >= 3) return false;
    ui_surface_t *s = &g_surfs[surface];
    if (!s->active || !s->configured || s->width <= 0 || s->height <= 0) return false;
    int idx = s->bufs[0].busy ? 1 : 0;
    if (!shm_buf_ensure(&s->bufs[idx], s->width, s->height)) return false;
    s->cur_buf = idx;
    g_draw_cr = s->bufs[idx].cr;
    cairo_save(g_draw_cr);
    return true;
}

void wl_end_draw(int32_t surface) {
    if (surface < 0 || surface >= 3 || !g_draw_cr) return;
    ui_surface_t *s = &g_surfs[surface];
    cairo_restore(g_draw_cr);
    g_draw_cr = NULL;
    shm_buf_t *b = &s->bufs[s->cur_buf];
    b->busy = true;
    wl_surface_attach(s->wl_surf, b->buffer, 0, 0);
    wl_surface_damage_buffer(s->wl_surf, 0, 0, b->width, b->height);
    wl_surface_commit(s->wl_surf);
    wl_display_flush(g_display);
    s->needs_redraw = false;
}

void wl_set_color(uint32_t rgba) {
    if (!g_draw_cr) return;
    double r = ((rgba >> 24) & 0xFF) / 255.0;
    double g = ((rgba >> 16) & 0xFF) / 255.0;
    double b = ((rgba >> 8) & 0xFF) / 255.0;
    double a = (rgba & 0xFF) / 255.0;
    cairo_set_source_rgba(g_draw_cr, r, g, b, a);
}

void wl_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_draw_cr || w <= 0 || h <= 0) return;
    cairo_rectangle(g_draw_cr, x, y, w, h);
    cairo_fill(g_draw_cr);
}

void wl_fill_rounded(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r) {
    if (!g_draw_cr || w <= 0 || h <= 0) return;
    if (r <= 0) { wl_fill_rect(x, y, w, h); return; }
    double rad = (double)r;
    double pi = 3.14159265358979323846;
    cairo_new_sub_path(g_draw_cr);
    cairo_arc(g_draw_cr, x + w - rad, y + rad, rad, -pi / 2, 0);
    cairo_arc(g_draw_cr, x + w - rad, y + h - rad, rad, 0, pi / 2);
    cairo_arc(g_draw_cr, x + rad, y + h - rad, rad, pi / 2, pi);
    cairo_arc(g_draw_cr, x + rad, y + rad, rad, pi, 3 * pi / 2);
    cairo_close_path(g_draw_cr);
    cairo_fill(g_draw_cr);
}

void wl_stroke_rect(int32_t x, int32_t y, int32_t w, int32_t h, double lw) {
    if (!g_draw_cr || w <= 0 || h <= 0) return;
    cairo_set_line_width(g_draw_cr, lw);
    cairo_rectangle(g_draw_cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0);
    cairo_stroke(g_draw_cr);
}

void wl_draw_line(double x1, double y1, double x2, double y2, double lw) {
    if (!g_draw_cr) return;
    cairo_set_line_width(g_draw_cr, lw);
    cairo_move_to(g_draw_cr, x1, y1);
    cairo_line_to(g_draw_cr, x2, y2);
    cairo_stroke(g_draw_cr);
}

void wl_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_draw_cr) return;
    cairo_save(g_draw_cr);
    cairo_rectangle(g_draw_cr, x, y, w, h);
    cairo_clip(g_draw_cr);
}

void wl_unclip(void) {
    if (!g_draw_cr) return;
    cairo_restore(g_draw_cr);
}

static PangoFontDescription *make_font_desc(int32_t mono, int32_t size_pt, bool bold) {
    char buf[96];
    snprintf(buf, sizeof(buf), "%s %s%d",
             mono ? "IBM Plex Mono" : "IBM Plex Sans",
             bold ? "Bold " : "", size_pt);
    return pango_font_description_from_string(buf);
}

void wl_draw_text(gs_str_t text, int32_t x, int32_t y, int32_t max_w, int32_t mono, int32_t size_pt, bool bold, int32_t align) {
    if (!g_draw_cr || text.len <= 0) return;
    PangoLayout *layout = pango_cairo_create_layout(g_draw_cr);
    PangoFontDescription *fd = make_font_desc(mono, size_pt, bold);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(layout, (const char *)text.data, (int)text.len);
    if (max_w > 0) {
        pango_layout_set_width(layout, max_w * PANGO_SCALE);
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        if (align == 1) pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
        else if (align == 2) pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
    }
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    cairo_move_to(g_draw_cr, x, y);
    pango_cairo_show_layout(g_draw_cr, layout);
    g_object_unref(layout);
}

int32_t wl_measure_text(gs_str_t text, int32_t mono, int32_t size_pt, bool bold) {
    if (!g_measure_layout || text.len <= 0) return 0;
    PangoFontDescription *fd = make_font_desc(mono, size_pt, bold);
    pango_layout_set_font_description(g_measure_layout, fd);
    pango_font_description_free(fd);
    pango_layout_set_width(g_measure_layout, -1);
    pango_layout_set_ellipsize(g_measure_layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_text(g_measure_layout, (const char *)text.data, (int)text.len);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(g_measure_layout, &tw, &th);
    return tw;
}
