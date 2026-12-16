# AGENTS.md

Guidance for coding agents working in `deskarium`—a native C11 freshwater ecosphere simulation and pixel-art desktop wallpaper (SDL3 windowed + Wayland `wlr-layer-shell`).

See `README.md` for user-facing usage and `ECOLOGY.md` for the conceptual ecological model.

## Build & Test

All builds compile with `-std=c11 -Wall -Wextra -Wpedantic` and should produce zero warnings.

```sh
make              # Build ./deskarium
make check        # Unit/invariant suite (tests/test_suite.c) + CLI checks (tests/test_cli.sh)
make check-asan   # test_suite under AddressSanitizer + UBSan
make test-eco     # Multi-seed, multi-season 24h ecological regression checks (tests/test_eco.c)
make test         # Quick 24h headless smoke run (--headless-sim 86400 --seed 42)
```

When to run what:
- Always run `make` and `make check`.
- Run `make check-asan` when modifying grids, entity arrays, `sim_resize`, or state loading/migration.
- Run `make test-eco` (plus longer headless runs below) for any simulation or ecological change.

## Headless Verification & Snapshots

Unit tests verify invariants and short-horizon stability, not emergent multi-day dynamics or visuals. Use headless mode to verify complex behaviors without a display:

```sh
# Multi-day seasonal trajectory (day 172 = summer, 355 = winter, 90 = spring)
./deskarium --headless-sim 259200 --seed 42 --day 172 --hour 6

# Perturbation / stress checks (e.g. blackout, small tank, host thermal/load overrides)
./deskarium --headless-sim 172800 --seed 42 --light 0.0
./deskarium --headless-sim 86400 --seed 42 --width 160 --height 120 --sim-temp 75 --sim-load 0.8

# Render a pixel-art snapshot for visual inspection (write to /tmp, not the repo root)
./deskarium --headless-sim 14400 --seed 42 --hud --snapshot /tmp/deskarium_check.ppm
```

Notes:
- Headless mode disables live host thermal/load/AC polling (`sysenv`), though `brightness_init()` still reads `/sys/class/backlight` once at startup unless `--light` is set. Fix `--seed`, `--day`, and `--hour` for comparable seasonal runs (keeping laptop backlight steady), or pass `--light` for strict determinism at constant irradiance.
- In telemetry output, check for diurnal `O2` swings (neither flat nor hypoxic), bounded `NH3`/`NO3` without steady drift, active populations + propagules (`prp`) remaining below `MAX_*` caps, and plausible stress/recovery trajectories across multiple seeds and seasons.
- `--headless-sim` calls `sim_step` (which delegates to `sim_step_coarse` with `max_substep=0.25s`), whereas `tests/test_eco.c` uses `max_substep=1.0s` and `state_catchup` uses `max_substep=2.0s`. Ecological changes must remain numerically stable and consistent across substeps up to `2.0s`.

## Approaching Ecological Changes

1. **Read `ECOLOGY.md` first.** Update it if your change alters modeled trophic pathways, guilds, dormancy mechanics, or documented simplifications.
2. **No artificial caps or magic respawners.** The `MAX_*` limits in `src/sim.h` exist strictly for memory safety. Population regulation must remain emergent (light, nutrients, space, crowding/interference, predation). Recovery after crashes must come from finite, cue-gated propagule banks or physiological dormancy—true local extinction under prolonged stress must remain possible.
3. **Respect timescale decoupling.** Organism life histories are compressed (minutes to hours) while solar/seasonal forcing runs on an uncompressed 24h/365d clock. Check overnight plant survival vs. multi-day darkness and propagule viability windows.
4. **Preserve determinism.** Always use `rng_*` from `Sim->rng_state` (`src/sim_internal.h`), never libc `rand()` or wall-clock time inside simulation code.
5. **Validate beyond 24 hours.** After `make test-eco` passes, verify multi-day/multi-season headless runs across several seeds (e.g., summer `172`, winter `355`, spring `90`) and stress regimes. For structural model changes, check the five diagnostics in `ECOLOGY.md` Section 8 (long-term N-budget drift, diurnal `O2` P:R balance, guild knockouts, pulse/press perturbations, and multi-season coexistence).

## Architecture & Cross-Cutting Invariants

- **Keep core headless:** `CORE_SRCS` in `Makefile` (`util`, `brightness`, `sysenv`, `light`, `sim_*`, `state`, `render`) must stay free of SDL3 and Wayland headers/APIs so `test_suite` and `test_eco` build and run headlessly. Display code belongs in `src/backends.c`, `src/backend_sdl.c`, `src/backend_wayland.c`, and `src/main.c`.
- **State persistence & migrations (`src/state.h`, `src/state.c`):** If you add or change serialized `Sim` or entity fields, update `state_save`/`state_load`, bump `DESKARIUM_STATE_VERSION` when changing the format, keep backward compatibility with older state versions (`v1..vN`), and update the roundtrip/migration tests in `tests/test_suite.c`.
- **Dynamic resize & invariants:** Any new spatial grid, entity field, or slot-index reference (like `Hydra.anchor_idx`) must survive `sim_resize` cleanly without OOB access or NaN/Inf, and should be validated in `assert_sim_invariants()` in `tests/test_suite.c`.
- **CLI & documentation sync:** Keep CLI options and keybindings synchronized across `print_usage()` in `src/main.c`, `docs/deskarium.1` (mdoc man page), `tests/test_cli.sh`, and `README.md` (when user-facing behavior changes).
- **Generated files & cleanliness:** Do not edit generated Wayland protocol sources under `build/proto/`, and avoid leaving temporary snapshots or state files in the repository tree.
