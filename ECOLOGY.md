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
   Stores local `light`, dissolved oxygen (`o2`), **ammonia (`ammonia`)**, **nitrate (`nitrate`)**, slow-adapting **nitrifying bacteria (`nitrifiers`)**, unmineralized organic matter (`detritus`), and suspended phytoplankton (`water_algae`).
2. **Fine front-glass biofilm grid (`ceil(width/4) × ceil(height/4)`, `4 × 4` px per cell):**
   Stores periphyton / glass-algae density (`biofilm ∈ [0, 1]`) growing directly on the front glass pane. Its higher resolution allows grazing snails to carve distinct, persistent clear trails across the glass.

When a window or display changes dimensions (or a saved state is loaded onto a differently shaped display), `sim_resize` bilinearly resamples both grids and the substrate contour and proportionally remaps all organisms into the new water column and substrate bounds. Population sizes themselves are **not** artificially soft-capped—instead, tank width, water volume, and surface area naturally set emergent carrying capacities through physical spacing (for rooted runners and monolayer duckweed), nutrient budgets, glass biofilm area, and predator-prey encounters.

### Fixed sub-stepping & seasonal thermal pacing

`sim_step(s, dt, ambient_light, season_temp)` subdivides any incoming time delta into sub-steps of at most `0.25 s`. This keeps diffusion, settling, and biological rate equations numerically stable whether running at `1×` real time, `300×` fast-forward in SDL mode, or multi-day headless soak runs.

All metabolic, growth, grazing, and decomposition steps scale by a mild $Q_{10}$-like thermal factor combining the lagged seasonal water temperature with smoothed host CPU heat (`env_heat ∈ [0, 1]` mapped from `35–85 °C` with ~`45 s` water thermal inertia via [src/sysenv.c](src/sysenv.c)):
$$\text{bio\_scale} = 0.78 + 0.38 \cdot \text{clamp}(\text{season\_temp} + 0.25 \cdot \text{env\_heat},\; 0,\; 1.25)$$
where `season_temp ∈ [0, 1]` lags the solar solstice by ~28 days (peaking in late July in the northern hemisphere, ~`0.78×` in cool idle winter water up to ~`1.25×` in warm summer water beside a hot CPU). Host CPU thermal state (`env_heat`) also gently drives open-water thermal convection (`diff_water` `0.18 -> 0.24`), duckweed eddies, plant sway, mote drift, and deep sediment outgassing frequency, while smoothed CPU load (`env_agitation ∈ [0, 1]` from `/proc/stat`) agitates waterline meniscus ripples and surface $\text{O}_2$ gas exchange (`0.065 -> 0.11 / s`). On battery power (`/sys/class/power_supply/`), the indoor desk-lamp screen-glow floor dims subtly (`0.72×`) toward natural window light and wallpaper mode steps down to `8 FPS`. Visual particle motion (`step_particles`) runs at unscaled `step` so bubbles and swaying stay smooth year-round.

In each sub-step, systems update in a deterministic causal order:
1. `step_environment` (light propagation, microbial decomposition, gas exchange, phytoplankton, diffusion/settling, glass biofilm)
2. `step_plants` (rooted plants + floating duckweed)
3. `step_worms` (substrate cleanup crew)
4. `step_snails` (egg incubation + glass grazing & estivation)
5. `step_shrimp` (scavenging, hiding refuge, berried egg carriage & swimming)
6. `step_microfauna` (zooplankton grazing & darting)
7. `step_hydra` (ambush predation & budding)
8. `step_propagules` (gravity settling, buoyant turion ascent, viability decay, & local cue germination)
9. `step_particles` ($\text{O}_2$ bubbles & drifting motes)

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
3. **Solar irradiance (`solar_irradiance ∈ [0, 1]`):** Normalized against peak summer midday $\sin\alpha_{\max}$ at latitude $\phi$, ramped smoothly through civil twilight ($\alpha \in [-7^\circ, +8^\circ]$) with mild atmospheric scatter (`pow(direct_sun, 0.78)`), and modulated by **slow stochastic weather cloudiness** (`weather_cloud ∈ [0.0, 0.75]`):
   $$\text{solar\_irradiance} = \text{clear\_irr} \cdot (1 - 0.62 \cdot \text{weather\_cloud})$$
   Every `30–120 min` of simulated time, the tank selects a new cloudiness target (skewed toward clear/partly-cloudy with occasional overcast spells) and drifts smoothly toward it, softening god-rays and nudging the ecosystem organically across days.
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

