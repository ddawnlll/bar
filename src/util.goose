namespace util;

fn in_rect(px: i32, py: i32, x: i32, y: i32, w: i32, h: i32) -> bool {
    return px >= x && px < x + w && py >= y && py < y + h;
}

fn to_lower(c: u8) -> u8 {
    if c >= 'A' && c <= 'Z' { return c + 32; }
    return c;
}

fn str_gt(a: const u8[:], b: const u8[:]) -> bool {
    let n = if a.len < b.len { a.len } else { b.len };
    for i in 0..n {
        let ca = to_lower(a[i]);
        let cb = to_lower(b[i]);
        if ca != cb { return ca > cb; }
    }
    return a.len > b.len;
}

fn contains_ci(hay: const u8[:], needle: const u8[:]) -> bool {
    if needle.len == 0 { return true; }
    if needle.len > hay.len { return false; }
    let lim = hay.len - needle.len + 1;
    for i in 0..lim {
        var ok = true;
        for j in 0..needle.len {
            if to_lower(hay[i + j]) != to_lower(needle[j]) {
                ok = false;
                break;
            }
        }
        if ok { return true; }
    }
    return false;
}

fn pad2(v: i32) -> u8[>..] {
    var out: u8[>..] = [];
    if v < 10 { format(out, "0", v); } else { format(out, v); }
    return out;
}

fn month_name(m: i32) -> const u8[:] {
    if m == 1 { return "January"; }
    if m == 2 { return "February"; }
    if m == 3 { return "March"; }
    if m == 4 { return "April"; }
    if m == 5 { return "May"; }
    if m == 6 { return "June"; }
    if m == 7 { return "July"; }
    if m == 8 { return "August"; }
    if m == 9 { return "September"; }
    if m == 10 { return "October"; }
    if m == 11 { return "November"; }
    if m == 12 { return "December"; }
    return "";
}

fn wday_short(w: i32) -> const u8[:] {
    if w == 0 { return "Sun"; }
    if w == 1 { return "Mon"; }
    if w == 2 { return "Tue"; }
    if w == 3 { return "Wed"; }
    if w == 4 { return "Thu"; }
    if w == 5 { return "Fri"; }
    return "Sat";
}

fn fmt_kb(kb: i64) -> u8[>..] {
    var out: u8[>..] = [];
    if kb >= 1048576 {
        let g10 = (kb * 10) / 1048576;
        format(out, g10 / 10, ".", g10 % 10, " GiB");
    } else if kb >= 1024 {
        format(out, kb / 1024, " MiB");
    } else {
        format(out, kb, " KiB");
    }
    return out;
}

fn fmt_rate(kbs: f64) -> u8[>..] {
    var out: u8[>..] = [];
    if kbs >= 1024.0 {
        let m10 = (kbs / 1024.0 * 10.0) as! i64;
        format(out, m10 / 10, ".", m10 % 10, " MB/s");
    } else {
        let k = kbs as! i64;
        format(out, k, " KB/s");
    }
    return out;
}

fn append_utf8(out: u8[..128]&, cp: u32) {
    if out.len + 3 >= 128 { return; }
    if cp < 0x80 {
        out.push(cp as! u8);
    } else if cp < 0x800 {
        out.push((0xC0 | (cp >> 6)) as! u8);
        out.push((0x80 | (cp & 0x3F)) as! u8);
    } else if cp < 0x10000 {
        out.push((0xE0 | (cp >> 12)) as! u8);
        out.push((0x80 | ((cp >> 6) & 0x3F)) as! u8);
        out.push((0x80 | (cp & 0x3F)) as! u8);
    }
}

fn pop_utf8(buf: u8[..128]&) {
    while buf.len > 0 {
        let b = buf[buf.len - 1];
        buf.pop();
        if (b & 0xC0) != 0x80 { break; }
    }
}
