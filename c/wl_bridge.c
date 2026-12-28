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
#include <ft2build.h>
#include FT_FREETYPE_H
#include <png.h>
#include <ctype.h>

#include "proto/xdg-shell-client-protocol.h"
#include "proto/xdg-decoration-unstable-v1-client-protocol.h"
#include "proto/wlr-layer-shell-unstable-v1-client-protocol.h"
#include "proto/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "proto/ext-workspace-v1-client-protocol.h"
#include "proto/wlr-output-management-unstable-v1-client-protocol.h"
#include "proto/cursor-shape-v1-client-protocol.h"

/* ---- Event ring queue ---- */
#define EV_Q_CAP 256
static wl_event_t g_evq[EV_Q_CAP];
static int g_evq_head = 0;
static int g_evq_tail = 0;

static void push_event(wl_event_t ev) {
    /* Coalesce consecutive pointer move events for the same surface */
    if (ev.kind == EV_POINTER_MOVE && g_evq_head != g_evq_tail) {
        int prev = (g_evq_tail + EV_Q_CAP - 1) % EV_Q_CAP;
        if (g_evq[prev].kind == EV_POINTER_MOVE && g_evq[prev].surface == ev.surface) {
            g_evq[prev].x = ev.x;
            g_evq[prev].y = ev.y;
            return;
        }
    }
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
static volatile sig_atomic_t g_sig_usr2 = 0;
static volatile sig_atomic_t g_sig_quit = 0;

static void handle_sigusr1(int sig) { (void)sig; g_sig_reload = 1; }
static void handle_sigusr2(int sig) { (void)sig; g_sig_usr2 = 1; }
static void handle_sigterm(int sig) { (void)sig; g_sig_quit = 1; }

/* ---- SHM Buffer ---- */
typedef struct {
    struct wl_buffer *buffer;
    uint32_t *pixels;
    size_t size;
    int32_t width;
    int32_t height;
    bool busy;
} shm_buf_t;

static void shm_buf_release(void *data, struct wl_buffer *wl_buffer) {
    (void)wl_buffer;
    shm_buf_t *b = (shm_buf_t *)data;
    b->busy = false;
}
static const struct wl_buffer_listener g_buf_listener = { .release = shm_buf_release };

static void shm_buf_destroy(shm_buf_t *b) {
    if (b->buffer) { wl_buffer_destroy(b->buffer); b->buffer = NULL; }
    if (b->pixels && b->pixels != MAP_FAILED) { munmap(b->pixels, b->size); b->pixels = NULL; }
    b->size = 0; b->width = 0; b->height = 0; b->busy = false;
}

static int create_shm_file(size_t size) {
    int fd = memfd_create("bar-shm", MFD_CLOEXEC);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) < 0) { close(fd); return -1; }
    return fd;
}

/* ---- Surface container ---- */
typedef struct {
    bool active;
    bool configured;
    bool redraw_pending;
    bool title_redraw_pending;
    int64_t last_draw_ms;
    int32_t width;
    int32_t height;
    struct wl_surface *wl_surf;
    struct zwlr_layer_surface_v1 *layer_surf;
    struct xdg_surface *xdg_surf;
    struct xdg_toplevel *xdg_top;
    struct zxdg_toplevel_decoration_v1 *xdg_deco;
    shm_buf_t bufs[3];
    int cur_buf;
    int last_buf;
    int32_t dirty_x0, dirty_y0, dirty_x1, dirty_y1;
} ui_surface_t;

/* ---- Foreign Toplevels ---- */
#define MAX_TOPLEVELS 64
typedef struct {
    bool used;
    bool initialized;
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char title[256];
    char app_id[128];
    int32_t state; /* bit0: active, bit1: minimized, bit2: maximized, bit3: fullscreen */
    int32_t pending_state;
    char pending_title[256];
    char pending_app_id[128];
} toplevel_t;

static toplevel_t g_toplevels[MAX_TOPLEVELS];
static struct zwlr_foreign_toplevel_manager_v1 *g_toplevel_mgr = NULL;

/* ---- Workspaces (ext-workspace-v1) ---- */
#define MAX_WORKSPACES 16
typedef struct {
    bool used;
    struct ext_workspace_handle_v1 *handle;
    char name[64];
    int32_t state; /* bit0: active, bit1: urgent, bit2: hidden */
} workspace_t;

static workspace_t g_workspaces[MAX_WORKSPACES];
static struct ext_workspace_manager_v1 *g_ws_mgr = NULL;

/* ---- Output Management (wlr-output-management) ---- */
#define MAX_HEADS 8
#define MAX_MODES 48
typedef struct {
    struct zwlr_output_mode_v1 *handle;
    int32_t width;
    int32_t height;
    int32_t refresh;
    bool preferred;
} out_mode_t;

typedef struct {
    bool used;
    struct zwlr_output_head_v1 *handle;
    char name[64];
    char desc[128];
    bool enabled;
    double scale;
    struct zwlr_output_mode_v1 *current_mode;
    out_mode_t modes[MAX_MODES];
    int mode_count;
} out_head_t;

static out_head_t g_heads[MAX_HEADS];
static struct zwlr_output_manager_v1 *g_out_mgr = NULL;
static uint32_t g_out_serial = 0;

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
static struct wp_cursor_shape_manager_v1 *g_cursor_mgr = NULL;
static struct wp_cursor_shape_device_v1 *g_cursor_dev = NULL;

static bool g_want_toplevel = false;
static bool g_want_workspace = false;
static bool g_want_output = false;

static int32_t g_output_w = 1920;
static int32_t g_output_h = 1080;
static int32_t g_extra_fd = -1;
static int32_t g_extra_fd2 = -1;
static int32_t g_extra_fd3 = -1;

static ui_surface_t g_surfs[3];
static int64_t g_next_timer_ms = 0;

// Titles are informational. Keep the latest one without repainting at terminal update rates.
#define TITLE_REDRAW_INTERVAL_MS 50

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int g_pointer_surf = -1;
static int32_t g_pointer_x = 0;
static int32_t g_pointer_y = 0;

/* XKB */
static struct xkb_context *g_xkb_ctx = NULL;
static struct xkb_keymap *g_xkb_keymap = NULL;
static struct xkb_state *g_xkb_state = NULL;
static int32_t g_key_mods = 0;

/* FreeType2 */
static FT_Library g_ft = NULL;
static FT_Face g_faces[4] = { NULL, NULL, NULL, NULL }; /* 0: sans, 1: sans-bold, 2: mono, 3: mono-bold */
static void clear_glyph_cache(void);

/* Current draw state */
static uint32_t *g_pix = NULL;
static int32_t g_dw = 0, g_dh = 0;
static int32_t g_cx0 = 0, g_cy0 = 0, g_cx1 = 0, g_cy1 = 0;
static uint8_t g_cr = 255, g_cg = 255, g_cb = 255, g_ca = 255;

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
    b->pixels = (uint32_t *)data;
    b->size = size;
    b->width = w;
    b->height = h;
    b->busy = false;
    return true;
}

static int find_surface_idx(struct wl_surface *s) {
    for (int i = 0; i < 3; i++) {
        if (g_surfs[i].active && g_surfs[i].wl_surf == s) return i;
    }
    return -1;
}

