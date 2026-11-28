namespace mode_bar;

import os;
import src.bridge;
import src.theme;
import src.util;

// Popup kinds
let POP_NONE: i32 = 0;
let POP_LAUNCHER: i32 = 1;
let POP_VOLUME: i32 = 2;
let POP_NET: i32 = 3;
let POP_CAL: i32 = 4;
let POP_POWER: i32 = 5;
let POP_TRAY: i32 = 6;

struct HitBox {
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    kind: i32, // 1=apps, 2=ws, 3=task, 4=mem, 5=vol, 6=net, 7=bat, 8=clock, 9=set, 10=pwr
    index: i32,
}

struct BarState {
    th: theme::Theme,
    theme_id: i32,
    bar_h: i32,
    show_icons: bool,
    font_size: i32,
    hover_x: i32,
    hover_y: i32,
    hover_hit: i32,
    pop_hover_x: i32,
    pop_hover_y: i32,
    popup: i32,
    dragging_sink: bool,
    dragging_src: bool,
    // Cached status
    time: bridge::SysTime,
    mem: bridge::SysMem,
    bat: bridge::SysBat,
    last_min: i32,
    last_mem_pct: i32,
    // Launcher state
    search: u8[..128],
    launch_sel: i32,
    launch_scroll: i32,
    // Calendar state
    cal_year: i32,
    cal_month: i32,
    // Tray menu state
    tray_menu_idx: i32,
    // Hit boxes for bar
    hits: HitBox[..64],
    tl_x: i32,
    tl_rx: i32,
}

fn close_popup(st: BarState&) {
    if st.popup == POP_LAUNCHER {
        bridge::sys_app_clear();
        st.search.clear();
    }
    st.popup = POP_NONE;
    st.dragging_sink = false;
    st.dragging_src = false;
    bridge::wl_close_popup();
    trim_memory();
    bridge::wl_request_redraw(bridge::SURF_BAR);
}

fn open_popup(st: BarState&, kind: i32, anchor_x: i32, anchor_right: bool) {
    if st.popup == kind {
        close_popup(st);
        return;
    }
    if st.popup != POP_NONE {
        close_popup(st);
    }
    st.popup = kind;
    st.pop_hover_x = -1;
    st.pop_hover_y = -1;
    let margin_b = st.bar_h + 6;
    if kind == POP_LAUNCHER {
        bridge::sys_app_scan();
        st.search.clear();
        st.launch_sel = 0;
        st.launch_scroll = 0;
        bridge::wl_open_popup(6, margin_b, 360, 390, false, true);
    } else if kind == POP_VOLUME {
        bridge::sys_audio_refresh();
        bridge::wl_open_popup(anchor_x, margin_b, 320, 310, anchor_right, true);
    } else if kind == POP_NET {
        bridge::sys_net_refresh();
        bridge::sys_bt_refresh();
        bridge::wl_open_popup(anchor_x, margin_b, 320, 360, anchor_right, true);
    } else if kind == POP_CAL {
        bridge::sys_get_time(st.time);
        st.cal_year = st.time.year;
        st.cal_month = st.time.month;
        bridge::wl_open_popup(anchor_x, margin_b, 276, 268, anchor_right, true);
    } else if kind == POP_POWER {
        bridge::wl_open_popup(6, margin_b, 176, 188, true, true);
    } else if kind == POP_TRAY {
        let n = bridge::sys_tray_menu_count();
        var ph: i32 = 16;
        for i: i32 in 0..n {
            if bridge::sys_tray_menu_is_sep(i) { ph += 10; }
            else { ph += 30; }
        }
        if ph < 46 { ph = 46; }
        bridge::wl_open_popup(anchor_x, margin_b, 220, ph, anchor_right, true);
    }
    bridge::wl_request_redraw(bridge::SURF_BAR);
}

fn draw_taskbar_items(st: BarState&, x: i32, rx: i32, pad_y: i32, btn_h: i32, text_y: i32, push_hits: bool) {
    let th = st.th;
    let tl_n = bridge::wl_toplevel_count();
    let task_avail = rx - x;
    if tl_n > 0 && task_avail > 40 {
        var item_w = (task_avail - (tl_n - 1) * 4) / tl_n;
        if item_w > 220 { item_w = 220; }
        if item_w < 64 { item_w = 64; }
        var tx = x;
        for i in 0..tl_n {
            if tx + 48 > rx { break; }
            let draw_w = if tx + item_w > rx { rx - tx } else { item_w };
            let title = bridge::cstr(bridge::wl_toplevel_title(i));
            let app_id = bridge::cstr(bridge::wl_toplevel_app_id(i));
            let tst = bridge::wl_toplevel_state(i);
            let active = (tst & 1) != 0;
            let minimized = (tst & 2) != 0;
            let hov = util::in_rect(st.hover_x, st.hover_y, tx, pad_y, draw_w, btn_h);

            if active {
                bridge::wl_set_color(th.hover);
                bridge::wl_fill_rounded(tx, pad_y, draw_w, btn_h, 2);
                bridge::wl_set_color(th.accent);
                bridge::wl_fill_rect(tx + 4, pad_y + btn_h - 2, draw_w - 8, 2);
            } else if hov {
                bridge::wl_set_color(th.surface);
                bridge::wl_fill_rounded(tx, pad_y, draw_w, btn_h, 2);
            }

            if minimized {
                bridge::wl_set_color(th.fg_muted);
            } else if active {
                bridge::wl_set_color(th.fg_bright);
            } else {
                bridge::wl_set_color(th.fg);
            }

            var lbl: u8[>..] = [];
            if title.len > 0 {
                if minimized { format(lbl, "[", title, "]"); } else { format(lbl, title); }
            } else if app_id.len > 0 {
                format(lbl, app_id);
            } else {
                format(lbl, "Window");
            }
            var text_x = tx + 8;
            var text_w = draw_w - 16;
            if st.show_icons && app_id.len > 0 && draw_w >= 44 {
                let ic = bridge::sys_icon_for_app_id(app_id);
                if ic >= 0 {
                    bridge::wl_draw_icon(ic, tx + 6, pad_y + (btn_h - 16) / 2);
                    text_x = tx + 26;
                    text_w = draw_w - 32;
                }
            }
            bridge::wl_draw_text(lbl, text_x, text_y, text_w, 0, st.font_size, active, 0);
            if push_hits {
                st.hits.push(HitBox { x: tx, y: pad_y, w: draw_w, h: btn_h, kind: 3, index: i });
            }
            tx += draw_w + 4;
        }
    }
}

fn draw_bar_taskbar(st: BarState&) {
    if st.tl_rx <= st.tl_x { draw_bar(st); return; }
    let h = bridge::wl_get_height(bridge::SURF_BAR);
    if !bridge::wl_begin_draw_clip(bridge::SURF_BAR, st.tl_x, 0, st.tl_rx - st.tl_x, h) { return; }
    let th = st.th;
    bridge::wl_set_color(th.bg);
    bridge::wl_fill_rect(st.tl_x, 1, st.tl_rx - st.tl_x, h - 1);
    let pad_y: i32 = 4;
    let btn_h: i32 = h - 8;
    let text_y: i32 = (h - 14) / 2;
    draw_taskbar_items(st, st.tl_x, st.tl_rx, pad_y, btn_h, text_y, false);
    bridge::wl_end_draw(bridge::SURF_BAR);
}

