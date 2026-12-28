#ifndef WL_BRIDGE_H
#define WL_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    const uint8_t *data;
    int64_t len;
} gs_str_t;

/* Surface kinds */
#define SURF_BAR    0
#define SURF_POPUP  1
#define SURF_WINDOW 2

/* Event types */
#define EV_NONE          0
#define EV_REDRAW        1
#define EV_POINTER_MOVE  2
#define EV_POINTER_DOWN  3
#define EV_POINTER_UP    4
#define EV_POINTER_LEAVE 5
#define EV_SCROLL        6
#define EV_KEY           7
#define EV_CLOSE         8
#define EV_OUTPUT        11
#define EV_TIMER         12
#define EV_SIGNAL        13
#define EV_DBUS          14
#define EV_SIGUSR2       15
#define EV_TRAY          16
#define EV_AUDIO         17

/* Pointer buttons */
#define BTN_LEFT   272
#define BTN_RIGHT  273
#define BTN_MIDDLE 274

/* Special keys */
#define KEY_BACKSPACE 1
#define KEY_ENTER     2
#define KEY_ESCAPE    3
#define KEY_TAB       4
#define KEY_UP        5
#define KEY_DOWN      6
#define KEY_LEFT      7
#define KEY_RIGHT     8
#define KEY_DELETE    9
#define KEY_HOME      10
#define KEY_END       11
#define KEY_PGUP      12
#define KEY_PGDN      13

typedef struct {
    int32_t kind;
    int32_t surface;
    int32_t x;
    int32_t y;
    int32_t button;
    int32_t delta;
    int32_t key;
    int32_t mods;
    uint32_t unicode;
} wl_event_t;

/* Core lifecycle */
bool wl_init(bool need_toplevel, bool need_workspace, bool need_output);
void wl_shutdown(void);
void wl_set_extra_fd(int32_t fd);
void wl_set_extra_fd2(int32_t fd);
void wl_set_extra_fd3(int32_t fd);
int32_t wl_poll_event(wl_event_t *ev, int32_t timeout_ms);
void wl_request_redraw(int32_t surface);
int32_t wl_get_width(int32_t surface);
int32_t wl_get_height(int32_t surface);
int32_t wl_get_output_width(void);
int32_t wl_get_output_height(void);

/* Surfaces */
bool wl_create_bar(int32_t height, int32_t edge_top);
bool wl_open_popup(int32_t x, int32_t y, int32_t w, int32_t h, bool anchor_right, bool keyboard);
void wl_close_popup(void);
bool wl_popup_is_open(void);
bool wl_create_window(gs_str_t title, gs_str_t app_id, int32_t w, int32_t h);

/* Drawing (Direct ARGB32 + FreeType2 on SHM buffer) */
bool wl_begin_draw(int32_t surface);
bool wl_begin_draw_clip(int32_t surface, int32_t x, int32_t y, int32_t w, int32_t h);
void wl_end_draw(int32_t surface);
void wl_set_color(uint32_t rgba);
void wl_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h);
void wl_fill_rounded(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r);
void wl_stroke_rect(int32_t x, int32_t y, int32_t w, int32_t h, double lw);
void wl_draw_line(double x1, double y1, double x2, double y2, double lw);
void wl_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void wl_unclip(void);
void wl_draw_text(gs_str_t text, int32_t x, int32_t y, int32_t max_w, int32_t mono, int32_t size_pt, bool bold, int32_t align);
int32_t wl_measure_text(gs_str_t text, int32_t mono, int32_t size_pt, bool bold);

/* 16x16 ARGB32 icon cache (libpng + SNI pixmaps) */
int32_t wl_icon_load(gs_str_t name);
int32_t wl_icon_load_cstr(const char *name);
int32_t wl_icon_register_argb_be(const char *key, const uint8_t *argb_be, int32_t w, int32_t h);
bool wl_draw_icon(int32_t icon_id, int32_t x, int32_t y);

/* Foreign toplevel management */
int32_t wl_toplevel_count(void);
uint64_t wl_toplevel_title(int32_t idx);
uint64_t wl_toplevel_app_id(int32_t idx);
int32_t wl_toplevel_state(int32_t idx);
void wl_toplevel_click(int32_t idx);
void wl_toplevel_activate(int32_t idx);
void wl_toplevel_close(int32_t idx);

/* Workspace management (ext-workspace-v1) */
int32_t wl_workspace_count(void);
uint64_t wl_workspace_name(int32_t idx);
int32_t wl_workspace_state(int32_t idx);
void wl_workspace_activate(int32_t idx);
uint64_t wl_active_layout_code(void); /* short code for the active xkb layout, e.g. "en_us" */

/* Output management (wlr-output-management-unstable-v1) */
int32_t wl_output_head_count(void);
uint64_t wl_output_head_name(int32_t idx);
uint64_t wl_output_head_desc(int32_t idx);
double wl_output_head_scale(int32_t idx);
bool wl_output_head_enabled(int32_t idx);
int32_t wl_output_mode_count(int32_t head_idx);
int32_t wl_output_mode_width(int32_t head_idx, int32_t mode_idx);
int32_t wl_output_mode_height(int32_t head_idx, int32_t mode_idx);
int32_t wl_output_mode_refresh(int32_t head_idx, int32_t mode_idx);
int32_t wl_output_mode_flags(int32_t head_idx, int32_t mode_idx);
bool wl_output_apply(int32_t head_idx, int32_t mode_idx, double scale);

#endif
