# Deskarium Ecosystem Dynamics

This document describes the biological, physical, and chemical model implemented in `deskarium` (primarily in [src/sim.h](src/sim.h), [src/sim.c](src/sim.c), [src/brightness.c](src/brightness.c), and [src/light.c](src/light.c)).

The simulation is modeled after a **Walstad-style closed freshwater ecosphere ("jarrarium")** viewed in cross-section against the front pane of glass: light enters from above (blending real diurnal/seasonal solar cycles with your display brightness), fuels multiple competing primary producers, and cycles organic matter through grazers, scavengers, predators, and substrate decomposers back into dissolved plant nutrients.

---

## 1. Spatial Structure & Time Integration

The tank uses dynamic virtual pixel dimensions (`width × height`, clamped to `120..640 × 90..420`, default `320 × 180`) computed from the window or output resolution at a fixed physical pixel size (`--pixel-size`, default `4` windowed, `6` wallpaper) so pixels stay square with zero letterboxing or cropping. It is split vertically into three physical zones:

| Zone | Vertical extent | Ecological role |
|---|---|---|
| **Air gap** | `y < waterline_y` (~`7.8%` of height, `10..18 px`) | Atmospheric $\text{O}_2$ reservoir (`0.90`); receives incoming light; supports floating duckweed on the meniscus. |
| **Water column** | `waterline_y <= y < substrate_y[x]` | Dissolved $\text{O}_2$, nutrients, suspended microalgae, settling detritus, swimming fauna, plant stems, and the submerged front glass pane. |
| **Substrate** | `substrate_y[x] <= y < height` | Rolling sand/soil contour (bottom ~`18%` of tank height) with slow diffusion, rich organic detritus pockets, plant roots, and detritus worms. |

### Dual-grid representation & live resizing

Two dynamically allocated spatial grids couple the continuous environment to discrete individual organisms:

1. **Coarse chemistry & light grid (`ceil(width/8) × ceil(height/8)`, `8 × 8` px per cell):**
   Stores local `light`, dissolved oxygen (`o2`), dissolved plant-available nutrients (`nutrients`, representing lumped inorganic N/P), unmineralized organic matter (`detritus`), and suspended phytoplankton (`water_algae`).
2. **Fine front-glass biofilm grid (`ceil(width/4) × ceil(height/4)`, `4 × 4` px per cell):**
   Stores periphyton / glass-algae density (`biofilm ∈ [0, 1]`) growing directly on the front glass pane. Its higher resolution allows grazing snails to carve distinct, persistent clear trails across the glass.

When a window or display changes dimensions (or a saved state is loaded onto a differently shaped display), `sim_resize` bilinearly resamples both grids and the substrate contour, proportionally remaps all organisms into the new water column and substrate bounds, and adjusts soft carrying capacities with tank width (`width / 320` for rooted plants, duckweed, and worms) and area (`(width * height) / (320 * 180)` for snails, shrimp, microfauna, and *Hydra*).

### Fixed sub-stepping & seasonal thermal pacing

`sim_step(s, dt, ambient_light, season_temp)` subdivides any incoming time delta into sub-steps of at most `0.25 s`. This keeps diffusion, settling, and biological rate equations numerically stable whether running at `1×` real time, `300×` fast-forward in SDL mode, or multi-day headless soak runs.

All metabolic, growth, grazing, and decomposition steps scale by a mild $Q_{10}$-like seasonal thermal factor:
$$\text{bio\_scale} = 0.78 + 0.38 \cdot \text{season\_temp}$$
where `season_temp ∈ [0, 1]` lags the solar solstice by ~28 days (peaking in late July in the northern hemisphere, ~`0.78×` in cool winter water up to ~`1.16×` in warm summer water). Cooler winter metabolism naturally helps organisms weather shorter winter photoperiods without starving, while warmer summer water speeds up growth and nutrient cycling. Visual particle motion (`step_particles`) runs at unscaled `step` so bubbles and swaying stay smooth year-round.