fn draw_bar(st: BarState&) {
    if !bridge::wl_begin_draw(bridge::SURF_BAR) { return; }
    let w = bridge::wl_get_width(bridge::SURF_BAR);
    let h = bridge::wl_get_height(bridge::SURF_BAR);
    let th = st.th;
    st.hits.clear();

    // Background + subtle 1px top border
    bridge::wl_set_color(th.bg);
    bridge::wl_fill_rect(0, 0, w, h);
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(0, 0, w, 1);

    let pad_y: i32 = 4;
    let btn_h: i32 = h - 8;
    let text_y: i32 = (h - 14) / 2;
    var x: i32 = 6;

    // 1. Launcher button ("Apps")
    let apps_lbl = "Apps";
    let apps_w = bridge::wl_measure_text(apps_lbl, 1, 10, true) + 16;
    let apps_hov = util::in_rect(st.hover_x, st.hover_y, x, pad_y, apps_w, btn_h);
    if st.popup == POP_LAUNCHER || apps_hov {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(x, pad_y, apps_w, btn_h, 2);
    }
    bridge::wl_set_color(th.launcher);
    bridge::wl_draw_text(apps_lbl, x + 8, text_y, 0, 1, 10, true, 0);
    st.hits.push(HitBox { x: x, y: pad_y, w: apps_w, h: btn_h, kind: 1, index: 0 });
    x += apps_w + 6;

    // Divider
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(x, 8, 1, h - 16);
    x += 7;

    // 2. Workspaces (ext-workspace-v1)
    let ws_n = bridge::wl_workspace_count();
    for i in 0..ws_n {
        let wname = bridge::cstr(bridge::wl_workspace_name(i));
        let wst = bridge::wl_workspace_state(i);
        let active = (wst & 1) != 0;
        let urgent = (wst & 2) != 0;
        let ww = bridge::wl_measure_text(wname, 1, 10, active) + 14;
        let hov = util::in_rect(st.hover_x, st.hover_y, x, pad_y, ww, btn_h);
        if active {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(x, pad_y, ww, btn_h, 2);
            bridge::wl_set_color(th.accent_fg);
        } else if urgent {
            bridge::wl_set_color(th.err);
            bridge::wl_fill_rounded(x, pad_y, ww, btn_h, 2);
            bridge::wl_set_color(th.fg_bright);
        } else {
            if hov {
                bridge::wl_set_color(th.hover);
                bridge::wl_fill_rounded(x, pad_y, ww, btn_h, 2);
            }
            bridge::wl_set_color(th.fg);
        }
        bridge::wl_draw_text(wname, x + 7, text_y, 0, 1, 10, active, 0);
        st.hits.push(HitBox { x: x, y: pad_y, w: ww, h: btn_h, kind: 2, index: i });
        x += ww + 3;
    }

    if ws_n > 0 {
        x += 3;
        bridge::wl_set_color(th.border);
        bridge::wl_fill_rect(x, 8, 1, h - 16);
        x += 7;
    }

    // 3. Measure right-side status items first so taskbar knows its exact budget
    var rx: i32 = w - 6;

    // Power button
    let pwr_lbl = "Pwr";
    let pwr_w = bridge::wl_measure_text(pwr_lbl, 1, 10, false) + 14;
    rx -= pwr_w;
    let pwr_x = rx;
    rx -= 4;

    // Settings button
    let set_lbl = "Set";
    let set_w = bridge::wl_measure_text(set_lbl, 1, 10, false) + 14;
    rx -= set_w;
    let set_x = rx;
    rx -= 6;

    // Clock
    var clk_buf: u8[>..] = [];
    format(clk_buf, util::pad2(st.time.hour), ":", util::pad2(st.time.min));
    let clk_w = bridge::wl_measure_text(clk_buf, 1, 10, true) + 16;
    rx -= clk_w;
    let clk_x = rx;
    rx -= 4;

    // Battery (only if present)
    var bat_buf: u8[>..] = [];
    var bat_w: i32 = 0;
    var bat_x: i32 = 0;
    if st.bat.present {
        if st.bat.charging {
            format(bat_buf, "Bat+", st.bat.pct, "%");
        } else {
            format(bat_buf, "Bat ", st.bat.pct, "%");
        }
        bat_w = bridge::wl_measure_text(bat_buf, 1, 10, false) + 14;
        rx -= bat_w;
        bat_x = rx;
        rx -= 4;
    }

    // Network + BT
    var net_buf: u8[>..] = [];
    let ntype = bridge::sys_net_type();
    let nlbl = bridge::cstr(bridge::sys_net_label());
    if ntype == 2 {
        format(net_buf, "Wi-Fi ", nlbl);
    } else if ntype == 1 {
        format(net_buf, "Net ", nlbl);
    } else {
        format(net_buf, "Offline");
    }
    if bridge::sys_bt_present() && bridge::sys_bt_powered() {
        format(net_buf, " BT");
    }
    let net_w = bridge::wl_measure_text(net_buf, 1, 10, false) + 14;
    rx -= net_w;
    let net_x = rx;
    rx -= 4;

    // Volume
    var vol_buf: u8[>..] = [];
    if bridge::sys_audio_sink_muted() {
        format(vol_buf, "Vol mute");
    } else {
        format(vol_buf, "Vol ", bridge::sys_audio_sink_vol(), "%");
    }
    let vol_w = bridge::wl_measure_text(vol_buf, 1, 10, false) + 14;
    rx -= vol_w;
    let vol_x = rx;
    rx -= 4;

    // Memory
    var mem_buf: u8[>..] = [];
    format(mem_buf, "Mem ", st.mem.used_pct, "%");
    let mem_w = bridge::wl_measure_text(mem_buf, 1, 10, false) + 14;
    rx -= mem_w;
    let mem_x = rx;
    rx -= 6;

    // System Tray (background/hidden apps like Discord via StatusNotifierItem)
    let tray_n = bridge::sys_tray_count();
    var tray_xs: i32[32] = [0; 32];
    var tray_ws: i32[32] = [0; 32];
    var tray_div_x: i32 = -1;
    if tray_n > 0 {
        tray_div_x = rx;
        rx -= 6;
        var ti = tray_n - 1;
        while ti >= 0 {
            if ti < 32 {
                let tlbl = bridge::cstr(bridge::sys_tray_label(ti));
                let tic = if st.show_icons { bridge::sys_tray_icon(ti) } else { -1 };
                let pad_ic: i32 = if tic >= 0 { 28 } else { 22 };
                var tw = bridge::wl_measure_text(tlbl, 0, st.font_size, false) + pad_ic;
                if tw > 120 { tw = 120; }
                rx -= tw;
                tray_xs[ti] = rx;
                tray_ws[ti] = tw;
                rx -= 4;
            }
            ti -= 1;
        }
    }
    rx -= 6;

    // 4. Taskbar (running applications, text-first)
    st.tl_x = x;
    st.tl_rx = rx;
    draw_taskbar_items(st, x, rx, pad_y, btn_h, text_y, true);

    // 5. Draw right-side controls
    // System Tray items
    if tray_n > 0 {
        for ti: i32 in 0..tray_n {
            if ti >= 32 { break; }
            let tx = tray_xs[ti];
            let tw = tray_ws[ti];
            let thov = util::in_rect(st.hover_x, st.hover_y, tx, pad_y, tw, btn_h);
            bridge::wl_set_color(if thov { th.hover } else { th.surface });
            bridge::wl_fill_rounded(tx, pad_y, tw, btn_h, 2);
            let tic = if st.show_icons { bridge::sys_tray_icon(ti) } else { -1 };
            var t_tx = tx + 17;
            var t_tw = tw - 22;
            if tic >= 0 {
                bridge::wl_draw_icon(tic, tx + 5, pad_y + (btn_h - 16) / 2);
                t_tx = tx + 24;
                t_tw = tw - 28;
            } else {
                // Small sage dot indicating background tray app
                bridge::wl_set_color(th.ok);
                bridge::wl_fill_rounded(tx + 7, pad_y + (btn_h - 6) / 2, 6, 6, 3);
            }
            let tlbl = bridge::cstr(bridge::sys_tray_label(ti));
            bridge::wl_set_color(if thov { th.fg_bright } else { th.fg });
            bridge::wl_draw_text(tlbl, t_tx, text_y, t_tw, 0, st.font_size, false, 0);
            st.hits.push(HitBox { x: tx, y: pad_y, w: tw, h: btn_h, kind: 11, index: ti });
        }
        if tray_div_x > 0 {
            bridge::wl_set_color(th.border);
            bridge::wl_fill_rect(tray_div_x, 8, 1, h - 16);
        }
    }

    // Mem
    if util::in_rect(st.hover_x, st.hover_y, mem_x, pad_y, mem_w, btn_h) {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(mem_x, pad_y, mem_w, btn_h, 2);
    }
    bridge::wl_set_color(if st.mem.used_pct >= 85 { th.err } else { th.fg });
    bridge::wl_draw_text(mem_buf, mem_x + 7, text_y, 0, 1, 10, false, 0);
    st.hits.push(HitBox { x: mem_x, y: pad_y, w: mem_w, h: btn_h, kind: 4, index: 0 });

    // Vol
    if st.popup == POP_VOLUME || util::in_rect(st.hover_x, st.hover_y, vol_x, pad_y, vol_w, btn_h) {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(vol_x, pad_y, vol_w, btn_h, 2);
    }
    bridge::wl_set_color(if bridge::sys_audio_sink_muted() { th.fg_muted } else { th.fg });
    bridge::wl_draw_text(vol_buf, vol_x + 7, text_y, 0, 1, 10, false, 0);
    st.hits.push(HitBox { x: vol_x, y: pad_y, w: vol_w, h: btn_h, kind: 5, index: 0 });

    // Net
    if st.popup == POP_NET || util::in_rect(st.hover_x, st.hover_y, net_x, pad_y, net_w, btn_h) {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(net_x, pad_y, net_w, btn_h, 2);
    }
    bridge::wl_set_color(if ntype == 0 { th.warn } else { th.fg });
    bridge::wl_draw_text(net_buf, net_x + 7, text_y, 0, 1, 10, false, 0);
    st.hits.push(HitBox { x: net_x, y: pad_y, w: net_w, h: btn_h, kind: 6, index: 0 });

    // Bat
    if st.bat.present {
        if util::in_rect(st.hover_x, st.hover_y, bat_x, pad_y, bat_w, btn_h) {
            bridge::wl_set_color(th.hover);
            bridge::wl_fill_rounded(bat_x, pad_y, bat_w, btn_h, 2);
        }
        let bcol = if st.bat.charging { th.ok } else if st.bat.pct <= 15 { th.err } else { th.fg };
        bridge::wl_set_color(bcol);
        bridge::wl_draw_text(bat_buf, bat_x + 7, text_y, 0, 1, 10, false, 0);
        st.hits.push(HitBox { x: bat_x, y: pad_y, w: bat_w, h: btn_h, kind: 7, index: 0 });
    }

    // Clock
    if st.popup == POP_CAL || util::in_rect(st.hover_x, st.hover_y, clk_x, pad_y, clk_w, btn_h) {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(clk_x, pad_y, clk_w, btn_h, 2);
    }
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text(clk_buf, clk_x + 8, text_y, 0, 1, 10, true, 0);
    st.hits.push(HitBox { x: clk_x, y: pad_y, w: clk_w, h: btn_h, kind: 8, index: 0 });

    // Settings
    if util::in_rect(st.hover_x, st.hover_y, set_x, pad_y, set_w, btn_h) {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(set_x, pad_y, set_w, btn_h, 2);
    }
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(set_lbl, set_x + 7, text_y, 0, 1, 10, false, 0);
    st.hits.push(HitBox { x: set_x, y: pad_y, w: set_w, h: btn_h, kind: 9, index: 0 });

    // Power
    if st.popup == POP_POWER || util::in_rect(st.hover_x, st.hover_y, pwr_x, pad_y, pwr_w, btn_h) {
        bridge::wl_set_color(th.hover);
        bridge::wl_fill_rounded(pwr_x, pad_y, pwr_w, btn_h, 2);
    }
    bridge::wl_set_color(th.err);
    bridge::wl_draw_text(pwr_lbl, pwr_x + 7, text_y, 0, 1, 10, false, 0);
    st.hits.push(HitBox { x: pwr_x, y: pad_y, w: pwr_w, h: btn_h, kind: 10, index: 0 });

    bridge::wl_end_draw(bridge::SURF_BAR);
}

