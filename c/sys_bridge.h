#ifndef SYS_BRIDGE_H
#define SYS_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>
#include "wl_bridge.h"

typedef struct {
    int32_t year;
    int32_t month;  /* 1..12 */
    int32_t day;    /* 1..31 */
    int32_t wday;   /* 0=Sun..6=Sat */
    int32_t hour;
    int32_t min;
    int32_t sec;
} sys_time_t;

typedef struct {
    int64_t total_kb;
    int64_t avail_kb;
    int64_t used_kb;
    int64_t swap_total_kb;
    int64_t swap_used_kb;
    int32_t used_pct;
} sys_mem_t;

typedef struct {
    int32_t total_pct;
    int32_t core_count;
    int32_t core_pct[32];
} sys_cpu_t;

typedef struct {
    double disk_read_kbs;
    double disk_write_kbs;
    double net_rx_kbs;
    double net_tx_kbs;
} sys_io_t;

typedef struct {
    bool present;
    int32_t pct;
    bool charging;
    int32_t power_mw;
} sys_bat_t;

/* Time & Calendar */
void sys_get_time(sys_time_t *t);
int32_t sys_days_in_month(int32_t year, int32_t month);
int32_t sys_first_wday(int32_t year, int32_t month); /* 0=Mon..6=Sun */

/* Metrics */
void sys_mem_info(sys_mem_t *m);
void sys_cpu_sample(sys_cpu_t *c);
void sys_io_sample(sys_io_t *io);
int64_t sys_disk_avail_kb(gs_str_t path); /* statvfs free-space (for unprivileged) in KiB, -1 on error */
void sys_battery_info(sys_bat_t *b);

/* Processes (only used by bar monitor) */
void sys_proc_refresh(void);
int32_t sys_proc_count(void);
int32_t sys_proc_pid(int32_t idx);
uint64_t sys_proc_name(int32_t idx);
int32_t sys_proc_cpu_tenths(int32_t idx);
int64_t sys_proc_mem_kb(int32_t idx);
int32_t sys_proc_state(int32_t idx);
bool sys_proc_kill(int32_t pid, int32_t sig);

/* App Launcher */
void sys_app_scan(void);
void sys_app_clear(void);
int32_t sys_app_count(void);
uint64_t sys_app_name(int32_t idx);
uint64_t sys_app_comment(int32_t idx);
int32_t sys_app_icon(int32_t idx);
int32_t sys_icon_for_app_id(gs_str_t app_id);
void sys_app_launch(int32_t idx);
void sys_spawn_cmd(gs_str_t cmd);
void sys_spawn_self(gs_str_t arg);

/* Audio (PipeWire / WirePlumber) */
int32_t sys_audio_init(void);
void sys_audio_shutdown(void);
bool sys_audio_dispatch(void);
int32_t sys_audio_fd(void);
void sys_audio_refresh(void);
int32_t sys_audio_sink_vol(void);
bool sys_audio_sink_muted(void);
int32_t sys_audio_source_vol(void);
bool sys_audio_source_muted(void);
int32_t sys_audio_sink_count(void);
int32_t sys_audio_sink_id(int32_t idx);
uint64_t sys_audio_sink_name(int32_t idx);
bool sys_audio_sink_is_default(int32_t idx);
int32_t sys_audio_source_count(void);
int32_t sys_audio_source_id(int32_t idx);
uint64_t sys_audio_source_name(int32_t idx);
bool sys_audio_source_is_default(int32_t idx);
void sys_audio_set_sink_vol(int32_t pct);
void sys_audio_toggle_sink_mute(void);
void sys_audio_set_default_sink(int32_t id);
void sys_audio_set_source_vol(int32_t pct);
void sys_audio_toggle_source_mute(void);
void sys_audio_set_default_source(int32_t id);

/* D-Bus: NetworkManager, BlueZ, login1 */
int32_t sys_dbus_init(void);
void sys_dbus_shutdown(void);
int32_t sys_dbus_dispatch(void);

/* Network */
void sys_net_refresh(void);
int32_t sys_net_type(void); /* 0=offline, 1=ethernet, 2=wifi */
uint64_t sys_net_label(void);
uint64_t sys_net_ip(void);
bool sys_net_has_wifi(void);
bool sys_net_wifi_enabled(void);
int32_t sys_net_ap_count(void);
uint64_t sys_net_ap_ssid(int32_t idx);
int32_t sys_net_ap_strength(int32_t idx);
bool sys_net_ap_active(int32_t idx);
void sys_net_set_wifi(bool enabled);
void sys_net_scan_wifi(void);
void sys_net_connect_wifi(gs_str_t ssid);
void sys_net_disconnect(void);

