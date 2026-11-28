# Changelog

## 0.1.1

- Reduce panel and compositor work by coalescing redraw requests, ignoring window notifications that do not change taskbar content, and reporting only changed screen regions to Wayland.
- Skip commits for unchanged frames and retry when a shared-memory buffer becomes available instead of blocking on a compositor round trip.
- Limit title-only repaints to one per 50 ms without delaying focus, window-list changes, or input.
- Add `bar --version` to report the installed version.
