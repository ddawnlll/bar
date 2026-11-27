namespace theme;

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
        // Tao Parchment (matches fuzzel/mako/Tao titlebars)
        return Theme {
            bg: 0xDCD7BAFF,
            bg_alt: 0xD2CCB0FF,
            surface: 0xE5E0C7FF,
            hover: 0xC4B28AFF,
            border: 0x706450FF,
            fg: 0x252320FF,
            fg_bright: 0x161412FF,
            fg_muted: 0x5A5245FF,
            accent: 0x79501DFF,
            accent_fg: 0xF4EADAFF,
            launcher: 0x79501DFF,
            ok: 0x4E6839FF,
            warn: 0x8F5E15FF,
            err: 0x9E3D37FF,
            info: 0x3D5E6EFF,
        };
    } else if id == 2 {
        // Sumi Ink (deeper warm ink)
        return Theme {
            bg: 0x252320FF,
            bg_alt: 0x1E1C1AFF,
            surface: 0x302D29FF,
            hover: 0x413C35FF,
            border: 0x4E473BFF,
            fg: 0xDCD7BAFF,
            fg_bright: 0xF4EADAFF,
            fg_muted: 0x8B8276FF,
            accent: 0xC4B28AFF,
            accent_fg: 0x252320FF,
            launcher: 0xD8A657FF,
            ok: 0xA3B18AFF,
            warn: 0xD8A657FF,
            err: 0xC4746EFF,
            info: 0x8BA4B0FF,
        };
    } else if id == 3 {
        // Moss (warm forest olive)
        return Theme {
            bg: 0x2C3029FF,
            bg_alt: 0x242821FF,
            surface: 0x363B32FF,
            hover: 0x464D40FF,
            border: 0x555E4EFF,
            fg: 0xDCD7BAFF,
            fg_bright: 0xF4EADAFF,
            fg_muted: 0x8D9485FF,
            accent: 0xA3B18AFF,
            accent_fg: 0x20241DFF,
            launcher: 0xD8A657FF,
            ok: 0xA3B18AFF,
            warn: 0xD8A657FF,
            err: 0xC4746EFF,
            info: 0x9CB6AFFF,
        };
    }
    // 0: Tao Dark (default — exact existing sfwbar/foot/swaylock palette)
    return Theme {
        bg: 0x34312DFF,
        bg_alt: 0x2B2825FF,
        surface: 0x3E3A35FF,
        hover: 0x4B453BFF,
        border: 0x534B3DFF,
        fg: 0xDCD7BAFF,
        fg_bright: 0xF4EADAFF,
        fg_muted: 0x8B8276FF,
        accent: 0xC4B28AFF,
        accent_fg: 0x252320FF,
        launcher: 0xD8A657FF,
        ok: 0xA3B18AFF,
        warn: 0xD8A657FF,
        err: 0xC4746EFF,
        info: 0x8BA4B0FF,
    };
}

fn theme_name(id: i32) -> const u8[:] {
    if id == 1 { return "Tao Parchment"; }
    if id == 2 { return "Sumi Ink"; }
    if id == 3 { return "Moss"; }
    return "Tao Dark";
}
