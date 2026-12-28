# bar

A native Wayland desktop bar, activity monitor, and settings panel compiled into a single binary.

Written in Goose with a C interop layer over `wayland-client`, `freetype2`, `libpng`, `xkbcommon`, and `libdbus-1`. Renders directly into shared-memory ARGB32 buffers without Cairo, Pango, GTK, or Qt.

Website: <https://ddawnlll.github.io/bar/>

## Screenshots

### Panel (`bar`)

![bar running at the bottom of a 2560x1440 labwc desktop](docs/img/bar.png)

### Mini panel (`bar mini`)

![bar mini top strip on sway: workspace numbers on the left, RAM/disk/net/layout/clock status on the right](docs/img/mini.png)

The 24 px strip above is the full bar: workspace numbers left (focused highlighted), one right-aligned status line (`RAM … GiB avail | / … avail | Net down … up … | Layout … | date time`) built in-process from `/proc` with zero subprocesses.

### Activity Monitor (`bar monitor`)

![Activity Monitor showing CPU, memory, swap, disk, network IO, and process list](docs/img/monitor.png)

### Settings (`bar settings`)

![Settings window showing Display configuration for DP-1 at 2560x1440 165 Hz](docs/img/settings.png)

## Features

All three modes ship in one `bar` executable (~328 KB unstripped):

- **Panel (`bar`, `bar --top`)**
  - 34 px layer-shell panel anchored to the bottom or top edge (`LAYER_TOP`).
  - Searchable `.desktop` application launcher with 16x16 PNG icons (lazy-scanned on open, freed on close).
  - Workspace switcher (`ext-workspace-v1`) and running window taskbar (`wlr-foreign-toplevel-management-unstable-v1`, with app icons, left-click to focus/minimize, right-click to close).
  - Built-in system tray (`org.kde.StatusNotifierWatcher` and `org.freedesktop.StatusNotifierWatcher` on Session D-Bus) with SNI `IconPixmap` / `IconName` icons and native `com.canonical.dbusmenu` right-click popups anchored above the tray item.
  - Memory usage indicator (click to open `bar monitor`).
  - Audio volume and microphone popup (`wpctl` / PipeWire-WirePlumber) with mute toggles and default device switching.
  - Network and Bluetooth popup (System D-Bus + `nmcli` / `bluetoothctl`) with Wi-Fi scan/connect and Bluetooth scan/pair/connect.
  - Battery indicator (shown automatically when `/sys/class/power_supply/BAT*` is present).
  - Clock with interactive monthly calendar popup.
  - Power menu (Lock via `swaylock`, Logout, Suspend, Restart, Shutdown via `org.freedesktop.login1`).
