namespace mode_monitor;

import src.bridge;
import src.theme;
import src.util;

struct MonState {
    th: theme::Theme,
    cpu: bridge::SysCpu,
    mem: bridge::SysMem,
    io: bridge::SysIo,
    cpu_hist: i32[60],
    mem_hist: i32[60],
    hist_len: i32,
    sort_col: i32, // 0=pid, 1=name, 2=cpu, 3=mem
    sort_desc: bool,
    filter: u8[..128],
    sel_pid: i32,
    scroll: i32,
    hover_x: i32,
    hover_y: i32,
    hover_row: i32,
    status_msg: u8[..128],
}

fn push_hist(arr: i32[60]&, val: i32, count: i32) {
    if count < 60 {
        arr[count] = val;
    } else {
        for i in 0..59 { arr[i] = arr[i + 1]; }
        arr[59] = val;
    }
}

fn draw_graph(th: theme::Theme, x: i32, y: i32, w: i32, h: i32, title: const u8[:], sub: const u8[:], data: i32[60]&, len: i32, col: u32) {
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(x, y, w, h, 2);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(x, y, w, h, 1.0);

    bridge::wl_set_color(th.fg_bright);
    bridge::wl_draw_text(title, x + 10, y + 6, w - 20, 0, 10, true, 0);
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(sub, x + 10, y + 6, w - 20, 1, 9, false, 2);

    let gx = x + 8;
    let gy = y + 26;
    let gw = w - 16;
    let gh = h - 34;

    // Subtle 50% gridline
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(gx, gy + gh / 2, gw, 1);

    if len >= 2 {
        bridge::wl_set_color(col);
        for i in 1..len {
            let x1 = (gx + ((i - 1) * gw) / 59) as! f64;
            let x2 = (gx + (i * gw) / 59) as! f64;
            let v1 = if data[i - 1] > 100 { 100 } else if data[i - 1] < 0 { 0 } else { data[i - 1] };
            let v2 = if data[i] > 100 { 100 } else if data[i] < 0 { 0 } else { data[i] };
            let y1 = (gy + gh - (v1 * gh) / 100) as! f64;
            let y2 = (gy + gh - (v2 * gh) / 100) as! f64;
            bridge::wl_draw_line(x1, y1, x2, y2, 1.8);
        }
    }
}

fn build_proc_view(st: MonState&) -> i32[>..] {
    var idxs: i32[>..] = [];
    let n = bridge::sys_proc_count();
    for i in 0..n {
        let nm = bridge::cstr(bridge::sys_proc_name(i));
        var pid_s: u8[>..] = [];
        format(pid_s, bridge::sys_proc_pid(i));
        if util::contains_ci(nm, st.filter) || util::contains_ci(pid_s, st.filter) {
            idxs.push(i);
        }
    }
    // Simple insertion sort (fast for <= 512 processes)
    for i in 1..idxs.len {
        let key = idxs[i];
        var j: i64 = i - 1;
        while j >= 0 {
            let a = idxs[j];
            let b = key;
            var swap = false;
            if st.sort_col == 0 {
                let pa = bridge::sys_proc_pid(a);
                let pb = bridge::sys_proc_pid(b);
                swap = if st.sort_desc { pa < pb } else { pa > pb };
            } else if st.sort_col == 2 {
                let ca = bridge::sys_proc_cpu_tenths(a);
                let cb = bridge::sys_proc_cpu_tenths(b);
                swap = if st.sort_desc { ca < cb } else { ca > cb };
            } else if st.sort_col == 3 {
                let ma = bridge::sys_proc_mem_kb(a);
                let mb = bridge::sys_proc_mem_kb(b);
                swap = if st.sort_desc { ma < mb } else { ma > mb };
            } else {
                let na = bridge::cstr(bridge::sys_proc_name(a));
                let nb = bridge::cstr(bridge::sys_proc_name(b));
                let cmp = util::str_gt(na, nb);
                swap = if st.sort_desc { !cmp && na != nb } else { cmp };
            }
            if !swap { break; }
            idxs[j + 1] = idxs[j];
            j -= 1;
        }
        idxs[j + 1] = key;
    }
    return idxs;
}

