namespace mode_settings;

import src.bridge;
import src.theme;
import src.util;

struct SetState {
    th: theme::Theme,
    theme_id: i32,
    tab: i32, // 0=Display, 1=Audio, 2=Network, 3=Input, 4=Appearance, 5=Themes, 6=Power
    hover_x: i32,
    hover_y: i32,
    hover_zone: i32,
    // Display
    sel_head: i32,
    sel_mode: i32,
    sel_scale_idx: i32, // 0=1.0, 1=1.25, 2=1.5, 3=2.0
    mode_scroll: i32,
    // Input
    mouse_speed: f64,
    mouse_accel: i32, // 0=adaptive, 1=flat
    xkb_idx: i32,
    // Appearance
    show_icons: bool,
    bar_pos: i32,
    bar_h: i32,
    font_size: i32,
    // Custom Theme Editor
    editing_theme: bool,
    edit_field: i32, // 0=name, 1..6=hex colors (bg, surface, border, fg, accent, launcher)
    edit_name: u8[..128],
    edit_hex0: u8[..128], // bg
    edit_hex1: u8[..128], // surface
    edit_hex2: u8[..128], // border
    edit_hex3: u8[..128], // fg
    edit_hex4: u8[..128], // accent
    edit_hex5: u8[..128], // launcher
    edit_base: theme::Theme,
    // Status banner
    status: u8[..128],
    bat: bridge::SysBat,
}

fn hex_digit(v: u32) -> u8 {
    let n = v & 0xF;
    if n < 10 { return (48 + n) as! u8; }
    return (55 + n) as! u8;
}

fn color_to_hex(c: u32, out: u8[..128]&) {
    out.clear();
    let rgb = (c >> 8) & 0xFFFFFF;
    out.push(hex_digit(rgb >> 20));
    out.push(hex_digit(rgb >> 16));
    out.push(hex_digit(rgb >> 12));
    out.push(hex_digit(rgb >> 8));
    out.push(hex_digit(rgb >> 4));
    out.push(hex_digit(rgb));
}

fn parse_hex_u32(s: const u8[:], fallback: u32) -> u32 {
    if s.len < 6 { return fallback; }
    var v: u32 = 0;
    for i in 0..6 {
        let ch = s[i];
        var d: u32 = 0;
        if ch >= 48 && ch <= 57 { d = ch - 48; }
        else if ch >= 65 && ch <= 70 { d = ch - 55; }
        else if ch >= 97 && ch <= 102 { d = ch - 87; }
        else { return fallback; }
        v = (v << 4) | d;
    }
    return (v << 8) | 0xFF;
}

fn start_theme_editor(st: SetState&, base: theme::Theme, name: const u8[:]) {
    st.editing_theme = true;
    st.edit_field = 0;
    st.edit_base = base;
    st.edit_name.clear();
    format(st.edit_name, name);
    color_to_hex(base.bg, st.edit_hex0);
    color_to_hex(base.surface, st.edit_hex1);
    color_to_hex(base.border, st.edit_hex2);
    color_to_hex(base.fg, st.edit_hex3);
    color_to_hex(base.accent, st.edit_hex4);
    color_to_hex(base.launcher, st.edit_hex5);
}

fn scale_val(idx: i32) -> f64 {
    if idx == 1 { return 1.25; }
    if idx == 2 { return 1.5; }
    if idx == 3 { return 2.0; }
    return 1.0;
}

fn scale_lbl(idx: i32) -> const u8[:] {
    if idx == 1 { return "125%"; }
    if idx == 2 { return "150%"; }
    if idx == 3 { return "200%"; }
    return "100%";
}

fn xkb_preset_layout(idx: i32) -> const u8[:] {
    if idx == 1 { return "us,tr"; }
    if idx == 2 { return "tr"; }
    if idx == 3 { return "us,de"; }
    return "us";
}

fn xkb_preset_label(idx: i32) -> const u8[:] {
    if idx == 1 { return "US + Turkish (Alt+Shift)"; }
    if idx == 2 { return "Turkish (TR)"; }
    if idx == 3 { return "US + German (Alt+Shift)"; }
    return "English (US)";
}

fn draw_btn(th: theme::Theme, x: i32, y: i32, w: i32, h: i32, lbl: const u8[:], active: bool, hx: i32, hy: i32) {
    let hov = util::in_rect(hx, hy, x, y, w, h);
    if active {
        bridge::wl_set_color(th.accent);
        bridge::wl_fill_rounded(x, y, w, h, 2);
        bridge::wl_set_color(th.accent_fg);
    } else {
        bridge::wl_set_color(if hov { th.hover } else { th.surface });
        bridge::wl_fill_rounded(x, y, w, h, 2);
        bridge::wl_set_color(th.fg);
    }
    bridge::wl_draw_text(lbl, x, y + (h - 14) / 2, w, 0, 9, active, 1);
}