/* ---- Foreign Toplevel Listeners ---- */
static void tl_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title) {
    (void)h;
    toplevel_t *t = (toplevel_t *)data;
    snprintf(t->pending_title, sizeof(t->pending_title), "%s", title ? title : "");
}
static void tl_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *app_id) {
    (void)h;
    toplevel_t *t = (toplevel_t *)data;
    snprintf(t->pending_app_id, sizeof(t->pending_app_id), "%s", app_id ? app_id : "");
}
static void tl_output_enter(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)d; (void)h; (void)o; }
static void tl_output_leave(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)d; (void)h; (void)o; }
static void tl_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *arr) {
    (void)h;
    toplevel_t *t = (toplevel_t *)data;
    int32_t st = 0;
    uint32_t *p;
    wl_array_for_each(p, arr) {
        if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) st |= 1;
        else if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) st |= 2;
        else if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) st |= 4;
        else if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) st |= 8;
    }
    t->pending_state = st;
}
static void tl_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)h;
    toplevel_t *t = (toplevel_t *)data;
    bool changed = !t->initialized || ((t->state ^ t->pending_state) & 3) ||
                   strcmp(t->app_id, t->pending_app_id);
    bool title_changed = strcmp(t->title, t->pending_title) != 0;
    t->initialized = true;
    memcpy(t->title, t->pending_title, sizeof(t->title));
    memcpy(t->app_id, t->pending_app_id, sizeof(t->app_id));
    t->state = t->pending_state;
    if (changed) wl_request_redraw(SURF_BAR);
    else if (title_changed && g_surfs[SURF_BAR].active) g_surfs[SURF_BAR].title_redraw_pending = true;
}
static void tl_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
    toplevel_t *t = (toplevel_t *)data;
    zwlr_foreign_toplevel_handle_v1_destroy(h);
    memset(t, 0, sizeof(*t));
    wl_request_redraw(SURF_BAR);
}
static void tl_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p) {
    (void)d; (void)h; (void)p;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener g_tl_handle_listener = {
    .title = tl_title, .app_id = tl_app_id,
    .output_enter = tl_output_enter, .output_leave = tl_output_leave,
    .state = tl_state, .done = tl_done, .closed = tl_closed, .parent = tl_parent,
};

static void tl_mgr_toplevel(void *d, struct zwlr_foreign_toplevel_manager_v1 *m,
                            struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)d; (void)m;
    for (int i = 0; i < MAX_TOPLEVELS; i++) {
        if (!g_toplevels[i].used) {
            memset(&g_toplevels[i], 0, sizeof(g_toplevels[i]));
            g_toplevels[i].used = true;
            g_toplevels[i].handle = h;
            zwlr_foreign_toplevel_handle_v1_add_listener(h, &g_tl_handle_listener, &g_toplevels[i]);
            return;
        }
    }
    zwlr_foreign_toplevel_handle_v1_destroy(h);
}
static void tl_mgr_finished(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener g_tl_mgr_listener = {
    .toplevel = tl_mgr_toplevel, .finished = tl_mgr_finished,
};

/* ---- Workspace Listeners (ext-workspace-v1) ---- */
static void ws_id(void *d, struct ext_workspace_handle_v1 *h, const char *id) { (void)d; (void)h; (void)id; }
static void ws_name(void *d, struct ext_workspace_handle_v1 *h, const char *name) {
    (void)h;
    workspace_t *w = (workspace_t *)d;
    snprintf(w->name, sizeof(w->name), "%s", name ? name : "");
}
static void ws_coords(void *d, struct ext_workspace_handle_v1 *h, struct wl_array *c) { (void)d; (void)h; (void)c; }
static void ws_state(void *d, struct ext_workspace_handle_v1 *h, uint32_t st) {
    (void)h;
    workspace_t *w = (workspace_t *)d;
    int32_t s = 0;
    if (st & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) s |= 1;
    if (st & EXT_WORKSPACE_HANDLE_V1_STATE_URGENT) s |= 2;
    if (st & EXT_WORKSPACE_HANDLE_V1_STATE_HIDDEN) s |= 4;
    w->state = s;
}
static void ws_caps(void *d, struct ext_workspace_handle_v1 *h, uint32_t c) { (void)d; (void)h; (void)c; }
static void ws_removed(void *d, struct ext_workspace_handle_v1 *h) {
    workspace_t *w = (workspace_t *)d;
    ext_workspace_handle_v1_destroy(h);
    memset(w, 0, sizeof(*w));
}
static const struct ext_workspace_handle_v1_listener g_ws_handle_listener = {
    .id = ws_id, .name = ws_name, .coordinates = ws_coords,
    .state = ws_state, .capabilities = ws_caps, .removed = ws_removed,
};

static void wsg_caps(void *d, struct ext_workspace_group_handle_v1 *g, uint32_t c) { (void)d; (void)g; (void)c; }
static void wsg_out_enter(void *d, struct ext_workspace_group_handle_v1 *g, struct wl_output *o) { (void)d; (void)g; (void)o; }
static void wsg_out_leave(void *d, struct ext_workspace_group_handle_v1 *g, struct wl_output *o) { (void)d; (void)g; (void)o; }
static void wsg_ws_enter(void *d, struct ext_workspace_group_handle_v1 *g, struct ext_workspace_handle_v1 *w) { (void)d; (void)g; (void)w; }
static void wsg_ws_leave(void *d, struct ext_workspace_group_handle_v1 *g, struct ext_workspace_handle_v1 *w) { (void)d; (void)g; (void)w; }
static void wsg_removed(void *d, struct ext_workspace_group_handle_v1 *g) { (void)d; ext_workspace_group_handle_v1_destroy(g); }
static const struct ext_workspace_group_handle_v1_listener g_wsg_listener = {
    .capabilities = wsg_caps, .output_enter = wsg_out_enter, .output_leave = wsg_out_leave,
    .workspace_enter = wsg_ws_enter, .workspace_leave = wsg_ws_leave, .removed = wsg_removed,
};

static void ws_mgr_group(void *d, struct ext_workspace_manager_v1 *m, struct ext_workspace_group_handle_v1 *g) {
    (void)d; (void)m;
    ext_workspace_group_handle_v1_add_listener(g, &g_wsg_listener, NULL);
}
static void ws_mgr_workspace(void *d, struct ext_workspace_manager_v1 *m, struct ext_workspace_handle_v1 *h) {
    (void)d; (void)m;
    for (int i = 0; i < MAX_WORKSPACES; i++) {
        if (!g_workspaces[i].used) {
            memset(&g_workspaces[i], 0, sizeof(g_workspaces[i]));
            g_workspaces[i].used = true;
            g_workspaces[i].handle = h;
            ext_workspace_handle_v1_add_listener(h, &g_ws_handle_listener, &g_workspaces[i]);
            return;
        }
    }
    ext_workspace_handle_v1_destroy(h);
}
static void ws_mgr_done(void *d, struct ext_workspace_manager_v1 *m) {
    (void)d; (void)m;
    wl_request_redraw(SURF_BAR);
}
static void ws_mgr_finished(void *d, struct ext_workspace_manager_v1 *m) { (void)d; (void)m; }
static const struct ext_workspace_manager_v1_listener g_ws_mgr_listener = {
    .workspace_group = ws_mgr_group, .workspace = ws_mgr_workspace,
    .done = ws_mgr_done, .finished = ws_mgr_finished,
};

/* ---- Output Management Listeners (wlr-output-management) ---- */
static void om_size(void *d, struct zwlr_output_mode_v1 *m, int32_t w, int32_t h) {
    (void)m; out_mode_t *om = (out_mode_t *)d; om->width = w; om->height = h;
}
static void om_refresh(void *d, struct zwlr_output_mode_v1 *m, int32_t r) {
    (void)m; out_mode_t *om = (out_mode_t *)d; om->refresh = r;
}
static void om_preferred(void *d, struct zwlr_output_mode_v1 *m) {
    (void)m; out_mode_t *om = (out_mode_t *)d; om->preferred = true;
}
static void om_finished(void *d, struct zwlr_output_mode_v1 *m) {
    (void)d; zwlr_output_mode_v1_destroy(m);
}
static const struct zwlr_output_mode_v1_listener g_om_listener = {
    .size = om_size, .refresh = om_refresh, .preferred = om_preferred, .finished = om_finished,
};

static void oh_name(void *d, struct zwlr_output_head_v1 *h, const char *n) {
    (void)h; out_head_t *oh = (out_head_t *)d; snprintf(oh->name, sizeof(oh->name), "%s", n ? n : "");
}
static void oh_desc(void *d, struct zwlr_output_head_v1 *h, const char *desc) {
    (void)h; out_head_t *oh = (out_head_t *)d; snprintf(oh->desc, sizeof(oh->desc), "%s", desc ? desc : "");
}
static void oh_phys(void *d, struct zwlr_output_head_v1 *h, int32_t w, int32_t ht) { (void)d; (void)h; (void)w; (void)ht; }
static void oh_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) {
    (void)h;
    out_head_t *oh = (out_head_t *)d;
    if (oh->mode_count < MAX_MODES) {
        out_mode_t *om = &oh->modes[oh->mode_count++];
        memset(om, 0, sizeof(*om));
        om->handle = m;
        zwlr_output_mode_v1_add_listener(m, &g_om_listener, om);
    }
}
static void oh_enabled(void *d, struct zwlr_output_head_v1 *h, int32_t en) {
    (void)h; ((out_head_t *)d)->enabled = (en != 0);
}
static void oh_cur_mode(void *d, struct zwlr_output_head_v1 *h, struct zwlr_output_mode_v1 *m) {
    (void)h; ((out_head_t *)d)->current_mode = m;
}
static void oh_pos(void *d, struct zwlr_output_head_v1 *h, int32_t x, int32_t y) { (void)d; (void)h; (void)x; (void)y; }
static void oh_transform(void *d, struct zwlr_output_head_v1 *h, int32_t t) { (void)d; (void)h; (void)t; }
static void oh_scale(void *d, struct zwlr_output_head_v1 *h, wl_fixed_t s) {
    (void)h; ((out_head_t *)d)->scale = wl_fixed_to_double(s);
}
static void oh_finished(void *d, struct zwlr_output_head_v1 *h) {
    out_head_t *oh = (out_head_t *)d;
    zwlr_output_head_v1_destroy(h);
    memset(oh, 0, sizeof(*oh));
}
static void oh_make(void *d, struct zwlr_output_head_v1 *h, const char *m) { (void)d; (void)h; (void)m; }
static void oh_model(void *d, struct zwlr_output_head_v1 *h, const char *m) { (void)d; (void)h; (void)m; }
static void oh_serial(void *d, struct zwlr_output_head_v1 *h, const char *s) { (void)d; (void)h; (void)s; }
static void oh_adaptive(void *d, struct zwlr_output_head_v1 *h, uint32_t st) { (void)d; (void)h; (void)st; }

static const struct zwlr_output_head_v1_listener g_oh_listener = {
    .name = oh_name, .description = oh_desc, .physical_size = oh_phys,
    .mode = oh_mode, .enabled = oh_enabled, .current_mode = oh_cur_mode,
    .position = oh_pos, .transform = oh_transform, .scale = oh_scale,
    .finished = oh_finished, .make = oh_make, .model = oh_model,
    .serial_number = oh_serial, .adaptive_sync = oh_adaptive,
};