// ---- Popup Drawing ----
fn filtered_apps(st: BarState&) -> i32[>..] {
    var out: i32[>..] = [];
    let n = bridge::sys_app_count();
    for i in 0..n {
        let name = bridge::cstr(bridge::sys_app_name(i));
        let comm = bridge::cstr(bridge::sys_app_comment(i));
        if util::contains_ci(name, st.search) || util::contains_ci(comm, st.search) {
            out.push(i);
        }
    }
    return out;
}

fn draw_popup_launcher(st: BarState&, w: i32, h: i32) {
    let th = st.th;
    // Search input box
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(10, 10, w - 20, 32, 2);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(10, 10, w - 20, 32, 1.0);
    if st.search.len == 0 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("Search applications...", 18, 18, w - 36, 0, 10, false, 0);
    } else {
        var q: u8[>..] = [];
        format(q, st.search, "_");
        bridge::wl_set_color(th.fg_bright);
        bridge::wl_draw_text(q, 18, 18, w - 36, 0, 10, false, 0);
    }

    let matches = filtered_apps(st);
    if st.launch_sel >= (matches.len as! i32) { st.launch_sel = (matches.len as! i32) - 1; }
    if st.launch_sel < 0 { st.launch_sel = 0; }
    let vis: i32 = 10;
    if st.launch_sel < st.launch_scroll { st.launch_scroll = st.launch_sel; }
    if st.launch_sel >= st.launch_scroll + vis { st.launch_scroll = st.launch_sel - vis + 1; }

    var y: i32 = 50;
    for row in 0..vis {
        let idx = st.launch_scroll + row;
        if idx >= (matches.len as! i32) { break; }
        let app_i = matches[idx];
        let hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, 10, y, w - 20, 32);
        if idx == st.launch_sel {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(10, y, w - 20, 30, 2);
            bridge::wl_set_color(th.accent_fg);
        } else {
            if hov {
                bridge::wl_set_color(th.hover);
                bridge::wl_fill_rounded(10, y, w - 20, 30, 2);
            }
            bridge::wl_set_color(th.fg);
        }
        let name = bridge::cstr(bridge::sys_app_name(app_i));
        var ax: i32 = 18;
        var aw: i32 = w - 36;
        if st.show_icons {
            let aic = bridge::sys_app_icon(app_i);
            if aic >= 0 {
                bridge::wl_draw_icon(aic, 16, y + 7);
                ax = 38;
                aw = w - 54;
            }
        }
        bridge::wl_draw_text(name, ax, y + 7, aw, 0, st.font_size, idx == st.launch_sel, 0);
        y += 32;
    }
    if matches.len == 0 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No matching applications", 18, 60, w - 36, 0, 10, false, 0);
    }
    // Footer count
    var ftr: u8[>..] = [];
    format(ftr, matches.len, " apps  |  Enter to launch  |  Esc to close");
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(ftr, 12, h - 22, w - 24, 1, 9, false, 0);
}

