namespace mode_mini;

import src.bridge;
import src.util;

// bar mini: the ~3 MiB panel. One thin edge bar, workspaces on the left,
// a single right-aligned status line on the right. No launcher, taskbar,
// tray, popups, D-Bus or audio: the process only binds wayland-client and
// ext-workspace-v1, loads one mono font, and wakes once per second to
// re-read /proc (zero subprocesses).
//
// Appearance and segments are customisable in ~/.config/bar/config:
//   mini_height=20 mini_font_size=9
//   mini_workspaces=1 mini_ram=1 mini_disk=1 mini_net=1 mini_layout=1 mini_clock=1
//   mini_bg=323232 mini_fg=FFFFFF
//   mini_ws_bg=7AD8ED mini_ws_fg=5C5C5C
//   mini_ws_active_bg=285577 mini_ws_active_fg=FFFFFF
// Send SIGUSR1 to reload colours/segments/font size without restarting
// (height is fixed at startup).

struct MiniState {
    bg: u32,
    fg: u32,
    ws_bg: u32,
    ws_fg: u32,
    ws_active_bg: u32,
    ws_active_fg: u32,
    height: i32,
    font_size: i32,
    show_ws: bool,
    show_ram: bool,
    show_disk: bool,
    show_net: bool,
    show_layout: bool,
    show_clock: bool,
    time: bridge::SysTime,
    mem: bridge::SysMem,
    io: bridge::SysIo,
    net_seen: bool,
    status: u8[..512],
    ws_x: i32[64],
    ws_w: i32[64],
    ws_n: i32,
}

fn load_cfg(st: MiniState&) {
    st.bg = bridge::sys_cfg_read_mini_color(0);
    st.fg = bridge::sys_cfg_read_mini_color(1);
    st.ws_bg = bridge::sys_cfg_read_mini_color(2);
    st.ws_fg = bridge::sys_cfg_read_mini_color(3);
    st.ws_active_bg = bridge::sys_cfg_read_mini_color(4);
    st.ws_active_fg = bridge::sys_cfg_read_mini_color(5);
    st.font_size = bridge::sys_cfg_read_mini_font_size();
    st.show_ws = bridge::sys_cfg_read_mini_show(0);
    st.show_ram = bridge::sys_cfg_read_mini_show(1);
    st.show_disk = bridge::sys_cfg_read_mini_show(2);
    st.show_net = bridge::sys_cfg_read_mini_show(3);
    st.show_layout = bridge::sys_cfg_read_mini_show(4);
    st.show_clock = bridge::sys_cfg_read_mini_show(5);
}

fn same_bytes(a: const u8[:], b: const u8[:]) -> bool {
    if a.len != b.len { return false; }
    for i in 0..a.len {
        if a[i] != b[i] { return false; }
    }
    return true;
}

// Bytes/s -> "24.5 KiB/s" / "2.1 MiB/s", matching the usual status scripts.
fn fmt_rate(kibs: f64) -> u8[>..] {
    var out: u8[>..] = [];
    if kibs >= 1024.0 {
        let m10 = (kibs / 1024.0 * 10.0) as! i64;
        format(out, m10 / 10, ".", m10 % 10, " MiB/s");
    } else if kibs < 1.0 {
        format(out, (kibs * 1024.0) as! i64, " B/s");
    } else {
        let k10 = (kibs * 10.0) as! i64;
        format(out, k10 / 10, ".", k10 % 10, " KiB/s");
    }
    return out;
}

// KiB -> df -h style ("147G", "9.8G", "512M").
fn fmt_disk(kb: i64) -> u8[>..] {
    var out: u8[>..] = [];
    if kb < 0 {
        format(out, "?");
    } else if kb >= 1048576 {
        let g10 = (kb * 10) / 1048576;
        if g10 >= 1000 {
            format(out, g10 / 10, "G");
        } else {
            format(out, g10 / 10, ".", g10 % 10, "G");
        }
    } else if kb >= 1024 {
        let m10 = (kb * 10) / 1024;
        if m10 >= 1000 {
            format(out, m10 / 10, "M");
        } else {
            format(out, m10 / 10, ".", m10 % 10, "M");
        }
    } else {
        format(out, kb, "K");
    }
    return out;
}

fn build_status(st: MiniState&) -> u8[>..] {
    var buf: u8[>..] = [];
    var first: bool = true;

    if st.show_ram {
        if !first { format(buf, " | "); }
        first = false;
        let g10 = (st.mem.avail_kb * 10) / 1048576;
        format(buf, "RAM ", g10 / 10, ".", g10 % 10, " GiB avail");
    }
    if st.show_disk {
        if !first { format(buf, " | "); }
        first = false;
        format(buf, "/ ", fmt_disk(bridge::sys_disk_avail_kb("/")), " avail");
    }
    if st.show_net {
        if !first { format(buf, " | "); }
        first = false;
        if st.net_seen {
            format(buf, "Net down ", fmt_rate(st.io.net_rx_kbs), " up ", fmt_rate(st.io.net_tx_kbs));
        } else {
            format(buf, "Net down -- up --");
        }
    }
    if st.show_layout {
        if !first { format(buf, " | "); }
        first = false;
        format(buf, "Layout ", bridge::cstr(bridge::wl_active_layout_code()));
    }
    if st.show_clock {
        if !first { format(buf, " | "); }
        first = false;
        format(buf, st.time.year, "-", util::pad2(st.time.month), "-", util::pad2(st.time.day),
               " ", util::pad2(st.time.hour), ":", util::pad2(st.time.min), ":", util::pad2(st.time.sec));
    }
    return buf;
}

