namespace theme;

import src.bridge;

let PRESET_COUNT: i32 = 8;

struct Theme {
    bg: u32,
    bg_alt: u32,
    surface: u32,
    hover: u32,
    border: u32,
    fg: u32,
    fg_bright: u32,
    fg_muted: u32,
    accent: u32,
    accent_fg: u32,
    launcher: u32,
    ok: u32,
    warn: u32,
    err: u32,
    info: u32,
}

fn get_theme(id: i32) -> Theme {
    if id == 1 {
        // Tao Parchment
        return Theme {
            bg: 0xDCD7BAFF, bg_alt: 0xD2CCB0FF, surface: 0xE5E0C7FF, hover: 0xC4B28AFF, border: 0x706450FF,
            fg: 0x252320FF, fg_bright: 0x161412FF, fg_muted: 0x5A5245FF, accent: 0x79501DFF, accent_fg: 0xF4EADAFF,
            launcher: 0x79501DFF, ok: 0x4E6839FF, warn: 0x8F5E15FF, err: 0x9E3D37FF, info: 0x3D5E6EFF,
        };
    } else if id == 2 {
        // Sumi Ink
        return Theme {
            bg: 0x252320FF, bg_alt: 0x1E1C1AFF, surface: 0x302D29FF, hover: 0x413C35FF, border: 0x4E473BFF,
            fg: 0xDCD7BAFF, fg_bright: 0xF4EADAFF, fg_muted: 0x8B8276FF, accent: 0xC4B28AFF, accent_fg: 0x252320FF,
            launcher: 0xD8A657FF, ok: 0xA3B18AFF, warn: 0xD8A657FF, err: 0xC4746EFF, info: 0x8BA4B0FF,
        };
    } else if id == 3 {
        // Moss
        return Theme {
            bg: 0x2C3029FF, bg_alt: 0x242821FF, surface: 0x363B32FF, hover: 0x464D40FF, border: 0x555E4EFF,
            fg: 0xDCD7BAFF, fg_bright: 0xF4EADAFF, fg_muted: 0x8D9485FF, accent: 0xA3B18AFF, accent_fg: 0x20241DFF,
            launcher: 0xD8A657FF, ok: 0xA3B18AFF, warn: 0xD8A657FF, err: 0xC4746EFF, info: 0x9CB6AFFF,
        };
    } else if id == 4 {
        // Gruvbox Dark
        return Theme {
            bg: 0x282828FF, bg_alt: 0x1D2021FF, surface: 0x3C3836FF, hover: 0x504945FF, border: 0x665C54FF,
            fg: 0xEBDBB2FF, fg_bright: 0xFBF1C7FF, fg_muted: 0xA89984FF, accent: 0xD79921FF, accent_fg: 0x282828FF,
            launcher: 0xFE8019FF, ok: 0xB8BB26FF, warn: 0xFABD2FFF, err: 0xFB4934FF, info: 0x83A598FF,
        };
    } else if id == 5 {
        // Nord
        return Theme {
            bg: 0x2E3440FF, bg_alt: 0x242933FF, surface: 0x3B4252FF, hover: 0x434C5EFF, border: 0x4C566AFF,
            fg: 0xD8DEE9FF, fg_bright: 0xECEFF4FF, fg_muted: 0x8892A4FF, accent: 0x88C0D0FF, accent_fg: 0x2E3440FF,
            launcher: 0xEBCB8BFF, ok: 0xA3BE8CFF, warn: 0xEBCB8BFF, err: 0xBF616AFF, info: 0x81A1C1FF,
        };
    } else if id == 6 {
        // Rose Pine
        return Theme {
            bg: 0x191724FF, bg_alt: 0x1F1D2EFF, surface: 0x26233AFF, hover: 0x312E46FF, border: 0x403D52FF,
            fg: 0xE0DEF4FF, fg_bright: 0xF5F3FFFF, fg_muted: 0x908CAAFF, accent: 0xEBBCBAFF, accent_fg: 0x191724FF,
            launcher: 0xF6C177FF, ok: 0x9CCFD8FF, warn: 0xF6C177FF, err: 0xEB6F92FF, info: 0xC4A7E7FF,
        };
    } else if id == 7 {
        // Catppuccin Mocha
        return Theme {
            bg: 0x1E1E2EFF, bg_alt: 0x181825FF, surface: 0x313244FF, hover: 0x45475AFF, border: 0x585B70FF,
            fg: 0xCDD6F4FF, fg_bright: 0xF5E0DCFF, fg_muted: 0xA6ADC8FF, accent: 0xCBA6F7FF, accent_fg: 0x1E1E2EFF,
            launcher: 0xF9E2AFFF, ok: 0xA6E3A1FF, warn: 0xF9E2AFFF, err: 0xF38BA8FF, info: 0x89B4FAFF,
        };
    }
    // 0: Tao Dark (default)
    return Theme {
        bg: 0x34312DFF, bg_alt: 0x2B2825FF, surface: 0x3E3A35FF, hover: 0x4B453BFF, border: 0x534B3DFF,
        fg: 0xDCD7BAFF, fg_bright: 0xF4EADAFF, fg_muted: 0x8B8276FF, accent: 0xC4B28AFF, accent_fg: 0x252320FF,
        launcher: 0xD8A657FF, ok: 0xA3B18AFF, warn: 0xD8A657FF, err: 0xC4746EFF, info: 0x8BA4B0FF,
    };
}

fn theme_name(id: i32) -> const u8[:] {
    if id == 1 { return "Tao Parchment"; }
    if id == 2 { return "Sumi Ink"; }
    if id == 3 { return "Moss"; }
    if id == 4 { return "Gruvbox Dark"; }
    if id == 5 { return "Nord"; }
    if id == 6 { return "Rose Pine"; }
    if id == 7 { return "Catppuccin Mocha"; }
    return "Tao Dark";
}

fn get_custom_theme(idx: i32) -> Theme {
    return Theme {
        bg: bridge::sys_theme_custom_color(idx, 0),
        bg_alt: bridge::sys_theme_custom_color(idx, 1),
        surface: bridge::sys_theme_custom_color(idx, 2),
        hover: bridge::sys_theme_custom_color(idx, 3),
        border: bridge::sys_theme_custom_color(idx, 4),
        fg: bridge::sys_theme_custom_color(idx, 5),
        fg_bright: bridge::sys_theme_custom_color(idx, 6),
        fg_muted: bridge::sys_theme_custom_color(idx, 7),
        accent: bridge::sys_theme_custom_color(idx, 8),
        accent_fg: bridge::sys_theme_custom_color(idx, 9),
        launcher: bridge::sys_theme_custom_color(idx, 10),
        ok: bridge::sys_theme_custom_color(idx, 11),
        warn: bridge::sys_theme_custom_color(idx, 12),
        err: bridge::sys_theme_custom_color(idx, 13),
        info: bridge::sys_theme_custom_color(idx, 14),
    };
}

fn load_active_theme() -> Theme {
    let tid = bridge::sys_cfg_read_theme();
    if tid >= 0 {
        return get_theme(tid);
    }
    bridge::sys_theme_scan();
    let act = bridge::cstr(bridge::sys_theme_active_custom());
    let n = bridge::sys_theme_custom_count();
    for i: i32 in 0..n {
        let nm = bridge::cstr(bridge::sys_theme_custom_name(i));
        if nm == act {
            return get_custom_theme(i);
        }
    }
    return get_theme(0);
}