fn draw_slider(th: theme::Theme, x: i32, y: i32, w: i32, pct: i32, muted: bool) {
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(x, y + 6, w, 6, 2);
    let fw = (w * pct) / 100;
    bridge::wl_set_color(if muted { th.fg_muted } else { th.accent });
    if fw > 0 { bridge::wl_fill_rounded(x, y + 6, fw, 6, 2); }
    let kx = x + fw - 4;
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_fill_rounded(kx, y + 2, 8, 14, 2);
}

fn draw_popup_volume(st: BarState&, w: i32, h: i32) {
    let th = st.th;
    let svol = bridge::sys_audio_sink_vol();
    let smute = bridge::sys_audio_sink_muted();
    let mvol = bridge::sys_audio_source_vol();
    let mmute = bridge::sys_audio_source_muted();

    // Output header + mute toggle
    var hdr: u8[>..] = [];
    format(hdr, "Output  ", svol, "%");
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text(hdr, 14, 12, 180, 0, 10, true, 0);

    let mb_x = w - 74;
    let mb_hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, mb_x, 10, 60, 22);
    bridge::wl_set_color(if smute { th.err } else if mb_hov { th.hover } else { th.surface });
    bridge::wl_fill_rounded(mb_x, 10, 60, 22, 2);
    bridge::wl_set_color(if smute { th.fg_bright } else { th.fg });
    bridge::wl_draw_text(if smute { "Muted" } else { "Mute" }, mb_x, 14, 60, 1, 9, false, 1);

    draw_slider(th, 14, 38, w - 28, svol, smute);

    // Output devices
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text("Output Devices", 14, 68, w - 28, 1, 9, false, 0);
    let sn = bridge::sys_audio_sink_count();
    var y: i32 = 88;
    for i in 0..sn {
        if i >= 3 { break; }
        let is_def = bridge::sys_audio_sink_is_default(i);
        let hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, 12, y, w - 24, 24);
        if is_def {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(12, y, w - 24, 24, 2);
            bridge::wl_set_color(th.accent_fg);
        } else {
            if hov { bridge::wl_set_color(th.hover); bridge::wl_fill_rounded(12, y, w - 24, 24, 2); }
            bridge::wl_set_color(th.fg);
        }
        let nm = bridge::cstr(bridge::sys_audio_sink_name(i));
        bridge::wl_draw_text(nm, 18, y + 4, w - 36, 0, 9, is_def, 0);
        y += 26;
    }

    // Divider
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(12, 174, w - 24, 1);

    // Microphone header + mute
    var mhdr: u8[>..] = [];
    format(mhdr, "Microphone  ", mvol, "%");
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text(mhdr, 14, 184, 180, 0, 10, true, 0);

    let mm_hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, mb_x, 182, 60, 22);
    bridge::wl_set_color(if mmute { th.err } else if mm_hov { th.hover } else { th.surface });
    bridge::wl_fill_rounded(mb_x, 182, 60, 22, 2);
    bridge::wl_set_color(if mmute { th.fg_bright } else { th.fg });
    bridge::wl_draw_text(if mmute { "Muted" } else { "Mute" }, mb_x, 186, 60, 1, 9, false, 1);

    draw_slider(th, 14, 210, w - 28, mvol, mmute);

    // Input devices
    let srn = bridge::sys_audio_source_count();
    var sy: i32 = 238;
    for i in 0..srn {
        if i >= 2 { break; }
        let is_def = bridge::sys_audio_source_is_default(i);
        let hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, 12, sy, w - 24, 24);
        if is_def {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(12, sy, w - 24, 24, 2);
            bridge::wl_set_color(th.accent_fg);
        } else {
            if hov { bridge::wl_set_color(th.hover); bridge::wl_fill_rounded(12, sy, w - 24, 24, 2); }
            bridge::wl_set_color(th.fg);
        }
        let nm = bridge::cstr(bridge::sys_audio_source_name(i));
        bridge::wl_draw_text(nm, 18, sy + 4, w - 36, 0, 9, is_def, 0);
        sy += 26;
    }
    let _ = h;
}