In each sub-step, systems update in a deterministic causal order:
1. `step_environment` (light propagation, microbial decomposition, gas exchange, phytoplankton, diffusion/settling, glass biofilm)
2. `step_plants` (rooted plants + floating duckweed)
3. `step_worms` (substrate cleanup crew)
4. `step_snails` (egg incubation + glass grazing)
5. `step_shrimp` (scavenging & swimming)
6. `step_microfauna` (zooplankton grazing & darting)
7. `step_hydra` (ambush predation & budding)
8. `step_particles` ($\text{O}_2$ bubbles & drifting motes)

---

## 2. Energy Input: Diurnal/Seasonal Solar Cycle & Screen Brightness Blending

Light is the sole external energy input to the closed tank, combining an astronomical solar model ([src/light.c](src/light.c)) with the live backlight sensor ([src/brightness.c](src/brightness.c)).

### Astronomical solar position & seasonal cycle

Using local calendar time (or the virtual clock when fast-forwarding / overriding `--day` and `--hour`) and observer latitude $\phi$ (`--lat`, default `45.0° N`):
1. **Solar declination:**
   $$\delta = 23.44^\circ \cdot \sin\!\left(\frac{2\pi}{365}(\text{day\_frac} - 80)\right)$$
   giving zero declination around the March 21 equinox, $+23.44^\circ$ at the June 21 solstice, and $-23.44^\circ$ at the December 21 solstice.
2. **Solar elevation angle:** from hour angle $H = 15^\circ \cdot (\text{hour} - 12)$,
   $$\sin\alpha = \sin\phi\sin\delta + \cos\phi\cos\delta\cos H$$
3. **Solar irradiance (`solar_irradiance ∈ [0, 1]`):** Normalized against peak summer midday $\sin\alpha_{\max}$ at latitude $\phi$, ramped smoothly through civil twilight ($\alpha \in [-7^\circ, +8^\circ]$) with mild atmospheric scatter (`pow(direct_sun, 0.78)`). At `45° N`, summer noon reaches `1.00` over a ~15.4 h photoperiod, whereas winter noon peaks near `0.56` over an ~8.6 h photoperiod.
4. **Visual cues derived from solar geometry:**
   - `sun_slant = -0.42 * sin(H)`: angled underwater god-rays sweep smoothly from left (morning) through vertical (noon) to right (evening).
   - `twilight_warmth`: peaks near the horizon ($\alpha \in [-6^\circ, +18^\circ]$) to warm dawn/dusk light shafts, air glow, and surface meniscus.
   - `night_factor`: transitions smoothly to `1.0` below `-6°`, shifting the water into a serene deep indigo moonlit palette with gentle lunar waterline shimmer so the desktop remains legible at night.
   - `season_temp`: sinusoidal seasonal water warmth lagging the solstice by ~28 days (hemisphere-aware for negative latitudes).

### Blending screen brightness with the solar arc

1. Every `0.75 s`, `deskarium` reads `/sys/class/backlight/<device>/brightness` divided by `max_brightness` into `raw ∈ [0, 1]` (falling back to `0.65` if no backlight device exists), smoothed with a ~2-second exponential filter and lifted by `B = smoothed_raw^0.72`.
2. Two lighting curves are computed:
   - **Pure screen reference:** $L_{\text{screen}} = 0.18 + 0.82\,B$
   - **Solar + screen coupled curve:**
     $$L_{\text{solar+screen}} = 0.06 + 0.16\,B + \text{solar\_irradiance} \cdot (0.46 + 0.30\,B)$$
     At night (`solar_irradiance = 0`), light drops into a dim moonlit + gentle monitor-glow baseline (`0.06..0.22`), slowing photosynthesis overnight. During the day, solar altitude sets the seasonal envelope while screen brightness modulates room/canopy intensity.
3. Final irradiance blends the two via `w = --solar-blend` (default `0.80`; `0.0` = pure screen brightness, `1.0` = full diurnal+screen coupling):
   $$\text{ambient\_light} = (1 - w)\,L_{\text{screen}} + w\,L_{\text{solar+screen}}$$
   Manual `--light` or `[`/`]` overrides bypass solar blending so you can test fixed irradiance regimes directly.

