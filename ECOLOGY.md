# An Ecological Introduction to Deskarium

`deskarium` simulates a **Walstad-inspired freshwater ecosphere ("jarrarium")** viewed in vertical cross-section: a sunlit, thermally paced, quasi-closed aquatic microcosm where light drives competing primary producers and organic matter cycles continuously through grazers, filter-feeders, scavengers, ambush predators, and redox-stratified sediment microbes.

This document introduces the ecological model—its physical habitat, biogeochemical cycles, trophic structure, coexistence mechanisms, and modeling boundaries—independent of software or rendering implementation details.

---

## 1. The Habitat: Vertical Zonation & Microhabitats

The ecosphere is organized into three coupled physical zones, crossed by continuous spatial fields (light, dissolved oxygen, ammonia, nitrate, nitrifying bacteria, detritus, suspended microalgae, and front-glass biofilm) and populated by discrete individual organisms:

| Zone | Physical character | Ecological role |
|---|---|---|
| **Air–water interface** | Atmospheric $\text{O}_2$ boundary and surface meniscus | Exchanges oxygen with the atmosphere; supports floating duckweed mats that compete for top-down light and dampen gas transfer. |
| **Water column (pelagic)** | Convectively mixed open water bordered by a submerged glass surface | Carries dissolved $\text{O}_2$, dissolved nitrogen, phytoplankton, and settling floc; supports submerged foliage, swimming fauna, and grazing periphyton on the front glass. |
| **Substrate (benthic)** | Contoured sand cap overlying buried organic soil | Slow pore-water diffusion creates a vertical oxygen gradient from an oxygenated sand cap (aerobic nitrification, detritivores, filter-feeders) down to an anoxic soil layer (anaerobic denitrification and nutrient pockets). |

### Structural microhabitats
Hardscape elements—**river boulders** and **sunken bogwood**—participate directly in habitat structure rather than acting as passive scenery:
- **Substrate partitioning:** Solid rock excludes rooted vascular stems while providing anchor surfaces for epiphytic moss and grazing surfaces for hardscape periphyton (*aufwuchs*).
- **Light refugia & shelter:** Overhanging wood arches and boulder ledges cast shaded pockets where shade-tolerant understory plants thrive and stressed epibenthic fauna take cover.
- **Organic leaching:** Submerged driftwood grows carbon-subsidized aufwuchs, slowly sheds trace benthic detritus, and releases subtle humic tannins that slightly attenuate light.

Carrying capacities are **never enforced by artificial population caps**. Instead, physical space (rooted spacing, monolayer water surface, hardscape and glass area), nutrient budgets, light attenuation, and local crowding naturally bound every guild.

---

## 2. External Forcing & Timescales