fn draw_popup_net(st: BarState&, w: i32, h: i32) {
    let th = st.th;
    // Network header
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Network", 14, 12, 120, 0, 10, true, 0);

    let ntype = bridge::sys_net_type();
    let nlbl = bridge::cstr(bridge::sys_net_label());
    let nip = bridge::cstr(bridge::sys_net_ip());
    var status: u8[>..] = [];
    if ntype == 1 { format(status, "Ethernet: ", nlbl); }
    else if ntype == 2 { format(status, "Wi-Fi: ", nlbl); }
    else { format(status, "Disconnected"); }
    if nip.len > 0 { format(status, " (", nip, ")"); }
    bridge::wl_set_color(if ntype > 0 { th.ok } else { th.warn });
    bridge::wl_draw_text(status, 14, 34, w - 28, 1, 9, false, 0);

    // Wi-Fi toggle / scan / disconnect buttons
    var bx: i32 = 14;
    if bridge::sys_net_has_wifi() {
        let wen = bridge::sys_net_wifi_enabled();
        bridge::wl_set_color(if wen { th.accent } else { th.surface });
        bridge::wl_fill_rounded(bx, 58, 84, 24, 2);
        bridge::wl_set_color(if wen { th.accent_fg } else { th.fg });
        bridge::wl_draw_text(if wen { "Wi-Fi On" } else { "Wi-Fi Off" }, bx, 63, 84, 1, 9, false, 1);
        bx += 90;

        bridge::wl_set_color(th.surface);
        bridge::wl_fill_rounded(bx, 58, 60, 24, 2);
        bridge::wl_set_color(th.fg);
        bridge::wl_draw_text("Scan", bx, 63, 60, 1, 9, false, 1);
        bx += 66;
    }
    if ntype > 0 {
        bridge::wl_set_color(th.surface);
        bridge::wl_fill_rounded(bx, 58, 92, 24, 2);
        bridge::wl_set_color(th.err);
        bridge::wl_draw_text("Disconnect", bx, 63, 92, 1, 9, false, 1);
    }

    // Wi-Fi AP list
    var y: i32 = 92;
    let apn = bridge::sys_net_ap_count();
    if bridge::sys_net_has_wifi() && apn > 0 {
        for i in 0..apn {
            if i >= 4 { break; }
            let act = bridge::sys_net_ap_active(i);
            let hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, 12, y, w - 24, 24);
            if act {
                bridge::wl_set_color(th.hover);
                bridge::wl_fill_rounded(12, y, w - 24, 24, 2);
            } else if hov {
                bridge::wl_set_color(th.surface);
                bridge::wl_fill_rounded(12, y, w - 24, 24, 2);
            }
            let ssid = bridge::cstr(bridge::sys_net_ap_ssid(i));
            bridge::wl_set_color(if act { th.ok } else { th.fg });
            bridge::wl_draw_text(ssid, 18, y + 4, w - 84, 0, 9, act, 0);
            var sig: u8[>..] = [];
            format(sig, bridge::sys_net_ap_strength(i), "%");
            bridge::wl_set_color(th.fg_muted);
            bridge::wl_draw_text(sig, w - 58, y + 4, 40, 1, 9, false, 2);
            y += 26;
        }
    } else if !bridge::sys_net_has_wifi() {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No Wi-Fi adapter detected", 14, y + 4, w - 28, 0, 9, false, 0);
    }

    // Bluetooth section
    let bt_y: i32 = 204;
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(12, bt_y, w - 24, 1);
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text("Bluetooth", 14, bt_y + 10, 120, 0, 10, true, 0);

    if !bridge::sys_bt_present() {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("No Bluetooth adapter / service inactive", 14, bt_y + 34, w - 28, 0, 9, false, 0);
    } else {
        let btp = bridge::sys_bt_powered();
        bridge::wl_set_color(if btp { th.accent } else { th.surface });
        bridge::wl_fill_rounded(w - 134, bt_y + 8, 56, 22, 2);
        bridge::wl_set_color(if btp { th.accent_fg } else { th.fg });
        bridge::wl_draw_text(if btp { "On" } else { "Off" }, w - 134, bt_y + 12, 56, 1, 9, false, 1);

        bridge::wl_set_color(th.surface);
        bridge::wl_fill_rounded(w - 72, bt_y + 8, 58, 22, 2);
        bridge::wl_set_color(th.fg);
        bridge::wl_draw_text("Scan", w - 72, bt_y + 12, 58, 1, 9, false, 1);

        let dn = bridge::sys_bt_dev_count();
        var dy = bt_y + 38;
        for i in 0..dn {
            if i >= 4 { break; }
            let conn = bridge::sys_bt_dev_connected(i);
            let hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, 12, dy, w - 24, 24);
            if hov { bridge::wl_set_color(th.hover); bridge::wl_fill_rounded(12, dy, w - 24, 24, 2); }
            let dn_str = bridge::cstr(bridge::sys_bt_dev_name(i));
            bridge::wl_set_color(if conn { th.ok } else { th.fg });
            bridge::wl_draw_text(dn_str, 18, dy + 4, w - 100, 0, 9, conn, 0);
            bridge::wl_set_color(th.fg_muted);
            bridge::wl_draw_text(if conn { "Conn" } else { "Pair" }, w - 70, dy + 4, 52, 1, 9, false, 2);
            dy += 26;
        }
        if dn == 0 {
            bridge::wl_set_color(th.fg_muted);
            bridge::wl_draw_text("No devices found", 14, dy + 4, w - 28, 0, 9, false, 0);
        }
    }
    let _ = h;
}

fn draw_popup_cal(st: BarState&, w: i32, h: i32) {
    let th = st.th;
    // Today full date line
    var today_s: u8[>..] = [];
    format(today_s, util::wday_short(st.time.wday), ", ", st.time.day, " ", util::month_name(st.time.month), " ", st.time.year);
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(today_s, 14, 10, w - 28, 1, 9, false, 0);

    // Month header with < and > buttons
    bridge::wl_set_color(th.surface);
    bridge::wl_fill_rounded(12, 32, 26, 24, 2);
    bridge::wl_fill_rounded(w - 38, 32, 26, 24, 2);
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text("<", 12, 37, 26, 1, 10, true, 1);
    bridge::wl_draw_text(">", w - 38, 37, 26, 1, 10, true, 1);

    var mhdr: u8[>..] = [];
    format(mhdr, util::month_name(st.cal_month), " ", st.cal_year);
    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text(mhdr, 42, 37, w - 84, 0, 10, true, 1);

    // Weekday headers (Mo Tu We Th Fr Sa Su)
    let wdays = ["Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"];
    let cell_w: i32 = 36;
    let ox: i32 = 12;
    for c: i32 in 0..7 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text(wdays[c], ox + c * cell_w, 66, cell_w, 1, 9, false, 1);
    }

    let first = bridge::sys_first_wday(st.cal_year, st.cal_month);
    let dim = bridge::sys_days_in_month(st.cal_year, st.cal_month);
    var day: i32 = 1;
    var row: i32 = 0;
    var col: i32 = first;
    while day <= dim {
        let cx = ox + col * cell_w;
        let cy = 88 + row * 28;
        let is_today = (st.cal_year == st.time.year && st.cal_month == st.time.month && day == st.time.day);
        if is_today {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rounded(cx + 3, cy, cell_w - 6, 24, 2);
            bridge::wl_set_color(th.accent_fg);
        } else {
            bridge::wl_set_color(th.fg);
        }
        var db: u8[>..] = [];
        format(db, day);
        bridge::wl_draw_text(db, cx, cy + 5, cell_w, 1, 9, is_today, 1);
        day += 1;
        col += 1;
        if col == 7 { col = 0; row += 1; }
    }
    let _ = h;
}

fn draw_popup_power(st: BarState&, w: i32, h: i32) {
    let th = st.th;
    let items = ["Lock", "Logout", "Suspend", "Restart", "Shutdown"];
    var y: i32 = 10;
    for i in 0..5 {
        let hov = util::in_rect(st.pop_hover_x, st.pop_hover_y, 10, y, w - 20, 32);
        if hov {
            bridge::wl_set_color(if i >= 3 { th.err } else { th.hover });
            bridge::wl_fill_rounded(10, y, w - 20, 30, 2);
            bridge::wl_set_color(th.fg_bright);
        } else {
            bridge::wl_set_color(if i >= 3 { th.err } else { th.fg });
        }
        bridge::wl_draw_text(items[i], 20, y + 7, w - 40, 0, 10, false, 0);
        y += 34;
    }
    let _ = h;
}