## 3. Food Web & Two-Stage Nitrogen Cycle

```mermaid
flowchart TD
    L["Screen Brightness + Solar + Weather"] --> PLT["Rooted Plants (prefer NO3)"]
    L --> DW["Duckweed Rafts (love NH3+NO3)"]
    L --> ALG["Suspended Microalgae (love NH3)"]
    L --> BIO["Glass Biofilm (love NH3+NO3)"]

    DET["Detritus (sinks + soil pockets)"] -- "mineralization + worms" --> NH3["Ammonia (NH3/NH4+)"]
    NH3 -- "lagged aerobic nitrifiers (uses O2)" --> NO3["Nitrate (NO3-)"]

    NH3 --> ALG
    NH3 --> DW
    NH3 --> BIO
    NO3 --> PLT
    NO3 --> DW
    NO3 --> ALG
    NO3 --> BIO

    PLT -- "senescence collapse / leaf litter" --> DET
    DW -- "aging / dieback" --> DET
    ALG -- "sinking / decay" --> DET
    BIO -- "sloughing" --> DET

    BIO -- "grazed (clear trails)" --> SNL["Snails + Egg Clutches"]
    DET -- "scavenged" --> SHR["Dwarf Shrimp (NH3-sensitive)"]
    BIO -- "nibbled" --> SHR
    ALG -- "grazed" --> MIC["Ostracods & Copepods"]
    DET -- "grazed" --> MIC

    MIC -- "ambush predation" --> HYD["Hydra Polyps"]

    SNL -- "excretion / mortality" --> NH3
    SNL --> DET
    SHR -- "excretion / mortality" --> NH3
    SHR --> DET
    MIC -- "excretion / mortality" --> NH3
    MIC --> DET
    HYD -- "excretion / mortality" --> NH3
    HYD --> DET
    WRM["Detritus Worms"] -- "accelerated breakdown" --> NH3
    DET --> WRM
```

---

## 4. Water & Substrate Chemistry (`step_environment`)

All grid values are clamped to bounded physiological ranges (`o2 ∈ [0.05, 1.4]`, `ammonia ∈ [0, 1.5]`, `nitrate ∈ [0, 1.5]`, `nitrifiers ∈ [0.10, 1.0]`, `detritus ∈ [0, 2.0]`, `water_algae ∈ [0.002, 1.0]`, `biofilm ∈ [0, 1.0]`).

### Three-stage Walstad nitrogen cycle (`detritus -> ammonia -> nitrate -> N2`)
1. **Stage 1 — Heterotrophic mineralization (`detritus -> ammonia`):**
   Microbes (`0.0014/s` in substrate, `0.0009/s` in water, scaled by $\text{O}_2$, `98%` stoichiometric N conservation) and **detritus worms** convert settled `detritus` into `ammonia` (`NH3/NH4+`) while consuming $\text{O}_2$. Detritivores and grazers return ~`84–90%` of ingested nitrogen immediately as dissolved `ammonia` and fecal `detritus` (with the remainder returning upon death), keeping the closed nutrient loop mass-balanced.