fn draw_tab_display(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Display Configuration", ox, 18, cw, 0, 12, true, 0);

    let hn = bridge::wl_output_head_count();
    if hn == 0 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No outputs reported by compositor.", ox, 52, cw, 0, 10, false, 0);
        return;
    }

    // Output selector
    var hx = ox;
    for i in 0..hn {
        let nm = bridge::cstr(bridge::wl_output_head_name(i));
        draw_btn(th, hx, 48, 96, 26, nm, i == st.sel_head, st.hover_x, st.hover_y);
        hx += 104;
    }

    let desc = bridge::cstr(bridge::wl_output_head_desc(st.sel_head));
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(desc, ox, 82, cw, 1, 9, false, 0);

    // Scale selector
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Scale:", ox, 110, 60, 0, 10, false, 0);
    for si: i32 in 0..4 {
        draw_btn(th, ox + 64 + si * 74, 104, 66, 26, scale_lbl(si), si == st.sel_scale_idx, st.hover_x, st.hover_y);
    }

    // Modes list
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text("Resolution & Refresh Rate (scroll list):", ox, 144, cw, 1, 9, false, 0);

    let mn = bridge::wl_output_mode_count(st.sel_head);
    let vis: i32 = 9;
    var y: i32 = 166;
    for r in 0..vis {
        let mi = st.mode_scroll + r;
        if mi >= mn { break; }
        let mw = bridge::wl_output_mode_width(st.sel_head, mi);
        let mh = bridge::wl_output_mode_height(st.sel_head, mi);
        let mr = bridge::wl_output_mode_refresh(st.sel_head, mi);
        let mf = bridge::wl_output_mode_flags(st.sel_head, mi);
        let is_cur = (mf & 1) != 0;
        let is_sel = (mi == st.sel_mode);
        let hov = util::in_rect(st.hover_x, st.hover_y, ox, y, cw, 26);

        if is_sel {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(ox, y, cw, 24, 2);
            bridge::wl_set_color(th.accent_fg);
        } else {
            if hov { bridge::wl_set_color(th.hover); bridge::wl_fill_rounded(ox, y, cw, 24, 2); }
            else { bridge::wl_set_color(th.bg_alt); bridge::wl_fill_rounded(ox, y, cw, 24, 2); }
            bridge::wl_set_color(if is_cur { th.ok } else { th.fg });
        }
        var ml: u8[>..] = [];
        let hz10 = (mr + 50) / 100;
        format(ml, mw, "x", mh, "  @  ", hz10 / 10, ".", hz10 % 10, " Hz");
        if is_cur { format(ml, "  [current]"); }
        bridge::wl_draw_text(ml, ox + 10, y + 5, cw - 20, 1, 9, is_sel || is_cur, 0);
        y += 28;
    }

    draw_btn(th, ox, 430, 180, 30, "Apply & Save to labwc", true, st.hover_x, st.hover_y);
}

fn draw_tab_audio(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Audio (PipeWire / WirePlumber)", ox, 18, cw, 0, 12, true, 0);

    let svol = bridge::sys_audio_sink_vol();
    let smute = bridge::sys_audio_sink_muted();
    var shdr: u8[>..] = [];
    format(shdr, "Output Volume: ", svol, "%");
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text(shdr, ox, 54, 220, 0, 10, true, 0);
    draw_btn(th, ox + cw - 80, 50, 80, 24, if smute { "Muted" } else { "Mute" }, smute, st.hover_x, st.hover_y);

    // Output slider
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(ox, 86, cw, 8, 2);
    bridge::wl_set_color(if smute { th.fg_muted } else { th.accent });
    bridge::wl_fill_rounded(ox, 86, (cw * svol) / 100, 8, 2);

    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text("Output Devices:", ox, 110, cw, 1, 9, false, 0);
    let sn = bridge::sys_audio_sink_count();
    var y: i32 = 132;
    for i in 0..sn {
        if i >= 4 { break; }
        let def = bridge::sys_audio_sink_is_default(i);
        let nm = bridge::cstr(bridge::sys_audio_sink_name(i));
        draw_btn(th, ox, y, cw, 26, nm, def, st.hover_x, st.hover_y);
        y += 30;
    }

    // Microphone
    let mvol = bridge::sys_audio_source_vol();
    let mmute = bridge::sys_audio_source_muted();
    var mhdr: u8[>..] = [];
    format(mhdr, "Input (Microphone): ", mvol, "%");
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text(mhdr, ox, 266, 240, 0, 10, true, 0);
    draw_btn(th, ox + cw - 80, 262, 80, 24, if mmute { "Muted" } else { "Mute" }, mmute, st.hover_x, st.hover_y);

    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(ox, 298, cw, 8, 2);
    bridge::wl_set_color(if mmute { th.fg_muted } else { th.ok });
    bridge::wl_fill_rounded(ox, 298, (cw * mvol) / 100, 8, 2);

    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text("Input Devices:", ox, 322, cw, 1, 9, false, 0);
    let srn = bridge::sys_audio_source_count();
    var sy: i32 = 344;
    for i in 0..srn {
        if i >= 3 { break; }
        let def = bridge::sys_audio_source_is_default(i);
        let nm = bridge::cstr(bridge::sys_audio_source_name(i));
        draw_btn(th, ox, sy, cw, 26, nm, def, st.hover_x, st.hover_y);
        sy += 30;
    }
}

fn draw_tab_net(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Network & Bluetooth (D-Bus)", ox, 18, cw, 0, 12, true, 0);

    let nt = bridge::sys_net_type();
    let nl = bridge::cstr(bridge::sys_net_label());
    let ip = bridge::cstr(bridge::sys_net_ip());
    var ns: u8[>..] = [];
    if nt == 1 { format(ns, "Ethernet connected: ", nl, "  IP: ", ip); }
    else if nt == 2 { format(ns, "Wi-Fi connected: ", nl, "  IP: ", ip); }
    else { format(ns, "Disconnected"); }
    bridge::wl_set_color(if nt > 0 { th.ok } else { th.warn });
    bridge::wl_draw_text(ns, ox, 52, cw, 1, 10, false, 0);

    var bx = ox;
    if bridge::sys_net_has_wifi() {
        let wen = bridge::sys_net_wifi_enabled();
        draw_btn(th, bx, 82, 100, 26, if wen { "Wi-Fi: On" } else { "Wi-Fi: Off" }, wen, st.hover_x, st.hover_y);
        bx += 108;
        draw_btn(th, bx, 82, 86, 26, "Scan Wi-Fi", false, st.hover_x, st.hover_y);
        bx += 94;
    }
    if nt > 0 {
        draw_btn(th, bx, 82, 104, 26, "Disconnect", false, st.hover_x, st.hover_y);
    }

    var y: i32 = 122;
    let apn = bridge::sys_net_ap_count();
    for i in 0..apn {
        if i >= 4 { break; }
        let ssid = bridge::cstr(bridge::sys_net_ap_ssid(i));
        var row: u8[>..] = [];
        format(row, ssid, "  (", bridge::sys_net_ap_strength(i), "%)");
        draw_btn(th, ox, y, cw, 26, row, bridge::sys_net_ap_active(i), st.hover_x, st.hover_y);
        y += 30;
    }

    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(ox, 256, cw, 1);
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Bluetooth", ox, 270, cw, 0, 11, true, 0);

    if !bridge::sys_bt_present() {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No Bluetooth adapter detected or bluetooth.service is inactive.", ox, 300, cw, 0, 10, false, 0);
    } else {
        let btp = bridge::sys_bt_powered();
        draw_btn(th, ox, 300, 110, 26, if btp { "BT Power: On" } else { "BT Power: Off" }, btp, st.hover_x, st.hover_y);
        draw_btn(th, ox + 118, 300, 100, 26, "Scan BT", false, st.hover_x, st.hover_y);
        let dn = bridge::sys_bt_dev_count();
        var dy: i32 = 340;
        for i in 0..dn {
            if i >= 4 { break; }
            let dnm = bridge::cstr(bridge::sys_bt_dev_name(i));
            draw_btn(th, ox, dy, cw, 26, dnm, bridge::sys_bt_dev_connected(i), st.hover_x, st.hover_y);
            dy += 30;
        }
    }
}