fn draw_popup_tray(st: BarState&, w: i32, h: i32) {
    let th = st.th;
    let n = bridge::sys_tray_menu_count();
    var y: i32 = 8;
    for i: i32 in 0..n {
        if bridge::sys_tray_menu_is_sep(i) {
            bridge::wl_set_color(th.border);
            bridge::wl_fill_rect(10, y + 4, w - 20, 1);
            y += 10;
            continue;
        }
        let en = bridge::sys_tray_menu_enabled(i);
        let hov = en && util::in_rect(st.pop_hover_x, st.pop_hover_y, 8, y, w - 16, 28);
        if hov {
            bridge::wl_set_color(th.hover);
            bridge::wl_fill_rounded(8, y, w - 16, 28, 2);
        }
        let chk = bridge::sys_tray_menu_checked(i);
        let lbl = bridge::cstr(bridge::sys_tray_menu_label(i));
        bridge::wl_set_color(if !en { th.fg_muted } else if hov { th.fg_bright } else { th.fg });
        if chk >= 0 {
            var buf: u8[>..] = [];
            format(buf, if chk == 1 { "[x] " } else { "[ ] " }, lbl);
            bridge::wl_draw_text(buf, 16, y + 6, w - 32, 0, 10, false, 0);
        } else {
            bridge::wl_draw_text(lbl, 16, y + 6, w - 32, 0, 10, false, 0);
        }
        y += 30;
    }
    let _ = h;
}

fn draw_popup(st: BarState&) {
    if st.popup == POP_NONE { return; }
    if !bridge::wl_begin_draw(bridge::SURF_POPUP) { return; }
    let w = bridge::wl_get_width(bridge::SURF_POPUP);
    let h = bridge::wl_get_height(bridge::SURF_POPUP);
    let th = st.th;

    bridge::wl_set_color(th.bg);
    bridge::wl_fill_rect(0, 0, w, h);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(0, 0, w, h, 1.0);

    if st.popup == POP_LAUNCHER { draw_popup_launcher(st, w, h); }
    else if st.popup == POP_VOLUME { draw_popup_volume(st, w, h); }
    else if st.popup == POP_NET { draw_popup_net(st, w, h); }
    else if st.popup == POP_CAL { draw_popup_cal(st, w, h); }
    else if st.popup == POP_POWER { draw_popup_power(st, w, h); }
    else if st.popup == POP_TRAY { draw_popup_tray(st, w, h); }

    bridge::wl_end_draw(bridge::SURF_POPUP);
}

fn handle_bar_click(st: BarState&, x: i32, y: i32, btn: i32) {
    let w = bridge::wl_get_width(bridge::SURF_BAR);
    for i in 0..st.hits.len {
        let hb = st.hits[i];
        if util::in_rect(x, y, hb.x, hb.y, hb.w, hb.h) {
            if hb.kind == 1 { // Apps
                open_popup(st, POP_LAUNCHER, 6, false);
            } else if hb.kind == 2 { // Workspace
                if st.popup != POP_NONE { close_popup(st); }
                bridge::wl_workspace_activate(hb.index);
            } else if hb.kind == 3 { // Taskbar window
                if st.popup != POP_NONE { close_popup(st); }
                if btn == bridge::BTN_RIGHT {
                    bridge::wl_toplevel_close(hb.index);
                } else {
                    bridge::wl_toplevel_click(hb.index);
                }
            } else if hb.kind == 4 { // Memory -> Activity Monitor
                if st.popup != POP_NONE { close_popup(st); }
                bridge::sys_spawn_self("monitor");
            } else if hb.kind == 5 { // Volume
                if btn == bridge::BTN_MIDDLE || btn == bridge::BTN_RIGHT {
                    bridge::sys_audio_toggle_sink_mute();
                    bridge::wl_request_redraw(bridge::SURF_BAR);
                } else {
                    let rx = w - (hb.x + hb.w);
                    open_popup(st, POP_VOLUME, if rx < 6 { 6 } else { rx }, true);
                }
            } else if hb.kind == 6 { // Network & BT
                let rx = w - (hb.x + hb.w);
                open_popup(st, POP_NET, if rx < 6 { 6 } else { rx }, true);
            } else if hb.kind == 8 { // Clock -> Calendar
                let rx = w - (hb.x + hb.w);
                open_popup(st, POP_CAL, if rx < 6 { 6 } else { rx }, true);
            } else if hb.kind == 9 { // Settings
                if st.popup != POP_NONE { close_popup(st); }
                bridge::sys_spawn_self("settings");
            } else if hb.kind == 10 { // Power
                open_popup(st, POP_POWER, 6, true);
            } else if hb.kind == 11 { // System Tray item
                if btn == bridge::BTN_RIGHT {
                    let was_same = (st.popup == POP_TRAY && st.tray_menu_idx == hb.index);
                    if st.popup != POP_NONE { close_popup(st); }
                    if !was_same {
                        let cnt = bridge::sys_tray_menu_load(hb.index);
                        if cnt > 0 {
                            st.tray_menu_idx = hb.index;
                            let rx = w - (hb.x + hb.w);
                            open_popup(st, POP_TRAY, if rx < 6 { 6 } else { rx }, true);
                        } else {
                            bridge::sys_tray_click(hb.index, x, y, btn);
                        }
                    }
                } else {
                    if st.popup != POP_NONE { close_popup(st); }
                    bridge::sys_tray_click(hb.index, x, y, btn);
                }
            }
            return;
        }
    }
    if st.popup != POP_NONE { close_popup(st); }
}

