namespace bridge;

import ffi;

// Surface constants
let SURF_BAR: i32 = 0;
let SURF_POPUP: i32 = 1;
let SURF_WINDOW: i32 = 2;

// Event kinds
let EV_NONE: i32 = 0;
let EV_REDRAW: i32 = 1;
let EV_POINTER_MOVE: i32 = 2;
let EV_POINTER_DOWN: i32 = 3;
let EV_POINTER_UP: i32 = 4;
let EV_POINTER_LEAVE: i32 = 5;
let EV_SCROLL: i32 = 6;
let EV_KEY: i32 = 7;
let EV_CLOSE: i32 = 8;
let EV_OUTPUT: i32 = 11;
let EV_TIMER: i32 = 12;
let EV_SIGNAL: i32 = 13;
let EV_DBUS: i32 = 14;
let EV_SIGUSR2: i32 = 15;
let EV_TRAY: i32 = 16;
let EV_AUDIO: i32 = 17;

// Mouse buttons
let BTN_LEFT: i32 = 272;
let BTN_RIGHT: i32 = 273;
let BTN_MIDDLE: i32 = 274;

// Special keys
let KEY_BACKSPACE: i32 = 1;
let KEY_ENTER: i32 = 2;
let KEY_ESCAPE: i32 = 3;
let KEY_TAB: i32 = 4;
let KEY_UP: i32 = 5;
let KEY_DOWN: i32 = 6;
let KEY_LEFT: i32 = 7;
let KEY_RIGHT: i32 = 8;
let KEY_DELETE: i32 = 9;
let KEY_HOME: i32 = 10;
let KEY_END: i32 = 11;
let KEY_PGUP: i32 = 12;
let KEY_PGDN: i32 = 13;

struct WlEvent {
    kind: i32,
    surface: i32,
    x: i32,
    y: i32,
    button: i32,
    delta: i32,
    key: i32,
    mods: i32,
    unicode: u32,
}

struct SysTime {
    year: i32,
    month: i32,
    day: i32,
    wday: i32,
    hour: i32,
    min: i32,
    sec: i32,
}

struct SysMem {
    total_kb: i64,
    avail_kb: i64,
    used_kb: i64,
    swap_total_kb: i64,
    swap_used_kb: i64,
    used_pct: i32,
    pad 4,
}

struct SysCpu {
    total_pct: i32,
    core_count: i32,
    core_pct: i32[32],
}

struct SysIo {
    disk_read_kbs: f64,
    disk_write_kbs: f64,
    net_rx_kbs: f64,
    net_tx_kbs: f64,
}

struct SysBat {
    present: bool,
    pad 3,
    pct: i32,
    charging: bool,
    pad 3,
    power_mw: i32,
}

// Wayland Core
extern fn wl_init(need_toplevel: bool, need_workspace: bool, need_output: bool) -> bool;
extern fn wl_shutdown();
extern fn wl_set_extra_fd(fd: i32);
extern fn wl_set_extra_fd2(fd: i32);
extern fn wl_set_extra_fd3(fd: i32);
extern fn wl_poll_event(ev: WlEvent&, timeout_ms: i32) -> i32;
extern fn wl_request_redraw(surface: i32);
extern fn wl_get_width(surface: i32) -> i32;
extern fn wl_get_height(surface: i32) -> i32;
extern fn wl_get_output_width() -> i32;
extern fn wl_get_output_height() -> i32;

// Surfaces
extern fn wl_create_bar(height: i32, edge_top: i32) -> bool;
extern fn wl_open_popup(x: i32, y: i32, w: i32, h: i32, anchor_right: bool, keyboard: bool) -> bool;
extern fn wl_close_popup();
extern fn wl_popup_is_open() -> bool;
extern fn wl_create_window(title: const u8[:], app_id: const u8[:], w: i32, h: i32) -> bool;

// Drawing
extern fn wl_begin_draw(surface: i32) -> bool;
extern fn wl_begin_draw_clip(surface: i32, x: i32, y: i32, w: i32, h: i32) -> bool;
extern fn wl_end_draw(surface: i32);
extern fn wl_set_color(rgba: u32);
extern fn wl_fill_rect(x: i32, y: i32, w: i32, h: i32);
extern fn wl_fill_rounded(x: i32, y: i32, w: i32, h: i32, r: i32);
extern fn wl_stroke_rect(x: i32, y: i32, w: i32, h: i32, lw: f64);
extern fn wl_draw_line(x1: f64, y1: f64, x2: f64, y2: f64, lw: f64);
extern fn wl_clip(x: i32, y: i32, w: i32, h: i32);
extern fn wl_unclip();
extern fn wl_draw_text(text: const u8[:], x: i32, y: i32, max_w: i32, mono: i32, size_pt: i32, bold: bool, align: i32);
extern fn wl_measure_text(text: const u8[:], mono: i32, size_pt: i32, bold: bool) -> i32;
extern fn wl_icon_load(name: const u8[:]) -> i32;
extern fn wl_draw_icon(icon_id: i32, x: i32, y: i32) -> bool;