static void out_mgr_head(void *d, struct zwlr_output_manager_v1 *m, struct zwlr_output_head_v1 *h) {
    (void)d; (void)m;
    for (int i = 0; i < MAX_HEADS; i++) {
        if (!g_heads[i].used) {
            memset(&g_heads[i], 0, sizeof(g_heads[i]));
            g_heads[i].used = true;
            g_heads[i].handle = h;
            g_heads[i].scale = 1.0;
            zwlr_output_head_v1_add_listener(h, &g_oh_listener, &g_heads[i]);
            return;
        }
    }
    zwlr_output_head_v1_destroy(h);
}
static void out_mgr_done(void *d, struct zwlr_output_manager_v1 *m, uint32_t serial) {
    (void)d; (void)m;
    g_out_serial = serial;
    wl_event_t ev = { .kind = EV_OUTPUT, .surface = SURF_WINDOW };
    push_event(ev);
}
static void out_mgr_finished(void *d, struct zwlr_output_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_output_manager_v1_listener g_out_mgr_listener = {
    .head = out_mgr_head, .done = out_mgr_done, .finished = out_mgr_finished,
};

static int g_cfg_result = 0;
static void cfg_succeeded(void *d, struct zwlr_output_configuration_v1 *c) {
    (void)d; g_cfg_result = 1; zwlr_output_configuration_v1_destroy(c);
}
static void cfg_failed(void *d, struct zwlr_output_configuration_v1 *c) {
    (void)d; g_cfg_result = -1; zwlr_output_configuration_v1_destroy(c);
}
static void cfg_cancelled(void *d, struct zwlr_output_configuration_v1 *c) {
    (void)d; g_cfg_result = -1; zwlr_output_configuration_v1_destroy(c);
}
static const struct zwlr_output_configuration_v1_listener g_cfg_listener = {
    .succeeded = cfg_succeeded, .failed = cfg_failed, .cancelled = cfg_cancelled,
};

/* ---- wl_output ---- */
static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                         int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    (void)d; (void)o; (void)r;
    if (flags & WL_OUTPUT_MODE_CURRENT) { g_output_w = w; g_output_h = h; }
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
    if (g_cursor_mgr && !g_cursor_dev && g_pointer) {
        g_cursor_dev = wp_cursor_shape_manager_v1_get_pointer(g_cursor_mgr, g_pointer);
    }
    if (g_cursor_dev) {
        wp_cursor_shape_device_v1_set_shape(g_cursor_dev, serial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    }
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
    (void)d; (void)p; (void)serial; (void)time;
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
static void kb_enter(void *d, struct wl_keyboard *kb, uint32_t s, struct wl_surface *sf, struct wl_array *k) {
    (void)d; (void)kb; (void)s; (void)sf; (void)k;
}
static void kb_leave(void *d, struct wl_keyboard *kb, uint32_t s, struct wl_surface *sf) {
    (void)d; (void)kb; (void)s; (void)sf;
}
static void kb_key(void *d, struct wl_keyboard *kb, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    (void)d; (void)kb; (void)serial; (void)time;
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
static void kb_repeat(void *d, struct wl_keyboard *kb, int32_t r, int32_t dl) { (void)d; (void)kb; (void)r; (void)dl; }
static const struct wl_keyboard_listener g_kb_listener = {
    .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave,
    .key = kb_key, .modifiers = kb_modifiers, .repeat_info = kb_repeat,
};

/* Short code for the currently active xkb layout group. */
uint64_t wl_active_layout_code(void) {
    static char buf[32];
    const char *name = NULL;
    if (g_xkb_state && g_xkb_keymap) {
        xkb_layout_index_t n = xkb_keymap_num_layouts(g_xkb_keymap);
        for (xkb_layout_index_t i = 0; i < n; i++) {
            if (xkb_state_layout_index_is_active(g_xkb_state, i,
                    XKB_STATE_LAYOUT_EFFECTIVE) == 1) {
                name = xkb_keymap_layout_get_name(g_xkb_keymap, i);
                break;
            }
        }
    }
    if (!name || !*name) {
        snprintf(buf, sizeof(buf), "?");
    } else if (strcmp(name, "English (US)") == 0) {
        snprintf(buf, sizeof(buf), "en_us");
    } else if (strcmp(name, "Turkish") == 0) {
        snprintf(buf, sizeof(buf), "tr_q");
    } else {
        /* Fallback: lowercased layout name, trailing " (...)" dropped. */
        size_t n = 0;
        for (size_t i = 0; name[i] && n < sizeof(buf) - 1; i++) {
            char ch = name[i];
            if (ch == ' ' || ch == '(') break;
            buf[n++] = (char)tolower((unsigned char)ch);
        }
        buf[n] = '\0';
        if (!*buf) snprintf(buf, sizeof(buf), "?");
    }
    return (uint64_t)(uintptr_t)buf;
}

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
static void xdg_wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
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
    } else if (strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        g_cursor_mgr = wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (g_want_toplevel && strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        g_toplevel_mgr = wl_registry_bind(reg, name, &zwlr_foreign_toplevel_manager_v1_interface, ver < 3 ? ver : 3);
        zwlr_foreign_toplevel_manager_v1_add_listener(g_toplevel_mgr, &g_tl_mgr_listener, NULL);
    } else if (g_want_workspace && strcmp(iface, ext_workspace_manager_v1_interface.name) == 0) {
        g_ws_mgr = wl_registry_bind(reg, name, &ext_workspace_manager_v1_interface, 1);
        ext_workspace_manager_v1_add_listener(g_ws_mgr, &g_ws_mgr_listener, NULL);
    } else if (g_want_output && strcmp(iface, zwlr_output_manager_v1_interface.name) == 0) {
        g_out_mgr = wl_registry_bind(reg, name, &zwlr_output_manager_v1_interface, ver < 4 ? ver : 4);
        zwlr_output_manager_v1_add_listener(g_out_mgr, &g_out_mgr_listener, NULL);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener g_reg_listener = { .global = reg_global, .global_remove = reg_remove };

/* ---- Layer & XDG Surface Listeners ---- */
static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
    int idx = (int)(intptr_t)data;
    ui_surface_t *s = &g_surfs[idx];
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    bool changed = !s->configured || (w > 0 && s->width != (int32_t)w) ||
                   (h > 0 && s->height != (int32_t)h);
    if (w > 0) s->width = (int32_t)w;
    if (h > 0) s->height = (int32_t)h;
    s->configured = true;
    if (changed) wl_request_redraw(idx);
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

static void xdg_surf_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    int idx = (int)(intptr_t)data;
    ui_surface_t *s = &g_surfs[idx];
    xdg_surface_ack_configure(xs, serial);
    s->configured = true;
    wl_request_redraw(idx);
}
static const struct xdg_surface_listener g_xdg_surf_listener = { .configure = xdg_surf_configure };

static void xdg_top_configure(void *data, struct xdg_toplevel *xt, int32_t w, int32_t h, struct wl_array *st) {
    (void)xt; (void)st;
    int idx = (int)(intptr_t)data;
    if (w > 0) g_surfs[idx].width = w;
    if (h > 0) g_surfs[idx].height = h;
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

/* ---- FreeType2 Initialization ---- */
static void init_fonts(void) {
    FT_Init_FreeType(&g_ft);
}

static FT_Face load_face(int idx) {
    if (!g_ft) return NULL;
    static const char *paths[4][3] = {
        { "/usr/share/fonts/TTF/IBMPlexSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf" },
        { "/usr/share/fonts/TTF/IBMPlexSans-Bold.ttf",    "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf" },
        { "/usr/share/fonts/TTF/IBMPlexMono-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf", "/usr/share/fonts/noto/NotoSansMono-Regular.ttf" },
        { "/usr/share/fonts/TTF/IBMPlexMono-Bold.ttf",    "/usr/share/fonts/TTF/DejaVuSansMono-Bold.ttf", "/usr/share/fonts/noto/NotoSansMono-Bold.ttf" },
    };
    for (int j = 0; j < 3; j++) {
        if (FT_New_Face(g_ft, paths[idx][j], 0, &g_faces[idx]) == 0) return g_faces[idx];
    }
    if (idx == 1) return g_faces[0] ? g_faces[0] : load_face(0);
    if (idx == 2) return g_faces[0] ? g_faces[0] : load_face(0);
    if (idx == 3) return g_faces[2] ? g_faces[2] : load_face(2);
    return NULL;
}

/* ---- Core Lifecycle ---- */
bool wl_init(bool need_toplevel, bool need_workspace, bool need_output) {
    memset(g_surfs, 0, sizeof(g_surfs));
    memset(g_toplevels, 0, sizeof(g_toplevels));
    memset(g_workspaces, 0, sizeof(g_workspaces));
    memset(g_heads, 0, sizeof(g_heads));
    g_want_toplevel = need_toplevel;
    g_want_workspace = need_workspace;
    g_want_output = need_output;

    signal(SIGUSR1, handle_sigusr1);
    signal(SIGUSR2, handle_sigusr2);
    signal(SIGTERM, handle_sigterm);
    signal(SIGINT, handle_sigterm);
    signal(SIGCHLD, SIG_IGN);

    g_display = wl_display_connect(NULL);
    if (!g_display) return false;
    g_registry = wl_display_get_registry(g_display);
    wl_registry_add_listener(g_registry, &g_reg_listener, NULL);
    wl_display_roundtrip(g_display);
    wl_display_roundtrip(g_display);

    init_fonts();
    return (g_compositor != NULL && g_shm != NULL);
}

void wl_shutdown(void) {
    wl_close_popup();
    for (int i = 0; i < 3; i++) {
        if (!g_surfs[i].active) continue;
        shm_buf_destroy(&g_surfs[i].bufs[0]);
        shm_buf_destroy(&g_surfs[i].bufs[1]);
        shm_buf_destroy(&g_surfs[i].bufs[2]);
        if (g_surfs[i].xdg_deco) zxdg_toplevel_decoration_v1_destroy(g_surfs[i].xdg_deco);
        if (g_surfs[i].xdg_top) xdg_toplevel_destroy(g_surfs[i].xdg_top);
        if (g_surfs[i].xdg_surf) xdg_surface_destroy(g_surfs[i].xdg_surf);
        if (g_surfs[i].layer_surf) zwlr_layer_surface_v1_destroy(g_surfs[i].layer_surf);
        if (g_surfs[i].wl_surf) wl_surface_destroy(g_surfs[i].wl_surf);
        g_surfs[i].active = false;
    }
    if (g_ft) {
        clear_glyph_cache();
        for (int i = 0; i < 4; i++) {
            bool dup = false;
            for (int j = 0; j < i; j++) if (g_faces[i] == g_faces[j]) dup = true;
            if (g_faces[i] && !dup) FT_Done_Face(g_faces[i]);
        }
        memset(g_faces, 0, sizeof(g_faces));
        FT_Done_FreeType(g_ft);
        g_ft = NULL;
    }
    if (g_xkb_state) { xkb_state_unref(g_xkb_state); g_xkb_state = NULL; }
    if (g_xkb_keymap) { xkb_keymap_unref(g_xkb_keymap); g_xkb_keymap = NULL; }
    if (g_xkb_ctx) { xkb_context_unref(g_xkb_ctx); g_xkb_ctx = NULL; }
    if (g_cursor_dev) { wp_cursor_shape_device_v1_destroy(g_cursor_dev); g_cursor_dev = NULL; }
    if (g_cursor_mgr) { wp_cursor_shape_manager_v1_destroy(g_cursor_mgr); g_cursor_mgr = NULL; }
    if (g_display) { wl_display_disconnect(g_display); g_display = NULL; }
}

void wl_set_extra_fd(int32_t fd) { g_extra_fd = fd; }
void wl_set_extra_fd2(int32_t fd) { g_extra_fd2 = fd; }
void wl_set_extra_fd3(int32_t fd) { g_extra_fd3 = fd; }

bool wl_create_bar(int32_t height, int32_t edge_top) {
    if (!g_layer_shell || !g_compositor) return false;
    ui_surface_t *s = &g_surfs[SURF_BAR];
    s->last_buf = -1;
    s->active = true;
    s->width = g_output_w;
    s->height = height;
    s->wl_surf = wl_compositor_create_surface(g_compositor);
    s->layer_surf = zwlr_layer_shell_v1_get_layer_surface(
        g_layer_shell, s->wl_surf, NULL, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "bar");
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
    s->last_buf = -1;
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
    shm_buf_destroy(&s->bufs[2]);
    if (s->layer_surf) { zwlr_layer_surface_v1_destroy(s->layer_surf); s->layer_surf = NULL; }
    if (s->wl_surf) { wl_surface_destroy(s->wl_surf); s->wl_surf = NULL; }
    s->active = false;
    s->configured = false;
    s->redraw_pending = false;
    if (g_pointer_surf == SURF_POPUP) g_pointer_surf = -1;
    wl_display_flush(g_display);
}

bool wl_popup_is_open(void) { return g_surfs[SURF_POPUP].active; }

bool wl_create_window(gs_str_t title, gs_str_t app_id, int32_t w, int32_t h) {
    if (!g_xdg_wm || !g_compositor) return false;
    ui_surface_t *s = &g_surfs[SURF_WINDOW];
    s->last_buf = -1;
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

static int available_buffer(const ui_surface_t *s) {
    for (int i = 0; i < 3; i++) {
        if (i != s->last_buf && !s->bufs[i].busy) return i;
    }
    // Prefer preserving the comparison buffer, but don't stall if it is the only free one.
    return s->last_buf >= 0 && !s->bufs[s->last_buf].busy ? s->last_buf : -1;
}

static bool pop_redraw(wl_event_t *ev) {
    for (int i = 0; i < 3; i++) {
        ui_surface_t *s = &g_surfs[i];
        if (!s->active || !s->configured || available_buffer(s) < 0) continue;
        if (!s->redraw_pending && (!s->title_redraw_pending ||
            monotonic_ms() < s->last_draw_ms + TITLE_REDRAW_INTERVAL_MS)) continue;
        bool title_only = !s->redraw_pending && s->title_redraw_pending;
        s->redraw_pending = false;
        s->title_redraw_pending = false;
        *ev = (wl_event_t){ .kind = EV_REDRAW, .surface = i, .delta = title_only ? 1 : 0 };
        return true;
    }
    return false;
}

int32_t wl_poll_event(wl_event_t *ev, int32_t timeout_ms) {
    if (g_sig_quit) { ev->kind = EV_CLOSE; ev->surface = -1; return 1; }
    if (g_sig_reload) { g_sig_reload = 0; ev->kind = EV_SIGNAL; ev->surface = -1; return 1; }
    if (g_sig_usr2) { g_sig_usr2 = 0; ev->kind = EV_SIGUSR2; ev->surface = -1; return 1; }
    if (pop_event(ev)) return 1;
    if (pop_redraw(ev)) return 1;

    int64_t now = monotonic_ms();
    if (timeout_ms > 0) {
        if (g_next_timer_ms == 0) g_next_timer_ms = now + timeout_ms;
        if (now >= g_next_timer_ms) {
            g_next_timer_ms = now + timeout_ms;
            *ev = (wl_event_t){ .kind = EV_TIMER, .surface = -1 };
            return 1;
        }
    }

    while (wl_display_prepare_read(g_display) != 0) {
        if (wl_display_dispatch_pending(g_display) < 0) {
            /* Compositor disconnected us (e.g. sway reload destroys the
             * old bar client). Without this the loop spins at 100% CPU. */
            ev->kind = EV_CLOSE;
            ev->surface = -1;
            return 1;
        }
        if (pop_event(ev)) return 1;
        if (pop_redraw(ev)) return 1;
    }
    wl_display_flush(g_display);

    struct pollfd pfds[4];
    int nfds = 1;
    int idx_fd1 = -1, idx_fd2 = -1, idx_fd3 = -1;
    pfds[0].fd = wl_display_get_fd(g_display);
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;
    if (g_extra_fd >= 0) {
        idx_fd1 = nfds;
        pfds[nfds].fd = g_extra_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }
    if (g_extra_fd2 >= 0) {
        idx_fd2 = nfds;
        pfds[nfds].fd = g_extra_fd2;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }
    if (g_extra_fd3 >= 0) {
        idx_fd3 = nfds;
        pfds[nfds].fd = g_extra_fd3;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }

    int wait_ms = timeout_ms;
    if (timeout_ms > 0) {
        int64_t timer_rem = g_next_timer_ms - monotonic_ms();
        if (timer_rem < 0) timer_rem = 0;
        if (timer_rem < wait_ms) wait_ms = (int)timer_rem;
    }
    ui_surface_t *bar = &g_surfs[SURF_BAR];
    if (bar->active && bar->configured && bar->title_redraw_pending && available_buffer(bar) >= 0) {
        int64_t remaining = bar->last_draw_ms + TITLE_REDRAW_INTERVAL_MS - monotonic_ms();
        if (remaining < 0) remaining = 0;
        if (wait_ms < 0 || remaining < wait_ms) wait_ms = (int)remaining;
    }
    int r = poll(pfds, (nfds_t)nfds, wait_ms);
    if (r > 0 && (pfds[0].revents & (POLLHUP | POLLERR))) {
        ev->kind = EV_CLOSE;
        ev->surface = -1;
        return 1;
    }
    if (r > 0 && (pfds[0].revents & POLLIN)) {
        wl_display_read_events(g_display);
        wl_display_dispatch_pending(g_display);
    } else {
        wl_display_cancel_read(g_display);
    }

    if (r > 0 && idx_fd1 >= 0 && (pfds[idx_fd1].revents & POLLIN)) {
        wl_event_t dev = { .kind = EV_DBUS, .surface = -1 };
        push_event(dev);
    }
    if (r > 0 && idx_fd2 >= 0 && (pfds[idx_fd2].revents & POLLIN)) {
        wl_event_t tev = { .kind = EV_TRAY, .surface = -1 };
        push_event(tev);
    }
    if (r > 0 && idx_fd3 >= 0 && (pfds[idx_fd3].revents & (POLLIN | POLLHUP | POLLERR))) {
        wl_event_t aev = { .kind = EV_AUDIO, .surface = -1 };
        push_event(aev);
    }

    if (g_sig_quit) { ev->kind = EV_CLOSE; ev->surface = -1; return 1; }
    if (g_sig_reload) { g_sig_reload = 0; ev->kind = EV_SIGNAL; ev->surface = -1; return 1; }
    if (g_sig_usr2) { g_sig_usr2 = 0; ev->kind = EV_SIGUSR2; ev->surface = -1; return 1; }
    if (pop_event(ev)) return 1;
    if (pop_redraw(ev)) return 1;
    if (timeout_ms > 0 && monotonic_ms() >= g_next_timer_ms) {
        g_next_timer_ms = monotonic_ms() + timeout_ms;
        *ev = (wl_event_t){ .kind = EV_TIMER, .surface = -1 };
        return 1;
    }
    return 0;
}

void wl_request_redraw(int32_t surface) {
    if (surface < 0 || surface >= 3 || !g_surfs[surface].active) return;
    g_surfs[surface].redraw_pending = true;
}

int32_t wl_get_width(int32_t surface) { return (surface >= 0 && surface < 3) ? g_surfs[surface].width : 0; }
int32_t wl_get_height(int32_t surface) { return (surface >= 0 && surface < 3) ? g_surfs[surface].height : 0; }
int32_t wl_get_output_width(void) { return g_output_w; }
int32_t wl_get_output_height(void) { return g_output_h; }

/* ---- Direct ARGB32 Software Renderer + FreeType2 ---- */
static inline void blend_px(int32_t x, int32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < g_cx0 || x >= g_cx1 || y < g_cy0 || y >= g_cy1 || a == 0) return;
    uint32_t *dst = &g_pix[y * g_dw + x];
    if (a == 255) {
        *dst = (255u << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        return;
    }
    uint32_t d = *dst;
    uint32_t dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
    uint32_t inv = 255u - a;
    uint32_t or_ = (r * a + dr * inv) / 255u;
    uint32_t og_ = (g * a + dg * inv) / 255u;
    uint32_t ob_ = (b * a + db * inv) / 255u;
    *dst = (255u << 24) | (or_ << 16) | (og_ << 8) | ob_;
}

bool wl_begin_draw_clip(int32_t surface, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (surface < 0 || surface >= 3) return false;
    ui_surface_t *s = &g_surfs[surface];
    if (!s->active || !s->configured || s->width <= 0 || s->height <= 0) return false;
    int idx = available_buffer(s);
    if (idx < 0) {
        s->redraw_pending = true; // Retry after a wl_buffer.release wakes the event loop.
        return false;
    }
    if (idx == s->last_buf) s->last_buf = -1;
    if (!shm_buf_ensure(&s->bufs[idx], s->width, s->height)) return false;
    s->redraw_pending = false;
    s->title_redraw_pending = false;
    if (surface == SURF_BAR) s->last_draw_ms = monotonic_ms();
    s->cur_buf = idx;
    g_pix = s->bufs[idx].pixels;
    g_dw = s->width;
    g_dh = s->height;
    int32_t cx0 = x < 0 ? 0 : x;
    int32_t cy0 = y < 0 ? 0 : y;
    int32_t cx1 = (x + w) > g_dw ? g_dw : (x + w);
    int32_t cy1 = (y + h) > g_dh ? g_dh : (y + h);
    if (cx0 > 0 || cy0 > 0 || cx1 < g_dw || cy1 < g_dh) {
        if (s->last_buf >= 0 && s->bufs[s->last_buf].width == g_dw && s->bufs[s->last_buf].height == g_dh) {
            memcpy(g_pix, s->bufs[s->last_buf].pixels, (size_t)g_dw * (size_t)g_dh * 4u);
        } else {
            cx0 = 0; cy0 = 0; cx1 = g_dw; cy1 = g_dh;
        }
    }
    g_cx0 = cx0; g_cy0 = cy0; g_cx1 = cx1; g_cy1 = cy1;
    s->dirty_x0 = cx0; s->dirty_y0 = cy0; s->dirty_x1 = cx1; s->dirty_y1 = cy1;
    return true;
}

bool wl_begin_draw(int32_t surface) {
    if (surface < 0 || surface >= 3) return false;
    return wl_begin_draw_clip(surface, 0, 0, g_surfs[surface].width, g_surfs[surface].height);
}

/* Compare against the last committed contents, not the reused buffer's old pixels. */
static bool buffer_damage(const shm_buf_t *b, const shm_buf_t *prev,
                          int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1,
                          int *x, int *y, int *w, int *h) {
    if (!prev || b->width != prev->width || b->height != prev->height) {
        *x = 0; *y = 0; *w = b->width; *h = b->height;
        return true;
    }
    if (rx0 < 0) rx0 = 0;
    if (ry0 < 0) ry0 = 0;
    if (rx1 > b->width) rx1 = b->width;
    if (ry1 > b->height) ry1 = b->height;
    if (rx0 >= rx1 || ry0 >= ry1) return false;
    int left = b->width, right = -1, top = b->height, bottom = -1;
    size_t span = (size_t)(rx1 - rx0);
    for (int row = ry0; row < ry1; row++) {
        size_t offset = (size_t)row * b->width;
        const uint32_t *a = b->pixels + offset + rx0;
        const uint32_t *p = prev->pixels + offset + rx0;
        if (memcmp(a, p, span * sizeof(*a)) == 0) continue;
        if (top == b->height) top = row;
        bottom = row;
        for (int col = rx0; col < left; col++) {
            if (a[col - rx0] != p[col - rx0]) { left = col; break; }
        }
        for (int col = rx1 - 1; col > right; col--) {
            if (a[col - rx0] != p[col - rx0]) { right = col; break; }
        }
    }
    if (bottom < 0) return false;
    *x = left; *y = top; *w = right - left + 1; *h = bottom - top + 1;
    return true;
}

void wl_end_draw(int32_t surface) {
    if (surface < 0 || surface >= 3 || !g_pix) return;
    ui_surface_t *s = &g_surfs[surface];
    g_pix = NULL;
    shm_buf_t *b = &s->bufs[s->cur_buf];
    const shm_buf_t *prev = s->last_buf < 0 ? NULL : &s->bufs[s->last_buf];
    int x, y, w, h;
    if (!buffer_damage(b, prev, s->dirty_x0, s->dirty_y0, s->dirty_x1, s->dirty_y1, &x, &y, &w, &h)) return;
    s->last_buf = s->cur_buf;
    b->busy = true;
    wl_surface_attach(s->wl_surf, b->buffer, 0, 0);
    wl_surface_damage_buffer(s->wl_surf, x, y, w, h);
    wl_surface_commit(s->wl_surf);
    wl_display_flush(g_display);
    if (s->cur_buf != 2 && s->last_buf != 2 && s->bufs[2].buffer && !s->bufs[2].busy) {
        shm_buf_destroy(&s->bufs[2]);
    }
}

void wl_set_color(uint32_t rgba) {
    g_cr = (uint8_t)((rgba >> 24) & 0xFF);
    g_cg = (uint8_t)((rgba >> 16) & 0xFF);
    g_cb = (uint8_t)((rgba >> 8) & 0xFF);
    g_ca = (uint8_t)(rgba & 0xFF);
}

void wl_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_pix || w <= 0 || h <= 0) return;
    int32_t x0 = x < g_cx0 ? g_cx0 : x;
    int32_t y0 = y < g_cy0 ? g_cy0 : y;
    int32_t x1 = (x + w) > g_cx1 ? g_cx1 : (x + w);
    int32_t y1 = (y + h) > g_cy1 ? g_cy1 : (y + h);
    if (x0 >= x1 || y0 >= y1) return;
    if (g_ca == 255) {
        uint32_t c = (255u << 24) | ((uint32_t)g_cr << 16) | ((uint32_t)g_cg << 8) | g_cb;
        for (int32_t yy = y0; yy < y1; yy++) {
            uint32_t *row = &g_pix[yy * g_dw + x0];
            for (int32_t xx = 0; xx < x1 - x0; xx++) row[xx] = c;
        }
    } else {
        for (int32_t yy = y0; yy < y1; yy++)
            for (int32_t xx = x0; xx < x1; xx++)
                blend_px(xx, yy, g_cr, g_cg, g_cb, g_ca);
    }
}

void wl_fill_rounded(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r) {
    if (!g_pix || w <= 0 || h <= 0) return;
    if (r <= 1) { wl_fill_rect(x, y, w, h); return; }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    wl_fill_rect(x + r, y, w - 2 * r, h);
    wl_fill_rect(x, y + r, r, h - 2 * r);
    wl_fill_rect(x + w - r, y + r, r, h - 2 * r);
    int32_t r2 = r * r;
    for (int32_t dy = 0; dy < r; dy++) {
        for (int32_t dx = 0; dx < r; dx++) {
            int32_t dist2 = (r - 1 - dx) * (r - 1 - dx) + (r - 1 - dy) * (r - 1 - dy);
            if (dist2 <= r2) {
                blend_px(x + dx, y + dy, g_cr, g_cg, g_cb, g_ca);
                blend_px(x + w - 1 - dx, y + dy, g_cr, g_cg, g_cb, g_ca);
                blend_px(x + dx, y + h - 1 - dy, g_cr, g_cg, g_cb, g_ca);
                blend_px(x + w - 1 - dx, y + h - 1 - dy, g_cr, g_cg, g_cb, g_ca);
            }
        }
    }
}

void wl_stroke_rect(int32_t x, int32_t y, int32_t w, int32_t h, double lw) {
    int32_t t = (int32_t)lw;
    if (t < 1) t = 1;
    wl_fill_rect(x, y, w, t);
    wl_fill_rect(x, y + h - t, w, t);
    wl_fill_rect(x, y, t, h);
    wl_fill_rect(x + w - t, y, t, h);
}

void wl_draw_line(double x1, double y1, double x2, double y2, double lw) {
    if (!g_pix) return;
    int steps = (int)ceil(fmax(fabs(x2 - x1), fabs(y2 - y1)));
    if (steps < 1) steps = 1;
    int thick = (int)round(lw);
    if (thick < 1) thick = 1;
    for (int i = 0; i <= steps; i++) {
        double t = (double)i / (double)steps;
        int32_t px = (int32_t)round(x1 + (x2 - x1) * t);
        int32_t py = (int32_t)round(y1 + (y2 - y1) * t);
        for (int dy = 0; dy < thick; dy++)
            for (int dx = 0; dx < thick; dx++)
                blend_px(px + dx, py + dy, g_cr, g_cg, g_cb, g_ca);
    }
}

void wl_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    g_cx0 = x < 0 ? 0 : x;
    g_cy0 = y < 0 ? 0 : y;
    g_cx1 = (x + w) > g_dw ? g_dw : (x + w);
    g_cy1 = (y + h) > g_dh ? g_dh : (y + h);
}

void wl_unclip(void) { g_cx0 = 0; g_cy0 = 0; g_cx1 = g_dw; g_cy1 = g_dh; }

static uint32_t utf8_next(const uint8_t *s, int64_t len, int64_t *pos) {
    if (*pos >= len) return 0;
    uint8_t c = s[(*pos)++];
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0 && *pos < len) {
        uint32_t cp = (c & 0x1F) << 6;
        cp |= (s[(*pos)++] & 0x3F);
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && *pos + 1 < len) {
        uint32_t cp = (c & 0x0F) << 12;
        cp |= (s[(*pos)++] & 0x3F) << 6;
        cp |= (s[(*pos)++] & 0x3F);
        return cp;
    }
    if ((c & 0xF8) == 0xF0 && *pos + 2 < len) {
        uint32_t cp = (c & 0x07) << 18;
        cp |= (s[(*pos)++] & 0x3F) << 12;
        cp |= (s[(*pos)++] & 0x3F) << 6;
        cp |= (s[(*pos)++] & 0x3F);
        return cp;
    }
    return '?';
}

enum { GLYPH_SETS = 128, GLYPH_WAYS = 4, MAX_GLYPH_BYTES = 4096, TEXT_CACHE_SIZE = 64 };

typedef struct {
    uint64_t hash;
    int32_t len, width;
    FT_Face face;
    int32_t size_pt;
    char text[64];
} text_cache_entry_t;

static text_cache_entry_t g_text_cache[TEXT_CACHE_SIZE];

typedef struct {
    const uint8_t *pixels;
    unsigned width, rows;
    int pitch, left, top;
    FT_Pos advance;
    bool mono;
} glyph_bitmap_t;

typedef struct {
    FT_Face face;
    int32_t size_pt;
    FT_UInt gid;
    bool measured, rendered;
    FT_Pos advance;
    glyph_bitmap_t bitmap;
    uint8_t *pixels;
} glyph_cache_entry_t;

static glyph_cache_entry_t g_glyphs[GLYPH_SETS][GLYPH_WAYS];
static unsigned g_glyph_victim[GLYPH_SETS];
static FT_Face g_sized_face;
static int32_t g_sized_pt;

static void clear_glyph_cache(void) {
    for (unsigned set = 0; set < GLYPH_SETS; set++) {
        for (unsigned way = 0; way < GLYPH_WAYS; way++) free(g_glyphs[set][way].pixels);
    }
    memset(g_glyphs, 0, sizeof(g_glyphs));
    memset(g_glyph_victim, 0, sizeof(g_glyph_victim));
    memset(g_text_cache, 0, sizeof(g_text_cache));
    g_sized_face = NULL;
}

static FT_Face select_face(int32_t mono, int32_t size_pt, bool bold) {
    int idx = (mono ? 2 : 0) + (bold ? 1 : 0);
    FT_Face f = g_faces[idx];
    if (!f) f = load_face(idx);
    if (!f) return NULL;
    if (f != g_sized_face || size_pt != g_sized_pt) {
        if (FT_Set_Char_Size(f, 0, (FT_F26Dot6)size_pt * 64, 96, 96) != 0) return NULL;
        g_sized_face = f;
        g_sized_pt = size_pt;
    }
    return f;
}

static glyph_cache_entry_t *glyph_entry(FT_Face f, FT_UInt gid) {
    unsigned set = (gid * 37u + (uint32_t)g_sized_pt * 53u + (unsigned)((uintptr_t)f >> 4)) % GLYPH_SETS;
    for (unsigned way = 0; way < GLYPH_WAYS; way++) {
        glyph_cache_entry_t *e = &g_glyphs[set][way];
        if (e->face == f && e->size_pt == g_sized_pt && e->gid == gid) return e;
    }
    glyph_cache_entry_t *e = &g_glyphs[set][g_glyph_victim[set]++ % GLYPH_WAYS];
    free(e->pixels);
    *e = (glyph_cache_entry_t){ .face = f, .size_pt = g_sized_pt, .gid = gid };
    return e;
}

static FT_Pos glyph_advance(FT_Face f, FT_UInt gid) {
    glyph_cache_entry_t *e = glyph_entry(f, gid);
    if (!e->measured) {
        if (FT_Load_Glyph(f, gid, FT_LOAD_TARGET_LIGHT) != 0) return 0;
        e->advance = f->glyph->advance.x;
        e->measured = true;
    }
    return e->advance;
}

static bool glyph_bitmap(FT_Face f, FT_UInt gid, glyph_bitmap_t *out) {
    glyph_cache_entry_t *e = glyph_entry(f, gid);
    if (e->rendered) { *out = e->bitmap; return true; }
    if (FT_Load_Glyph(f, gid, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) return false;
    const FT_GlyphSlot slot = f->glyph;
    const FT_Bitmap *bm = &slot->bitmap;
    *out = (glyph_bitmap_t){ .pixels = bm->buffer, .width = bm->width, .rows = bm->rows,
                            .pitch = bm->pitch, .left = slot->bitmap_left,
                            .top = slot->bitmap_top, .advance = slot->advance.x };
    if (!bm->width || !bm->rows) {
        out->width = out->rows = 0;
        out->pixels = NULL;
    } else {
        if (bm->pixel_mode == FT_PIXEL_MODE_MONO) {
            out->mono = true;
            return true;
        }
        if (bm->pixel_mode != FT_PIXEL_MODE_GRAY) return false;
        // Keep oversized bitmaps usable without storing them or growing the cache.
        if (bm->width > MAX_GLYPH_BYTES / bm->rows) return true;
        e->pixels = malloc((size_t)bm->rows * bm->width);
        if (!e->pixels) return true;
        for (unsigned row = 0; row < bm->rows; row++) {
            memcpy(e->pixels + (size_t)row * bm->width,
                   bm->buffer + (ptrdiff_t)row * bm->pitch, bm->width);
        }
        out->pixels = e->pixels;
        out->pitch = (int)bm->width;
    }
    e->bitmap = *out;
    e->rendered = true;
    return true;
}

static inline void blend_glyph_px(int32_t x, int32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t cov) {
    if (x < g_cx0 || x >= g_cx1 || y < g_cy0 || y >= g_cy1 || cov == 0) return;
    /* Mild stem darkening / gamma lift for crisp antialiased text */
    uint32_t a = cov;
    if (a < 255) {
        a = (a * 255 + (255 - a) * a / 3) / 255;
        if (a > 255) a = 255;
    }
    a = (a * g_ca) / 255;
    if (a == 0) return;
    uint32_t *dst = &g_pix[y * g_dw + x];
    if (a == 255) {
        *dst = (255u << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        return;
    }
    uint32_t d = *dst;
    uint32_t dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
    uint32_t inv = 255u - a;
    uint32_t or_ = (r * a + dr * inv + 127u) / 255u;
    uint32_t og_ = (g * a + dg * inv + 127u) / 255u;
    uint32_t ob_ = (b * a + db * inv + 127u) / 255u;
    *dst = (255u << 24) | (or_ << 16) | (og_ << 8) | ob_;
}

static int32_t measure_text(FT_Face f, gs_str_t text) {
    if (!f || text.len <= 0) return 0;
    uint64_t h = 14695981039346656037ULL;
    if (text.len <= 64) {
        for (int64_t i = 0; i < text.len; i++) {
            h ^= text.data[i];
            h *= 1099511628211ULL;
        }
        h ^= (uint64_t)(uintptr_t)f ^ ((uint64_t)g_sized_pt << 32);
        text_cache_entry_t *tc = &g_text_cache[h % TEXT_CACHE_SIZE];
        if (tc->face == f && tc->size_pt == g_sized_pt && tc->hash == h &&
            tc->len == (int32_t)text.len && memcmp(tc->text, text.data, (size_t)text.len) == 0) {
            return tc->width;
        }
    }
    int64_t pen_266 = 0;
    int64_t pos = 0;
    FT_UInt prev_gid = 0;
    bool has_kern = FT_HAS_KERNING(f);
    while (pos < text.len) {
        uint32_t cp = utf8_next(text.data, text.len, &pos);
        FT_UInt gid = FT_Get_Char_Index(f, cp);
        if (cp >= 0x80 && gid == 0) continue;
        if (has_kern && prev_gid && gid) {
            FT_Vector kd;
            if (FT_Get_Kerning(f, prev_gid, gid, FT_KERNING_DEFAULT, &kd) == 0) pen_266 += kd.x;
        }
        pen_266 += glyph_advance(f, gid);
        prev_gid = gid;
    }
    int32_t w = (int32_t)((pen_266 + 32) >> 6);
    if (text.len <= 64) {
        text_cache_entry_t *tc = &g_text_cache[h % TEXT_CACHE_SIZE];
        tc->hash = h;
        tc->len = (int32_t)text.len;
        tc->width = w;
        tc->face = f;
        tc->size_pt = g_sized_pt;
        memcpy(tc->text, text.data, (size_t)text.len);
    }
    return w;
}

int32_t wl_measure_text(gs_str_t text, int32_t mono, int32_t size_pt, bool bold) {
    FT_Face f = select_face(mono, size_pt, bold);
    return f ? measure_text(f, text) : 0;
}

static void draw_glyph(const glyph_bitmap_t *bm, int32_t x, int32_t baseline) {
    int32_t gx = x + bm->left;
    int32_t gy = baseline - bm->top;
    for (unsigned r = 0; r < bm->rows; r++) {
        const uint8_t *row = bm->pixels + (ptrdiff_t)r * bm->pitch;
        for (unsigned c = 0; c < bm->width; c++) {
            uint8_t cov = bm->mono ? ((row[c / 8] & (0x80u >> (c % 8))) ? 255 : 0) : row[c];
            if (cov) blend_glyph_px(gx + (int32_t)c, gy + (int32_t)r, g_cr, g_cg, g_cb, cov);
        }
    }
}

void wl_draw_text(gs_str_t text, int32_t x, int32_t y, int32_t max_w, int32_t mono, int32_t size_pt, bool bold, int32_t align) {
    if (!g_pix || text.len <= 0) return;
    FT_Face f = select_face(mono, size_pt, bold);
    if (!f) return;

    int32_t total_w = max_w > 0 ? measure_text(f, text) : 0;
    bool ellipsize = (max_w > 0 && total_w > max_w);
    int32_t dot_w = 0;
    if (ellipsize) {
        gs_str_t dots = { (const uint8_t *)"...", 3 };
        dot_w = measure_text(f, dots);
    }

    int32_t start_x = x;
    if (max_w > 0 && !ellipsize) {
        if (align == 1) start_x = x + (max_w - total_w) / 2;
        else if (align == 2) start_x = x + (max_w - total_w);
    }
    int64_t pen_266 = (int64_t)start_x * 64;
    int32_t baseline = y + (int32_t)((f->size->metrics.ascender + 32) >> 6);
    int32_t limit_x = (max_w > 0) ? (x + max_w - (ellipsize ? dot_w : 0)) : 1000000;

    int64_t pos = 0;
    FT_UInt prev_gid = 0;
    bool has_kern = FT_HAS_KERNING(f);
    while (pos < text.len) {
        uint32_t cp = utf8_next(text.data, text.len, &pos);
        FT_UInt gid = FT_Get_Char_Index(f, cp);
        if (cp >= 0x80 && gid == 0) continue;
        if (has_kern && prev_gid && gid) {
            FT_Vector kd;
            if (FT_Get_Kerning(f, prev_gid, gid, FT_KERNING_DEFAULT, &kd) == 0) pen_266 += kd.x;
        }
        glyph_bitmap_t bm;
        if (!glyph_bitmap(f, gid, &bm)) continue;
        int32_t pen_x = (int32_t)((pen_266 + 32) >> 6);
        int32_t adv_px = (int32_t)((bm.advance + 32) >> 6);
        if (ellipsize && pen_x + adv_px > limit_x) {
            FT_UInt dot_gid = FT_Get_Char_Index(f, '.');
            if (glyph_bitmap(f, dot_gid, &bm)) {
                for (int d = 0; d < 3; d++) {
                    draw_glyph(&bm, (int32_t)((pen_266 + 32) >> 6), baseline);
                    pen_266 += bm.advance;
                }
            }
            break;
        }
        draw_glyph(&bm, pen_x, baseline);
        pen_266 += bm.advance;
        prev_gid = gid;
    }
}

/* ---- Foreign Toplevel API ---- */
static toplevel_t *get_nth_toplevel(int32_t idx) {
    int n = 0;
    for (int i = 0; i < MAX_TOPLEVELS; i++) {
        if (g_toplevels[i].used) {
            if (n == idx) return &g_toplevels[i];
            n++;
        }
    }
    return NULL;
}

int32_t wl_toplevel_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_TOPLEVELS; i++) if (g_toplevels[i].used) n++;
    return n;
}
uint64_t wl_toplevel_title(int32_t idx) {
    toplevel_t *t = get_nth_toplevel(idx);
    return t ? (uint64_t)(uintptr_t)t->title : 0;
}
uint64_t wl_toplevel_app_id(int32_t idx) {
    toplevel_t *t = get_nth_toplevel(idx);
    return t ? (uint64_t)(uintptr_t)t->app_id : 0;
}
int32_t wl_toplevel_state(int32_t idx) {
    toplevel_t *t = get_nth_toplevel(idx);
    return t ? t->state : 0;
}
void wl_toplevel_click(int32_t idx) {
    toplevel_t *t = get_nth_toplevel(idx);
    if (!t || !t->handle || !g_seat) return;
    if (t->state & 2) { /* minimized -> restore & activate */
        zwlr_foreign_toplevel_handle_v1_unset_minimized(t->handle);
        zwlr_foreign_toplevel_handle_v1_activate(t->handle, g_seat);
    } else if (t->state & 1) { /* active -> minimize */
        zwlr_foreign_toplevel_handle_v1_set_minimized(t->handle);
    } else { /* inactive -> activate */
        zwlr_foreign_toplevel_handle_v1_activate(t->handle, g_seat);
    }
    wl_display_flush(g_display);
}
void wl_toplevel_activate(int32_t idx) {
    toplevel_t *t = get_nth_toplevel(idx);
    if (!t || !t->handle || !g_seat) return;
    if (t->state & 2) zwlr_foreign_toplevel_handle_v1_unset_minimized(t->handle);
    zwlr_foreign_toplevel_handle_v1_activate(t->handle, g_seat);
    wl_display_flush(g_display);
}
void wl_toplevel_close(int32_t idx) {
    toplevel_t *t = get_nth_toplevel(idx);
    if (!t || !t->handle) return;
    zwlr_foreign_toplevel_handle_v1_close(t->handle);
    wl_display_flush(g_display);
}

/* ---- Workspace API ---- */
static workspace_t *get_nth_workspace(int32_t idx) {
    int n = 0;
    for (int i = 0; i < MAX_WORKSPACES; i++) {
        if (g_workspaces[i].used) {
            if (n == idx) return &g_workspaces[i];
            n++;
        }
    }
    return NULL;
}

int32_t wl_workspace_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_WORKSPACES; i++) if (g_workspaces[i].used) n++;
    return n;
}
uint64_t wl_workspace_name(int32_t idx) {
    workspace_t *w = get_nth_workspace(idx);
    return w ? (uint64_t)(uintptr_t)w->name : 0;
}
int32_t wl_workspace_state(int32_t idx) {
    workspace_t *w = get_nth_workspace(idx);
    return w ? w->state : 0;
}
void wl_workspace_activate(int32_t idx) {
    workspace_t *w = get_nth_workspace(idx);
    if (!w || !w->handle || !g_ws_mgr) return;
    ext_workspace_handle_v1_activate(w->handle);
    ext_workspace_manager_v1_commit(g_ws_mgr);
    wl_display_flush(g_display);
}