fn draw_tab_input(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Mouse, Keyboard & Shortcuts (labwc)", ox, 18, cw, 0, 12, true, 0);

    // Mouse speed
    let spd100 = (st.mouse_speed * 100.0) as! i32;
    var sp_s: u8[>..] = [];
    format(sp_s, "Pointer Speed: ", spd100, "%  (-100 to +100)");
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text(sp_s, ox, 54, cw, 1, 9, false, 0);

    let pct = ((st.mouse_speed + 1.0) * 50.0) as! i32;
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(ox, 78, cw, 8, 2);
    bridge::wl_set_color(th.accent);
    bridge::wl_fill_rounded(ox, 78, (cw * pct) / 100, 8, 2);

    // Accel profile
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Acceleration:", ox, 106, 100, 0, 10, false, 0);
    draw_btn(th, ox + 110, 100, 100, 26, "Adaptive", st.mouse_accel == 0, st.hover_x, st.hover_y);
    draw_btn(th, ox + 218, 100, 100, 26, "Flat", st.mouse_accel == 1, st.hover_x, st.hover_y);

    // Keyboard layouts
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Keyboard Layout:", ox, 144, cw, 0, 10, true, 0);
    for ki: i32 in 0..4 {
        let kx = ox + (ki % 2) * (cw / 2 + 4);
        let ky = 168 + (ki / 2) * 32;
        draw_btn(th, kx, ky, cw / 2 - 4, 26, xkb_preset_label(ki), ki == st.xkb_idx, st.hover_x, st.hover_y);
    }

    // Active labwc shortcuts
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(ox, 242, cw, 1);
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text("Active labwc Shortcuts (~/.config/labwc/rc.xml):", ox, 252, cw, 1, 9, false, 0);
    let scn = bridge::sys_cfg_shortcut_count();
    var sy: i32 = 274;
    for i in 0..scn {
        if i >= 9 { break; }
        let k = bridge::cstr(bridge::sys_cfg_shortcut_key(i));
        let a = bridge::cstr(bridge::sys_cfg_shortcut_action(i));
        bridge::wl_set_color(th.accent);
        bridge::wl_draw_text(k, ox, sy, 130, 1, 9, true, 0);
        bridge::wl_set_color(th.fg);
        bridge::wl_draw_text(a, ox + 136, sy, cw - 136, 0, 9, false, 0);
        sy += 20;
    }
}

fn draw_tab_appearance(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Appearance & Layout", ox, 18, cw, 0, 12, true, 0);

    // App Icons
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("App Icons:", ox, 56, 120, 0, 10, false, 0);
    draw_btn(th, ox + 124, 50, 110, 26, "Show Icons", st.show_icons, st.hover_x, st.hover_y);
    draw_btn(th, ox + 242, 50, 110, 26, "Text Only", !st.show_icons, st.hover_x, st.hover_y);

    // Bar Position
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Bar Position:", ox, 92, 120, 0, 10, false, 0);
    draw_btn(th, ox + 124, 86, 110, 26, "Bottom", st.bar_pos == 0, st.hover_x, st.hover_y);
    draw_btn(th, ox + 242, 86, 110, 26, "Top", st.bar_pos == 1, st.hover_x, st.hover_y);

    // Bar Height
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Bar Height:", ox, 128, 120, 0, 10, false, 0);
    draw_btn(th, ox + 124, 122, 74, 26, "30 px", st.bar_h == 30, st.hover_x, st.hover_y);
    draw_btn(th, ox + 204, 122, 74, 26, "34 px", st.bar_h == 34, st.hover_x, st.hover_y);
    draw_btn(th, ox + 284, 122, 74, 26, "38 px", st.bar_h == 38, st.hover_x, st.hover_y);

    // Font Size
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Font Size:", ox, 164, 120, 0, 10, false, 0);
    draw_btn(th, ox + 124, 158, 74, 26, "9 pt", st.font_size == 9, st.hover_x, st.hover_y);
    draw_btn(th, ox + 204, 158, 74, 26, "10 pt", st.font_size == 10, st.hover_x, st.hover_y);
    draw_btn(th, ox + 284, 158, 74, 26, "11 pt", st.font_size == 11, st.hover_x, st.hover_y);

    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(ox, 198, cw, 1);
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Wallpaper (applied via swaybg & saved to autostart):", ox, 210, cw, 0, 10, false, 0);

    let cur_wp = bridge::cstr(bridge::sys_wall_current());
    let wn = bridge::sys_wall_count();
    var y: i32 = 238;
    for i in 0..wn {
        if i >= 9 { break; }
        let nm = bridge::cstr(bridge::sys_wall_name(i));
        let wp = bridge::cstr(bridge::sys_wall_path(i));
        draw_btn(th, ox, y, cw, 26, nm, wp == cur_wp, st.hover_x, st.hover_y);
        y += 30;
    }
    if wn == 0 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No wallpapers found in ~/.local/share/wallpapers", ox, 242, cw, 0, 10, false, 0);
    }
}

