# deskarium

A lightweight, native C + SDL3 + Wayland (`wlr-layer-shell`) dynamic desktop background simulating a closed pixel-art aquarium behind a pane of glass.

## Features

- **Closed-ecosystem simulation (dynamic virtual pixel tank)** — adapts to the exact aspect ratio of your window or monitor at a fixed pixel size (`120..640 × 90..420` virtual px, with carrying capacities scaling naturally to tank area); see [ECOLOGY.md](ECOLOGY.md) for a full breakdown of the chemistry, light attenuation, trophic interactions, and stability mechanics:
  - **2D water & substrate chemistry:** light attenuation with depth, drifting duckweed rafts, and overcast weather; dissolved $\text{O}_2$ with vertical convective overturn and a deep-soil anaerobic redox gradient; **three-stage Walstad nitrogen cycle (`detritus -> ammonia -> nitrate -> N2`)** via mineralization, lagged aerobic nitrification, and deep-soil anaerobic denitrification; occasional deep soil nutrient/gas bubbles; suspended microalgae; and a finer front-glass biofilm grid.
  - **Hardscape microhabitats (driftwood & river boulders):** procedurally generated per seed (scaling with tank width and persisted in tank state)—gnarled arching bogwood and faceted river boulders that exclude rooted stems on solid rock, host **epiphytic Java moss** on top of stones and branches, cast real shadow pockets beneath arches, grow rich driftwood/rock aufwuchs biofilm grazed by perched shrimp, provide shelter and *Hydra* anchor points, and leach a subtle warm amber blackwater tannin tint.
  - **Primary producers (stratified plant guilds):** four niche-differentiated aquatic flora across two vertical strata—sun-loving *Rotala* canopy stems (blushing coral-rose under bright overhead sun), mid-light *Vallisneria* ribbon grass, shade-tolerant foreground *Cryptocoryne* olive-bronze rosettes, and creeping benthic/epiphytic Java moss cushions—with species-specific light curves, root vs. water-column nutrient uptake, $\text{O}_2$ pearling, natural senescence, and seasonal succession, plus cohesive drifting duckweed rafts (which scrub surface nutrients, locally dampen air–water $\text{O}_2$ exchange, and host root-grazing snails, upside-down foraging shrimp, and hanging *Hydra* polyps), suspended microalgae, and glass biofilm.
  - **Cleanup crew, filter-feeders, grazers & micro-predators:** detritus worms, half-buried **fingernail clams (*Sphaeriidae*)** with extending twin filtering siphons (bridging pelagic algal blooms to benthic detritus, brooding live juveniles, and clamping shut in clear/stressed water), glass-grazing snails (with shell-retracted estivation, egg clutches, and tiny hatchlings), ammonia-sensitive dwarf shrimp (with plant-cover hiding, visible golden berried eggs, and juveniles $\to$ adults), darting ostracods/copepods, and sessile *Hydra* polyps—all with finite lifespans, **zero artificial soft population caps**, and **zero infinite magic spawners** (resilience comes from real, finite, visibly rendered resting stages and behavioral dormancy, so true local extinction is possible under prolonged extreme stress).
- **Diurnal/seasonal solar & screen-brightness light blending:** combines real local time-of-day and seasonal solar elevation/photoperiod (`--lat`, `--solar-blend`) with `/sys/class/backlight/*/brightness`—sweeping underwater sunbeams from morning to dusk, warming dawn/dusk twilight, shifting into a serene moonlit indigo palette at night, and applying gentle $Q_{10}$ seasonal metabolic pacing.
- **Host computing-environment sensors (`SysEnv`):** automatically polls Linux CPU package temperature (`hwmon` / `thermal_zone`), aggregate CPU load (`/proc/stat`), and AC/battery power state (`/sys/class/power_supply/`):
  - **CPU heat (`35–85 °C`, ~45 s water thermal inertia):** gently warms $Q_{10}$ metabolism, drives internal thermal convection (stronger water mixing, livelier duckweed eddies, plant sway, and sediment outgassing).
  - **CPU load (~5 s smoothing):** agitates the waterline meniscus (stronger surface ripples & faster $\text{O}_2$ gas exchange), drifts water motes, and makes shrimp slightly livelier under sustained load vs. calm glassy stillness at idle.
  - **AC vs. battery:** automatically scales `--wallpaper` from `15 FPS` on AC down to `8 FPS` on battery (unless `--fps` is pinned) and subtly dims the indoor desk-lamp glow toward natural window light when unplugged. Disable with `--no-sys-sensors` or test regimes with `--sim-temp`, `--sim-load`, and `--sim-battery`.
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
./deskarium --bg 2e3440                    # Theme-matched backdrop (auto-derives water)
./deskarium --bg dce8ee --water 7eb8c4     # Frosted backlit tank + custom water tint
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

# Manually restock a guild that went locally extinct in a persistent tank
./deskarium --wallpaper --restock shrimp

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