/* ---- Output Management API ---- */
static out_head_t *get_nth_head(int32_t idx) {
    int n = 0;
    for (int i = 0; i < MAX_HEADS; i++) {
        if (g_heads[i].used) {
            if (n == idx) return &g_heads[i];
            n++;
        }
    }
    return NULL;
}

int32_t wl_output_head_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_HEADS; i++) if (g_heads[i].used) n++;
    return n;
}
uint64_t wl_output_head_name(int32_t idx) {
    out_head_t *h = get_nth_head(idx);
    return h ? (uint64_t)(uintptr_t)h->name : 0;
}
uint64_t wl_output_head_desc(int32_t idx) {
    out_head_t *h = get_nth_head(idx);
    return h ? (uint64_t)(uintptr_t)h->desc : 0;
}
double wl_output_head_scale(int32_t idx) {
    out_head_t *h = get_nth_head(idx);
    return h ? h->scale : 1.0;
}
bool wl_output_head_enabled(int32_t idx) {
    out_head_t *h = get_nth_head(idx);
    return h ? h->enabled : false;
}
int32_t wl_output_mode_count(int32_t head_idx) {
    out_head_t *h = get_nth_head(head_idx);
    return h ? h->mode_count : 0;
}
int32_t wl_output_mode_width(int32_t head_idx, int32_t mode_idx) {
    out_head_t *h = get_nth_head(head_idx);
    return (h && mode_idx >= 0 && mode_idx < h->mode_count) ? h->modes[mode_idx].width : 0;
}
int32_t wl_output_mode_height(int32_t head_idx, int32_t mode_idx) {
    out_head_t *h = get_nth_head(head_idx);
    return (h && mode_idx >= 0 && mode_idx < h->mode_count) ? h->modes[mode_idx].height : 0;
}
int32_t wl_output_mode_refresh(int32_t head_idx, int32_t mode_idx) {
    out_head_t *h = get_nth_head(head_idx);
    return (h && mode_idx >= 0 && mode_idx < h->mode_count) ? h->modes[mode_idx].refresh : 0;
}
int32_t wl_output_mode_flags(int32_t head_idx, int32_t mode_idx) {
    out_head_t *h = get_nth_head(head_idx);
    if (!h || mode_idx < 0 || mode_idx >= h->mode_count) return 0;
    int32_t f = 0;
    if (h->modes[mode_idx].handle == h->current_mode) f |= 1;
    if (h->modes[mode_idx].preferred) f |= 2;
    return f;
}
bool wl_output_apply(int32_t head_idx, int32_t mode_idx, double scale) {
    out_head_t *h = get_nth_head(head_idx);
    if (!g_out_mgr || !h || mode_idx < 0 || mode_idx >= h->mode_count) return false;
    struct zwlr_output_configuration_v1 *cfg = zwlr_output_manager_v1_create_configuration(g_out_mgr, g_out_serial);
    zwlr_output_configuration_v1_add_listener(cfg, &g_cfg_listener, NULL);
    struct zwlr_output_configuration_head_v1 *ch = zwlr_output_configuration_v1_enable_head(cfg, h->handle);
    zwlr_output_configuration_head_v1_set_mode(ch, h->modes[mode_idx].handle);
    zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(scale));
    g_cfg_result = 0;
    zwlr_output_configuration_v1_apply(cfg);
    wl_display_roundtrip(g_display);
    return g_cfg_result == 1;
}

