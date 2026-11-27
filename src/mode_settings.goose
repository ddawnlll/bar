namespace mode_settings;

import src.bridge;
import src.theme;
import src.util;

struct SetState {
    th: theme::Theme,
    theme_id: i32,
    tab: i32, // 0=Display, 1=Audio, 2=Network, 3=Input, 4=Appearance, 5=Power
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
    // Status banner
    status: u8[..128],
    bat: bridge::SysBat,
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
    bridge::wl_draw_text("Appearance, Color Theme & Wallpaper", ox, 18, cw, 0, 12, true, 0);

    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Color Theme (persisted & applied live to bar):", ox, 52, cw, 0, 10, false, 0);
    for ti: i32 in 0..4 {
        let tx = ox + (ti % 2) * (cw / 2 + 4);
        let ty = 78 + (ti / 2) * 34;
        draw_btn(th, tx, ty, cw / 2 - 4, 28, theme::theme_name(ti), ti == st.theme_id, st.hover_x, st.hover_y);
    }

    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(ox, 160, cw, 1);
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("Wallpaper (applied via swaybg & saved to autostart):", ox, 174, cw, 0, 10, false, 0);

    let cur_wp = bridge::cstr(bridge::sys_wall_current());
    let wn = bridge::sys_wall_count();
    var y: i32 = 204;
    for i in 0..wn {
        if i >= 8 { break; }
        let nm = bridge::cstr(bridge::sys_wall_name(i));
        let wp = bridge::cstr(bridge::sys_wall_path(i));
        draw_btn(th, ox, y, cw, 26, nm, wp == cur_wp, st.hover_x, st.hover_y);
        y += 30;
    }
    if wn == 0 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No wallpapers found in ~/.local/share/wallpapers", ox, 208, cw, 0, 10, false, 0);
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

    let tabs = ["Display", "Audio", "Network & BT", "Input", "Appearance", "Power"];
    var ty: i32 = 52;
    for i in 0..6 {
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
    else if st.tab == 5 { draw_tab_power(st, ox, cw); }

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
    if x < sb_w && y >= 52 && y < 52 + 6 * 36 {
        let nt = (y - 52) / 36;
        if nt >= 0 && nt < 6 {
            st.tab = nt;
            st.status.clear();
            if nt == 1 { bridge::sys_audio_refresh(); }
            else if nt == 2 { bridge::sys_net_refresh(); bridge::sys_bt_refresh(); }
            else if nt == 3 { bridge::sys_cfg_scan_shortcuts(); }
            else if nt == 4 { bridge::sys_wall_scan(); }
            else if nt == 5 { bridge::sys_battery_info(st.bat); }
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
        for ti: i32 in 0..4 {
            let tx = ox + (ti % 2) * (cw / 2 + 4);
            let ty = 78 + (ti / 2) * 34;
            if util::in_rect(x, y, tx, ty, cw / 2 - 4, 28) {
                st.theme_id = ti;
                st.th = theme::get_theme(ti);
                bridge::sys_cfg_write_theme(ti);
                st.status.clear(); format(st.status, "Applied & saved theme: ", theme::theme_name(ti));
                draw_settings(st);
                return;
            }
        }
        if y >= 204 {
            let i = (y - 204) / 30;
            if i >= 0 && i < bridge::sys_wall_count() {
                bridge::sys_wall_apply(i);
                st.status.clear(); format(st.status, "Applied wallpaper & saved to labwc/autostart");
                draw_settings(st);
            }
        }
    } else if st.tab == 5 {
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

    if !bridge::wl_create_window("Settings", "bar-settings", 720, 520) {
        print("bar settings: failed to create window");
        bridge::sys_dbus_shutdown();
        bridge::wl_shutdown();
        exit(1);
    }

    var st = default<SetState>();
    st.theme_id = bridge::sys_cfg_read_theme();
    st.th = theme::get_theme(st.theme_id);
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
            if bridge::sys_dbus_dispatch() && st.tab == 2 {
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
        } else if ev.kind == bridge::EV_KEY && ev.key == bridge::KEY_ESCAPE {
            running = false;
        }
    }

    bridge::sys_dbus_shutdown();
    bridge::wl_shutdown();
}