fn draw_theme_card(th: theme::Theme, p: theme::Theme, x: i32, y: i32, w: i32, h: i32, name: const u8[:], active: bool, hx: i32, hy: i32) {
    let hov = util::in_rect(hx, hy, x, y, w, h);
    if active {
        bridge::wl_set_color(th.accent);
        bridge::wl_fill_rounded(x, y, w, h, 2);
        bridge::wl_set_color(th.accent_fg);
    } else {
        bridge::wl_set_color(if hov { th.hover } else { th.surface });
        bridge::wl_fill_rounded(x, y, w, h, 2);
        bridge::wl_set_color(th.fg);
    }
    // 4 color swatches on the left
    let sy = y + (h - 12) / 2;
    bridge::wl_set_color(p.bg);       bridge::wl_fill_rect(x + 8,  sy, 10, 12);
    bridge::wl_set_color(p.surface);  bridge::wl_fill_rect(x + 18, sy, 10, 12);
    bridge::wl_set_color(p.accent);   bridge::wl_fill_rect(x + 28, sy, 10, 12);
    bridge::wl_set_color(p.launcher); bridge::wl_fill_rect(x + 38, sy, 10, 12);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(x + 8, sy, 40, 12, 1.0);

    bridge::wl_set_color(if active { th.accent_fg } else { th.fg });
    bridge::wl_draw_text(name, x + 56, y + (h - 14) / 2, w - 64, 0, 9, active, 0);
}

fn draw_hex_field(th: theme::Theme, x: i32, y: i32, w: i32, lbl: const u8[:], val: const u8[:], col: u32, focused: bool) {
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(lbl, x, y + 6, 84, 0, 9, false, 0);
    // Swatch
    bridge::wl_set_color(col);
    bridge::wl_fill_rect(x + 86, y + 4, 20, 18);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(x + 86, y + 4, 20, 18, 1.0);
    // Input box
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(x + 112, y, w - 112, 26, 2);
    bridge::wl_set_color(if focused { th.accent } else { th.border });
    bridge::wl_stroke_rect(x + 112, y, w - 112, 26, 1.0);
    var txt: u8[>..] = [];
    if focused { format(txt, "#", val, "_"); } else { format(txt, "#", val); }
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text(txt, x + 120, y + 6, w - 124, 1, 9, false, 0);
}

fn draw_tab_themes(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Themes", ox, 18, cw, 0, 12, true, 0);

    // Pre-defined themes (8 presets in 2x4 grid)
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Pre-defined Themes:", ox, 48, cw, 0, 10, false, 0);
    let col_w = (cw - 8) / 2;
    for ti: i32 in 0..theme::PRESET_COUNT {
        let tx = ox + (ti % 2) * (col_w + 8);
        let ty = 72 + (ti / 2) * 34;
        let pt = theme::get_theme(ti);
        draw_theme_card(th, pt, tx, ty, col_w, 28, theme::theme_name(ti), st.theme_id == ti, st.hover_x, st.hover_y);
    }

    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(ox, 214, cw, 1);

    // Custom themes section
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Your Themes (~/.config/bar/themes/):", ox, 226, cw - 120, 0, 10, false, 0);
    draw_btn(th, ox + cw - 112, 222, 112, 24, if st.editing_theme { "Cancel" } else { "+ New Theme" }, st.editing_theme, st.hover_x, st.hover_y);

    if st.editing_theme {
        // Name field
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("Theme Name:", ox, 264, 96, 0, 9, false, 0);
        bridge::wl_set_color(th.bg_alt);
        bridge::wl_fill_rounded(ox + 98, 258, cw - 98, 26, 2);
        bridge::wl_set_color(if st.edit_field == 0 { th.accent } else { th.border });
        bridge::wl_stroke_rect(ox + 98, 258, cw - 98, 26, 1.0);
        var ntxt: u8[>..] = [];
        if st.edit_field == 0 { format(ntxt, st.edit_name, "_"); } else { format(ntxt, st.edit_name); }
        bridge::wl_set_color(th.fg_bright);
        bridge::wl_draw_text(ntxt, ox + 106, 264, cw - 114, 1, 9, false, 0);

        // 6 hex color fields (2 columns x 3 rows)
        let c0 = parse_hex_u32(st.edit_hex0, st.edit_base.bg);
        let c1 = parse_hex_u32(st.edit_hex1, st.edit_base.surface);
        let c2 = parse_hex_u32(st.edit_hex2, st.edit_base.border);
        let c3 = parse_hex_u32(st.edit_hex3, st.edit_base.fg);
        let c4 = parse_hex_u32(st.edit_hex4, st.edit_base.accent);
        let c5 = parse_hex_u32(st.edit_hex5, st.edit_base.launcher);

        draw_hex_field(th, ox,             296, col_w, "Background", st.edit_hex0, c0, st.edit_field == 1);
        draw_hex_field(th, ox + col_w + 8, 296, col_w, "Surface",    st.edit_hex1, c1, st.edit_field == 2);
        draw_hex_field(th, ox,             330, col_w, "Border",     st.edit_hex2, c2, st.edit_field == 3);
        draw_hex_field(th, ox + col_w + 8, 330, col_w, "Text",       st.edit_hex3, c3, st.edit_field == 4);
        draw_hex_field(th, ox,             364, col_w, "Accent",     st.edit_hex4, c4, st.edit_field == 5);
        draw_hex_field(th, ox + col_w + 8, 364, col_w, "Highlight",  st.edit_hex5, c5, st.edit_field == 6);

        draw_btn(th, ox, 408, 160, 30, "Save & Apply Theme", true, st.hover_x, st.hover_y);
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("Click a field and type 6-digit hex (RRGGBB).", ox + 172, 416, cw - 172, 0, 9, false, 0);
    } else {
        let cn = bridge::sys_theme_custom_count();
        let act = bridge::cstr(bridge::sys_theme_active_custom());
        var y: i32 = 258;
        for i: i32 in 0..cn {
            if i >= 7 { break; }
            let nm = bridge::cstr(bridge::sys_theme_custom_name(i));
            let ct = theme::get_custom_theme(i);
            let is_act = (st.theme_id < 0 && nm == act);
            draw_theme_card(th, ct, ox, y, cw - 116, 28, nm, is_act, st.hover_x, st.hover_y);
            draw_btn(th, ox + cw - 110, y, 52, 28, "Edit", false, st.hover_x, st.hover_y);
            draw_btn(th, ox + cw - 52,  y, 52, 28, "Del",  false, st.hover_x, st.hover_y);
            y += 34;
        }
        if cn == 0 {
            bridge::wl_set_color(th.fg_muted);
            bridge::wl_draw_text("No custom themes yet. Click '+ New Theme' to create one.", ox, 266, cw, 0, 10, false, 0);
        }
    }
}

