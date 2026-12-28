# Changelog

## Unreleased

- Add `bar mini`: a swaybar-style mini panel (20 px top bar, workspace numbers left, one status line right) that binds only `wayland-client` + `ext-workspace-v1` — no D-Bus, tray, audio, launcher or taskbar. Status (`RAM … avail | / … avail | Net down/up … | Layout … | date time`) is built in-process from `/proc` and `statvfs` with zero subprocesses, refreshing once per second and redrawing only on change. Segments, colours, height and font size are configurable via `mini_*` keys in `~/.config/bar/config` (`SIGUSR1` reloads live). Measured on sway 1.12: RSS 6.6 MiB, PSS 1.3 MiB, heap flat under workspace switching (unlike swaybar, whose heap grows ~48 KiB per workspace-focus event — see swaywm/sway#9572).
- Fix mini net rates stuck at `0 B/s`: mini refreshed on `got <= 0` poll returns, which arrive in bursts, and each burst re-sample within 50 ms clobbered the computed rates in `sys_io_sample`. Mini now refreshes only on `EV_TIMER`, and `sys_io_sample` keeps previous rates (and its baseline) when called again within 50 ms.
- Fix `wl_poll_event` spinning at 100% CPU after the compositor disconnects the client (e.g. sway reload destroying the old bar client): return `EV_CLOSE` on prepare-read failure and on `POLLHUP`/`POLLERR` so panel/mini/monitor exit cleanly instead of leaving a ghost process after reload.

## 0.1.3

- Eliminate periodic audio subprocesses: replace 5-second `wpctl` polling with a zero-dependency PipeWire/PulseAudio native Unix-socket monitor (`EV_AUDIO` in `c/sys_bridge.c` and `c/wl_bridge.c`), dropping idle wakeups by 43% (23 to 13 over 15 s) and child process CPU to 0.
- Granular D-Bus dispatch: `sys_dbus_dispatch()` returns a NetworkManager/BlueZ bitmask so only the changed subsystem refreshes.
- Dirty-region taskbar rasterization (`wl_begin_draw_clip` + `draw_bar_taskbar`), 64-entry text measurement cache (`0.127 s` vs `0.133 s` on 3,000-frame benchmark), lazy FreeType face loading, and adaptive 3rd-buffer SHM cleanup.
- Add `Makefile` `release` target (`-Os -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -Wl,--gc-sections -Wl,--as-needed -s`), shrinking the binary from 340,320 B (332.3 KiB) to 238,480 B (232.9 KiB).
- Lower 100 Hz title-churn panel CPU by 40% vs v0.1.2 (0.333% to 0.200% of one core) and achieve 0.000% idle CPU over 15 s.

## 0.1.2

- Add a bounded cache for FreeType glyph metrics and grayscale bitmaps in `c/wl_bridge.c`, cutting panel CPU under rapid window-title updates from 1.50% to 0.20–0.30% of one core on `labwc` (and 93% less CPU in the 3,000-frame offscreen text benchmark).
- Fix `EV_TIMER` starvation in `wl_poll_event` using a monotonic deadline so clock, memory, and battery updates fire reliably every 5 seconds even during continuous Wayland, D-Bus, or pointer activity.
- Poll default audio sink volume and mute state on the 5-second timer (`sys_audio_poll_sink`) so external volume changes update automatically without requiring `SIGUSR2`.

## 0.1.1

- Reduce panel and compositor work by coalescing redraw requests, ignoring window notifications that do not change taskbar content, and reporting only changed screen regions to Wayland.
- Skip commits for unchanged frames and retry when a shared-memory buffer becomes available instead of blocking on a compositor round trip.
- Limit title-only repaints to one per 50 ms without delaying focus, window-list changes, or input.
- Add `bar --version` to report the installed version.