/* Bluetooth */
void sys_bt_refresh(void);
bool sys_bt_present(void);
bool sys_bt_powered(void);
int32_t sys_bt_dev_count(void);
uint64_t sys_bt_dev_name(int32_t idx);
uint64_t sys_bt_dev_addr(int32_t idx);
bool sys_bt_dev_connected(int32_t idx);
bool sys_bt_dev_paired(int32_t idx);
void sys_bt_set_powered(bool on);
void sys_bt_scan(bool start);
void sys_bt_toggle_dev(int32_t idx);

/* Power */
void sys_power_action(int32_t action); /* 0=lock, 1=logout, 2=suspend, 3=reboot, 4=poweroff */

/* Persistent Settings */
int32_t sys_cfg_read_theme(void);
void sys_cfg_write_theme(int32_t theme_id);
bool sys_cfg_read_icons(void);
void sys_cfg_write_icons(bool enabled);
int32_t sys_cfg_read_pos(void);
void sys_cfg_write_pos(int32_t pos);
int32_t sys_cfg_read_height(void);
void sys_cfg_write_height(int32_t h);
int32_t sys_cfg_read_font_size(void);
void sys_cfg_write_font_size(int32_t pt);
/* Mini mode (~/.config/bar/config mini_* keys). Segment: 0=workspaces 1=ram 2=disk 3=net 4=layout 5=clock */
bool sys_cfg_read_mini_show(int32_t segment);
/* Color field: 0=bg 1=fg 2=ws_bg 3=ws_fg 4=ws_active_bg 5=ws_active_fg (RGBA u32) */
uint32_t sys_cfg_read_mini_color(int32_t field);
int32_t sys_cfg_read_mini_height(void);
int32_t sys_cfg_read_mini_font_size(void);

/* Custom themes (~/.config/bar/themes/*.theme) */
void sys_theme_scan(void);
int32_t sys_theme_custom_count(void);
uint64_t sys_theme_custom_name(int32_t idx);
uint32_t sys_theme_custom_color(int32_t idx, int32_t field);
uint64_t sys_theme_active_custom(void);
void sys_theme_select_custom(gs_str_t name);
void sys_theme_save_custom(gs_str_t name,
    uint32_t bg, uint32_t bg_alt, uint32_t surface, uint32_t hover, uint32_t border,
    uint32_t fg, uint32_t fg_bright, uint32_t fg_muted, uint32_t accent, uint32_t accent_fg,
    uint32_t launcher, uint32_t ok, uint32_t warn, uint32_t err, uint32_t info);
void sys_theme_delete_custom(gs_str_t name);
double sys_cfg_read_mouse_speed(void);
int32_t sys_cfg_read_mouse_accel(void); /* 0=adaptive, 1=flat */
void sys_cfg_write_mouse(double speed, int32_t accel);
uint64_t sys_cfg_read_xkb_layout(void);
uint64_t sys_cfg_read_xkb_options(void);
void sys_cfg_write_xkb(gs_str_t layout, gs_str_t options);
void sys_cfg_persist_display(gs_str_t name, int32_t w, int32_t h, int32_t refresh_mhz, double scale);
void sys_wall_scan(void);
int32_t sys_wall_count(void);
uint64_t sys_wall_name(int32_t idx);
uint64_t sys_wall_path(int32_t idx);
uint64_t sys_wall_current(void);
void sys_wall_apply(int32_t idx);
void sys_cfg_scan_shortcuts(void);
int32_t sys_cfg_shortcut_count(void);
uint64_t sys_cfg_shortcut_key(int32_t idx);
uint64_t sys_cfg_shortcut_action(int32_t idx);

/* System Tray (StatusNotifierWatcher / StatusNotifierItem + dbusmenu over Session D-Bus) */
int32_t sys_tray_init(void);
void sys_tray_shutdown(void);
bool sys_tray_dispatch(void);
int32_t sys_tray_count(void);
uint64_t sys_tray_label(int32_t idx);
int32_t sys_tray_icon(int32_t idx);
void sys_tray_click(int32_t idx, int32_t x, int32_t y, int32_t btn);
int32_t sys_tray_menu_load(int32_t tray_idx);
int32_t sys_tray_menu_count(void);
uint64_t sys_tray_menu_label(int32_t idx);
bool sys_tray_menu_enabled(int32_t idx);
bool sys_tray_menu_is_sep(int32_t idx);
int32_t sys_tray_menu_checked(int32_t idx);
void sys_tray_menu_activate(int32_t tray_idx, int32_t menu_idx);

#endif