### Vertical attenuation & shading

Within each `8 px`-wide column `gx`, light starts at `ambient_light` and attenuates downward:
1. **Floating duckweed canopy:** Each duckweed cluster in column `gx` adds `0.16 * size` to `surface_shade[gx]`, capped at `0.68`. Entering water light is `ambient_light * (1 - surface_shade[gx])`.
2. **Water & turbidity absorption:** Passing through each water cell attenuates light by:
   $$\text{atten} = 0.032 + 0.18 \cdot \text{water\_algae}$$
   Suspended algal blooms therefore self-shade deeper plants, creating real competition for light.
3. **Substrate penetration:** Inside substrate cells, light drops by `75%` per cell (`light *= 0.25`), confining photosynthesis to the water column and glass surface.

---

## 3. Food Web & Nutrient Cycle

```mermaid
flowchart TD
    L["Screen Brightness -> Light"] --> PLT["Rooted Plants"]
    L --> DW["Floating Duckweed"]
    L --> ALG["Suspended Microalgae"]
    L --> BIO["Glass Biofilm"]

    NUT["Dissolved Nutrients (N/P)"] --> PLT
    NUT --> DW
    NUT --> ALG
    NUT --> BIO

    PLT -- "leaf turnover / dieback" --> DET["Detritus (sinks to substrate)"]
    DW -- "mortality" --> DET
    ALG -- "sinking / decay" --> DET
    BIO -- "sloughing" --> DET

    BIO -- "grazed (clear trails)" --> SNL["Snails"]
    DET -- "scavenged" --> SHR["Dwarf Shrimp"]
    BIO -- "nibbled" --> SHR
    ALG -- "grazed" --> MIC["Ostracods & Copepods"]
    DET -- "grazed" --> MIC

    MIC -- "ambush predation" --> HYD["Hydra Polyps"]

    SNL -- "waste / mortality" --> DET
    SHR -- "waste / mortality" --> DET
    MIC -- "waste / mortality" --> DET
    HYD -- "mortality" --> DET

    DET -- "mineralization (uses O2)" --> MICR["Substrate & Water Microbes"]
    DET -- "accelerated mineralization" --> WRM["Detritus Worms"]
    MICR --> NUT
    WRM --> NUT
    SHR -- "excretion" --> NUT
    MIC -- "excretion" --> NUT
    HYD -- "excretion" --> NUT
```

Oxygen ($\text{O}_2$) runs in parallel across the same web:
- **Sources:** Photosynthesis from rooted plants (into mid-water, upper-water, and root-zone substrate), suspended microalgae, and glass biofilm, plus passive gas exchange at the waterline toward equilibrium `0.85`.
- **Sinks:** Plant respiration, microbial and worm decomposition of detritus, and animal respiration (snails, shrimp, microfauna, hydra).

---

## 4. Water & Substrate Chemistry (`step_environment`)

All grid values are clamped to bounded physiological ranges (`o2 ∈ [0.05, 1.4]`, `nutrients ∈ [0, 1.5]`, `detritus ∈ [0, 2.0]`, `water_algae ∈ [0.002, 1.0]`, `biofilm ∈ [0, 1.0]`).

### Microbial mineralization
In every non-air cell, implicit heterotrophic bacteria convert `detritus` into plant-available `nutrients`, slowed under hypoxia:
- $\text{o2\_factor} = 0.35 + 0.65 \cdot \text{clamp}(\text{o2} / 0.6, 0, 1)$
- Base rate: `0.0014 / s` in substrate, `0.0009 / s` in water
- Each unit mineralized adds `+0.90` to `nutrients` and consumes `-0.30` from `o2`.
- Substrate bacterial mineralization is intentionally slow enough that **detritus worms play a meaningful functional role** in recycling settled organic matter.