### Light: the sole external energy input
Primary production is driven by an astronomical diurnal and seasonal solar cycle (declination, latitude-dependent photoperiod, solar elevation, and twilight transitions), modulated by two additional factors:
- **Stochastic weather:** Slow-drifting cloudiness shifts irradiance smoothly between clear skies and overcast spells, introducing natural day-to-day variability.
- **Ambient room coupling:** The solar curve blends with an external ambient-light signal (the host display's brightness), letting daytime irradiance respond to real room conditions while still dropping into dim nocturnal baselines after sunset.

Within each vertical column, light attenuates downward through four successive filters:
1. **Floating duckweed canopy** at the meniscus.
2. **Water and phytoplankton turbidity**, so algal blooms actively self-shade submerged macrophytes.
3. **Hardscape overhangs and tall plant canopies**, creating shaded understory microhabitats.
4. **Substrate opacity**, confining photosynthesis to the water column and sediment surface.

### Thermal pacing, mixing, and offline continuity
All biological rates (metabolism, photosynthesis, grazing, decomposition, and aging) scale by a mild $Q_{10}$-like thermal factor combining lagged seasonal water temperature (peaking roughly four weeks after the summer solstice) with gentle external warmth from the host environment. External thermal and mechanical signals also subtly modulate vertical convective mixing, sediment outgassing frequency, and surface meniscus agitation (which accelerates air–water $\text{O}_2$ exchange). When the system is offline, elapsed intervals advance through the true diurnal solar darkness and sunrise cycle rather than pausing in place.

### Biological vs. astronomical timescales
A defining design choice of `deskarium` is **timescale decoupling**: organismal life histories are compressed by roughly two to three orders of magnitude relative to real-world aquaria (microfauna turn over in tens of minutes, snails and worms in roughly an hour, shrimp in a few hours, rooted plants and clams over several hours, and dormant propagules remain viable for one to two days), whereas the solar photoperiod and seasonal arc run on an uncompressed 24-hour / 365-day clock.

This compression makes succession, bloom–bust cycles, and trophic waves observable during ordinary daily viewing, and shapes two specific biological behaviors in the model:
- **Nocturnal plant quiescence:** During dark hours, submerged plants throttle respiration and aging so vigorous canopies persist across real-time nights instead of senescing before dawn, while prolonged multi-day darkness or deep winter shade still thins sun-demanding species.
- **Short-horizon propagule banking:** Dormant resting stages bridge transient crashes, cloudy spells, and short anoxic events (1–2 days) rather than multi-month winter dormancy; seasonal persistence across winter instead relies on cooler $Q_{10}$ metabolism, shade-tolerant guilds, and living refugia.

---

## 3. Biogeochemistry: Redox Stratification & the Three-Stage Nitrogen Cycle

`deskarium` models nutrient cycling as a **single-currency nitrogen budget** across dimensionless concentration fields, structured around the three redox stages of a dirted Walstad tank:

1. **Heterotrophic mineralization (`detritus → NH₃/NH₄⁺`)**
   Aerobic bacteria and burrowing detritus worms break down settled organic matter into dissolved ammonia while consuming $\text{O}_2$. Grazers and detritivores also excrete the large majority of ingested nitrogen immediately as dissolved ammonia and fecal detritus, returning the remainder upon mortality.
2. **Lagged aerobic nitrification (`NH₃/NH₄⁺ → NO₃⁻`)**
   Oxygen-dependent nitrifying bacteria—most active in the aerated upper sand cap—oxidize ammonia into nitrate while drawing down $\text{O}_2$. Crucially, the nitrifier population adapts **slowly** to changing ammonia availability. When a large senescing plant collapses or a buried soil pocket vents, this biological lag creates a transient ammonia spike before biofiltration catches up.
3. **Deep-soil anaerobic denitrification (`excess NO₃⁻ + organic C → N₂` gas)**
   Tight pore-water $\text{O}_2$ diffusion and sediment oxygen demand maintain a persistent vertical redox gradient: well-oxygenated open water transitions through an aerobic sand cap into anoxic deep soil. In these anoxic pockets, heterotrophic denitrifiers reduce excess nitrate using organic carbon and vent tiny $\text{N}_2$ bubbles—acting as a natural **nutrient pressure-relief valve** that prevents runaway nitrate accumulation during dim seasons while leaving baseline nutrients available for primary producers.

### Spatial heterogeneity & transport
- **Episodic soil upwelling:** Buried Walstad soil pockets periodically vent localized pulses of detritus, ammonia, and soil gas into the lower water column, breaking spatial uniformity and creating shifting benthic hotspots for worms and root feeders.
- **Differential nutrient affinity drives succession:** Opportunistic algae, duckweed, and glass biofilm strongly exploit transient ammonia spikes, whereas rooted macrophytes preferentially draw mineralized nitrate through their root zones. Elevated water-column ammonia simultaneously stresses ammonia-sensitive shrimp and drives benthic fauna upward toward cleaner water.
- **Transport & gas exchange:** Dissolved solutes diffuse via Fickian exchange across water and pore water, assisted by mass-conserving vertical convective overturn. Particulate detritus settles by gravity and disperses laterally across the water column and sand surface. Surface $\text{O}_2$ equilibrates with the air gap, except where dense floating duckweed rafts locally throttle gas exchange.

---

## 4. Food Web & Trophic Pathways

```mermaid
flowchart TD
    L["Solar Cycle + Cloudiness + Ambient Light"] --> PLT["Rooted & Epiphytic Flora (prefer NO3)"]
    L --> DW["Duckweed Rafts (NH3 + NO3)"]
    L --> ALG["Suspended Microalgae (love NH3)"]
    L --> BIO["Glass & Hardscape Biofilm (NH3 + NO3)"]

    SOIL["Buried Soil Pockets & Driftwood"] -- "basal upwelling / leaching" --> DET["Detritus (sinks & disperses)"]
    SOIL --> NH3["Ammonia (NH3/NH4+)"]

    DET -- "mineralization + worms" --> NH3
    NH3 -- "lagged aerobic nitrifiers (-O2)" --> NO3["Nitrate (NO3-)"]
    NO3 -- "anoxic deep-soil denitrification" --> N2["N2 Gas (vented)"]

    NH3 --> PLT
    NH3 --> ALG
    NH3 --> DW
    NH3 --> BIO
    NO3 --> PLT
    NO3 --> DW
    NO3 --> ALG
    NO3 --> BIO

    PLT -- "senescence / litter" --> DET
    DW -- "aging / root exudates" --> DET
    ALG -- "sinking / decay" --> DET
    BIO -- "sloughing" --> DET

    BIO -- "grazed" --> SNL["Snails"]
    PLT -. "senescing foliage" .-> SNL
    PLT -. "senescing foliage" .-> SHR["Dwarf Shrimp (NH3-sensitive)"]
    DW -. "root periphyton" .-> SNL
    DW -. "root periphyton" .-> SHR

    DET -- "burrow feeding (lowest R*)" --> WRM["Detritus Worms"]
    WRM -- "accelerated mineralization" --> NH3

    DET -- "scavenged" --> SHR
    BIO -- "grazed" --> SHR
    DET -- "carrion hotspots" --> SNL

    ALG -- "filter-feeding" --> CLM["Fingernail Clams"]
    DET -- "suspended floc" --> CLM
    CLM -- "pseudofeces (pelagic->benthic)" --> DET

    ALG -- "grazed" --> MIC["Ostracods & Copepods"]
    DET -- "suspended floc" --> MIC
    MIC -- "ambush predation" --> HYD["Hydra Polyps"]

    SNL -- "excretion / mortality" --> NH3
    SNL --> DET
    SHR -- "excretion / mortality" --> NH3
    SHR --> DET
    CLM -- "excretion / mortality" --> NH3
    CLM --> DET
    MIC -- "excretion / mortality" --> NH3
    MIC --> DET
    HYD -- "excretion / mortality" --> NH3
    HYD --> DET
```

---

## 5. Ecological Guilds & Coexistence Mechanisms

### 5.1 Primary Producers: Light & Nutrient Niche Partitioning

Four macrophyte guilds occupy two non-excluding vertical strata—a **tall canopy** and a **low foreground/benthic understory**—so shade-adapted flora naturally colonize beneath swaying stems without competitive exclusion:

| Guild | Stratum | Light response | Nutrient pathway | Ecological role |
|---|---|---|---|---|
| ***Rotala*** | Tall canopy | High-light pioneer (steep Hill response); casts dense canopy shade | Mixed root and water-column feeder with strong $\text{NH}_3$ uptake; rapid vegetative spread | Dominates bright summer regimes; thins back and banks rhizomes during prolonged dim periods. |
| ***Vallisneria*** | Tall canopy | Mid-light specialist (Monod curve); moderate shading | Strong root feeder preferring mineralized $\text{NO}_3^-$; steady turnover | Resilient year-round canopy backbone that assumes dominance in low-angle winter light. |
| ***Cryptocoryne*** | Low understory | Shade-tolerant rosette; weakly attenuated by canopy/hardscape shade | Deep-root $\text{NO}_3^-$ specialist; slow-growing and long-lived | Persists beneath tall canopies and overhanging hardscape, tapping deep soil nitrate. |
| **Java moss** | Benthic / epiphytic | Ultra-low-light cushion colonizing rock, wood, and shaded sand | Oligotrophic water-column epiphyte with high $\text{NH}_3$ affinity; very long-lived | Buffers trace ammonia in lean, shaded microhabitats and shelters grazing fauna. |

All rooted plants undergo age-dependent senescence, visibly declining before collapsing into localized detritus pulses and depositing dormant resting propagules. Healthy individuals reproduce clonally via horizontal runners within their own stratum, and vigorously photosynthesizing foliage vents $\text{O}_2$ bubbles.

Three fast-responding non-vascular producers compete alongside them:
- **Floating duckweed rafts:** Form cohesive non-overlapping monolayers that act as **ecosystem engineers**—aggressively scrubbing upper-column nitrogen, shading submerged flora, damping air–water $\text{O}_2$ exchange under dense cover, and suspending dangling roots that host grazing snails, inverted foraging shrimp, and downward-hanging *Hydra*.
- **Suspended microalgae (phytoplankton):** Opportunistic pelagic primary producers that bloom rapidly during ammonia pulses, increasing water turbidity and fueling zooplankton booms.
- **Glass & hardscape biofilm (periphyton):** Attached algal-microbial films growing on sunlit surfaces (modulated by foliage shading and brushing), forming the primary grazing pasture for snails and perched shrimp.

### 5.2 Consumers, Decomposers & Predators

All fauna have finite lifespans, visible juvenile-to-adult growth, and populations governed solely by food availability, water quality, crowding, and predation:

- **Detritus worms ($r$-selected benthic mineralizers):** Follow substrate detritus gradients and accelerate conversion of organic sediment into ammonia. They possess the **lowest detritus break-even threshold ($R^*$)** in the tank, securing a permanent buried-soil niche below what surface scavengers can exploit. When deep pore water turns hypoxic, worms migrate upward toward the sand surface.
- **Fingernail clams (*Sphaeriidae*, $K$-selected benthic filter-feeders):** Half-buried in open sand, clams extend twin siphons to filter suspended phytoplankton and excess water-column floc, then biodeposit nutrient-rich pseudofeces onto the sediment floor. By **coupling the fast pelagic channel to the slow benthic channel**, they suppress turbid algal blooms before microalgae can shade out rooted macrophytes. Local filtration-plume overlap naturally caps bed density; mature clams brood live juveniles internally and clamp shut into low-metabolism torpor during lean or stressed water conditions.
- **Snails (flexible surface grazers):** Graze clear trails through front-glass biofilm, rasp hardscape aufwuchs, chew senescing plant foliage and overcrowded duckweed, and scavenge rich bottom carrion hotspots strictly above worm and shrimp refuge floors. Under severe famine or toxic water, snails seal into their shells (**estivation**), drastically cutting metabolism and slowing egg-clutch incubation until conditions recover.
- **Dwarf shrimp ($K$-selected epibenthic omnivores):** Longer-lived scavengers and grazers of floc, biofilm, aufwuchs, senescing foliage, and duckweed roots, exhibiting gentle crepuscular/nocturnal foraging boldness. Local **Beddington–DeAngelis foraging interference** (crowding-reduced intake and personal-space jostling) naturally dampens boom–bust cycles. Females carry external egg clutches (**berried**) before releasing juveniles. Because shrimp are sensitive to elevated ammonia and hypoxia, they actively flee sour bottom pockets into cleaner mid-water cover and shelter in low-metabolism hiding refugia during lean spells.
- **Ostracods & copepods ($r$-selected pelagic grazers):** Fast-turnover microfauna that graze suspended microalgae and fine floc above a small algal refuge floor. They exhibit daytime positive phototaxis toward sunlit upper water (drifting calmer and deeper at night) and surge in response to emerald algal blooms.
- ***Hydra* polyps (sessile ambush predators):** Anchor onto plant stems, driftwood, glass, and drifting duckweed roots, capturing passing microfauna and budding into spatially separated colonies following zooplankton blooms—providing the ecosystem's top-down predatory feedback.

---

## 6. Persistence, Dormancy & True Extinction (The Storage Effect)

There are **no hidden repopulation timers or indestructible species** in the simulation. Resilience emerges from two distinct real-world persistence strategies:

### 1. Finite, cue-gated propagule banks ($r$-selected & clonal guilds)
Living organisms deposit finite resting stages that settle into the substrate, age over a limited viability window, and decay back into detritus if favorable cues never arrive—creating a true **Chesson storage effect**:

| Resting stage | Produced by | Germination / hatch trigger |
|---|---|---|
| **Canopy rhizomes** | Senescing *Rotala* & *Vallisneria* | Species-specific benthic light threshold, local soil $\text{NO}_3^-$, and open canopy space. |
| **Understory corms & spores** | Senescing *Cryptocoryne* & Java moss | Low benthic light, local soil $\text{NO}_3^-$ (or water N for moss), and open understory space. |
| **Buoyant turions** | Stressed / aging duckweed | Sufficient surface light, upper-column nitrogen, and open water surface (ascending from sediment when triggered). |
| **Egg cocoons** | Mature & aging detritus worms | Adequate burrow detritus and $\text{O}_2$, staggered by bet-hedging dormancy delays. |
| **Ephippia (resting eggs)** | Mature & dying microfauna | Oxygenated mid-water paired with an algal bloom cue, staggered by bet-hedging delays. |
| **Thecate resting cysts** | Mature & stressed *Hydra* | Clean, oxygenated mid-water with live microfauna prey nearby, staggered by bet-hedging delays. |

### 2. Behavioral & physiological dormancy ($K$-selected macro-invertebrates)
Just as in real aquaria, snails, dwarf shrimp, and fingernail clams produce no sand-buried resting cysts. Instead, they endure resource troughs and short water-quality excursions through **snail estivation**, **shrimp low-metabolism cover hiding**, **bivalve shell-closure torpor**, and protected egg/gill broods.

Under normal diurnal and seasonal light regimes, all guilds self-sustain indefinitely. Under prolonged extreme darkness or severe cascading collapse that outlasts dormancy and propagule viability, **guilds genuinely go locally extinct**—requiring deliberate external reintroduction (playing aquarist) if you wish to restore them.

---

## 7. Emergent Ecosystem Dynamics

Across hours, days, and seasons, coupling these mechanisms produces recognizable freshwater dynamics:
- **Diurnal breathing:** Overnight, low irradiance stalls photosynthesis while microbes, worms, and fauna continue respiring and mineralizing detritus—recharging dissolved nitrogen and gently relaxing $\text{O}_2$ toward atmospheric equilibrium. After sunrise, accelerating photosynthesis draws down dissolved nutrients and drives daytime $\text{O}_2$ supersaturation and plant pearling.
- **Seasonal succession:** Bright, long, warm summer days favor high-light *Rotala* canopies, brisker $Q_{10}$ turnover, stronger algal pulses, and livelier microfauna–*Hydra* oscillations. Cool, short, low-angle winter days calm metabolic pace and shift canopy dominance toward *Vallisneria* over a steady *Cryptocoryne* and Java moss understory.
- **Disturbance & trophic cascades:** When a mature plant senesces or a buried soil pocket vents, the resulting ammonia pulse outpaces slow-adapting nitrifiers—briefly feeding phytoplankton and duckweed, triggering a zooplankton surge, attracting *Hydra* budding, and funneling energy back to the benthos through clam filtration and detritivore mineralization.

---

## 8. Model Boundaries, Simplifications & How to Evaluate It

### Deliberate simplifications & known ecological boundaries
To stay lightweight and behaviorally legible, the model makes several explicit abstractions worth keeping in mind when comparing it to a physical Walstad aquarium:
- **Nitrogen-only nutrient currency:** Phosphorus (often co-limiting or primary-limiting in real freshwaters) and explicit C:N:P stoichiometry are omitted; nitrogen serves as the sole limiting mineral nutrient.
- **Implicit $\text{CO}_2$, pH, and carbonate chemistry:** Real Walstad tanks depend heavily on benthic microbial $\text{CO}_2$ production to fuel submerged plants, give floating duckweed an atmospheric $\text{CO}_2$ advantage, and experience diurnal pH shifts that sharply alter $\text{NH}_3/\text{NH}_4^+$ toxicity. Here, $\text{CO}_2$ and pH buffering are implicit in the light and $\text{O}_2$ dynamics, and nitrification merges $\text{NO}_2^-$ and $\text{NO}_3^-$ into one lagged step.
- **Temperature-independent $\text{O}_2$ saturation:** Surface $\text{O}_2$ relaxes toward a fixed equilibrium regardless of seasonal or external warmth, omitting the Henry's-law decrease in oxygen solubility that intensifies warm-water hypoxia in real ponds.
- **Quasi-closed mass balance:** Fluxes are ecologically tuned rather than strictly conserved in a single tracked elemental mass variable, and periodic buried-soil upwelling plus driftwood leaching act as an ongoing basal subsidy balanced against deep-soil denitrification rather than a finite, gradually depleting soil reserve.
- **Thin top-down predation & no anaerobic $\text{H}_2\text{S}$:** Only *Hydra* act as predators (strictly on microfauna); worms, snails, shrimp, and clams face no predation (including no egg or juvenile predation), and anoxic soil pockets vent detritus and ammonia rather than toxic hydrogen sulfide.
- **Dimensionless units & compressed demography:** State variables are uncalibrated dimensionless indices, and organism lifespans are compressed relative to real-time astronomical forcing (Section 2).

### Evaluating the simulated ecosystem
If you inspect or stress-test `deskarium` as a model ecosystem, five ecological diagnostics reveal far more than simple short-term survival:
1. **Long-term nitrogen budget drift:** Track total system nitrogen (dissolved $\text{NH}_3$ + $\text{NO}_3^-$ + detritus + organism biomass) across multi-week and multi-season runs to verify whether basal soil inputs and denitrification settle into a genuine dynamic equilibrium rather than saturating or draining out.
2. **Whole-system metabolism (P:R balance):** Examine diurnal $\text{O}_2$ curves across seasons to check whether daytime primary production balances nocturnal community respiration and whether surface gas exchange leaves realistic room for nighttime $\text{O}_2$ sag under dense duckweed cover.
3. **Functional guild knockouts:** Exclude individual guilds (e.g., fingernail clams, worms, snails, duckweed, or *Hydra*) and test whether their removal produces measurable regime shifts—such as turbid algal blooms without clams or unchecked biofilm without snails—confirming functional coupling rather than decorative coexistence.
4. **Pulse and press perturbations:** Subject the tank to multi-day blackouts, extreme constant light, or varying latitudes and tank dimensions to map resistance, resilience, tipping points, propagule-mediated recovery, and small-habitat extinction risk.
5. **Multi-season coexistence & phase lags:** Verify that all four macrophyte guilds persist across full annual solar cycles through seasonal niche switching, and check whether disturbance pulses propagate with realistic temporal lags across `NH₃ → algae → microfauna → Hydra`.
