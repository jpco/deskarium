# deskarium

A lightweight, native C pixel-art desktop wallpaper that simulates a living, self-sustaining freshwater ecosphere ("jarrarium") behind your windows.

![deskarium living pixel-art freshwater ecosphere](docs/deskarium.gif)

Runs on Linux either as an **interactive SDL3 window** or as a **native Wayland background wallpaper** (`wlr-layer-shell`, e.g. River, Sway, Hyprland, and other wlroots compositors).

## Highlights

- **A real closed ecosystem, not a screensaver:** Stratified plants (*Rotala*, *Vallisneria*, *Cryptocoryne*, Java moss), drifting duckweed rafts, microalgae, glass biofilm, detritus worms, fingernail clams, snails, dwarf shrimp, microfauna, and *Hydra* interact over simulated light, oxygen, and Walstad nitrogen cycles. There are no artificial population caps or magic respawners—stability comes from real ecological feedbacks and finite resting stages, so local extinction is genuinely possible under prolonged stress.
- **Driven by the sun, seasons, and your screen:** Blends your local solar elevation, photoperiod, and drifting cloud cover with laptop backlight brightness (`/sys/class/backlight`), shifting from sweeping daytime sunbeams to moonlit indigo nights.
- **Subtly responsive to your machine:** Reads Linux CPU temperature, CPU load, and AC/battery power to gently influence water convection, surface ripples, metabolic pace, and wallpaper frame rate (`15 FPS` on AC, `8 FPS` on battery).
- **Persistent across reboots and sleep:** Automatically saves your wallpaper tank to `$XDG_STATE_HOME/deskarium/tank.state` (or `~/.local/state/deskarium/tank.state`) and fast-forwards offline intervals through the real solar cycle when you return.
- **Crisp at any aspect ratio:** Dynamically adapts virtual tank dimensions to your monitor or window with square nearest-neighbor pixels, zero letterboxing, and optional custom backdrop/water colors to match your desktop theme.

For a deep dive into the food web, biogeochemistry, dormancy strategies, and modeling tradeoffs, see [ECOLOGY.md](ECOLOGY.md).

## Quick Start

### Dependencies

Requires `gcc` (or `clang`), `make`, `pkg-config`, `wayland-scanner`, `sdl3`, `wayland-client`, and `wayland-protocols`.

### Build & Run

```sh
make
./deskarium              # Open in an interactive window (press H for the ecology HUD)
./deskarium --wallpaper  # Run as a persistent Wayland desktop background
```

## Usage

### Windowed mode (SDL3)

Windowed mode is ideal for exploring the ecosystem, fast-forwarding time, or inspecting your live wallpaper tank. Resizing the window smoothly resizes the tank in place.

```sh
./deskarium --hud --pixel-size 4
./deskarium --bg 2e3440                  # Match your desktop theme (auto-derives water)
./deskarium --bg dce8ee --water 7eb8c4   # Custom backdrop + custom water tint
```

| Keys | Action |
|---|---|
| `H` / `Tab` | Toggle ecology HUD |
| `Space` | Pause / resume |
| `1` `2` `3` `4` | Simulation speed (`1×`, `10×`, `60×`, `300×`) |
| `[` / `]` | Manual light override down / up (`L` restores auto solar + backlight) |
| `,` / `.` | Shift virtual clock `-1 h` / `+1 h` |
| `S` / `C` | Advance season `+30 days` / sync back to system clock |
| `-` / `=` | Adjust virtual pixel size (`2..10` px) |
| `B` | Highlight front-glass biofilm |
| `R` | Re-seed a fresh tank |
| `Q` / `Esc` | Quit |

### Wayland wallpaper mode

Uses `wlr-layer-shell-unstable-v1` (`LAYER_BACKGROUND`) with low CPU overhead:

```sh
./deskarium --wallpaper --output eDP-1 --lat 45.0 --pixel-size 6
```

To launch automatically on login (for example, in a River `init` script):

```sh
riverctl spawn "/path/to/deskarium --wallpaper"
```

### Persistence & tank care

State persistence is **on by default in `--wallpaper` mode** (saving every 5 minutes and on clean exit) and **off by default in windowed mode** so experiments won't overwrite your live tank.

```sh
./deskarium --hud --persist               # Inspect your live wallpaper tank in a window
./deskarium --wallpaper --reset           # Start over with a fresh seed
./deskarium --wallpaper --restock shrimp  # Reintroduce a locally extinct guild
./deskarium --wallpaper --no-save         # Run without loading or saving state
```

### Headless simulation & snapshots

Run fast headless telemetry or render a pixel-art `.ppm` snapshot without opening a display:

```sh
./deskarium --headless-sim 14400 --seed 42 --snapshot tank.ppm
make test                            # 24-hour headless simulation check
```

Run `./deskarium --help` or `man docs/deskarium.1` for the full option reference (or install both binary and man page with `sudo make install`).