### Surface gas exchange
In water cells immediately below `WATERLINE_Y`, dissolved $\text{O}_2$ relaxes toward atmospheric equilibrium (`0.85`) at `0.065 / s`:
$$\Delta \text{o2} = (0.85 - \text{o2}) \cdot 0.065 \cdot dt$$
This acts as a realistic physical damper: supersaturated $\text{O}_2$ slowly off-gasses at the surface, and hypoxic water slowly re-aerates from the top down.

### Suspended microalgae (phytoplankton)
In water cells, suspended microalgae follow Monod nutrient limitation with logistic self-limiting growth:
- $n_{\text{lim}} = \frac{\text{nutrients}}{\text{nutrients} + 0.20}$
- $\text{growth} = 0.016 \cdot \text{light} \cdot n_{\text{lim}} \cdot (\text{water\_algae} + 0.014) \cdot (1 - \text{water\_algae}) \cdot dt$
- Nutrient uptake is `0.75 * growth` (capped by available nutrients); $\text{O}_2$ output is `+0.65 * growth`.
- Mortality/sinking decays algae at `(0.0040 + 0.0045 * water_algae) * water_algae * dt`, returning `80%` to `detritus`.
- Visually, `water_algae > 0.06` gradually tints the water column emerald-olive.

### Diffusion & gravity settling
Each sub-step computes 4-neighbor explicit diffusion on a double-buffered copy (`grid_tmp`):
- **Water diffusion coefficient:** `0.14 * dt` (for `o2` and `nutrients`; `0.7×` that rate for `water_algae`).
- **Substrate pore-water diffusion:** `0.03 * dt` (nearly `5×` slower, preserving local nutrient pockets and oxygen gradients inside the soil).
- **Gravity settling:** Water-column `detritus` settles downward into the cell below at `0.12 * dt` until it reaches the substrate surface, where it accumulates as a visible fluffy organic layer (`det_thick` in [src/render.c](src/render.c)).

### Front-glass biofilm (periphyton)
In each submerged cell of the `80 × 45` glass grid:
- $n_{\text{lim}} = \frac{\text{nutrients}}{\text{nutrients} + 0.14}, \quad l_{\text{lim}} = \frac{\text{light}}{\text{light} + 0.25}$
- $\text{grow} = 0.0125 \cdot l_{\text{lim}} \cdot n_{\text{lim}} \cdot (\text{biofilm} + 0.065) \cdot (1 - \text{biofilm}) \cdot dt$
- Natural sloughing scales quadratically: `0.0016 * biofilm^2 * dt`, returning organic flakes (`0.18 * slough`) into local water `detritus`.
- Growth removes `0.14 * grow` from local nutrients and releases `0.10 * grow` of $\text{O}_2$.

---

## 5. Trophic Guilds & Organism Mechanics

### 5.1 Primary Producers

#### Rooted Plants (`Plant`: *Vallisneria* ribbon grass & leafy stem plants)
- **Resource uptake:** Sample average light across the upper half of the stem (`0.45 * mid + 0.55 * top`) through a hyperbolic photosynthesis-irradiance (P-I) curve:
  $$l_{\text{curve}} = \frac{\text{light}}{\text{light} + 0.26}$$
  Pull nutrients predominantly from the substrate (`72%` root cell, `28%` mid-water cell) via Monod saturation (`K = 0.16`).
- **Photosynthesis vs. respiration:**
  - Gross rate: `0.0135 * l_curve * n_factor * dt` (nutrient uptake = `0.52 * photo`, throttled if local nutrients are insufficient).
  - Respiration scales with plant height: `(0.0021 + 0.0020 * height / 110) * dt`.
  - Releases $\text{O}_2$ into mid-water (`+0.55 * photo - 0.95 * resp`), upper water (`+0.38 * photo - 0.30 * resp`), and slightly oxygenates the root zone (`+0.22 * photo`) just like real rooted macrophytes, producing a smooth diurnal $\text{O}_2$ rise during daylight and gentle respiratory dip overnight.
