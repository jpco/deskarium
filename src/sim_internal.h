#ifndef DESKARIUM_SIM_INTERNAL_H
#define DESKARIUM_SIM_INTERNAL_H

#include "sim.h"
#include "util.h"

/* --- Fast deterministic xorshift64* PRNG --- */
static inline uint64_t rng_u64(Sim *s) {
    uint64_t x = s->rng_state;
    if (x == 0) x = 0x9e3779b97f4a7c15ULL;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    s->rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static inline float rng_f(Sim *s) {
    return (float)((rng_u64(s) >> 11) * (1.0 / 9007199254740992.0));
}

static inline float rng_range(Sim *s, float lo, float hi) {
    return lo + (hi - lo) * rng_f(s);
}

/* --- Spatial grid indexing --- */
static inline int grid_idx(const Sim *s, int gx, int gy) {
    return gy * s->grid_w + gx;
}

static inline int bio_idx(const Sim *s, int bx, int by) {
    return by * s->bio_w + bx;
}

static inline int px_to_gx(const Sim *s, float x) {
    return clampi((int)(x / (float)GRID_CELL), 0, s->grid_w - 1);
}

static inline int px_to_gy(const Sim *s, float y) {
    return clampi((int)(y / (float)GRID_CELL), 0, s->grid_h - 1);
}

static inline int px_to_bx(const Sim *s, float x) {
    return clampi((int)(x / (float)BIO_CELL), 0, s->bio_w - 1);
}

static inline int px_to_by(const Sim *s, float y) {
    return clampi((int)(y / (float)BIO_CELL), 0, s->bio_h - 1);
}

static inline bool cell_is_substrate(const Sim *s, int gx, int gy) {
    float cx = (gx + 0.5f) * GRID_CELL;
    float cy = (gy + 0.5f) * GRID_CELL;
    return cy >= sim_substrate_y_at(s, cx);
}

static inline bool cell_is_air(const Sim *s, int gy) {
    return (gy + 0.5f) * GRID_CELL < (float)s->waterline_y;
}

/* Look up the water cell at (x, y), walking upward if (x, y) lands inside substrate. */
static inline Cell *water_cell_at(Sim *s, float x, float y, int *gx_out, int *gy_out) {
    int gx = px_to_gx(s, x);
    int gy = px_to_gy(s, y);
    while (gy > 0 && cell_is_substrate(s, gx, gy)) gy--;
    if (gx_out) *gx_out = gx;
    if (gy_out) *gy_out = gy;
    return &s->grid[grid_idx(s, gx, gy)];
}

static inline void bezier_pt(const WoodSeg *w, float t, float *ox, float *oy) {
    float omt = 1.0f - t;
    *ox = omt * omt * w->x0 + 2.0f * omt * t * w->cx + t * t * w->x1;
    *oy = omt * omt * w->y0 + 2.0f * omt * t * w->cy + t * t * w->y1;
}

static inline bool plant_is_understory(PlantKind k) {
    return (k == PLANT_CRYPT || k == PLANT_MOSS);
}

static inline float plant_base_y(const Sim *s, const Plant *p) {
    return (p->kind == PLANT_MOSS) ? sim_surface_y_at(s, p->x, NULL)
                                   : sim_substrate_y_at(s, p->x);
}

static inline bool plant_is_senescing(const Plant *p) {
    return p->age > p->max_age * 0.75f || p->health < 0.30f;
}

/* Species parameter table for the four rooted/epiphytic plant guilds */
typedef struct {
    bool is_understory;
    bool use_hill_light;
    PropaguleKind propagule;

    /* Growth & physiology */
    float k_light;
    float photo_max;
    float resp_base;
    float resp_h;
    float root_w;
    float nh3_aff;
    float no3_aff;
    float k_n;
    float canopy_shade_mul;
    float grow_rate;
    float min_h;
    float size_wt;
    float repro_rate;

    /* Reproduction & germination */
    float min_repro_h;
    float repro_spread;
    float min_sep;
    float child_h_min;
    float child_h_max;
    float germ_min_light;
    float germ_rate;
    float germ_h_min;
    float germ_h_max;

    /* Front-glass foliage shading */
    float glass_shade_peak;
} PlantSpec;

extern const PlantSpec PLANT_SPECS[PLANT_KIND_COUNT];

/* Internal spawners (defined in sim_core.c) */
int  spawn_plant(Sim *s, PlantKind kind, float x, float height, float energy, float init_age_frac);
int  spawn_duckweed(Sim *s, float x, float size, float energy, float init_age_frac);
int  spawn_worm(Sim *s, float x, float energy, float init_age_frac);
int  spawn_snail(Sim *s, float x, float y, float size, float energy, float init_age_frac);
int  spawn_eggs(Sim *s, float x, float y);
int  spawn_shrimp(Sim *s, float x, float y, float size, float energy, float init_age_frac);
int  spawn_clam(Sim *s, float x, float size, float energy, float init_age_frac);
int  spawn_micro(Sim *s, float x, float y, float energy, float init_age_frac);
int  spawn_hydra(Sim *s, float x, float y, HydraAnchor anchor_kind, int anchor_idx,
                 float anchor_frac, float energy, float init_age_frac);
void spawn_bubble(Sim *s, float x, float y, float radius, bool from_soil);
int  spawn_propagule(Sim *s, PropaguleKind kind, float x, float y,
                     float min_dormancy, float max_age);

/* Internal simulation sub-steps */
void sim_step_environment(Sim *s, float dt);
void sim_step_plants(Sim *s, float dt);
void sim_step_duckweed(Sim *s, float dt);
void sim_step_worms(Sim *s, float dt);
void sim_step_snails(Sim *s, float dt);
void sim_step_shrimp(Sim *s, float dt);
void sim_step_clams(Sim *s, float dt);
void sim_step_microfauna(Sim *s, float dt);
void sim_step_hydra(Sim *s, float dt);
void sim_step_propagules(Sim *s, float dt);
void sim_step_particles(Sim *s, float dt);
void sim_update_stats(Sim *s);

#endif /* DESKARIUM_SIM_INTERNAL_H */