fn draw_monitor(st: MonState&) {
    if !bridge::wl_begin_draw(bridge::SURF_WINDOW) { return; }
    let w = bridge::wl_get_width(bridge::SURF_WINDOW);
    let h = bridge::wl_get_height(bridge::SURF_WINDOW);
    let th = st.th;

    bridge::wl_set_color(th.bg);
    bridge::wl_fill_rect(0, 0, w, h);

    // Top metric graphs (CPU + Memory)
    let gw = (w - 36) / 2;
    var cpu_sub: u8[>..] = [];
    format(cpu_sub, st.cpu.total_pct, "% (", st.cpu.core_count, " cores)");
    draw_graph(th, 12, 12, gw, 108, "CPU", cpu_sub, st.cpu_hist, st.hist_len, th.accent);

    var mem_sub: u8[>..] = [];
    format(mem_sub, util::fmt_kb(st.mem.used_kb), " / ", util::fmt_kb(st.mem.total_kb), " (", st.mem.used_pct, "%)");
    draw_graph(th, 24 + gw, 12, gw, 108, "Memory", mem_sub, st.mem_hist, st.hist_len, th.ok);

    // Secondary metrics strip: Swap, Disk, Network
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(12, 128, w - 24, 30, 2);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(12, 128, w - 24, 30, 1.0);

    var strip: u8[>..] = [];
    format(strip, "Swap: ", util::fmt_kb(st.mem.swap_used_kb), "/", util::fmt_kb(st.mem.swap_total_kb),
           "   |   Disk R: ", util::fmt_rate(st.io.disk_read_kbs), "  W: ", util::fmt_rate(st.io.disk_write_kbs),
           "   |   Net RX: ", util::fmt_rate(st.io.net_rx_kbs), "  TX: ", util::fmt_rate(st.io.net_tx_kbs));
    bridge::wl_set_color(th.fg);
    bridge::wl_draw_text(strip, 20, 136, w - 40, 1, 9, false, 0);

    // Filter bar + End/Kill buttons
    let bar_y: i32 = 168;
    bridge::wl_set_color(th.bg_alt);
    bridge::wl_fill_rounded(12, bar_y, w - 210, 28, 2);
    bridge::wl_set_color(th.border);
    bridge::wl_stroke_rect(12, bar_y, w - 210, 28, 1.0);
    if st.filter.len == 0 {
        bridge::wl_set_color(th.fg_muted);
        bridge::wl_draw_text("Type to filter processes (name or PID)...", 20, bar_y + 7, w - 226, 0, 9, false, 0);
    } else {
        var fb: u8[>..] = [];
        format(fb, "Filter: ", st.filter, "_");
        bridge::wl_set_color(th.fg_bright);
        bridge::wl_draw_text(fb, 20, bar_y + 7, w - 226, 1, 9, false, 0);
    }

    let term_x = w - 188;
    let kill_x = w - 98;
    let has_sel = st.sel_pid > 0;
    bridge::wl_set_color(if has_sel { th.surface } else { th.bg_alt });
    bridge::wl_fill_rounded(term_x, bar_y, 84, 28, 2);
    bridge::wl_fill_rounded(kill_x, bar_y, 86, 28, 2);
    bridge::wl_set_color(if has_sel { th.warn } else { th.fg_muted });
    bridge::wl_draw_text("Terminate", term_x, bar_y + 7, 84, 1, 9, false, 1);
    bridge::wl_set_color(if has_sel { th.err } else { th.fg_muted });
    bridge::wl_draw_text("Kill -9", kill_x, bar_y + 7, 86, 1, 9, false, 1);

    // Process table headers
    let hdr_y: i32 = 204;
    bridge::wl_set_color(th.surface);
    bridge::wl_fill_rect(12, hdr_y, w - 24, 24);
    bridge::wl_set_color(th.border);
    bridge::wl_fill_rect(12, hdr_y + 23, w - 24, 1);

    let c_pid: i32 = 18;
    let c_name: i32 = 96;
    let c_cpu: i32 = w - 210;
    let c_mem: i32 = w - 120;

    bridge::wl_set_color(if st.sort_col == 0 { th.accent } else { th.fg_muted });
    bridge::wl_draw_text("PID", c_pid, hdr_y + 5, 70, 1, 9, true, 0);
    bridge::wl_set_color(if st.sort_col == 1 { th.accent } else { th.fg_muted });
    bridge::wl_draw_text("PROCESS", c_name, hdr_y + 5, c_cpu - c_name - 8, 1, 9, true, 0);
    bridge::wl_set_color(if st.sort_col == 2 { th.accent } else { th.fg_muted });
    bridge::wl_draw_text("CPU %", c_cpu, hdr_y + 5, 80, 1, 9, true, 2);
    bridge::wl_set_color(if st.sort_col == 3 { th.accent } else { th.fg_muted });
    bridge::wl_draw_text("MEMORY", c_mem, hdr_y + 5, 100, 1, 9, true, 2);

    // Process rows
    let procs = build_proc_view(st);
    let list_y = hdr_y + 26;
    let row_h: i32 = 24;
    let vis = (h - list_y - 26) / row_h;
    if st.scroll > (procs.len as! i32) - vis { st.scroll = (procs.len as! i32) - vis; }
    if st.scroll < 0 { st.scroll = 0; }

    for r in 0..vis {
        let vi = st.scroll + r;
        if vi >= (procs.len as! i32) { break; }
        let pi = procs[vi];
        let pid = bridge::sys_proc_pid(pi);
        let ry = list_y + r * row_h;
        let is_sel = (pid == st.sel_pid);
        let hov = (r == st.hover_row);

        if is_sel {
            bridge::wl_set_color(th.accent);
            bridge::wl_fill_rect(12, ry, w - 24, row_h - 1);
            bridge::wl_set_color(th.accent_fg);
        } else {
            if hov {
                bridge::wl_set_color(th.hover);
                bridge::wl_fill_rect(12, ry, w - 24, row_h - 1);
            } else if (r % 2) == 1 {
                bridge::wl_set_color(th.bg_alt);
                bridge::wl_fill_rect(12, ry, w - 24, row_h - 1);
            }
            bridge::wl_set_color(th.fg);
        }

        var pid_s: u8[>..] = [];
        format(pid_s, pid);
        bridge::wl_draw_text(pid_s, c_pid, ry + 4, 70, 1, 10, is_sel, 0);

        let nm = bridge::cstr(bridge::sys_proc_name(pi));
        bridge::wl_draw_text(nm, c_name, ry + 4, c_cpu - c_name - 8, 0, 10, is_sel, 0);

        let ct = bridge::sys_proc_cpu_tenths(pi);
        var cs: u8[>..] = [];
        format(cs, ct / 10, ".", ct % 10, "%");
        bridge::wl_draw_text(cs, c_cpu, ry + 4, 80, 1, 10, is_sel, 2);

        let ms = util::fmt_kb(bridge::sys_proc_mem_kb(pi));
        bridge::wl_draw_text(ms, c_mem, ry + 4, 100, 1, 10, is_sel, 2);
    }

    // Footer
    var ftr: u8[>..] = [];
    format(ftr, procs.len, " processes");
    if st.status_msg.len > 0 { format(ftr, "   |   ", st.status_msg); }
    bridge::wl_set_color(th.fg_muted);
    bridge::wl_draw_text(ftr, 14, h - 20, w - 28, 1, 9, false, 0);

    bridge::wl_end_draw(bridge::SURF_WINDOW);
}