- **Growth, shedding, and leaf turnover:**
  - Continuous minor leaf turnover feeds substrate detritus (`(0.0025 + 0.0025 * height / 110) * 0.85 * dt`), sustaining the benthic cleanup loop even in a healthy tank.
  - Above `energy > 0.52`, plants grow taller toward `max_height` (`72–118 px` for *Vallisneria*, `54–102 px` for stems) and recover `health`.
  - Below `energy < 0.26`, plants shrink, shift slightly olive/yellow in rendering, and shed dead leaf detritus into the water column. Below `height < 4.5 px`, the plant dies and deposits `+0.24` detritus into the root cell.
- **$\text{O}_2$ pearling:** When `actual_photo > 1.30 * resp`, `light > 0.42`, and `height > 18 px`, surplus oxygen accumulates in `pearling` and periodically spawns rising specular $\text{O}_2$ bubbles.
- **Propagation:** Healthy tall plants (`energy > 0.84`, `height > 34 px`) periodically send runners to nearby open substrate (`±26 px`, minimum spacing `7.5 px`, soft cap `26` plants).

#### Floating Duckweed (`Duckweed`)
- **Mechanics:** Drifts gently along the waterline, absorbs surface nutrients (`K = 0.20`), and experiences both hyperbolic light saturation (`K = 0.25`) and self-crowding (`crowd = 1 - clamp(1.25 * surface_shade, 0, 0.88)`).
- **Ecological role:** Competes with rooted plants for dissolved nutrients while casting dappled shade onto the water column below—naturally dampening excessive light. Divides when `energy > 0.85` (soft cap `28`).

---

### 5.2 Cleanup Crew / Decomposers

#### Detritus Worms (`Worm`: *Tubifex* / *Dero*-style)
- **Habitat & chemotaxis:** Live inside the substrate cross-section against the front glass and slowly creep horizontally up local substrate `detritus` gradients.
- **Hypoxic breathing behavior:** Just like real tubificid worms, their `emerge` fraction rises as overlying water $\text{O}_2$ drops:
  $$\text{target\_emerge} = \text{clamp}(0.18 + (0.78 - \text{o2}_{\text{water}}) \cdot 1.1, \; 0.08, \; 0.95)$$
  When oxygen is low, you visibly see more of their pink tails waving up out of the sand.
- **Nutrient recycling:** Consume up to `0.0045 * dt` of substrate `detritus`, converting `85%` directly back into substrate `nutrients` while using `0.25 * eat` of overlying $\text{O}_2$.
- **Lifecycle:** Reproduce when `energy > 0.84` (soft cap `22`); mortality returns `+0.08` detritus to substrate.

---

### 5.3 Primary Consumers (Grazers & Scavengers)

#### Glass-Grazing Snails (`Snail` & `EggClutch`)
- **Foraging & trail carving:** Crawl slowly across the submerged front glass (`1.3–2.1 px/s`, halved if `o2 < 0.25`), sampling 5 fan directions `7 px` ahead to steer smoothly toward denser glass `biofilm`. At their current `4×4` biofilm cell, they graze up to `0.24 * dt` directly to zero—leaving visible clear trails through the moss-tinted glass patina. Along the bottom (`y >= sub_y - 4`), they can also nibble substrate `detritus`.
- **Metabolism & growth:** Grow slowly in shell size (`0.65 -> 1.32`), consume $\text{O}_2$, and return `22%` of grazed material as sinking `detritus`. Metabolic stress nearly doubles under hypoxia (`o2 < 0.22`).
- **Reproduction:** Mature, well-fed snails (`energy > 0.82`, `size > 0.90`, `egg_timer <= 0`, soft cap `12`) deposit a translucent jelly `EggClutch` (`2–4` pearly eggs) onto the glass pane. Clutches incubate for `95–160 s` before hatching `1–2` baby snails (up to `14` active).