fn draw_tab_power(st: SetState&, ox: i32, cw: i32) {
    let th = st.th;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Power Management", ox, 18, cw, 0, 12, true, 0);

    if st.bat.present {
        var bs: u8[>..] = [];
        format(bs, "Battery: ", st.bat.pct, "%  (", if st.bat.charging { "Charging" } else { "Discharging" }, ")");
        bridge::wl_set_color(th.ok);
        bridge::wl_draw_text(bs, ox, 52, cw, 1, 10, false, 0);
    } else {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("Desktop / AC power (no battery detected).", ox, 52, cw, 0, 10, false, 0);
    }

    let acts = ["Lock Screen (swaylock)", "Logout (labwc)", "Suspend System", "Restart System", "Shutdown System"];
    var y: i32 = 90;
    for i in 0..5 {
        draw_btn(th, ox, y, 220, 32, acts[i], false, st.hover_x, st.hover_y);
        y += 40;
    }
}

fn draw_settings(st: SetState&) {
    if !bridge::wl_begin_draw(bridge::SURF_WINDOW) { return; }
    let w = bridge::wl_get_width(bridge::SURF_WINDOW);
    let h = bridge::wl_get_height(bridge::SURF_WINDOW);
    let th = st.th;

    bridge::wl_set_color(th.bg);
    bridge::wl_fill_rect(0, 0, w, h);

    // Sidebar
    let sb_w: i32 = 156;
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rect(0, 0, sb_w, h);
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(sb_w, 0, 1, h);

    bridge::wl_set_color(th.launcher);
    bridge::wl_draw_text("Settings", 16, 16, sb_w - 24, 1, 11, true, 0);

    let tabs = ["Display", "Audio", "Network & BT", "Input", "Appearance", "Themes", "Power"];
    var ty: i32 = 52;
    for i in 0..7 {
        let act = (i == st.tab);
        let hov = util::in_rect(st.hover_x, st.hover_y, 8, ty, sb_w - 16, 30);
        if act {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(8, ty, sb_w - 16, 30, 2);
            bridge::wl_set_color(th.accent_fg);
        } else {
            if hov { bridge::wl_set_color(th.hover); bridge::wl_fill_rounded(8, ty, sb_w - 16, 30, 2); }
            bridge::wl_set_color(th.fg);
        }
        bridge::wl_draw_text(tabs[i], 18, ty + 8, sb_w - 32, 0, 10, act, 0);
        ty += 36;
    }

    let ox = sb_w + 20;
    let cw = w - ox - 20;
    if st.tab == 0 { draw_tab_display(st, ox, cw); }
    else if st.tab == 1 { draw_tab_audio(st, ox, cw); }
    else if st.tab == 2 { draw_tab_net(st, ox, cw); }
    else if st.tab == 3 { draw_tab_input(st, ox, cw); }
    else if st.tab == 4 { draw_tab_appearance(st, ox, cw); }
    else if st.tab == 5 { draw_tab_themes(st, ox, cw); }
    else if st.tab == 6 { draw_tab_power(st, ox, cw); }

    if st.status.len > 0 {
        bridge::wl_set_color(th.ok);
        bridge::wl_draw_text(st.status, ox, h - 24, cw, 1, 9, false, 0);
    }

    bridge::wl_end_draw(bridge::SURF_WINDOW);
}