2. **Stage 2 — Lagged aerobic nitrification (`ammonia -> nitrate`):**
   Nitrifying bacteria (`nitrifiers`, `0.032/s` in the oxygenated upper sand cap, `0.016/s` in water, smooth $\text{O}_2$ ramp above `0.08`, floor `0.18`) oxidize `ammonia` into `nitrate` (`NO3-`, `99%` stoichiometric conservation) while consuming `0.16 * nitrified` of $\text{O}_2$.
   - The `nitrifiers` pool adapts slowly (`+0.0095 * ammonia * nit_o2 * (1 - nitrifiers)` growth vs. `-0.00028` decay), creating a **real biological cycling lag** whenever a large senescing plant collapses or a soil pocket surfaces.
   - **Differential affinity creates succession:** Fast opportunists (microalgae `1.65×`, duckweed `1.75×`, biofilm `1.55×`) eagerly exploit transient ammonia spikes, whereas rooted vascular plants strongly prefer mineralized `nitrate` (`0.85×` vs `0.35×` for ammonia). Meanwhile, elevated water-column `ammonia` stresses sensitive dwarf shrimp (`> 0.36`) and drives them upward out of sour bottom pockets.
3. **Stage 3 — Deep-soil anaerobic denitrification (`excess NO3- + organic C -> N2` gas):**
   Buried Walstad soil (`2+` grid cells below the aerobic sand cap) exhibits gentle **sediment oxygen demand (SOD)** alongside tight pore-water $\text{O}_2$ diffusion (`diff_sub_o2 = 0.012 * dt`), creating an authentic vertical redox gradient (`O2` ~`0.90` in open water $\to$ `~0.75` in the aerobic sand cap $\to$ `~0.05–0.18` in deep anoxic soil). In these anoxic pockets (`O2 < 0.30`), heterotrophic denitrifiers reduce excess nitrate (`NO3 > 0.35`) using organic carbon (`detritus` + humic soil carbon) and occasionally vent tiny rising $\text{N}_2$ micro-bubbles—acting as a natural **nutrient pressure-relief valve** that prevents chronic nitrate buildup during dim winters while leaving baseline nutrients intact for plants and algae.

### Deep Walstad soil pockets & anaerobic micro-bubbles
Every `220–480 s`, a random substrate column releases a small localized pocket of buried `detritus` (`+0.16..0.32`) and `ammonia` (`+0.05..0.12`), accompanied by a visible rising soil gas bubble (`from_soil = true`). This breaks spatial uniformity so localized growth hotspots and worm congregations shift across the tank floor over time.

### Hardscape microhabitats, driftwood tannins & aufwuchs
Procedural Nature-Aquarium hardscape (`Rock` river boulders + curved tapered `WoodSeg` sunken bogwood arches & boughs, scaling with tank width and persisted in `[hardscape]`) participates directly in tank physics and ecology:
- **Root exclusion vs. epiphyte anchor:** Solid river boulders exclude rooted vascular plants (`VAL`, `STEM`, `CRYPT`) so stems organically frame rock outcrops, while **epiphytic Java moss (`PLANT_MOSS`)** anchors directly onto boulder tops and driftwood boughs.
- **Hardscape shade & shelter:** Boulders (`0.22×` light) and overhanging driftwood arches (`0.55×` light) cast real shadow pockets underneath—creating shady caves where *Cryptocoryne* thrives and dwarf shrimp shelter when hiding.
- **Driftwood aufwuchs, carbon leaching & tannins:** Submerged wood grows rich grazing aufwuchs (`w->biofilm`) fueled by wood carbon + light + dissolved N (grazed by perched shrimp), slowly sheds trace organic detritus at its base, and equilibrates a subtle warm amber **blackwater tannin tint** (`s->tannin_level`, `~0.16–0.22`) that gently warms the water palette and softens harsh glare. *Hydra* also anchor directly onto driftwood twigs, while worms steer into open sand crevices around rock bases.