#### Dwarf Shrimp (`Shrimp`: *Neocaridina*-style)
- **Behavior:** Alternate between calm perched/walking foraging (`3.5–11 s` on the substrate or clinging to plant stems) and graceful mid-water gliding bursts (`1.8–5 s`).
- **Scavenging:** While perched/walking, pick at local water detritus (`0.008 * dt`), substrate surface detritus (`0.010 * dt`), and nearby biofilm (`0.018 * dt`). Excrete `30%` as dissolved `nutrients` and `25%` as `detritus`.
- **Sensitivity & breeding:** Swimming costs extra energy, and low oxygen (`o2 < 0.28`) imposes strong hypoxic stress (`+0.006 * dt`), mirroring real dwarf shrimp sensitivity. Breed only when `energy > 0.85` and `o2 > 0.45` (soft cap `10`).

#### Microfauna (`Microfauna`: Ostracods & Copepods)
- **Locomotion:** Two distinct swimming behaviors—**copepods** make jerky saltatory hops (`drag = 2.4`) while **ostracods** cruise in smooth tumbling arcs (`drag = 0.7`), both with slight gravity.
- **Filter/detritus grazing:** Graze suspended `water_algae` above a `0.005` refuge floor (`0.045 * avail_a * dt`) and fine water `detritus` (`0.020 * detritus * dt`), excreting `25%` nutrients and `20%` detritus.
- **Ecological role:** Rapidly respond to phytoplankton blooms (keeping water clear) while forming the prey base for *Hydra*. Reproduce when `energy > 0.80` (soft cap `56`).

---

### 5.4 Secondary Consumers (Top Trophic Layer)

#### *Hydra* Polyps (`Hydra`)
- **Attachment:** Sessile polyps anchored along host plant stems (swaying dynamically with their host plant) or directly on the glass if the host stem dies back.
- **Ambush predation:** When `energy < 0.94`, any `Microfauna` passing within `12.5 px` of the swaying tentacle crown is captured (`+0.36` energy), triggering a brief luminous green `digest_flash` in the renderer.
- **Metabolism & budding:** Very low resting metabolic cost (`0.00085 / s`, rising under hypoxia `o2 < 0.25`) allows polyps to wait patiently between captures. Polyp length visually scales with energy (`4.2–8.2 px`). Well-fed polyps (`energy > 0.86`, soft cap `9`) bud new polyps nearby.

---

## 6. Stability, Feedback Loops, and Dormant Recovery

Closed micro-ecosystems are prone to boom-and-bust extinction cascades. `deskarium` remains lively over indefinite desktop runtimes through two mechanisms:

### Natural negative feedbacks
1. **Light self-regulation:** High light + nutrients boost duckweed and phytoplankton, both of which shade deeper layers and draw down nutrients.
2. **Hyperbolic & Monod saturation:** Plants, duckweed, and biofilm saturate smoothly at high light/nutrients instead of exploding linearly.
3. **Proportional grazing with refuge floor:** Microfauna graze `water_algae` proportionally to concentration above `0.005`, preventing them from over-extracting energy from bare water.
4. **Surface $\text{O}_2$ buffering:** Waterline gas exchange prevents runaway supersaturation or complete asphyxiation.
5. **Hypoxic feedback on consumers:** If decomposition outstrips photosynthesis and $\text{O}_2$ drops below `0.22–0.28`, consumer metabolism rises and reproduction pauses until producers recover oxygen.

### Dormant resting-stage seed bank
Like real closed jars—where plant rhizomes, snail eggs, ostracod ephippia, and *Hydra* cysts lie dormant in substrate crevices—each guild maintains a recovery timer that ticks only if active count drops below a minimum threshold *and* environmental conditions are viable:

| Guild | Triggers when active `<` | Wait time | Environmental gate |
|---|---:|---:|---|
| Rooted plants | `6` | `35 s` | `ambient_light > 0.16` |
| Duckweed | `4` | `45 s` | `ambient_light > 0.20` |
| Detritus worms | `5` | `40 s` | Always viable in substrate |
| Snails | `3` | `55 s` | `avg_biofilm > 0.08` |
| Dwarf shrimp | `2` | `75 s` | `avg_o2 > 0.45` |
| Microfauna | `10` | `24 s` | Always viable (cysts/ephippia) |
| *Hydra* | `2` | `70 s` | `microfauna >= 14` |