fn handle_popup_click(st: BarState&, x: i32, y: i32) {
    let w = bridge::wl_get_width(bridge::SURF_POPUP);
    if st.popup == POP_LAUNCHER {
        let matches = filtered_apps(st);
        if y >= 50 && y < 50 + 320 {
            let idx = st.launch_scroll + (y - 50) / 32;
            if idx >= 0 && idx < (matches.len as! i32) {
                bridge::sys_app_launch(matches[idx]);
                close_popup(st);
            }
        }
    } else if st.popup == POP_VOLUME {
        let mb_x = w - 74;
        if util::in_rect(x, y, mb_x, 10, 60, 22) {
            bridge::sys_audio_toggle_sink_mute();
            bridge::wl_request_redraw(bridge::SURF_POPUP);
            bridge::wl_request_redraw(bridge::SURF_BAR);
        } else if util::in_rect(x, y, 10, 36, w - 20, 22) {
            st.dragging_sink = true;
            let pct = ((x - 14) * 100) / (w - 28);
            bridge::sys_audio_set_sink_vol(pct);
            bridge::wl_request_redraw(bridge::SURF_POPUP);
            bridge::wl_request_redraw(bridge::SURF_BAR);
        } else if y >= 88 && y < 166 {
            let idx = (y - 88) / 26;
            if idx >= 0 && idx < bridge::sys_audio_sink_count() {
                bridge::sys_audio_set_default_sink(bridge::sys_audio_sink_id(idx));
                bridge::wl_request_redraw(bridge::SURF_POPUP);
                bridge::wl_request_redraw(bridge::SURF_BAR);
            }
        } else if util::in_rect(x, y, mb_x, 182, 60, 22) {
            bridge::sys_audio_toggle_source_mute();
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if util::in_rect(x, y, 10, 208, w - 20, 22) {
            st.dragging_src = true;
            let pct = ((x - 14) * 100) / (w - 28);
            bridge::sys_audio_set_source_vol(pct);
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if y >= 238 && y < 290 {
            let idx = (y - 238) / 26;
            if idx >= 0 && idx < bridge::sys_audio_source_count() {
                bridge::sys_audio_set_default_source(bridge::sys_audio_source_id(idx));
                bridge::wl_request_redraw(bridge::SURF_POPUP);
            }
        }
    } else if st.popup == POP_NET {
        var bx: i32 = 14;
        if bridge::sys_net_has_wifi() {
            if util::in_rect(x, y, bx, 58, 84, 24) {
                bridge::sys_net_set_wifi(!bridge::sys_net_wifi_enabled());
                bridge::wl_request_redraw(bridge::SURF_POPUP);
                bridge::wl_request_redraw(bridge::SURF_BAR);
                return;
            }
            bx += 90;
            if util::in_rect(x, y, bx, 58, 60, 24) {
                bridge::sys_net_scan_wifi();
                bridge::sys_net_refresh();
                bridge::wl_request_redraw(bridge::SURF_POPUP);
                return;
            }
            bx += 66;
        }
        if bridge::sys_net_type() > 0 && util::in_rect(x, y, bx, 58, 92, 24) {
            bridge::sys_net_disconnect();
            bridge::wl_request_redraw(bridge::SURF_POPUP);
            bridge::wl_request_redraw(bridge::SURF_BAR);
            return;
        }
        if y >= 92 && y < 196 && bridge::sys_net_has_wifi() {
            let idx = (y - 92) / 26;
            if idx >= 0 && idx < bridge::sys_net_ap_count() {
                let ssid = bridge::cstr(bridge::sys_net_ap_ssid(idx));
                bridge::sys_net_connect_wifi(ssid);
                close_popup(st);
                return;
            }
        }
        let bt_y: i32 = 204;
        if bridge::sys_bt_present() {
            if util::in_rect(x, y, w - 134, bt_y + 8, 56, 22) {
                bridge::sys_bt_set_powered(!bridge::sys_bt_powered());
                bridge::wl_request_redraw(bridge::SURF_POPUP);
                bridge::wl_request_redraw(bridge::SURF_BAR);
                return;
            }
            if util::in_rect(x, y, w - 72, bt_y + 8, 58, 22) {
                bridge::sys_bt_scan(true);
                bridge::sys_bt_refresh();
                bridge::wl_request_redraw(bridge::SURF_POPUP);
                return;
            }
            if y >= bt_y + 38 {
                let idx = (y - (bt_y + 38)) / 26;
                if idx >= 0 && idx < bridge::sys_bt_dev_count() {
                    bridge::sys_bt_toggle_dev(idx);
                    bridge::sys_bt_refresh();
                    bridge::wl_request_redraw(bridge::SURF_POPUP);
                    return;
                }
            }
        }
    } else if st.popup == POP_CAL {
        if util::in_rect(x, y, 12, 32, 26, 24) {
            st.cal_month -= 1;
            if st.cal_month < 1 { st.cal_month = 12; st.cal_year -= 1; }
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if util::in_rect(x, y, w - 38, 32, 26, 24) {
            st.cal_month += 1;
            if st.cal_month > 12 { st.cal_month = 1; st.cal_year += 1; }
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if util::in_rect(x, y, 14, 10, w - 28, 20) {
            st.cal_year = st.time.year;
            st.cal_month = st.time.month;
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        }
    } else if st.popup == POP_POWER {
        if y >= 10 && y < 180 {
            let idx = (y - 10) / 34;
            if idx >= 0 && idx < 5 {
                close_popup(st);
                bridge::sys_power_action(idx);
            }
        }
    } else if st.popup == POP_TRAY {
        let n = bridge::sys_tray_menu_count();
        var cy: i32 = 8;
        for i: i32 in 0..n {
            if bridge::sys_tray_menu_is_sep(i) {
                cy += 10;
                continue;
            }
            if util::in_rect(x, y, 8, cy, w - 16, 28) {
                if bridge::sys_tray_menu_enabled(i) {
                    let tidx = st.tray_menu_idx;
                    close_popup(st);
                    bridge::sys_tray_menu_activate(tidx, i);
                }
                return;
            }
            cy += 30;
        }
    }
}

fn handle_key(st: BarState&, key: i32, uni: u32) {
    if key == bridge::KEY_ESCAPE {
        if st.popup != POP_NONE { close_popup(st); }
        return;
    }
    if st.popup == POP_LAUNCHER {
        if key == bridge::KEY_DOWN {
            st.launch_sel += 1;
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if key == bridge::KEY_UP {
            if st.launch_sel > 0 { st.launch_sel -= 1; }
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if key == bridge::KEY_ENTER {
            let matches = filtered_apps(st);
            if st.launch_sel >= 0 && st.launch_sel < (matches.len as! i32) {
                bridge::sys_app_launch(matches[st.launch_sel]);
                close_popup(st);
            }
        } else if key == bridge::KEY_BACKSPACE {
            util::pop_utf8(st.search);
            st.launch_sel = 0;
            st.launch_scroll = 0;
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        } else if uni >= 32 {
            util::append_utf8(st.search, uni);
            st.launch_sel = 0;
            st.launch_scroll = 0;
            bridge::wl_request_redraw(bridge::SURF_POPUP);
        }
    }
}

fn run(edge_top: i32) {
    if !bridge::wl_init(true, true, false) {
        print("bar: cannot connect to Wayland display");
        exit(1);
    }
    let dbus_fd = bridge::sys_dbus_init();
    if dbus_fd >= 0 { bridge::wl_set_extra_fd(dbus_fd); }
    let tray_fd = bridge::sys_tray_init();
    if tray_fd >= 0 { bridge::wl_set_extra_fd2(tray_fd); }
    let audio_fd = bridge::sys_audio_init();
    if audio_fd >= 0 { bridge::wl_set_extra_fd3(audio_fd); }

    var st = default<BarState>();
    st.theme_id = bridge::sys_cfg_read_theme();
    st.th = theme::load_active_theme();
    st.bar_h = bridge::sys_cfg_read_height();
    st.show_icons = bridge::sys_cfg_read_icons();
    st.font_size = bridge::sys_cfg_read_font_size();
    let cfg_top = if edge_top != 0 { 1 } else { bridge::sys_cfg_read_pos() };
    st.hover_x = -1;
    st.hover_y = -1;
    st.hover_hit = -1;
    st.pop_hover_x = -1;
    st.pop_hover_y = -1;
    st.last_min = -1;
    st.last_mem_pct = -1;

    bridge::sys_get_time(st.time);
    bridge::sys_mem_info(st.mem);
    bridge::sys_battery_info(st.bat);
    if audio_fd < 0 { bridge::sys_audio_refresh(); }
    bridge::sys_net_refresh();
    bridge::sys_bt_refresh();
    st.last_min = st.time.min;
    st.last_mem_pct = st.mem.used_pct;

    if !bridge::wl_create_bar(st.bar_h, cfg_top) {
        print("bar: failed to create layer-shell surface");
        bridge::sys_dbus_shutdown();
        bridge::wl_shutdown();
        exit(1);
    }

    var ev = default<bridge::WlEvent>();
    var running = true;
    while running {
        // Wake at 5s interval (only reads /proc/meminfo & localtime_r — zero subprocesses!)
        let got = bridge::wl_poll_event(ev, 5000);
        if got <= 0 { continue; }

        if ev.kind == bridge::EV_CLOSE {
            if ev.surface == bridge::SURF_POPUP {
                close_popup(st);
            } else {
                running = false;
            }
        } else if ev.kind == bridge::EV_REDRAW {
            if ev.surface == bridge::SURF_BAR {
                if ev.delta == 1 && st.tl_rx > st.tl_x { draw_bar_taskbar(st); }
                else { draw_bar(st); }
            }
            else if ev.surface == bridge::SURF_POPUP { draw_popup(st); }
        } else if ev.kind == bridge::EV_SIGNAL {
            st.theme_id = bridge::sys_cfg_read_theme();
            st.th = theme::load_active_theme();
            st.show_icons = bridge::sys_cfg_read_icons();
            st.font_size = bridge::sys_cfg_read_font_size();
            draw_bar(st);
            if st.popup != POP_NONE { draw_popup(st); }
        } else if ev.kind == bridge::EV_SIGUSR2 {
            bridge::sys_audio_refresh();
            draw_bar(st);
            if st.popup == POP_VOLUME { draw_popup(st); }
        } else if ev.kind == bridge::EV_DBUS {
            let mask = bridge::sys_dbus_dispatch();
            if mask != 0 {
                if (mask & 1) != 0 { bridge::sys_net_refresh(); }
                if (mask & 2) != 0 { bridge::sys_bt_refresh(); }
                draw_bar(st);
                if st.popup == POP_NET { draw_popup(st); }
            }
        } else if ev.kind == bridge::EV_TRAY {
            if bridge::sys_tray_dispatch() {
                draw_bar(st);
            }
        } else if ev.kind == bridge::EV_AUDIO {
            if bridge::sys_audio_dispatch() {
                draw_bar(st);
                if st.popup == POP_VOLUME { draw_popup(st); }
            }
            if bridge::sys_audio_fd() < 0 { bridge::wl_set_extra_fd3(-1); }
        } else if ev.kind == bridge::EV_TIMER {
            bridge::sys_get_time(st.time);
            bridge::sys_mem_info(st.mem);
            let old_bat = st.bat.pct;
            let old_chg = st.bat.charging;
            if st.bat.present { bridge::sys_battery_info(st.bat); }
            if st.time.min != st.last_min || st.mem.used_pct != st.last_mem_pct || st.bat.pct != old_bat || st.bat.charging != old_chg {
                st.last_min = st.time.min;
                st.last_mem_pct = st.mem.used_pct;
                draw_bar(st);
            }
        } else if ev.kind == bridge::EV_POINTER_MOVE {
            if ev.surface == bridge::SURF_BAR {
                st.hover_x = ev.x;
                st.hover_y = ev.y;
                var nh: i32 = -1;
                for i: i32 in 0..(st.hits.len as! i32) {
                    let hb = st.hits[i];
                    if util::in_rect(ev.x, ev.y, hb.x, hb.y, hb.w, hb.h) { nh = i; break; }
                }
                if nh != st.hover_hit {
                    st.hover_hit = nh;
                    draw_bar(st);
                }
            } else if ev.surface == bridge::SURF_POPUP {
                st.pop_hover_x = ev.x;
                st.pop_hover_y = ev.y;
                if st.dragging_sink {
                    let pw = bridge::wl_get_width(bridge::SURF_POPUP);
                    let pct = ((ev.x - 14) * 100) / (pw - 28);
                    bridge::sys_audio_set_sink_vol(pct);
                    draw_bar(st);
                    draw_popup(st);
                } else if st.dragging_src {
                    let pw = bridge::wl_get_width(bridge::SURF_POPUP);
                    let pct = ((ev.x - 14) * 100) / (pw - 28);
                    bridge::sys_audio_set_source_vol(pct);
                    draw_popup(st);
                } else {
                    draw_popup(st);
                }
            }
        } else if ev.kind == bridge::EV_POINTER_LEAVE {
            if ev.surface == bridge::SURF_BAR {
                st.hover_x = -1;
                st.hover_y = -1;
                if st.hover_hit != -1 {
                    st.hover_hit = -1;
                    draw_bar(st);
                }
            } else if ev.surface == bridge::SURF_POPUP {
                st.pop_hover_x = -1;
                st.pop_hover_y = -1;
                draw_popup(st);
            }
        } else if ev.kind == bridge::EV_POINTER_DOWN {
            if ev.surface == bridge::SURF_BAR {
                handle_bar_click(st, ev.x, ev.y, ev.button);
            } else if ev.surface == bridge::SURF_POPUP {
                handle_popup_click(st, ev.x, ev.y);
            }
        } else if ev.kind == bridge::EV_POINTER_UP {
            st.dragging_sink = false;
            st.dragging_src = false;
        } else if ev.kind == bridge::EV_SCROLL {
            if ev.surface == bridge::SURF_BAR {
                // Scroll on volume adjusts +/- 5%; scroll on workspaces switches workspace
                for i in 0..st.hits.len {
                    let hb = st.hits[i];
                    if util::in_rect(ev.x, ev.y, hb.x, hb.y, hb.w, hb.h) {
                        if hb.kind == 5 {
                            let nv = bridge::sys_audio_sink_vol() - ev.delta * 5;
                            bridge::sys_audio_set_sink_vol(nv);
                            draw_bar(st);
                            if st.popup == POP_VOLUME { draw_popup(st); }
                        } else if hb.kind == 2 {
                            let wn = bridge::wl_workspace_count();
                            for wi in 0..wn {
                                if (bridge::wl_workspace_state(wi) & 1) != 0 {
                                    var next = wi + ev.delta;
                                    if next < 0 { next = 0; }
                                    if next >= wn { next = wn - 1; }
                                    if next != wi { bridge::wl_workspace_activate(next); }
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            } else if ev.surface == bridge::SURF_POPUP && st.popup == POP_LAUNCHER {
                st.launch_scroll += ev.delta;
                if st.launch_scroll < 0 { st.launch_scroll = 0; }
                draw_popup(st);
            }
        } else if ev.kind == bridge::EV_KEY {
            handle_key(st, ev.key, ev.unicode);
        }
    }

    bridge::sys_tray_shutdown();
    bridge::sys_audio_shutdown();
    bridge::sys_dbus_shutdown();
    bridge::wl_shutdown();
}
