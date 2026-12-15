# deskarium

A lightweight, native C + SDL3 + Wayland (`wlr-layer-shell`) dynamic desktop background simulating a closed pixel-art aquarium behind a pane of glass.

## Features

- **Closed-ecosystem simulation (dynamic virtual pixel tank)** — adapts to the exact aspect ratio of your window or monitor at a fixed pixel size (`120..640 × 90..420` virtual px, with carrying capacities scaling naturally to tank area); see [ECOLOGY.md](ECOLOGY.md) for a full breakdown of the chemistry, light attenuation, trophic interactions, and stability mechanics:
  - **2D water & substrate chemistry:** light attenuation with depth and duckweed shading, dissolved $\text{O}_2$, dissolved nutrients, organic detritus settling, suspended microalgae, and front-glass biofilm.
  - **Primary producers:** rooted *Vallisneria* ribbon grass and leafy stem plants (with visible roots pressed against the glass and $\text{O}_2$ pearling bubbles when bright), floating duckweed, suspended microalgae, and front-glass biofilm.
  - **Cleanup crew / decomposers:** detritus worms living in the substrate pores (mineralizing settled detritus back into plant nutrients and poking tails higher into the water when $\text{O}_2$ dips).
  - **Grazers & scavengers:** glass-crawling snails that visibly clear winding trails through glass algae and lay egg clutches, *Neocaridina*-style dwarf shrimp, and darting ostracods/copepods.
  - **Micro-predators (top trophic layer):** sessile *Hydra* polyps anchored on plant stems or glass, capturing passing zooplankton and budding when well-fed.
  - **Resilient recovery:** dormant resting stages (rhizomes/eggs/cysts) allow the tank to ebb, bloom, and naturally rebound rather than locking permanently empty.
- **Diurnal/seasonal solar & screen-brightness light blending:** combines real local time-of-day and seasonal solar elevation/photoperiod (`--lat`, `--solar-blend`) with `/sys/class/backlight/*/brightness`—sweeping underwater sunbeams from morning to dusk, warming dawn/dusk twilight, shifting into a serene moonlit indigo palette at night, and applying gentle $Q_{10}$ seasonal metabolic pacing.
- **Persistent human-readable state & sleep catch-up:** enabled by default in `--wallpaper` mode (`$XDG_STATE_HOME/deskarium/tank.state`, falling back to `~/.local/state/deskarium/tank.state`) and opt-in for windowed mode (`--persist` / `--state PATH`). Saves atomically every 5 minutes and on clean exit, and fast-forwards offline/suspended intervals through the real solar curve with the screen treated as off.
- **Two display backends:**
  - **SDL3 windowed mode** for interactive viewing, time-lapse fast-forward (`1×`–`300×`), and an optional pixel-art ecology HUD.
  - **Native Wayland wallpaper mode** (`--wallpaper`) using `wlr-layer-shell-unstable-v1` (`LAYER_BACKGROUND`) for River and other wlroots compositors, with crisp nearest-neighbor pixel scaling and low CPU usage (default 15 FPS).

## Building

Requires `gcc` (or `clang`), `make`, `pkg-config`, `wayland-scanner`, `sdl3`, `wayland-client`, and `wayland-protocols`.

```sh
make
```

## Usage

### Windowed mode (SDL3)
```sh
./deskarium
./deskarium --hud --pixel-size 4
```

Resizing the window dynamically resizes the aquarium in place (resampling chemistry/biofilm grids and remapping organisms with crisp square pixels and zero letterboxing).

**Windowed controls:**
- `H` / `Tab` — toggle ecology HUD
- `Space` — pause / resume
- `1` / `2` / `3` / `4` — simulation speed (`1×`, `10×`, `60×`, `300×`)
- `[` / `]` — adjust manual light override down / up
- `L` — return to automatic brightness + solar blending
- `,` / `.` — shift virtual clock `-1 h` / `+1 h`
- `S` — advance virtual season (`+30 days`)
- `C` — sync back to live system clock
- `-` / `=` — decrease / increase virtual pixel size (`2..10` px)
- `B` — boost glass biofilm visibility (debug)
- `R` — re-seed a fresh tank
- `Q` / `Esc` — quit

### River desktop wallpaper mode
```sh
./deskarium --wallpaper
./deskarium --wallpaper --fps 15 --pixel-size 6 --output eDP-1 --lat 45.0 --solar-blend 0.80
```

Persistence is on by default in `--wallpaper` mode (off by default in windowed mode so test runs don't overwrite your live tank):
```sh
# Inspect your live tank in a window (loads & saves the same state file)
./deskarium --hud --persist

# Start a fresh wallpaper tank (overwriting saved state)
./deskarium --wallpaper --reset

# Disable persistence or offline catch-up
./deskarium --wallpaper --no-save
./deskarium --wallpaper --no-catchup
```

In your River `init` script:
```sh
riverctl spawn "/home/jpco/git/deskarium/deskarium --wallpaper"
```

### Headless simulation & snapshot
```sh
./deskarium --headless-sim 14400 --seed 42 --snapshot tank.ppm
```