fn handle_click(st: SetState&, x: i32, y: i32) {
    let w = bridge::wl_get_width(bridge::SURF_WINDOW);
    let sb_w: i32 = 156;
    // Sidebar tab click
    if x < sb_w && y >= 52 && y < 52 + 7 * 36 {
        let nt = (y - 52) / 36;
        if nt >= 0 && nt < 7 {
            st.tab = nt;
            st.editing_theme = false;
            st.status.clear();
            if nt == 1 { bridge::sys_audio_refresh(); }
            else if nt == 2 { bridge::sys_net_refresh(); bridge::sys_bt_refresh(); }
            else if nt == 3 { bridge::sys_cfg_scan_shortcuts(); }
            else if nt == 4 { bridge::sys_wall_scan(); }
            else if nt == 5 { bridge::sys_theme_scan(); }
            else if nt == 6 { bridge::sys_battery_info(st.bat); }
            draw_settings(st);
        }
        return;
    }

    let ox = sb_w + 20;
    let cw = w - ox - 20;
    if x < ox { return; }

    if st.tab == 0 {
        // Output selector
        let hn = bridge::wl_output_head_count();
        for i in 0..hn {
            if util::in_rect(x, y, ox + i * 104, 48, 96, 26) {
                st.sel_head = i;
                st.sel_mode = 0;
                st.mode_scroll = 0;
                draw_settings(st);
                return;
            }
        }
        // Scale selector
        for si: i32 in 0..4 {
            if util::in_rect(x, y, ox + 64 + si * 74, 104, 66, 26) {
                st.sel_scale_idx = si;
                draw_settings(st);
                return;
            }
        }
        // Mode list click
        if y >= 166 && y < 166 + 9 * 28 {
            let mi = st.mode_scroll + (y - 166) / 28;
            if mi >= 0 && mi < bridge::wl_output_mode_count(st.sel_head) {
                st.sel_mode = mi;
                draw_settings(st);
                return;
            }
        }
        // Apply & Save
        if util::in_rect(x, y, ox, 430, 180, 30) && hn > 0 {
            let sc = scale_val(st.sel_scale_idx);
            let ok = bridge::wl_output_apply(st.sel_head, st.sel_mode, sc);
            let hname = bridge::cstr(bridge::wl_output_head_name(st.sel_head));
            let mw = bridge::wl_output_mode_width(st.sel_head, st.sel_mode);
            let mh = bridge::wl_output_mode_height(st.sel_head, st.sel_mode);
            let mr = bridge::wl_output_mode_refresh(st.sel_head, st.sel_mode);
            bridge::sys_cfg_persist_display(hname, mw, mh, mr, sc);
            st.status.clear();
            if ok { format(st.status, "Applied & saved ", mw, "x", mh, " to ~/.config/labwc/autostart"); }
            else { format(st.status, "Saved to autostart (compositor rejected live switch)"); }
            draw_settings(st);
        }
    } else if st.tab == 1 {
        if util::in_rect(x, y, ox + cw - 80, 50, 80, 24) {
            bridge::sys_audio_toggle_sink_mute();
            draw_settings(st);
        } else if util::in_rect(x, y, ox, 80, cw, 20) {
            let pct = ((x - ox) * 100) / cw;
            bridge::sys_audio_set_sink_vol(pct);
            draw_settings(st);
        } else if y >= 132 && y < 252 {
            let i = (y - 132) / 30;
            if i >= 0 && i < bridge::sys_audio_sink_count() {
                bridge::sys_audio_set_default_sink(bridge::sys_audio_sink_id(i));
                draw_settings(st);
            }
        } else if util::in_rect(x, y, ox + cw - 80, 262, 80, 24) {
            bridge::sys_audio_toggle_source_mute();
            draw_settings(st);
        } else if util::in_rect(x, y, ox, 292, cw, 20) {
            let pct = ((x - ox) * 100) / cw;
            bridge::sys_audio_set_source_vol(pct);
            draw_settings(st);
        } else if y >= 344 && y < 434 {
            let i = (y - 344) / 30;
            if i >= 0 && i < bridge::sys_audio_source_count() {
                bridge::sys_audio_set_default_source(bridge::sys_audio_source_id(i));
                draw_settings(st);
            }
        }
    } else if st.tab == 2 {
        var bx = ox;
        if bridge::sys_net_has_wifi() {
            if util::in_rect(x, y, bx, 82, 100, 26) {
                bridge::sys_net_set_wifi(!bridge::sys_net_wifi_enabled());
                draw_settings(st); return;
            }
            bx += 108;
            if util::in_rect(x, y, bx, 82, 86, 26) {
                bridge::sys_net_scan_wifi();
                bridge::sys_net_refresh();
                draw_settings(st); return;
            }
            bx += 94;
        }
        if bridge::sys_net_type() > 0 && util::in_rect(x, y, bx, 82, 104, 26) {
            bridge::sys_net_disconnect();
            draw_settings(st); return;
        }
        if y >= 122 && y < 242 {
            let i = (y - 122) / 30;
            if i >= 0 && i < bridge::sys_net_ap_count() {
                bridge::sys_net_connect_wifi(bridge::cstr(bridge::sys_net_ap_ssid(i)));
                st.status.clear(); format(st.status, "Connecting to Wi-Fi...");
                draw_settings(st); return;
            }
        }
        if bridge::sys_bt_present() {
            if util::in_rect(x, y, ox, 300, 110, 26) {
                bridge::sys_bt_set_powered(!bridge::sys_bt_powered());
                draw_settings(st); return;
            }
            if util::in_rect(x, y, ox + 118, 300, 100, 26) {
                bridge::sys_bt_scan(true);
                bridge::sys_bt_refresh();
                draw_settings(st); return;
            }
            if y >= 340 {
                let i = (y - 340) / 30;
                if i >= 0 && i < bridge::sys_bt_dev_count() {
                    bridge::sys_bt_toggle_dev(i);
                    bridge::sys_bt_refresh();
                    draw_settings(st); return;
                }
            }
        }
    } else if st.tab == 3 {
        if util::in_rect(x, y, ox, 72, cw, 20) {
            let t = ((x - ox) as! f64) / cw;
            st.mouse_speed = t * 2.0 - 1.0;
            if st.mouse_speed < -1.0 { st.mouse_speed = -1.0; }
            if st.mouse_speed > 1.0 { st.mouse_speed = 1.0; }
            bridge::sys_cfg_write_mouse(st.mouse_speed, st.mouse_accel);
            st.status.clear(); format(st.status, "Saved mouse speed & reconfigured labwc");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 110, 100, 100, 26) {
            st.mouse_accel = 0;
            bridge::sys_cfg_write_mouse(st.mouse_speed, st.mouse_accel);
            st.status.clear(); format(st.status, "Set Adaptive acceleration & reconfigured labwc");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 218, 100, 100, 26) {
            st.mouse_accel = 1;
            bridge::sys_cfg_write_mouse(st.mouse_speed, st.mouse_accel);
            st.status.clear(); format(st.status, "Set Flat acceleration & reconfigured labwc");
            draw_settings(st);
        } else {
            for ki: i32 in 0..4 {
                let kx = ox + (ki % 2) * (cw / 2 + 4);
                let ky = 168 + (ki / 2) * 32;
                if util::in_rect(x, y, kx, ky, cw / 2 - 4, 26) {
                    st.xkb_idx = ki;
                    bridge::sys_cfg_write_xkb(xkb_preset_layout(ki), "grp:alt_shift_toggle");
                    st.status.clear(); format(st.status, "Saved keyboard layout to labwc/environment");
                    draw_settings(st);
                    return;
                }
            }
        }
    } else if st.tab == 4 {
        // Appearance controls
        if util::in_rect(x, y, ox + 124, 50, 110, 26) {
            st.show_icons = true;
            bridge::sys_cfg_write_icons(true);
            st.status.clear(); format(st.status, "Enabled app icons (applied live)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 242, 50, 110, 26) {
            st.show_icons = false;
            bridge::sys_cfg_write_icons(false);
            st.status.clear(); format(st.status, "Disabled app icons (applied live)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 124, 86, 110, 26) {
            st.bar_pos = 0;
            bridge::sys_cfg_write_pos(0);
            st.status.clear(); format(st.status, "Saved Bottom position (restart bar to move)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 242, 86, 110, 26) {
            st.bar_pos = 1;
            bridge::sys_cfg_write_pos(1);
            st.status.clear(); format(st.status, "Saved Top position (restart bar to move)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 124, 122, 74, 26) {
            st.bar_h = 30; bridge::sys_cfg_write_height(30);
            st.status.clear(); format(st.status, "Saved bar height 30 px (restart bar to resize)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 204, 122, 74, 26) {
            st.bar_h = 34; bridge::sys_cfg_write_height(34);
            st.status.clear(); format(st.status, "Saved bar height 34 px (restart bar to resize)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 284, 122, 74, 26) {
            st.bar_h = 38; bridge::sys_cfg_write_height(38);
            st.status.clear(); format(st.status, "Saved bar height 38 px (restart bar to resize)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 124, 158, 74, 26) {
            st.font_size = 9; bridge::sys_cfg_write_font_size(9);
            st.status.clear(); format(st.status, "Set font size 9 pt (applied live)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 204, 158, 74, 26) {
            st.font_size = 10; bridge::sys_cfg_write_font_size(10);
            st.status.clear(); format(st.status, "Set font size 10 pt (applied live)");
            draw_settings(st);
        } else if util::in_rect(x, y, ox + 284, 158, 74, 26) {
            st.font_size = 11; bridge::sys_cfg_write_font_size(11);
            st.status.clear(); format(st.status, "Set font size 11 pt (applied live)");
            draw_settings(st);
        } else if y >= 238 {
            let i = (y - 238) / 30;
            if i >= 0 && i < bridge::sys_wall_count() {
                bridge::sys_wall_apply(i);
                st.status.clear(); format(st.status, "Applied wallpaper & saved to labwc/autostart");
                draw_settings(st);
            }
        }
    } else if st.tab == 5 {
        let col_w = (cw - 8) / 2;
        // Pre-defined theme cards
        for ti: i32 in 0..theme::PRESET_COUNT {
            let tx = ox + (ti % 2) * (col_w + 8);
            let ty = 72 + (ti / 2) * 34;
            if util::in_rect(x, y, tx, ty, col_w, 28) {
                st.theme_id = ti;
                st.th = theme::get_theme(ti);
                bridge::sys_cfg_write_theme(ti);
                st.status.clear(); format(st.status, "Applied theme: ", theme::theme_name(ti));
                draw_settings(st);
                return;
            }
        }
        // "+ New Theme" / "Cancel" button
        if util::in_rect(x, y, ox + cw - 112, 222, 112, 24) {
            if st.editing_theme {
                st.editing_theme = false;
            } else {
                var def_name: u8[>..] = [];
                format(def_name, "my-theme-", bridge::sys_theme_custom_count() + 1);
                start_theme_editor(st, st.th, def_name);
            }
            draw_settings(st);
            return;
        }
        if st.editing_theme {
            if util::in_rect(x, y, ox + 98, 258, cw - 98, 26) { st.edit_field = 0; draw_settings(st); return; }
            if util::in_rect(x, y, ox,             296, col_w, 26) { st.edit_field = 1; draw_settings(st); return; }
            if util::in_rect(x, y, ox + col_w + 8, 296, col_w, 26) { st.edit_field = 2; draw_settings(st); return; }
            if util::in_rect(x, y, ox,             330, col_w, 26) { st.edit_field = 3; draw_settings(st); return; }
            if util::in_rect(x, y, ox + col_w + 8, 330, col_w, 26) { st.edit_field = 4; draw_settings(st); return; }
            if util::in_rect(x, y, ox,             364, col_w, 26) { st.edit_field = 5; draw_settings(st); return; }
            if util::in_rect(x, y, ox + col_w + 8, 364, col_w, 26) { st.edit_field = 6; draw_settings(st); return; }
            if util::in_rect(x, y, ox, 408, 160, 30) {
                let bg = parse_hex_u32(st.edit_hex0, st.edit_base.bg);
                let surf = parse_hex_u32(st.edit_hex1, st.edit_base.surface);
                let brd = parse_hex_u32(st.edit_hex2, st.edit_base.border);
                let fg = parse_hex_u32(st.edit_hex3, st.edit_base.fg);
                let acc = parse_hex_u32(st.edit_hex4, st.edit_base.accent);
                let lch = parse_hex_u32(st.edit_hex5, st.edit_base.launcher);
                bridge::sys_theme_save_custom(st.edit_name,
                    bg, st.edit_base.bg_alt, surf, brd, brd,
                    fg, fg, st.edit_base.fg_muted, acc, bg,
                    lch, st.edit_base.ok, st.edit_base.warn, st.edit_base.err, st.edit_base.info);
                st.theme_id = -1;
                st.th = theme::load_active_theme();
                st.editing_theme = false;
                st.status.clear(); format(st.status, "Saved & applied custom theme: ", st.edit_name);
                draw_settings(st);
                return;
            }
        } else {
            let cn = bridge::sys_theme_custom_count();
            for i: i32 in 0..cn {
                if i >= 7 { break; }
                let cy = 258 + i * 34;
                if util::in_rect(x, y, ox, cy, cw - 116, 28) {
                    let nm = bridge::cstr(bridge::sys_theme_custom_name(i));
                    bridge::sys_theme_select_custom(nm);
                    st.theme_id = -1;
                    st.th = theme::get_custom_theme(i);
                    st.status.clear(); format(st.status, "Applied custom theme: ", nm);
                    draw_settings(st);
                    return;
                } else if util::in_rect(x, y, ox + cw - 110, cy, 52, 28) {
                    let nm = bridge::cstr(bridge::sys_theme_custom_name(i));
                    start_theme_editor(st, theme::get_custom_theme(i), nm);
                    draw_settings(st);
                    return;
                } else if util::in_rect(x, y, ox + cw - 52, cy, 52, 28) {
                    let nm = bridge::cstr(bridge::sys_theme_custom_name(i));
                    bridge::sys_theme_delete_custom(nm);
                    st.theme_id = bridge::sys_cfg_read_theme();
                    st.th = theme::load_active_theme();
                    st.status.clear(); format(st.status, "Deleted custom theme");
                    draw_settings(st);
                    return;
                }
            }
        }
    } else if st.tab == 6 {
        if y >= 90 && y < 90 + 5 * 40 && x < ox + 220 {
            let idx = (y - 90) / 40;
            if idx >= 0 && idx < 5 {
                bridge::sys_power_action(idx);
            }
        }
    }
}

fn run() {
    if !bridge::wl_init(false, false, true) {
        print("bar settings: cannot connect to Wayland");
        exit(1);
    }
    let dbus_fd = bridge::sys_dbus_init();
    if dbus_fd >= 0 { bridge::wl_set_extra_fd(dbus_fd); }

    if !bridge::wl_create_window("Settings", "bar-settings", 740, 560) {
        print("bar settings: failed to create window");
        bridge::sys_dbus_shutdown();
        bridge::wl_shutdown();
        exit(1);
    }

    var st = default<SetState>();
    st.theme_id = bridge::sys_cfg_read_theme();
    st.th = theme::load_active_theme();
    st.show_icons = bridge::sys_cfg_read_icons();
    st.bar_pos = bridge::sys_cfg_read_pos();
    st.bar_h = bridge::sys_cfg_read_height();
    st.font_size = bridge::sys_cfg_read_font_size();
    st.hover_x = -1;
    st.hover_y = -1;
    st.hover_zone = -1;
    st.mouse_speed = bridge::sys_cfg_read_mouse_speed();
    st.mouse_accel = bridge::sys_cfg_read_mouse_accel();
    let cur_lay = bridge::cstr(bridge::sys_cfg_read_xkb_layout());
    if cur_lay == "us,tr" { st.xkb_idx = 1; }
    else if cur_lay == "tr" { st.xkb_idx = 2; }
    else if cur_lay == "us,de" { st.xkb_idx = 3; }
    else { st.xkb_idx = 0; }

    // Pre-select current display mode
    let mn = bridge::wl_output_mode_count(0);
    for mi in 0..mn {
        if (bridge::wl_output_mode_flags(0, mi) & 1) != 0 {
            st.sel_mode = mi;
            break;
        }
    }

    var ev = default<bridge::WlEvent>();
    var running = true;
    while running {
        let got = bridge::wl_poll_event(ev, 5000);
        if got <= 0 { continue; }
        if ev.kind == bridge::EV_CLOSE {
            running = false;
        } else if ev.kind == bridge::EV_REDRAW || ev.kind == bridge::EV_OUTPUT {
            draw_settings(st);
        } else if ev.kind == bridge::EV_DBUS {
            if bridge::sys_dbus_dispatch() != 0 && st.tab == 2 {
                bridge::sys_net_refresh();
                bridge::sys_bt_refresh();
                draw_settings(st);
            }
        } else if ev.kind == bridge::EV_POINTER_MOVE {
            st.hover_x = ev.x;
            st.hover_y = ev.y;
            let nz = (if ev.x < 156 { 1000 } else { 2000 }) + (ev.y / 26);
            if nz != st.hover_zone {
                st.hover_zone = nz;
                draw_settings(st);
            }
        } else if ev.kind == bridge::EV_POINTER_LEAVE {
            st.hover_x = -1;
            st.hover_y = -1;
            if st.hover_zone != -1 {
                st.hover_zone = -1;
                draw_settings(st);
            }
        } else if ev.kind == bridge::EV_POINTER_DOWN {
            handle_click(st, ev.x, ev.y);
        } else if ev.kind == bridge::EV_SCROLL {
            if st.tab == 0 {
                st.mode_scroll += ev.delta;
                if st.mode_scroll < 0 { st.mode_scroll = 0; }
                draw_settings(st);
            }
        } else if ev.kind == bridge::EV_KEY {
            if ev.key == bridge::KEY_ESCAPE {
                if st.editing_theme {
                    st.editing_theme = false;
                    draw_settings(st);
                } else {
                    running = false;
                }
            } else if st.tab == 5 && st.editing_theme {
                if ev.key == bridge::KEY_BACKSPACE {
                    if st.edit_field == 0 { util::pop_utf8(st.edit_name); }
                    else if st.edit_field == 1 { util::pop_utf8(st.edit_hex0); }
                    else if st.edit_field == 2 { util::pop_utf8(st.edit_hex1); }
                    else if st.edit_field == 3 { util::pop_utf8(st.edit_hex2); }
                    else if st.edit_field == 4 { util::pop_utf8(st.edit_hex3); }
                    else if st.edit_field == 5 { util::pop_utf8(st.edit_hex4); }
                    else if st.edit_field == 6 { util::pop_utf8(st.edit_hex5); }
                    draw_settings(st);
                } else if ev.unicode >= 32 && ev.unicode < 127 {
                    let ch = ev.unicode;
                    let is_hex = (ch >= 48 && ch <= 57) || (ch >= 65 && ch <= 70) || (ch >= 97 && ch <= 102);
                    if st.edit_field == 0 && st.edit_name.len < 40 {
                        util::append_utf8(st.edit_name, ch);
                        draw_settings(st);
                    } else if is_hex {
                        if st.edit_field == 1 && st.edit_hex0.len < 6 { util::append_utf8(st.edit_hex0, ch); }
                        else if st.edit_field == 2 && st.edit_hex1.len < 6 { util::append_utf8(st.edit_hex1, ch); }
                        else if st.edit_field == 3 && st.edit_hex2.len < 6 { util::append_utf8(st.edit_hex2, ch); }
                        else if st.edit_field == 4 && st.edit_hex3.len < 6 { util::append_utf8(st.edit_hex3, ch); }
                        else if st.edit_field == 5 && st.edit_hex4.len < 6 { util::append_utf8(st.edit_hex4, ch); }
                        else if st.edit_field == 6 && st.edit_hex5.len < 6 { util::append_utf8(st.edit_hex5, ch); }
                        draw_settings(st);
                    }
                }
            }
        }
    }

    bridge::sys_dbus_shutdown();
    bridge::wl_shutdown();
}