### Surface gas exchange, phytoplankton, convective mixing & biofilm
- **Surface $\text{O}_2$ exchange:** Relaxes top water cells toward `0.88` at `0.055 / s` (boosted by host CPU-load surface ripples, and damped locally by `1 - 0.72 * surface_shade[gx]` under thick floating duckweed mats so dense surface blankets create real air–water gas-exchange tension).
- **Suspended microalgae:** Driven by `eff_n = 1.65 * ammonia + 0.85 * nitrate` (`K = 0.22`, growth rate `0.024 / s`), creating visible emerald water blooms after ammonia/nutrient surges that subsequently fuel copepod/ostracod booms.
- **Diffusion, convective overturn & detritus dispersion:** Symmetric Fick's-law pairwise diffusion across the water column (`0.24 * dt`), bioturbated sand-water interface (`0.14 * dt` for dissolved N), and substrate pore water (`0.055 * dt` for dissolved N, `0.012 * dt` for $\text{O}_2$ to preserve the deep anoxic redox layer), **mass-conserving vertical water-column convective overturn** (`0.016/s` base, boosted by host thermal heat & agitation) so open water stays oxygenated regardless of tank height, downward gravity settling of `detritus` (`0.12 * dt`), and **mass-conserving horizontal floc & benthic-surface detritus dispersion** (`0.10/s` in water, `0.045/s` across the sand surface) so fallen litter spreads into natural contours rather than 1-column chimneys beside bare sand.
- **Front-glass biofilm (`ceil(W/4) × ceil(H/4)`):** Grows on `eff_n = 1.55 * ammonia + 0.85 * nitrate` (`0.0110 / s`, quadratic sloughing `0.0012 * bf^2`), shaded and gently brushed by nearby foreground/understory foliage (`up to 75%` local light cut + accelerated sloughing), allowing patchy mossy waves to build up on open glass between snail grazing sweeps.

---

## 5. Trophic Guilds & Organism Mechanics

### 5.1 Primary Producers

#### Stratified Aquatic Flora (`Plant`: 4 niche-differentiated guilds across 2 vertical strata)
Plants occupy two non-excluding vertical strata—**tall canopy** (`min_sep = 11 px`) and **low foreground understory** (`min_sep = 14 px`, drawn cleanly in front of canopy stems)—so shade-tolerant rosettes and benthic moss cushions naturally colonize beneath tall swaying stems without doubling total ecosystem nutrient drawdown (grid fluxes scale with species biomass weight `size_wt`):

| Species (`PlantKind`) | Stratum & morphology | Light curve & shade tolerance | Nutrient pathway & pacing | Ecological role |
|---|---|---|---|---|
| ***Rotala* (`PLANT_STEM`)** | Tall leafy stem pioneer; upper crown blushes coral-rose under bright overhead light (`ambient_light > 0.50`) | Sun-plant Hill curve ($n=1.75$, $K=0.40$); casts thicker canopy shade (`0.28`) | Mixed root/column feeder (`58%` root, high `NH3` affinity `0.65`), fast summer runners (`max_age 11,000–21,000 s`) | Thrives in bright summer sun (even on dim laptop screens); thins & banks rhizomes over dark winter stretches |
| ***Vallisneria* (`PLANT_VAL`)** | Tall swaying emerald-teal ribbon grass | Mid-light Monod curve ($K=0.26$); moderate shade (`0.20`) | Strong root feeder (`78%` root, `NO3` preference), steady growth (`max_age 14,000–26,000 s`) | Resilient year-round mid-light backbone; holds canopy dominance through dim winter days |
| ***Cryptocoryne* (`PLANT_CRYPT`)** | Low broad wavy olive-bronze foreground rosette (`11–26 px`) | Shade-tolerant Monod curve ($K=0.10$, `0.35×` canopy-shade attenuation) | Heavy deep-root feeder (`88%` root, deep taproots), slow & long-lived (`max_age 18,000–34,000 s`, `size_wt = 0.36`) | Thrives directly beneath tall canopies & hardscape overhangs, drawing deep soil nitrate |
| **Java Moss (`PLANT_MOSS`)** | Low feathery emerald cushion hugging contoured sand, rocks & driftwood (`5.5–13 px`) | Ultra-low-light Monod curve ($K=0.08$, `0.20×` shade attenuation) | Oligotrophic water-column epiphyte (`15%` root, $K_N=0.06$, `NH3` affinity `0.80`), very long-lived (`max_age 20,000–38,000 s`, `size_wt = 0.22`) | Carpets shaded floor & hardscape even in lean water, buffers trace ammonia, and shelters grazing shrimp |