/* ---- 16x16 ARGB32 Icon Cache (libpng + SNI IconPixmap) ---- */
#define MAX_ICONS 96
#define ICON_SZ   16
typedef struct {
    bool used;
    bool ok;
    char key[96];
    uint32_t px[ICON_SZ * ICON_SZ];
} icon_entry_t;

static icon_entry_t g_icons[MAX_ICONS];

static void box_downscale_rgba(const uint8_t *src, int sw, int sh, bool is_argb_be, uint32_t *dst) {
    for (int dy = 0; dy < ICON_SZ; dy++) {
        int sy0 = (dy * sh) / ICON_SZ;
        int sy1 = ((dy + 1) * sh) / ICON_SZ;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > sh) sy1 = sh;
        for (int dx = 0; dx < ICON_SZ; dx++) {
            int sx0 = (dx * sw) / ICON_SZ;
            int sx1 = ((dx + 1) * sw) / ICON_SZ;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > sw) sx1 = sw;
            uint32_t sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
            for (int sy = sy0; sy < sy1; sy++) {
                for (int sx = sx0; sx < sx1; sx++) {
                    const uint8_t *p = src + ((size_t)sy * (size_t)sw + (size_t)sx) * 4;
                    uint8_t r, g, b, a;
                    if (is_argb_be) { a = p[0]; r = p[1]; g = p[2]; b = p[3]; }
                    else            { r = p[0]; g = p[1]; b = p[2]; a = p[3]; }
                    sr += (uint32_t)r * a;
                    sg += (uint32_t)g * a;
                    sb += (uint32_t)b * a;
                    sa += a;
                    cnt++;
                }
            }
            if (cnt == 0 || sa == 0) {
                dst[dy * ICON_SZ + dx] = 0;
            } else {
                uint32_t a = sa / cnt;
                uint32_t r = sr / sa;
                uint32_t g = sg / sa;
                uint32_t b = sb / sa;
                if (a > 255) a = 255;
                if (r > 255) r = 255;
                if (g > 255) g = 255;
                if (b > 255) b = 255;
                dst[dy * ICON_SZ + dx] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
    }
}

