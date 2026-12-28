import os;
import src.mode_bar;
import src.mode_mini;
import src.mode_monitor;
import src.mode_settings;

let VERSION = "0.1.3";

fn main() {
    let a = args();
    var mode: i32 = 0; // 0=bar, 1=monitor, 2=settings, 3=mini
    var edge_top: i32 = 0;
    var mini_bottom: bool = false;

    for i in 1..a.len {
        if a[i] == "monitor" {
            mode = 1;
        } else if a[i] == "settings" {
            mode = 2;
        } else if a[i] == "mini" || a[i] == "--mini" {
            mode = 3;
        } else if a[i] == "--top" {
            edge_top = 1;
            mini_bottom = false;
        } else if a[i] == "--bottom" {
            mini_bottom = true;
        } else if a[i] == "-V" || a[i] == "--version" {
            print(VERSION);
            exit(0);
        } else if a[i] == "-h" || a[i] == "--help" {
            print("usage: bar [monitor | settings | mini] [--top | --bottom] [--version]");
            exit(0);
        }
    }

    if mode == 1 {
        mode_monitor::run();
    } else if mode == 2 {
        mode_settings::run();
    } else if mode == 3 {
        // Mini defaults to the top edge (like swaybar); --bottom flips it.
        mode_mini::run(if mini_bottom { 0 } else { 1 });
    } else {
        mode_bar::run(edge_top);
    }
}