---

## 7. Observed Diurnal & Seasonal Regimes

Running 24-hour headless simulations (`--seed 42`, `--lat 45.0`) across the winter and summer solstices demonstrates how the ecosystem breathes across day/night and seasons:

- **Pre-dawn night (`00:00–04:00`, `sun = 0.00`):** Low irradiance slows photosynthesis; dissolved `nutrients` climb toward `~0.50–0.55` as worms and microbes continue mineralizing detritus, `water_algae` clears to `~0.01`, and $\text{O}_2$ gently relaxes toward `~0.90–1.05` before sunrise.
- **Winter solstice noon (`DEC 21 12:00`, `sun = 0.56`, ~8.6 h day):** Moderate low-angle sunlight draws nutrients down to `~0.35`, with cooler winter `bio_scale` (~`0.82×`) keeping metabolism calm and balanced.
- **Summer solstice noon (`JUN 21 12:00`, `sun = 1.00`, ~15.4 h day):** Overhead sunbeams drive vigorous photosynthesis, $\text{O}_2$ saturation (`~1.28`), active pearling bubbles, deeper nutrient drawdown (`~0.30`), and slightly higher phytoplankton (`~0.03`) fueling oscillating *Hydra* populations.

You can inspect these transitions directly with:
```sh
# 24-hour winter vs. summer solstice telemetry
./deskarium --headless-sim 86400 --day 355 --hour 0 --seed 42
./deskarium --headless-sim 86400 --day 172 --hour 0 --seed 42

# Live interactive exploration (SDL3):
#   H = HUD, , / . = -1h / +1h, S = +30 days (season jump), C = live wall clock
#   3 / 4 = 60x / 300x speed, [ / ] = manual light override, L = auto brightness+solar
./deskarium --hud
```

---

### Offline & suspend catch-up

When persistence is enabled (default in `--wallpaper` mode, opt-in via `--persist` / `--state` in windowed mode), [src/state.c](src/state.c) saves the complete tank state atomically (`tmp` + `fsync` + `rename`) as a human-readable sectioned text file (`~56 KB`, ~450 lines) containing the substrate contour, pebbles, all four chemistry grid maps, the `80×45` glass biofilm map, and every active organism.

Across both reboots (`saved_unix` $\to$ `now`) and in-process system suspend/resume (detected when wall-clock time jumps $\ge 30\text{ s}$ between frames):
- `state_catchup` advances the tank across the missed interval (capped at `--max-catchup`, default `24 h`) in 60-second solar chunks using `sim_step_coarse(..., max_substep = 2.0f)` (~`0.7 s` real time for an 8-hour overnight sleep).
- During catch-up, the astronomical solar arc follows the actual elapsed wall-clock hours while display brightness is treated as `0.0` (screen off)—so overnight sleeps genuinely pass through dark hours and early-morning sunrise before you log back in.

---

## 8. Intentional Simplifications (and Future Directions)

To keep the simulation lightweight (<1% CPU as a background wallpaper) and legible in pixel art, the current model makes a few deliberate simplifications:
- **Lumped nutrients & implicit $\text{CO}_2$:** Nitrogen (ammonia $\to$ nitrite $\to$ nitrate) and phosphorus are combined into a single `nutrients` pool, and $\text{CO}_2$ is not tracked separately from light/$\text{O}_2$ balance.
- **Approximate mass conservation:** Organic fluxes are balanced by tuning rather than strict stoichiometric conservation of a single conserved N/C mass variable; individual soft population caps also bound maximum agent counts.

Natural next steps if you want to deepen the ecology later include splitting the nitrogen cycle (`ammonia -> nitrate`) so a newly seeded tank goes through a visible "cycling" phase, adding more aquatic plant/invertebrate species, or giving snail trails slower regrowth and finer resolution.