- **Mini panel (`bar mini`)**
  - A deliberately tiny alternative panel for people who want a swaybar-style strip, not a desktop shell: 20 px top bar (configurable), workspace numbers on the left, and one right-aligned status line on the right (`RAM … GiB avail | / … avail | Net down … up … | Layout … | date time`).
  - No launcher, taskbar, tray, popups, D-Bus or audio — it binds only `wayland-client` + `ext-workspace-v1`, loads one mono font, and wakes once per second to re-read `/proc` (zero subprocesses, redraws only when the text changes).
  - Measured on Void Linux / sway 1.12 (nested headless): RSS 6.6 MiB, **PSS 1.3 MiB**, private dirty 0.7 MiB, and flat under 1 workspace switch/s for 120 s (heap unchanged); in a live 2560x1440 sway session at 24 px: PSS 1.77 MiB. By comparison swaybar (1.12) starts at PSS 3.0–3.8 MiB and its heap grows ~48 KiB per workspace-focus event, reaching 31 MiB RSS within 16 minutes of active use in our test (swaywm/sway#9572). Segments and colours are configured with `mini_*` keys in `~/.config/bar/config` (see Configuration); `SIGUSR1` reloads them live.
- **Activity Monitor (`bar monitor`)**
  - Live CPU and memory history graphs sampled from `/proc/stat` and `/proc/meminfo`.
  - Swap, disk read/write throughput (`/proc/diskstats`), and network RX/TX throughput (`/proc/net/dev`).
  - Filterable, sortable process table with `SIGTERM` and `SIGKILL` controls.
  - Zero background polling when closed.
- **Settings (`bar settings`)**
  - **Display**: lists outputs and modes via `wlr-output-management-unstable-v1`, applies resolution, refresh rate, and scale live, and writes `wlr-randr` lines to `~/.config/labwc/autostart`.
  - **Audio**: sink/source volume sliders, mute toggles, and default device selection.
  - **Network & BT**: Wi-Fi and Bluetooth controls.
  - **Input**: pointer acceleration, natural scroll, tap-to-click, keyboard layout, and shortcut viewer (`~/.config/labwc/rc.xml` and `~/.config/labwc/environment`).
  - **Appearance**: toggle app icons (`Show Icons` / `Text Only`), bar position (`Bottom` / `Top`), bar height (`30` / `34` / `38 px`), font size (`9` / `10` / `11 pt`), and wallpaper picker (`swaybg`).
  - **Themes**: 8 pre-defined themes (Tao Dark, Tao Parchment, Sumi Ink, Moss, Gruvbox Dark, Nord, Rose Pine, Catppuccin Mocha) with live color swatches, plus a custom theme editor saving to `~/.config/bar/themes/<name>.theme` and reloading live via `SIGUSR1`.
  - **Power**: screen lock and session power actions.

## Supported Wayland Compositors

Developed and tested on **labwc** (`0.20.3`, `wlroots 0.20.2`).

Any wlroots-based compositor implementing these Wayland protocols will run `bar`:

| Protocol | Used for |
| --- | --- |
| `wlr-layer-shell-unstable-v1` | Bar and popup surfaces |
| `xdg-shell` and `xdg-decoration-unstable-v1` | Activity Monitor and Settings windows |
| `wlr-foreign-toplevel-management-unstable-v1` | Taskbar window list, focus, minimize, close |
| `ext-workspace-v1` | Workspace switcher |
| `wlr-output-management-unstable-v1` | Display resolution, refresh rate, and scale in `bar settings` |
| `cursor-shape-v1` (with `tablet-unstable-v2`) | Pointer cursor reset on surface enter |

Config persistence in `bar settings` (Display, Input, Wallpaper) writes to `labwc` files (`~/.config/labwc/{rc.xml,environment,autostart}`). On other compositors (such as Sway, River, or Wayfire), the bar, popups, Activity Monitor, and live `wlr-output-management` switching work, while `labwc` file writers are no-ops unless those files exist.

## Dependencies

### Build

- [Goose](https://github.com/aardappel/goose) compiler (`goose`)
- C compiler (`cc` / `gcc` or `clang`)
- Development headers and libraries:
  - `wayland` (`libwayland-client`)
  - `freetype2` (`libfreetype`)
  - `libpng` (`libpng16`)
  - `libxkbcommon`
  - `dbus` (`libdbus-1`)

On Arch Linux / CachyOS:

```sh
sudo pacman -S wayland freetype2 libpng libxkbcommon dbus
```

Generated Wayland protocol sources live in `c/proto/` alongside the XML specs in `protocols/`, so `wayland-scanner` is only needed if you regenerate them.

### Runtime (optional per feature)

- Fonts: searches `/usr/share/fonts/TTF/IBMPlexSans-{Regular,Bold}.ttf` and `IBMPlexMono-Regular.ttf`, falling back to `DejaVuSans` / `NotoSans`.
- Audio controls: `wpctl` (WirePlumber / PipeWire).
- Wi-Fi connect/scan: `nmcli` (NetworkManager).
- Bluetooth scan/connect: `bluetoothctl` (BlueZ).
- Screen lock: `swaylock`.
- Wallpaper switching: `swaybg`.
- Display persistence on startup: `wlr-randr`.

## Build and Install

```sh
git clone https://github.com/ddawnlll/bar.git
cd bar
goose build bar.goose
install -Dm755 bar ~/.local/bin/bar
```

To regenerate Wayland protocol C bindings if you update any XML in `protocols/`:

```sh
for xml in protocols/*.xml; do
    base=$(basename "$xml" .xml)
    wayland-scanner client-header "$xml" "c/proto/${base}-client-protocol.h"
    wayland-scanner private-code "$xml" "c/proto/${base}-protocol.c"
done
```

## Usage

```sh
bar            # Start bottom panel (default)
bar --top      # Start panel anchored to the top edge
bar mini       # Start the mini panel (top edge by default; --bottom flips it)
bar monitor    # Open Activity Monitor window
bar settings   # Open Settings window
bar --help     # Print usage
```

### sway Integration (mini as swaybar replacement)

Sway `execvp`s `swaybar_command` as a single token and appends `-b <bar-id>` (which `bar` ignores), so point it at a one-line wrapper script:

```sh
#!/bin/sh
exec /home/you/.local/bin/bar mini "$@"
```

```ini
# ~/.config/sway/config
bar {
    swaybar_command /home/you/.local/bin/bar-mini
}
```

Then `swaymsg reload`. Mini draws its own strip (top by default) and ignores swaybar config/status commands; appearance lives in `~/.config/bar/config` (`mini_*` keys). On reload sway kills the old bar client and mini exits cleanly and respawns.

### labwc Integration

In `~/.config/labwc/autostart`:

```sh
bar >/dev/null 2>&1 &
```

To refresh the volume indicator immediately when pressing hardware media keys, send `SIGUSR2` from `~/.config/labwc/rc.xml`:

```xml
<keybind key="XF86AudioRaiseVolume">
  <action name="Execute" command="sh -c 'wpctl set-volume -l 1.5 @DEFAULT_AUDIO_SINK@ 5%+ && pkill -USR2 -x bar'" />
</keybind>
<keybind key="XF86AudioLowerVolume">
  <action name="Execute" command="sh -c 'wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%- && pkill -USR2 -x bar'" />
</keybind>
<keybind key="XF86AudioMute">
  <action name="Execute" command="sh -c 'wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle && pkill -USR2 -x bar'" />
</keybind>
```

### Configuration

`~/.config/bar/config` stores theme and appearance preferences:

```ini
theme=0
icons=1
position=bottom
height=34
font_size=10
```

Set `theme=custom:<name>` to load a custom theme from `~/.config/bar/themes/<name>.theme`. Send `SIGUSR1` (`pkill -USR1 -x bar`) to reload theme, icon, and font settings without restarting.

Mini mode (`bar mini`) ignores the panel theme and reads its own keys (all optional, defaults shown):

```ini
mini_height=20
mini_font_size=9
mini_workspaces=1
mini_ram=1
mini_disk=1
mini_net=1
mini_layout=1
mini_clock=1
mini_bg=323232
mini_fg=FFFFFF
mini_ws_bg=7AD8ED
mini_ws_fg=5C5C5C
mini_ws_active_bg=285577
mini_ws_active_fg=FFFFFF
```

Colours are `RRGGBB` or `RRGGBBAA` hex. `SIGUSR1` reloads colours, segments and font size live; height is fixed at startup.

## Measured Performance

Measured on CachyOS (Linux `7.3.6-3-cachyos`), `labwc 0.20.3` (`wlroots 0.20.2`), 2560x1440 display at 165 Hz, compiled with `goose v2026.4`.

| Metric | `bar` (panel) | `bar monitor` | `bar settings` |
| --- | --- | --- | --- |
| Binary size (release executable, v0.2.0) | 241 KiB (246,696 B) | same binary | same binary |
| RSS (`/proc/$PID/smaps_rollup`) | 10.3 MB | 10.8 MB | 12.1 MB |
| PSS (`/proc/$PID/smaps_rollup`) | 2.6 MB | 2.7 MB | 3.3 MB |
| Private dirty memory | 1.4 MB | 1.1 MB | 1.1 MB |
| Cold startup to D-Bus ready (median of 5 runs) | 3.5 ms | - | - |
| Idle CPU over 10 s (`/proc/$PID/stat`) | 0.1% (1 tick) | - | - |

Startup time was measured from `exec` until `org.kde.StatusNotifierWatcher` became owned on the session D-Bus (which runs after Wayland connection, FreeType font load, layer-shell surface creation, and system D-Bus setup). Individual runs: `3.5, 5.1, 3.5, 3.4, 3.6 ms`.

### `bar mini` vs `swaybar` (measured on Void Linux / sway 1.12)

Measured 2026-12-28 via `/proc/$PID/smaps_rollup` (mini in a nested headless sway at the default 20 px; swaybar live at 2560x1440). swaybar heap growth is from a controlled nested test (120 workspace switches at 1/s, linear fit R²=1.0000) — see swaywm/sway#9572.

| Metric | `bar mini` | `swaybar` 1.12 |
| --- | --- | --- |
| PSS (fresh) | 1.35 MiB (1.77 MiB in a live 24 px session) | 3.0–3.8 MiB |
| RSS (fresh) | 6.5 MiB | 12.9–13.5 MiB |
| Private dirty (fresh) | 0.71 MiB | 2.46 MiB |
| Heap growth per workspace switch | 0 (flat over 120 switches) | ~48 KiB/switch, unbounded (31 MiB RSS after ~16 min of active use) |
| Status updates | in-process `/proc` reads, 0 subprocesses | external `status_command` script (our test script forked ~10 helpers/s; persistent subtree PSS 0.42 MiB) |
| Threads | 1 | 2 |

## Architecture

```text
bar.goose                CLI entrypoint (bar | mini | monitor | settings)
bar.build                Goose C-interop build manifest
src/
  bridge.goose           Extern declarations for wl_bridge and sys_bridge
  mode_bar.goose         Panel layout, popups (launcher, audio, net/bt, calendar, power, tray)
  mode_mini.goose        Mini strip panel (workspaces + one status line, no D-Bus/tray/audio)
  mode_monitor.goose     Activity Monitor UI and process table
  mode_settings.goose    Settings UI (6 tabs)
  theme.goose            4 warm color palettes
  util.goose             Geometry and formatting helpers
c/
  wl_bridge.{h,c}        Wayland client, triple-buffered SHM surfaces, FreeType2 text, event loop
  sys_bridge.{h,c}       /proc & /sys readers, PipeWire/wpctl, System D-Bus, SNI + dbusmenu host, config writers
  proto/                 Generated Wayland protocol C bindings
protocols/               Wayland protocol XML definitions
```

The event loop blocks in a single `poll()` call over three file descriptors: the Wayland display socket, the System D-Bus connection (NetworkManager / BlueZ), and the Session D-Bus connection (StatusNotifierWatcher). Timers wake only on minute boundaries for the clock and every 5 seconds for memory/battery updates.

## Known Limitations

- **Single output**: the panel binds to the default compositor output (`wl_output = NULL`) rather than spawning one surface per monitor.
- **System tray**: decodes SNI `IconPixmap` and PNG `IconName` icons at 16x16; submenus deeper than one level in `com.canonical.dbusmenu` are not expanded.
- **Settings persistence**: Display, Input, and Wallpaper persistence targets `labwc` (`~/.config/labwc/`).
- **Font paths**: FreeType loads TTF files from fixed `/usr/share/fonts/TTF/` and `/usr/share/fonts/noto/` paths rather than querying Fontconfig (keeping RSS low).
- **CLI helpers**: Wi-Fi connection, Bluetooth pairing, and PipeWire volume changes shell out to `nmcli`, `bluetoothctl`, and `wpctl` on user action.

## Contributing

Bug reports and patches are welcome via GitHub issues and pull requests at <https://github.com/ddawnlll/bar>.

Please keep changes small, direct, and dependency-free:
- Avoid adding GUI toolkits, Cairo/Pango, or background daemons.
- Keep idle memory and wakeups low; test RSS via `/proc/$PID/smaps_rollup`.
- Test changes live on a Wayland compositor (`labwc` or another wlroots compositor) before opening a PR.

## License

MIT. See [LICENSE](LICENSE).