- **Nocturnal quiescence, senescence & seasonal succession:** During dark nighttime hours (`ambient_light < 0.36`), plants enter smooth **dark-phase quiescence** (`diurnal_pace` down to `0.22×`), slowing aging, throttling starch respiration as reserves dip, and shedding height gradually—so lush summer canopies persist cleanly across 8–15 h real-time nights instead of melting every evening, while multi-day winter or deep-shade starvation still thins sun-demanding *Rotala*. Past `72%` of each plant's lifespan, photosynthetic vigor declines, foliage visibly yellows from emerald $\to$ olive-gold $\to$ russet-tan, and the stem thins before collapsing into a localized detritus pulse and depositing a species-specific dormant propagule. Because canopy species compete via distinct light curves and germination light gates (`c_wat->light > 0.22` for *Rotala* vs. `> 0.18` for *Vallisneria*), bright summer cycles favor coral-tipped *Rotala* while dim winter cycles shift dominance to *Vallisneria* over a persistent *Cryptocoryne*/moss understory.
- **$\text{O}_2$ pearling & propagation:** Vigorous sunlit foliage emits rising $\text{O}_2$ bubbles; healthy plants send vegetative runners within their own stratum (`±18..36 px`) strictly cloning their own species into open spacing.

#### Floating Duckweed Rafts (`Duckweed`)
- **Physical monolayer, N scrubbing & surface $\text{O}_2$ damping:** Surface-tension cohesion + elastic non-overlapping repulsion (`min_sep = size_i + size_j + 1.4 px`) and gentle spatially varying surface eddies pull fronds into wandering floating mats across open water. Fronds act as an aggressive upper-column nitrogen sponge (`take = photo * 0.42`, returning `55%` immediately as settling fine root-exudate floc plus `+0.14` detritus on death), live `1100–2800 s`, bud into open physical water surface (`>= 5.8 px`, `energy > 0.78`, `0.0095/s`), self-shade (`up to 86%`), and locally dampen air–water $\text{O}_2$ gas exchange (`up to 56%` under dense rafts).
- **Hanging-root microhabitat & grazing:** Lush fronds extend `4–11.5 px` dangling roots that serve as a living ceiling habitat: hungry snails on lean glass adaptively climb to graze finite, depletable root periphyton (and chew senescing fronds `> 72%` lifespan or trim overcrowded mats `> 50%` shade), well-fed shrimp occasionally swim up to cling upside-down beneath roots foraging periphyton and surface algae, and *Hydra* polyps anchor downward (`plant_idx <= -2`) onto drifting roots to ambush upper-column microfauna.

---

### 5.2 Cleanup Crew, Grazers, & Predators — Uncapped Emergent Waves

Every animal guild has a finite natural lifespan (`age / max_age`), visibly growing juveniles (tiny baby snails `0.50 -> 1.32`, compact juvenile shrimp `0.58 -> 1.05`), and **no artificial soft population caps** (only generous memory-safety array limits in [src/sim.h](src/sim.h)), so **food, water quality, predation, and generational lags** exclusively govern population waves:

- **Detritus Worms (`max_age 2200–5200 s`):** Creep up substrate `detritus` gradients, feed from the richer of their deep burrow or top sediment (assisted by gentle downward soil percolation), break even at `R*_worms = 0.18` (strictly below shrimp's `0.22` sand-skim floor for a guaranteed buried-soil niche), emerge higher when $\text{O}_2$ dips, release `ammonia` into the upper soil biofilter, and deposit buried egg cocoons.
- **Snails & Egg Clutches (`max_age 2600–6200 s`, incubation `140–240 s`):** Steer toward mossy glass `biofilm` patches all the way to the glass edges (`x ∈ [1.5, W - 1.5]`), carve crisp clear trails, rasp finite aufwuchs patina off driftwood limbs and river boulders (`> 0.04`), nibble yellowing/senescing submerged plant foliage (`age > 75%` or `health < 0.30`), scavenge rich bottom carrion/detritus hotspots along the sand line strictly above worm/shrimp refuges (`soil > 0.34` or `floc > 0.11`, with mass-conserving `NH3`/detritus recycling), climb upward out of hypoxic/ammonia-rich bottom water, crawl calmly at bright midday (`0.94×`) and slightly livelier in dim twilight/night (`1.08×`), grow from tiny hatchlings to adults, and lay `1–3` egg clutches. When glass biofilm runs lean (`near_bf < 0.045`, `energy < 0.45`), snails adaptively steer toward nearby duckweed roots, encrusted hardscape (`biofilm > 0.22`), senescing plants, or bottom carrion hotspots (`soil > 0.38` / `floc > 0.12`). Under toxic water near the surface (`NH3 > 0.42` or `O2 < 0.22`) or genuine bare-glass famine without alternative food right underfoot, snails retract visibly into their closed shells (**estivation**, cutting metabolism to ~`3.5%` and aging to `14%`) while egg clutch development slows to `20%` until conditions recover.
- **Dwarf Shrimp (`max_age 7200–14000 s`):** Longer-lived *K*-selected epibenthic grazers that alternate between perched foraging (water-column floc, glass biofilm, driftwood/rock aufwuchs, senescing submerged plant foliage `age > 75%` or `health < 0.30`, upside-down duckweed root grazing when well-fed, excess settled leaf microalgae above `0.012`, and a surface sand skim strictly above `0.22`) and gliding swims, showing gentle crepuscular/nocturnal boldness (longer, brisker bottom-foraging walks and shorter open swims in dim light vs. calmer daytime grazing). Local **Beddington–DeAngelis foraging interference** (`crowd_eff = 1 / (1 + 0.28 * neighbors_within_26px)` plus `10 px` personal-space jostling) dampens boom-bust limit cycles naturally with zero global cap. Mature females carry visible golden-amber egg clutches (**berried**, `320–480 s`) tucked under their abdomen before releasing juvenile shrimplets. During lean spells, shrimp shelter motionless in low-metabolism **hiding** cover (`met = 0.000045`, light biofilm/floc nibbling while respecting the `0.20` worm soil floor); if bottom water ever sours severely (`NH3 > 0.38` or `O2 < 0.18`), they actively swim upward into clean mid-water foliage instead of getting trapped on the floor.
- **Fingernail Clams (*Sphaeriidae*, `max_age 16,000–32,000 s`):** Long-lived *K*-selected benthic filter-feeders half-buried in open sand (avoiding solid rocks) that extend delicate pale twin siphons into the lower water column. They directly **couple the fast pelagic channel to the slow benthic channel**: specializing in suspended `water_algae` (above a `0.006` microfauna refuge) plus excess water-column floc strictly above a `0.022` shrimp refuge to buffer algal blooms before turbidity shades rooted plants, then biodepositing nutrient-rich pseudofeces (`detritus`) directly onto the sand floor for worms and shrimp. Local filtration-plume overlap (`crowd_eff = 1 / (1 + 0.35 * open_clams_within_28px)`) naturally limits bed density, mature clams brood live shelled juveniles inside their gills (`brood_timer = 550–900 s`), and during clear nights or stressed water they clamp their shells shut (`closed = true`, retracting siphons into deep bivalve torpor at `0.000004/s` metabolism and `5%` aging).
- **Ostracods & Copepods (`max_age 700–1800 s`):** Fast-turnover density-dependent grazers of suspended `water_algae` (above `0.005` refuge floor) and fine detritus; exhibit daytime positive phototaxis toward sunlit upper water (calmer, deeper drifting at night), swarm during emerald algal pulses, thin out as water clears, and shed sinking resting eggs (ephippia).
- ***Hydra* Polyps (`max_age 1800–4400 s`):** Sessile stem/driftwood/glass ambush predators (`13 px` tentacle reach, digest glow on capture) that also anchor downward onto drifting duckweed roots to hunt upper-column microfauna, budding into spaced colonies (`>= 7 px` minimum separation, `>= 0.14` stem-fraction spacing, max 1 polyp per duckweed frond root) following microfauna booms and depositing hardened thecate resting cysts.

---

## 6. Physical Resting-Stage Propagule Bank & True Extinction

There are **zero infinite magic spawners** or `if (active == 0)` safety timers anywhere in the simulation. Instead, resilience comes from **real, finite, visibly rendered resting stages** (`Propagule`, `MAX_PROPAGULES = 240` with fair per-kind pool share of `30` across `8` resting-stage types) deposited by living organisms and backed by a modest initial pond-mud seed bank at tank setup:

| Resting stage | Deposited by | Visual depiction | Germination / hatch cue | Finite viability |
|---|---|---|---|---|
| **Canopy rhizomes** (`PROP_RHIZOME_VAL`, `PROP_RHIZOME_STEM`) | Senescing/dying mature canopy plants (`78%` chance if `age > 650 s`) | Subtle pale-olive 2 px nodule buried in sand | Floor light (`> 0.22` for *Rotala*, `> 0.18` for *Val*), local `NO3 > 0.12`, open canopy spacing (`>= 9.5 px`) | `95,000–190,000 s` (~`26–53 h`) |
| **Understory corms & moss spores** (`PROP_RHIZOME_CRYPT`, `PROP_MOSS_SPORE`) | Senescing/dying *Cryptocoryne* & Java moss (`78%` chance if `age > 650 s`) | Warm bronze-olive 2 px corm in sand (*Crypt*); deep-green speck on upper sand (moss) | Low floor light (`> 0.07` *Crypt* + soil `NO3 > 0.12`; `> 0.05` moss + water `N > 0.05`), open understory spacing (`>= 13 px`) | `95,000–190,000 s` (~`26–53 h`) |
| **Duckweed turions** (`PROP_TURION`) | Stressed/senescing duckweed fronds (`65%` chance if `age > 240 s`) | Dark-emerald 2 px bud sinking to sand; floats visibly upward with a faint gas glint when buoyant | Surface `light > 0.34`, upper-column nutrients (`eff_n > 0.10`), open surface (`>= 6.0 px`) | `85,000–170,000 s` (~`24–47 h`) |
| **Worm egg cocoons** (`PROP_WORM_COCOON`) | Mature & aging detritus worms | Tiny warm-amber 2 px oval buried in deep soil | Local/burrow `detritus > 0.22` and `O2 > 0.22` (bet-hedging dormancy `400–3600 s`) | `90,000–180,000 s` (~`25–50 h`) |
| **Microfauna ephippia** (`PROP_EPHIPPIUM`) | Mature & dying ostracods/copepods | Pearly-tan speck settling onto upper sand | Mid-water `O2 > 0.34` and algal bloom cue (`water_algae > 0.068`, or sunlit `> 0.045`; bet-hedging dormancy `400–3600 s`) | `85,000–170,000 s` (~`24–47 h`) |
| ***Hydra* resting cysts** (`PROP_HYDRA_CYST`) | Mature & stressed/aging *Hydra* polyps | Pale-sage speck on sand | Mid-water `O2 > 0.38`, `NH3 < 0.28`, and live microfauna prey within `55 px` (bet-hedging dormancy `500–3800 s`) | `85,000–170,000 s` (~`24–47 h`) |

- **Behavioral survival instead of magic eggs for snails, shrimp & clams:** Just like real aquariums, snails, dwarf shrimp, and live-bearing fingernail clams have no dormant sand-buried cysts—they weather lean spells through real **snail estivation** + slowed egg clutches, **shrimp hiding refugia** + berried egg broods, and **clam shell-closure dormancy** + gill-brooded juveniles.
- **True local extinction & optional aquarist restocking:** Every propagule ages and eventually decays back to `detritus` (`+0.03`) if conditions stay hostile past its finite viability window. Under normal diurnal and seasonal light cycles, all 9 guilds self-sustain indefinitely; under prolonged extreme darkness or catastrophic collapse, guilds can genuinely go extinct. If you ever want to play aquarist and reintroduce a founder cohort into an existing persistent tank, pass `--restock <guild>` (`plants|duckweed|worms|snails|shrimp|clams|micro|hydra|all`).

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

When persistence is enabled (default in `--wallpaper` mode, opt-in via `--persist` / `--state` in windowed mode), [src/state.c](src/state.c) saves the complete tank state (`deskarium_state 5`, seamlessly loading/upgrading older `v1`–`v4` saves) atomically (`tmp` + `fsync` + `rename`) as a human-readable sectioned text file containing the substrate contour, pebbles, hardscape boulders/driftwood/tannin level (`[hardscape]`), all six chemistry grid maps, the front-glass biofilm map, every active organism (including snail estivation, shrimp hiding/berried state, and fingernail clam shell-closure/brooding state), and every active resting propagule.

Across both reboots (`saved_unix` $\to$ `now`) and in-process system suspend/resume (detected when wall-clock time jumps $\ge 30\text{ s}$ between frames):
- `state_catchup` advances the tank across the missed interval (capped at `--max-catchup`, default `24 h`) in 60-second solar chunks using `sim_step_coarse(..., max_substep = 2.0f)` (~`0.7 s` real time for an 8-hour overnight sleep).
- During catch-up, the astronomical solar arc follows the actual elapsed wall-clock hours while display brightness is treated as `0.0` (screen off)—so overnight sleeps genuinely pass through dark hours and early-morning sunrise before you log back in.

---

## 8. Intentional Simplifications (and Future Directions)

To keep the simulation lightweight (<1% CPU as a background wallpaper) and legible in pixel art, the current model makes a couple deliberate simplifications:
- **Implicit $\text{CO}_2$ & combined $\text{NO}_2^- / \text{NO}_3^-$:** Nitrification models `ammonia -> nitrate` in one lagged aerobic bacterial step rather than separately tracking nitrite, and dissolved $\text{CO}_2$ / pH carbonate buffering is implicit in the light/$\text{O}_2$ balance.
- **Approximate mass conservation:** Organic fluxes are balanced by ecological tuning rather than strict stoichiometric conservation of a single conserved C/N mass variable.

Natural next steps if you want to keep evolving `deskarium` include adding a paludarium/terrarium waterline mode, additional plant or micro-invertebrate species (e.g., *Daphnia*, planaria, floating frogbit), or interactive feeding/light tools in windowed mode.

---

## 9. Known Ecological Gaps & To-Dos

Cross-guild asymmetries identified where a real-aquarium mechanism currently applies to only a subset of organisms:

- [x] **Senescing submerged-plant nibbling (snails & shrimp):** Extended senescence grazing beyond duckweed so snails (`0.18 px/s`) and dwarf shrimp (`0.12 px/s`) nibble genuinely yellowing/decaying submerged foliage (`age > 75%` of lifespan or `health < 0.30`), converting dying plant height directly into grazer energy & `NH3` while accelerating turnover.
- [x] **Hardscape aufwuchs grazing for snails:** Snails now rasp finite `biofilm` patina (`> 0.04`) off driftwood limbs and river boulders whenever crossing hardscape, with lean-glass steering toward nearby encrusted wood/rock surfaces (`biofilm > 0.22`).
- [x] **Snail bottom-detritus & carrion scavenging:** Snails along the sand line (`y >= sub_y - 7 px`) now scavenge rich bottom detritus and fresh carrion hotspots strictly above worm/shrimp refuges (`soil > 0.34`, `floc > 0.11`) with mass-conserving `NH3`/detritus recycling and adaptive downward steering when hungry on lean glass.
- [x] **Diurnal animal behavioral rhythms & phototaxis:** Added light-coupled behaviors across microfauna (daytime upward positive phototaxis toward sunlit upper water, calmer/deeper drifting at night), dwarf shrimp (bolder, brisker crepuscular/nocturnal foraging walks vs. calmer daytime grazing), and snails (slightly livelier crawl in dim twilight/night, calmer at midday).
- [x] **Sessile *Hydra* spacing & crowding:** Enforced physical separation in `spawn_hydra`, budding, and cyst hatching (`>= 7 px` Euclidean distance, `>= 0.14` stem-fraction separation on shared stems, max 1 polyp per duckweed frond root) so polyps spread across stems and floating roots instead of stacking.