// Foreign toplevels
extern fn wl_toplevel_count() -> i32;
extern fn wl_toplevel_title(idx: i32) -> u64;
extern fn wl_toplevel_app_id(idx: i32) -> u64;
extern fn wl_toplevel_state(idx: i32) -> i32;
extern fn wl_toplevel_click(idx: i32);
extern fn wl_toplevel_activate(idx: i32);
extern fn wl_toplevel_close(idx: i32);

// Workspaces
extern fn wl_workspace_count() -> i32;
extern fn wl_workspace_name(idx: i32) -> u64;
extern fn wl_workspace_state(idx: i32) -> i32;
extern fn wl_workspace_activate(idx: i32);
extern fn wl_active_layout_code() -> u64;

// Output management
extern fn wl_output_head_count() -> i32;
extern fn wl_output_head_name(idx: i32) -> u64;
extern fn wl_output_head_desc(idx: i32) -> u64;
extern fn wl_output_head_scale(idx: i32) -> f64;
extern fn wl_output_head_enabled(idx: i32) -> bool;
extern fn wl_output_mode_count(head_idx: i32) -> i32;
extern fn wl_output_mode_width(head_idx: i32, mode_idx: i32) -> i32;
extern fn wl_output_mode_height(head_idx: i32, mode_idx: i32) -> i32;
extern fn wl_output_mode_refresh(head_idx: i32, mode_idx: i32) -> i32;
extern fn wl_output_mode_flags(head_idx: i32, mode_idx: i32) -> i32;
extern fn wl_output_apply(head_idx: i32, mode_idx: i32, scale: f64) -> bool;

// System Time & Metrics
extern fn sys_get_time(t: SysTime&);
extern fn sys_days_in_month(year: i32, month: i32) -> i32;
extern fn sys_first_wday(year: i32, month: i32) -> i32;
extern fn sys_mem_info(m: SysMem&);
extern fn sys_cpu_sample(c: SysCpu&);
extern fn sys_io_sample(io: SysIo&);
extern fn sys_disk_avail_kb(path: const u8[:]) -> i64;
extern fn sys_battery_info(b: SysBat&);

// Processes
extern fn sys_proc_refresh();
extern fn sys_proc_count() -> i32;
extern fn sys_proc_pid(idx: i32) -> i32;
extern fn sys_proc_name(idx: i32) -> u64;
extern fn sys_proc_cpu_tenths(idx: i32) -> i32;
extern fn sys_proc_mem_kb(idx: i32) -> i64;
extern fn sys_proc_state(idx: i32) -> i32;
extern fn sys_proc_kill(pid: i32, sig: i32) -> bool;

// Apps & Spawning
extern fn sys_app_scan();
extern fn sys_app_clear();
extern fn sys_app_count() -> i32;
extern fn sys_app_name(idx: i32) -> u64;
extern fn sys_app_comment(idx: i32) -> u64;
extern fn sys_app_icon(idx: i32) -> i32;
extern fn sys_icon_for_app_id(app_id: const u8[:]) -> i32;
extern fn sys_app_launch(idx: i32);
extern fn sys_spawn_cmd(cmd: const u8[:]);
extern fn sys_spawn_self(arg: const u8[:]);

// Audio
extern fn sys_audio_init() -> i32;
extern fn sys_audio_shutdown();
extern fn sys_audio_dispatch() -> bool;
extern fn sys_audio_fd() -> i32;
extern fn sys_audio_refresh();
extern fn sys_audio_sink_vol() -> i32;
extern fn sys_audio_sink_muted() -> bool;
extern fn sys_audio_source_vol() -> i32;
extern fn sys_audio_source_muted() -> bool;
extern fn sys_audio_sink_count() -> i32;
extern fn sys_audio_sink_id(idx: i32) -> i32;
extern fn sys_audio_sink_name(idx: i32) -> u64;
extern fn sys_audio_sink_is_default(idx: i32) -> bool;
extern fn sys_audio_source_count() -> i32;
extern fn sys_audio_source_id(idx: i32) -> i32;
extern fn sys_audio_source_name(idx: i32) -> u64;
extern fn sys_audio_source_is_default(idx: i32) -> bool;
extern fn sys_audio_set_sink_vol(pct: i32);
extern fn sys_audio_toggle_sink_mute();
extern fn sys_audio_set_default_sink(id: i32);
extern fn sys_audio_set_source_vol(pct: i32);
extern fn sys_audio_toggle_source_mute();
extern fn sys_audio_set_default_source(id: i32);

// D-Bus & Network & Bluetooth
extern fn sys_dbus_init() -> i32;
extern fn sys_dbus_shutdown();
extern fn sys_dbus_dispatch() -> i32;
extern fn sys_net_refresh();
extern fn sys_net_type() -> i32;
extern fn sys_net_label() -> u64;
extern fn sys_net_ip() -> u64;
extern fn sys_net_has_wifi() -> bool;
extern fn sys_net_wifi_enabled() -> bool;
extern fn sys_net_ap_count() -> i32;
extern fn sys_net_ap_ssid(idx: i32) -> u64;
extern fn sys_net_ap_strength(idx: i32) -> i32;
extern fn sys_net_ap_active(idx: i32) -> bool;
extern fn sys_net_set_wifi(enabled: bool);
extern fn sys_net_scan_wifi();
extern fn sys_net_connect_wifi(ssid: const u8[:]);
extern fn sys_net_disconnect();

