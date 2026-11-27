import os;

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

extern fn wl_init(need_toplevel: bool, need_workspace: bool, need_output: bool) -> bool;
extern fn wl_shutdown();
extern fn wl_poll_event(ev: WlEvent&, timeout_ms: i32) -> i32;
extern fn wl_create_bar(height: i32, edge_top: i32) -> bool;
extern fn wl_get_width(surface: i32) -> i32;
extern fn wl_get_height(surface: i32) -> i32;
extern fn wl_begin_draw(surface: i32) -> bool;
extern fn wl_end_draw(surface: i32);
extern fn wl_set_color(rgba: u32);
extern fn wl_fill_rect(x: i32, y: i32, w: i32, h: i32);
extern fn wl_draw_text(text: const u8[:], x: i32, y: i32, max_w: i32, mono: i32, size_pt: i32, bold: bool, align: i32);

fn main() {
    let a = args();
    var edge_top: i32 = 0;
    for i in 1..a.len {
        if a[i] == "--top" { edge_top = 1; }
    }
    if !wl_init(false, false, false) {
        print("failed to connect to Wayland");
        exit(1);
    }
    if !wl_create_bar(34, edge_top) {
        print("failed to create layer-shell bar");
        wl_shutdown();
        exit(1);
    }
    var ev = default<WlEvent>();
    var running = true;
    while running {
        let got = wl_poll_event(ev, 5000);
        if got > 0 {
            if ev.kind == 8 { // EV_CLOSE
                running = false;
            } else if ev.kind == 1 { // EV_REDRAW
                if wl_begin_draw(0) {
                    let w = wl_get_width(0);
                    let h = wl_get_height(0);
                    wl_set_color(0x34312DFF);
                    wl_fill_rect(0, 0, w, h);
                    wl_set_color(0x534B3DFF);
                    wl_fill_rect(0, 0, w, 1);
                    wl_set_color(0xD8A657FF);
                    wl_draw_text("Apps", 12, 8, 0, 1, 11, false, 0);
                    wl_set_color(0xDCD7BAFF);
                    wl_draw_text("bar (Goose + Wayland PoC)", 80, 8, 0, 1, 11, false, 0);
                    wl_end_draw(0);
                }
            }
        }
    }
    wl_shutdown();
}