fn draw_mini(st: MiniState&) {
    if !bridge::wl_begin_draw(bridge::SURF_BAR) { return; }
    let w = bridge::wl_get_width(bridge::SURF_BAR);
    let h = bridge::wl_get_height(bridge::SURF_BAR);
    let fs = st.font_size;
    var text_y: i32 = (h - fs - 4) / 2;
    if text_y < 0 { text_y = 0; }

    bridge::wl_set_color(st.bg);
    bridge::wl_fill_rect(0, 0, w, h);

    // Workspaces, left.
    st.ws_n = 0;
    if st.show_ws {
        var x: i32 = 0;
        let n = bridge::wl_workspace_count();
        for i in 0..n {
            let wname = bridge::cstr(bridge::wl_workspace_name(i));
            let wst = bridge::wl_workspace_state(i);
            let active = (wst & 1) != 0;
            let urgent = (wst & 2) != 0;
            let bw = bridge::wl_measure_text(wname, 1, fs, active) + 14;
            if active || urgent {
                bridge::wl_set_color(st.ws_active_bg);
                bridge::wl_fill_rect(x, 0, bw, h);
                bridge::wl_set_color(st.ws_active_fg);
            } else {
                bridge::wl_set_color(st.ws_bg);
                bridge::wl_fill_rect(x, 0, bw, h);
                bridge::wl_set_color(st.ws_fg);
            }
            bridge::wl_draw_text(wname, x + 7, text_y, 0, 1, fs, active, 0);
            if st.ws_n < 64 {
                st.ws_x[st.ws_n] = x;
                st.ws_w[st.ws_n] = bw;
                st.ws_n += 1;
            }
            x += bw;
        }
    }

    // Status line, right-aligned.
    if st.status.len > 0 {
        let sw = bridge::wl_measure_text(st.status, 1, fs, false);
        bridge::wl_set_color(st.fg);
        bridge::wl_draw_text(st.status, w - sw - 6, text_y, 0, 1, fs, false, 0);
    }

    bridge::wl_end_draw(bridge::SURF_BAR);
}

// Re-read the world (no subprocesses) and redraw only if the text changed.
fn refresh(st: MiniState&) {
    bridge::sys_get_time(st.time);
    bridge::sys_mem_info(st.mem);
    bridge::sys_io_sample(st.io);
    let buf = build_status(st);
    // sys_io_sample primes its counters on the first call; rates are real
    // from the second tick on.
    st.net_seen = true;
    if same_bytes(buf, st.status) { return; }
    st.status.clear();
    for i in 0..buf.len {
        if st.status.len < 512 { st.status.push(buf[i]); }
    }
    draw_mini(st);
}

fn cycle_workspace(st: MiniState&, delta: i32) {
    let n = bridge::wl_workspace_count();
    if n <= 0 { return; }
    for wi in 0..n {
        if (bridge::wl_workspace_state(wi) & 1) != 0 {
            var next = wi + delta;
            if next < 0 { next = 0; }
            if next >= n { next = n - 1; }
            if next != wi { bridge::wl_workspace_activate(next); }
            return;
        }
    }
}

fn run(edge_top: i32) {
    // No toplevels, outputs, popups, D-Bus, tray or audio in mini mode:
    // only the workspace protocol is bound.
    if !bridge::wl_init(false, true, false) {
        print("bar: cannot connect to Wayland display");
        exit(1);
    }

    var st = default<MiniState>();
    load_cfg(st);
    st.height = bridge::sys_cfg_read_mini_height();
    st.net_seen = false;
    st.ws_n = 0;

    bridge::sys_get_time(st.time);
    bridge::sys_mem_info(st.mem);
    bridge::sys_io_sample(st.io);

    if !bridge::wl_create_bar(st.height, edge_top) {
        print("bar: failed to create layer-shell surface");
        bridge::wl_shutdown();
        exit(1);
    }

    refresh(st);
    draw_mini(st);

    var ev = default<bridge::WlEvent>();
    var running = true;
    while running {
        let got = bridge::wl_poll_event(ev, 1000);
        // Not got<=0: poll returns 0 in bursts for internal Wayland events,
        // and re-sampling then clobbers the net rates (see sys_io_sample).
        if got <= 0 { continue; }
        if ev.kind == bridge::EV_TIMER {
            refresh(st);
        } else if ev.kind == bridge::EV_REDRAW {
            if ev.surface == bridge::SURF_BAR { draw_mini(st); }
        } else if ev.kind == bridge::EV_SIGNAL {
            load_cfg(st);
            refresh(st);
            draw_mini(st);
        } else if ev.kind == bridge::EV_CLOSE {
            running = false;
        } else if ev.kind == bridge::EV_POINTER_DOWN {
            if ev.surface == bridge::SURF_BAR && ev.button == bridge::BTN_LEFT {
                for i in 0..st.ws_n {
                    if util::in_rect(ev.x, ev.y, st.ws_x[i], 0, st.ws_w[i], st.height) {
                        bridge::wl_workspace_activate(i);
                        break;
                    }
                }
            }
        } else if ev.kind == bridge::EV_SCROLL {
            if ev.surface == bridge::SURF_BAR {
                if ev.delta > 0 { cycle_workspace(st, 1); }
                else if ev.delta < 0 { cycle_workspace(st, -1); }
            }
        }
    }

    bridge::wl_shutdown();
}