static bool load_png_to_16(const char *path, uint32_t *dst) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    uint8_t sig[8];
    if (fread(sig, 1, 8, fp) != 8 || png_sig_cmp(sig, 0, 8) != 0) {
        fclose(fp);
        return false;
    }
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) { fclose(fp); return false; }
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, NULL, NULL); fclose(fp); return false; }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        fclose(fp);
        return false;
    }
    png_init_io(png, fp);
    png_set_sig_bytes(png, 8);
    png_read_info(png, info);

    png_uint_32 w = png_get_image_width(png, info);
    png_uint_32 h = png_get_image_height(png, info);
    int ct = png_get_color_type(png, info);
    int bd = png_get_bit_depth(png, info);
    if (w == 0 || h == 0 || w > 1024 || h > 1024) {
        png_destroy_read_struct(&png, &info, NULL);
        fclose(fp);
        return false;
    }
    if (bd == 16) png_set_strip_16(png);
    if (ct == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (ct == PNG_COLOR_TYPE_GRAY && bd < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (ct == PNG_COLOR_TYPE_RGB || ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);

    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    png_bytep *rows = (png_bytep *)malloc((size_t)h * sizeof(png_bytep));
    if (!rgba || !rows) {
        free(rgba); free(rows);
        png_destroy_read_struct(&png, &info, NULL);
        fclose(fp);
        return false;
    }
    for (png_uint_32 y = 0; y < h; y++) rows[y] = rgba + (size_t)y * (size_t)w * 4;
    png_read_image(png, rows);
    png_destroy_read_struct(&png, &info, NULL);
    fclose(fp);

    box_downscale_rgba(rgba, (int)w, (int)h, false, dst);
    free(rows);
    free(rgba);
    return true;
}

static bool try_find_icon_png(const char *name, char *out, size_t cap) {
    if (!name || !name[0]) return false;
    if (name[0] == '/') {
        if (access(name, R_OK) == 0) { snprintf(out, cap, "%s", name); return true; }
        return false;
    }
    const char *home = getenv("HOME");
    static const char *sizes[] = { "32x32", "48x48", "24x24", "16x16", "64x64", "128x128", "256x256" };
    static const char *bases[] = {
        "/usr/share/icons/hicolor",
        "/usr/share/icons/Papirus",
        "/usr/share/icons/Adwaita"
    };
    char low[96];
    size_t nlen = strlen(name);
    if (nlen >= sizeof(low)) nlen = sizeof(low) - 1;
    for (size_t i = 0; i < nlen; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[nlen] = '\0';

    const char *cands[2] = { name, (strcmp(name, low) == 0) ? NULL : low };
    for (int ci = 0; ci < 2; ci++) {
        const char *cn = cands[ci];
        if (!cn) continue;
        if (home) {
            for (int si = 0; si < 7; si++) {
                snprintf(out, cap, "%s/.local/share/icons/hicolor/%s/apps/%s.png", home, sizes[si], cn);
                if (access(out, R_OK) == 0) return true;
            }
        }
        for (int bi = 0; bi < 3; bi++) {
            for (int si = 0; si < 7; si++) {
                snprintf(out, cap, "%s/%s/apps/%s.png", bases[bi], sizes[si], cn);
                if (access(out, R_OK) == 0) return true;
            }
        }
        snprintf(out, cap, "/usr/share/pixmaps/%s.png", cn);
        if (access(out, R_OK) == 0) return true;
        snprintf(out, cap, "/usr/share/pixmaps/%s", cn);
        if (access(out, R_OK) == 0 && strstr(out, ".png")) return true;
    }
    return false;
}

int32_t wl_icon_load_cstr(const char *name) {
    if (!name || !name[0]) return -1;
    int free_slot = -1;
    for (int i = 0; i < MAX_ICONS; i++) {
        if (g_icons[i].used) {
            if (strcmp(g_icons[i].key, name) == 0) return g_icons[i].ok ? i : -1;
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) return -1;
    icon_entry_t *ic = &g_icons[free_slot];
    ic->used = true;
    ic->ok = false;
    snprintf(ic->key, sizeof(ic->key), "%s", name);
    char path[384];
    if (try_find_icon_png(name, path, sizeof(path))) {
        ic->ok = load_png_to_16(path, ic->px);
    }
    return ic->ok ? free_slot : -1;
}

int32_t wl_icon_load(gs_str_t name) {
    if (!name.data || name.len <= 0) return -1;
    char buf[96];
    int64_t n = name.len < 95 ? name.len : 95;
    memcpy(buf, name.data, (size_t)n);
    buf[n] = '\0';
    return wl_icon_load_cstr(buf);
}

int32_t wl_icon_register_argb_be(const char *key, const uint8_t *argb_be, int32_t w, int32_t h) {
    if (!key || !key[0] || !argb_be || w <= 0 || h <= 0) return -1;
    int slot = -1;
    for (int i = 0; i < MAX_ICONS; i++) {
        if (g_icons[i].used && strcmp(g_icons[i].key, key) == 0) { slot = i; break; }
        if (!g_icons[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return -1;
    icon_entry_t *ic = &g_icons[slot];
    ic->used = true;
    ic->ok = true;
    snprintf(ic->key, sizeof(ic->key), "%s", key);
    box_downscale_rgba(argb_be, w, h, true, ic->px);
    return slot;
}

bool wl_draw_icon(int32_t icon_id, int32_t x, int32_t y) {
    if (icon_id < 0 || icon_id >= MAX_ICONS || !g_icons[icon_id].used || !g_icons[icon_id].ok) return false;
    if (!g_pix) return false;
    const uint32_t *src = g_icons[icon_id].px;
    for (int py = 0; py < ICON_SZ; py++) {
        int dy = y + py;
        if (dy < g_cy0 || dy >= g_cy1) continue;
        for (int px = 0; px < ICON_SZ; px++) {
            int dx = x + px;
            if (dx < g_cx0 || dx >= g_cx1) continue;
            uint32_t sp = src[py * ICON_SZ + px];
            uint32_t a = sp >> 24;
            if (a == 0) continue;
            uint32_t sr = (sp >> 16) & 0xFF;
            uint32_t sg = (sp >> 8) & 0xFF;
            uint32_t sb = sp & 0xFF;
            if (a == 255) {
                g_pix[dy * g_dw + dx] = 0xFF000000u | (sr << 16) | (sg << 8) | sb;
            } else {
                uint32_t dp = g_pix[dy * g_dw + dx];
                uint32_t dr = (dp >> 16) & 0xFF;
                uint32_t dg = (dp >> 8) & 0xFF;
                uint32_t db = dp & 0xFF;
                uint32_t ia = 255 - a;
                uint32_t or_ = (sr * a + dr * ia) / 255;
                uint32_t og  = (sg * a + dg * ia) / 255;
                uint32_t ob  = (sb * a + db * ia) / 255;
                g_pix[dy * g_dw + dx] = 0xFF000000u | (or_ << 16) | (og << 8) | ob;
            }
        }
    }
    return true;
}