fn sample_all(st: MonState&) {
    bridge::sys_cpu_sample(st.cpu);
    bridge::sys_mem_info(st.mem);
    bridge::sys_io_sample(st.io);
    bridge::sys_proc_refresh();
    push_hist(st.cpu_hist, st.cpu.total_pct, st.hist_len);
    push_hist(st.mem_hist, st.mem.used_pct, st.hist_len);
    if st.hist_len < 60 { st.hist_len += 1; }
}

fn run() {
    if !bridge::wl_init(false, false, false) {
        print("bar monitor: cannot connect to Wayland");
        exit(1);
    }
    if !bridge::wl_create_window("Activity Monitor", "bar-monitor", 760, 560) {
        print("bar monitor: failed to create window");
        bridge::wl_shutdown();
        exit(1);
    }

    var st = default<MonState>();
    st.th = theme::get_theme(bridge::sys_cfg_read_theme());
    st.sort_col = 2; // CPU descending
    st.sort_desc = true;
    st.hover_x = -1;
    st.hover_y = -1;
    st.hover_row = -1;

    // Initial baseline sample
    sample_all(st);

    var ev = default<bridge::WlEvent>();
    var running = true;
    while running {
        let got = bridge::wl_poll_event(ev, 1000);
        if got <= 0 { continue; }
        if ev.kind == bridge::EV_CLOSE {
            running = false;
        } else if ev.kind == bridge::EV_REDRAW {
            draw_monitor(st);
        } else if ev.kind == bridge::EV_SIGNAL {
            st.th = theme::get_theme(bridge::sys_cfg_read_theme());
            draw_monitor(st);
        } else if ev.kind == bridge::EV_TIMER {
            sample_all(st);
            draw_monitor(st);
        } else if ev.kind == bridge::EV_POINTER_MOVE {
            st.hover_x = ev.x;
            st.hover_y = ev.y;
            let h = bridge::wl_get_height(bridge::SURF_WINDOW);
            let nr = if ev.y >= 230 && ev.y < h - 24 { (ev.y - 230) / 24 } else { -1 };
            if nr != st.hover_row {
                st.hover_row = nr;
                draw_monitor(st);
            }
        } else if ev.kind == bridge::EV_POINTER_LEAVE {
            if st.hover_row != -1 {
                st.hover_row = -1;
                draw_monitor(st);
            }
        } else if ev.kind == bridge::EV_POINTER_DOWN {
            let w = bridge::wl_get_width(bridge::SURF_WINDOW);
            let h = bridge::wl_get_height(bridge::SURF_WINDOW);
            if util::in_rect(ev.x, ev.y, w - 188, 168, 84, 28) && st.sel_pid > 0 {
                st.status_msg.clear();
                if bridge::sys_proc_kill(st.sel_pid, 15) {
                    format(st.status_msg, "Sent SIGTERM to PID ", st.sel_pid);
                } else {
                    format(st.status_msg, "Failed to terminate PID ", st.sel_pid);
                }
                draw_monitor(st);
            } else if util::in_rect(ev.x, ev.y, w - 98, 168, 86, 28) && st.sel_pid > 0 {
                st.status_msg.clear();
                if bridge::sys_proc_kill(st.sel_pid, 9) {
                    format(st.status_msg, "Sent SIGKILL to PID ", st.sel_pid);
                } else {
                    format(st.status_msg, "Failed to kill PID ", st.sel_pid);
                }
                draw_monitor(st);
            } else if ev.y >= 204 && ev.y < 228 {
                var col: i32 = 1;
                if ev.x < 96 { col = 0; }
                else if ev.x >= w - 120 { col = 3; }
                else if ev.x >= w - 210 { col = 2; }
                if st.sort_col == col { st.sort_desc = !st.sort_desc; }
                else { st.sort_col = col; st.sort_desc = (col >= 2); }
                draw_monitor(st);
            } else if ev.y >= 230 && ev.y < h - 24 {
                let row = (ev.y - 230) / 24;
                let procs = build_proc_view(st);
                let vi = st.scroll + row;
                if vi >= 0 && vi < (procs.len as! i32) {
                    st.sel_pid = bridge::sys_proc_pid(procs[vi]);
                    draw_monitor(st);
                }
            }
        } else if ev.kind == bridge::EV_SCROLL {
            st.scroll += ev.delta * 3;
            if st.scroll < 0 { st.scroll = 0; }
            draw_monitor(st);
        } else if ev.kind == bridge::EV_KEY {
            if ev.key == bridge::KEY_ESCAPE {
                if st.filter.len > 0 { st.filter.clear(); st.scroll = 0; draw_monitor(st); }
                else { running = false; }
            } else if ev.key == bridge::KEY_BACKSPACE {
                util::pop_utf8(st.filter);
                st.scroll = 0;
                draw_monitor(st);
            } else if ev.unicode >= 32 {
                util::append_utf8(st.filter, ev.unicode);
                st.scroll = 0;
                draw_monitor(st);
            }
        }
    }

    bridge::wl_shutdown();
}
