# Changelog

## 0.1.2

- Add a bounded cache for FreeType glyph metrics and grayscale bitmaps in `c/wl_bridge.c`, cutting panel CPU under rapid window-title updates from 1.50% to 0.20–0.30% of one core on `labwc` (and 93% less CPU in the 3,000-frame offscreen text benchmark).
- Fix `EV_TIMER` starvation in `wl_poll_event` using a monotonic deadline so clock, memory, and battery updates fire reliably every 5 seconds even during continuous Wayland, D-Bus, or pointer activity.
- Poll default audio sink volume and mute state on the 5-second timer (`sys_audio_poll_sink`) so external volume changes update automatically without requiring `SIGUSR2`.

## 0.1.1

- Reduce panel and compositor work by coalescing redraw requests, ignoring window notifications that do not change taskbar content, and reporting only changed screen regions to Wayland.
- Skip commits for unchanged frames and retry when a shared-memory buffer becomes available instead of blocking on a compositor round trip.
- Limit title-only repaints to one per 50 ms without delaying focus, window-list changes, or input.
- Add `bar --version` to report the installed version.
