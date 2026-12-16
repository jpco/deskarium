# Future Directions & Ideas

An exploratory backlog of potential future directions for `deskarium`. Nothing here is a commitment; items are grouped by theme to preserve ideas without crowding the active documentation (`README.md`, `ECOLOGY.md`, `AGENTS.md`).

All future work should preserve the project's core principles:
- **Lightweight native C11:** minimal dependencies, low wallpaper CPU/battery overhead, and a display-free simulation core (`CORE_SRCS`).
- **Emergent ecology:** no artificial population caps or magic respawners; new mechanics must obey resource, spatial, and persistence rules.
- **Persistence compatibility:** any serialized additions bump `DESKARIUM_STATE_VERSION` with clean migration from earlier versions.

---

## 1. Inspectability & Visualization

Make the underlying spatial fields and individual organism state visible on demand in windowed mode.

- **Spatial field overlays:** Hotkeys in SDL3 mode to render live heatmaps over the tank for dissolved $\text{O}_2$, $\text{NH}_3$, $\text{NO}_3^-$, nitrifiers, benthic detritus, and light attenuation—making anoxic soil gradients, root-zone nutrient drawdown, and canopy shadows directly observable.
- **Click-to-inspect organism lens:** Hover or click an individual in windowed mode to display a compact pixel inspector card (species, age, energy, reproductive state, current behavior/stress cue).
- **24-hour HUD sparklines:** Maintain a compact, persisted ring buffer of key telemetry (diurnal $\text{O}_2$, $\text{NH}_3$, $\text{NO}_3^-$, guild counts) so the HUD can plot rolling 24-hour trends.

---

## 2. Ecological & Limnological Depth

Address explicit simplifications documented in `ECOLOGY.md` Section 8 and enrich trophic and behavioral realism.

- **Temperature-dependent $\text{O}_2$ solubility (Henry's law):** Couple surface $\text{O}_2$ saturation to `season_temp` and host thermal warmth (`env_heat`), so warm summer days and heavy host CPU load realistically tighten oxygen margins.
- **Dissolved $\text{CO}_2$ & diurnal pH coupling:** Track dissolved $\text{CO}_2$ supplied by benthic respiration and consumed by submerged plants—giving floating duckweed its real-world Walstad atmospheric-$\text{CO}_2$ advantage, grounding plant pearling, and linking diurnal pH shifts to unionized $\text{NH}_3$ toxicity.
- **Additional trophic guilds:**
  - *Benthic/glass micro-predator* (e.g., gliding **planaria / flatworms**) preying sparsely on detritus worms and weakened juvenile snails, adding top-down benthic pressure alongside *Hydra* in the pelagic zone.
  - *Detritus shredders* (e.g., **scuds / *Gammarus***) inhabiting Java moss cushions and accelerating breakdown of coarse plant litter.
  - *Filamentous / hair algae* blooming specifically under high light + excess $\text{NH}_3$ + stagnant water (low surface agitation), acting as a visible imbalance indicator that clears as grazers and rooted plants recover.
- **Micro-behaviors & life-cycle details:**
  - Translucent **shrimp molts (exuviae)** shed onto the substrate and grazed back into the cycle by snails and shrimp.
  - Faint **sand furrows** left behind crawling fingernail clams.
  - Rare **summer surface blossoms** on thriving *Vallisneria* / *Rotala* canopies during peak photoperiod.
- **New-tank maturation arc (optional):** Model early-tank succession from fresh nutrient-rich soil (initial diatom/algae flush → biofilter establishment → balanced clear-water climax) before settling into long-term equilibrium.

---

## 3. Aquarist Interaction & Live Wallpaper Control

Allow gentle, optional tending without violating the closed-ecosystem ethos or forcing wallpaper restarts.

- **Unix-socket control interface (`deskariumctl`):** Lightweight local IPC for querying or tending a running `--wallpaper` instance from a terminal, keybind, or status bar (e.g. Waybar / i3blocks):
  - `status` (compact text or JSON telemetry for status-bar widgets)
  - `restock <guild>` without restarting the wallpaper process
  - `feed` (drop a small organic/leaf-litter pulse that cascades through detritus → $\text{NH}_3$ → algae → grazers)
  - `trim` / `scoop` (thin overgrown canopy stems or excess floating duckweed)
  - `snapshot <path.ppm>` on demand
- **Windowed tactile interactions:** Optional mouse actions in SDL3 mode—gently tapping the glass (startling shrimp and sending a ripple), dropping a pinch of leaf litter, or stirring the water surface.

---

## 4. Desktop, Wayland & System Integration

Improve day-to-day ergonomics and ambient responsiveness as a Linux desktop wallpaper.

- **Local weather hook (network-free core):** Optionally read a local weather file (populated externally by a user script/cron) so real overcast skies and rain outside drive tank cloud cover and gentle raindrop ripples on the air–water meniscus.
- **Occlusion & DPMS power throttling:** Pause rendering (while preserving accurate simulation advancement) when displays enter DPMS sleep or when fullscreen windows completely occlude the wallpaper.
- **Multi-monitor modes:** Support spanning a single wide panoramic tank across adjacent Wayland outputs, or running independent tanks per output.
- **Configuration file:** Support a simple zero-dependency key/value config at `$XDG_CONFIG_HOME/deskarium/config` so compositor startup lines stay concise.

---

## 5. Virtual Limnology Lab, Presets & Time-Lapse

Turn `deskarium` into an even stronger tool for ecological experimentation and long-term observation.

- **Automated diagnostic & guild-knockout CLI:** Directly support the five evaluation diagnostics in `ECOLOGY.md` Section 8—e.g. `--without <guild>` knockout flags and `--telemetry-csv <path>` for multi-week nitrogen-budget, P:R balance, and phase-lag analysis.
- **Biome / hardscape presets:** Distinct starting templates built on the same physics:
  - *Blackwater Bogwood* (heavy driftwood, deep tannins, shade-loving moss & *Cryptocoryne*)
  - *Sunlit River Cobble* (bright rocky scape, brisk grazing biofilm & dwarf shrimp)
  - *Tall Jarrarium* (narrow vertical profile with a deep anoxic soil column)
- **Long-term time-lapse capture:** Optional periodic frame capture (e.g. one frame per simulated hour) from a persistent wallpaper tank so users can assemble multi-week or seasonal time-lapse animations of their living desktop.