extern fn sys_bt_refresh();
extern fn sys_bt_present() -> bool;
extern fn sys_bt_powered() -> bool;
extern fn sys_bt_dev_count() -> i32;
extern fn sys_bt_dev_name(idx: i32) -> u64;
extern fn sys_bt_dev_addr(idx: i32) -> u64;
extern fn sys_bt_dev_connected(idx: i32) -> bool;
extern fn sys_bt_dev_paired(idx: i32) -> bool;
extern fn sys_bt_set_powered(on: bool);
extern fn sys_bt_scan(start: bool);
extern fn sys_bt_toggle_dev(idx: i32);

// Power
extern fn sys_power_action(action: i32);

// Persistent Settings
extern fn sys_cfg_read_theme() -> i32;
extern fn sys_cfg_write_theme(theme_id: i32);
extern fn sys_cfg_read_icons() -> bool;
extern fn sys_cfg_write_icons(enabled: bool);
extern fn sys_cfg_read_pos() -> i32;
extern fn sys_cfg_write_pos(pos: i32);
extern fn sys_cfg_read_height() -> i32;
extern fn sys_cfg_write_height(h: i32);
extern fn sys_cfg_read_font_size() -> i32;
// Mini mode config. Segment: 0=workspaces 1=ram 2=disk 3=net 4=layout 5=clock.
// Color field: 0=bg 1=fg 2=ws_bg 3=ws_fg 4=ws_active_bg 5=ws_active_fg.
extern fn sys_cfg_read_mini_show(segment: i32) -> bool;
extern fn sys_cfg_read_mini_color(field: i32) -> u32;
extern fn sys_cfg_read_mini_height() -> i32;
extern fn sys_cfg_read_mini_font_size() -> i32;
extern fn sys_cfg_write_font_size(pt: i32);

// Custom themes (~/.config/bar/themes/*.theme)
extern fn sys_theme_scan();
extern fn sys_theme_custom_count() -> i32;
extern fn sys_theme_custom_name(idx: i32) -> u64;
extern fn sys_theme_custom_color(idx: i32, field: i32) -> u32;
extern fn sys_theme_active_custom() -> u64;
extern fn sys_theme_select_custom(name: const u8[:]);
extern fn sys_theme_save_custom(name: const u8[:],
    bg: u32, bg_alt: u32, surface: u32, hover: u32, border: u32,
    fg: u32, fg_bright: u32, fg_muted: u32, accent: u32, accent_fg: u32,
    launcher: u32, ok: u32, warn: u32, err: u32, info: u32);
extern fn sys_theme_delete_custom(name: const u8[:]);
extern fn sys_cfg_read_mouse_speed() -> f64;
extern fn sys_cfg_read_mouse_accel() -> i32;
extern fn sys_cfg_write_mouse(speed: f64, accel: i32);
extern fn sys_cfg_read_xkb_layout() -> u64;
extern fn sys_cfg_read_xkb_options() -> u64;
extern fn sys_cfg_write_xkb(layout: const u8[:], options: const u8[:]);
extern fn sys_cfg_persist_display(name: const u8[:], w: i32, h: i32, refresh_mhz: i32, scale: f64);
extern fn sys_wall_scan();
extern fn sys_wall_count() -> i32;
extern fn sys_wall_name(idx: i32) -> u64;
extern fn sys_wall_path(idx: i32) -> u64;
extern fn sys_wall_current() -> u64;
extern fn sys_wall_apply(idx: i32);
extern fn sys_cfg_scan_shortcuts();
extern fn sys_cfg_shortcut_count() -> i32;
extern fn sys_cfg_shortcut_key(idx: i32) -> u64;
extern fn sys_cfg_shortcut_action(idx: i32) -> u64;

// System Tray (StatusNotifierItem)
extern fn sys_tray_init() -> i32;
extern fn sys_tray_shutdown();
extern fn sys_tray_dispatch() -> bool;
extern fn sys_tray_count() -> i32;
extern fn sys_tray_label(idx: i32) -> u64;
extern fn sys_tray_icon(idx: i32) -> i32;
extern fn sys_tray_click(idx: i32, x: i32, y: i32, btn: i32);
extern fn sys_tray_menu_load(tray_idx: i32) -> i32;
extern fn sys_tray_menu_count() -> i32;
extern fn sys_tray_menu_label(idx: i32) -> u64;
extern fn sys_tray_menu_enabled(idx: i32) -> bool;
extern fn sys_tray_menu_is_sep(idx: i32) -> bool;
extern fn sys_tray_menu_checked(idx: i32) -> i32;
extern fn sys_tray_menu_activate(tray_idx: i32, menu_idx: i32);

fn cstr(p: u64) -> u8[>..] {
    return ffi::cstr(p);
}
