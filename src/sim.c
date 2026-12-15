#include "sim.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* --- Fast deterministic xorshift64* PRNG --- */
static uint64_t rng_u64(Sim *s) {
    uint64_t x = s->rng_state;
    if (x == 0) x = 0x9e3779b97f4a7c15ULL;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    s->rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static float rng_f(Sim *s) {
    return (float)((rng_u64(s) >> 11) * (1.0 / 9007199254740992.0));
}

static float rng_range(Sim *s, float lo, float hi) {
    return lo + (hi - lo) * rng_f(s);
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline int grid_idx(int gx, int gy) {
    return gy * GRID_W + gx;
}

static inline int bio_idx(int bx, int by) {
    return by * BIO_W + bx;
}

static inline int px_to_gx(float x) {
    int gx = (int)(x / (float)GRID_CELL);
    if (gx < 0) gx = 0;
    if (gx >= GRID_W) gx = GRID_W - 1;
    return gx;
}

static inline int px_to_gy(float y) {
    int gy = (int)(y / (float)GRID_CELL);
    if (gy < 0) gy = 0;
    if (gy >= GRID_H) gy = GRID_H - 1;
    return gy;
}

static inline int px_to_bx(float x) {
    int bx = (int)(x / (float)BIO_CELL);
    if (bx < 0) bx = 0;
    if (bx >= BIO_W) bx = BIO_W - 1;
    return bx;
}

static inline int px_to_by(float y) {
    int by = (int)(y / (float)BIO_CELL);
    if (by < 0) by = 0;
    if (by >= BIO_H) by = BIO_H - 1;
    return by;
}

float sim_substrate_y_at(const Sim *s, float x) {
    int ix = (int)x;
    if (ix < 0) ix = 0;
    if (ix >= TANK_W) ix = TANK_W - 1;
    return s->substrate_y[ix];
}

static bool cell_is_substrate(const Sim *s, int gx, int gy) {
    float cx = (gx + 0.5f) * GRID_CELL;
    float cy = (gy + 0.5f) * GRID_CELL;
    return cy >= sim_substrate_y_at(s, cx);
}

static bool cell_is_air(int gy) {
    return (gy + 0.5f) * GRID_CELL < (float)WATERLINE_Y;
}

/* --- Spawners --- */

static int spawn_plant(Sim *s, PlantKind kind, float x, float height, float energy) {
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (!s->plants[i].active) {
            Plant *p = &s->plants[i];
            p->active = true;
            p->kind = kind;
            p->x = clampf(x, 12.0f, (float)TANK_W - 12.0f);
            p->max_height = (kind == PLANT_VAL)
                ? rng_range(s, 72.0f, 118.0f)
                : rng_range(s, 54.0f, 102.0f);
            p->height = clampf(height, 6.0f, p->max_height);
            p->energy = clampf(energy, 0.25f, 1.0f);
            p->health = 0.85f;
            p->root_depth = rng_range(s, 8.0f, 20.0f);
            p->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            p->pearling = 0.0f;
            p->variant = (uint8_t)(rng_u64(s) & 3U);
            return i;
        }
    }
    return -1;
}

static int spawn_duckweed(Sim *s, float x, float size, float energy) {
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (!s->duckweed[i].active) {
            Duckweed *d = &s->duckweed[i];
            d->active = true;
            d->x = clampf(x, 6.0f, (float)TANK_W - 6.0f);
            d->vx = rng_range(s, -0.6f, 0.6f);
            d->size = clampf(size, 1.2f, 2.8f);
            d->energy = clampf(energy, 0.3f, 1.0f);
            d->root_len = rng_range(s, 4.0f, 11.0f);
            d->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            return i;
        }
    }
    return -1;
}

static int spawn_worm(Sim *s, float x, float energy) {
    for (int i = 0; i < MAX_WORMS; i++) {
        if (!s->worms[i].active) {
            Worm *w = &s->worms[i];
            w->active = true;
            w->x = clampf(x, 10.0f, (float)TANK_W - 10.0f);
            float sy = sim_substrate_y_at(s, w->x);
            w->y = rng_range(s, sy + 2.0f, (float)TANK_H - 6.0f);
            w->emerge = rng_range(s, 0.05f, 0.35f);
            w->energy = clampf(energy, 0.3f, 1.0f);
            w->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            w->speed = rng_range(s, 1.4f, 2.8f);
            w->length = rng_range(s, 6.0f, 11.0f);
            return i;
        }
    }
    return -1;
}

static int spawn_snail(Sim *s, float x, float y, float size, float energy) {
    for (int i = 0; i < MAX_SNAILS; i++) {
        if (!s->snails[i].active) {
            Snail *sn = &s->snails[i];
            sn->active = true;
            sn->x = clampf(x, 8.0f, (float)TANK_W - 8.0f);
            float sy = sim_substrate_y_at(s, sn->x);
            sn->y = clampf(y, (float)WATERLINE_Y + 4.0f, sy + 2.0f);
            sn->heading = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            sn->vx = cosf(sn->heading) * 1.0f;
            sn->vy = sinf(sn->heading) * 1.0f;
            sn->energy = clampf(energy, 0.35f, 1.0f);
            sn->size = clampf(size, 0.65f, 1.3f);
            sn->egg_timer = rng_range(s, 20.0f, 60.0f);
            sn->on_glass = true;
            sn->shell_tint = (uint8_t)(rng_u64(s) % 3U);
            return i;
        }
    }
    return -1;
}

static int spawn_eggs(Sim *s, float x, float y) {
    for (int i = 0; i < MAX_EGGS; i++) {
        if (!s->eggs[i].active) {
            EggClutch *e = &s->eggs[i];
            e->active = true;
            e->x = clampf(x, 8.0f, (float)TANK_W - 8.0f);
            e->y = clampf(y, (float)WATERLINE_Y + 6.0f, sim_substrate_y_at(s, e->x) - 4.0f);
            e->timer = rng_range(s, 95.0f, 160.0f);
            e->count = (uint8_t)(2 + (rng_u64(s) % 3U));
            return i;
        }
    }
    return -1;
}

static int spawn_shrimp(Sim *s, float x, float y, float energy) {
    for (int i = 0; i < MAX_SHRIMP; i++) {
        if (!s->shrimp[i].active) {
            Shrimp *sh = &s->shrimp[i];
            sh->active = true;
            sh->x = clampf(x, 10.0f, (float)TANK_W - 10.0f);
            float sy = sim_substrate_y_at(s, sh->x);
            sh->y = clampf(y, (float)WATERLINE_Y + 12.0f, sy - 2.0f);
            sh->vx = 0.0f;
            sh->vy = 0.0f;
            sh->energy = clampf(energy, 0.35f, 1.0f);
            sh->state_timer = rng_range(s, 2.0f, 8.0f);
            sh->anim_phase = rng_range(s, 0.0f, 6.28f);
            sh->facing = (rng_f(s) < 0.5f) ? -1 : 1;
            sh->swimming = (rng_f(s) < 0.35f);
            sh->tint = (uint8_t)(rng_u64(s) % 3U);
            return i;
        }
    }
    return -1;
}

static int spawn_micro(Sim *s, float x, float y, float energy) {
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        if (!s->microfauna[i].active) {
            Microfauna *m = &s->microfauna[i];
            m->active = true;
            m->kind = (rng_f(s) < 0.55f) ? MICRO_OSTRACOD : MICRO_COPEPOD;
            m->x = clampf(x, 6.0f, (float)TANK_W - 6.0f);
            float sy = sim_substrate_y_at(s, m->x);
            m->y = clampf(y, (float)WATERLINE_Y + 4.0f, sy - 2.0f);
            m->vx = rng_range(s, -6.0f, 6.0f);
            m->vy = rng_range(s, -3.0f, 3.0f);
            m->energy = clampf(energy, 0.35f, 1.0f);
            m->hop_timer = rng_range(s, 0.2f, 1.5f);
            return i;
        }
    }
    return -1;
}

static int spawn_hydra(Sim *s, float x, float y, int plant_idx, float plant_frac, float energy) {
    for (int i = 0; i < MAX_HYDRA; i++) {
        if (!s->hydra[i].active) {
            Hydra *h = &s->hydra[i];
            h->active = true;
            h->x = clampf(x, 12.0f, (float)TANK_W - 12.0f);
            float sy = sim_substrate_y_at(s, h->x);
            h->y = clampf(y, (float)WATERLINE_Y + 18.0f, sy - 10.0f);
            h->angle = rng_range(s, -1.1f, 1.1f) - (float)(M_PI * 0.5);
            h->length = rng_range(s, 5.0f, 8.0f);
            h->energy = clampf(energy, 0.4f, 1.0f);
            h->phase = rng_range(s, 0.0f, 6.28f);
            h->digest_flash = 0.0f;
            h->plant_idx = plant_idx;
            h->plant_frac = clampf(plant_frac, 0.35f, 0.85f);
            return i;
        }
    }
    return -1;
}

static void spawn_bubble(Sim *s, float x, float y, float radius) {
    for (int i = 0; i < MAX_BUBBLES; i++) {
        if (!s->bubbles[i].active) {
            Bubble *b = &s->bubbles[i];
            b->active = true;
            b->x = x;
            b->y = y;
            b->vy = -rng_range(s, 11.0f, 20.0f);
            b->wobble = rng_range(s, 0.0f, 6.28f);
            b->radius = radius;
            return;
        }
    }
}

void sim_init(Sim *s, uint64_t seed) {
    memset(s, 0, sizeof(*s));
    s->rng_state = seed ? seed : 0x5eedcafe12345678ULL;
    s->ambient_light = 0.65f;
    s->season_temp = 0.5f;

    /* Natural sloped/rolling substrate bed visible against the glass pane */
    float p1 = rng_range(s, 0.0f, 6.28f);
    float p2 = rng_range(s, 0.0f, 6.28f);
    float slope = rng_range(s, -5.0f, 5.0f);
    for (int x = 0; x < TANK_W; x++) {
        float u = (float)x / (float)TANK_W;
        float h = 148.0f
                + slope * (u - 0.5f)
                + 4.5f * sinf(u * 2.0f * (float)M_PI + p1)
                + 2.2f * sinf(u * 5.0f * (float)M_PI + p2);
        s->substrate_y[x] = clampf(h, 138.0f, 158.0f);
        s->strata_offset[x] = 9.0f + 3.0f * sinf(u * 3.0f * (float)M_PI + p2 * 0.7f);
    }

    /* Decorative pebbles embedded in substrate cross-section */
    for (int i = 0; i < MAX_PEBBLES; i++) {
        float px = rng_range(s, 6.0f, (float)TANK_W - 6.0f);
        float sy = sim_substrate_y_at(s, px);
        s->pebbles[i].x = px;
        s->pebbles[i].y = rng_range(s, sy + 1.0f, (float)TANK_H - 4.0f);
        s->pebbles[i].rx = rng_range(s, 2.0f, 5.5f);
        s->pebbles[i].ry = rng_range(s, 1.3f, 3.2f);
        s->pebbles[i].shade = (uint8_t)(rng_u64(s) % 4U);
    }

    /* Initialize water and substrate chemistry fields */
    for (int gy = 0; gy < GRID_H; gy++) {
        for (int gx = 0; gx < GRID_W; gx++) {
            Cell *c = &s->grid[grid_idx(gx, gy)];
            if (cell_is_air(gy)) {
                c->light = s->ambient_light;
                c->o2 = 0.90f;
                c->nutrients = 0.0f;
                c->detritus = 0.0f;
                c->water_algae = 0.0f;
            } else if (cell_is_substrate(s, gx, gy)) {
                c->light = 0.02f;
                c->o2 = 0.35f;
                c->nutrients = rng_range(s, 0.55f, 0.85f);
                c->detritus = rng_range(s, 0.45f, 0.80f);
                c->water_algae = 0.0f;
            } else {
                c->light = s->ambient_light * 0.8f;
                c->o2 = 0.82f;
                c->nutrients = rng_range(s, 0.30f, 0.45f);
                c->detritus = rng_range(s, 0.02f, 0.06f);
                c->water_algae = rng_range(s, 0.04f, 0.09f);
            }
        }
    }

    /* Initial light dusting of biofilm on glass (heavier near substrate & corners) */
    for (int by = 0; by < BIO_H; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        for (int bx = 0; bx < BIO_W; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            if (y < WATERLINE_Y + 2 || y > sim_substrate_y_at(s, x) + 2) {
                s->biofilm[bio_idx(bx, by)] = 0.0f;
            } else {
                float edge = fabsf(x / (float)TANK_W - 0.5f) * 2.0f;
                float depth = (y - WATERLINE_Y) / 140.0f;
                float base = 0.08f + 0.14f * edge * edge + 0.10f * depth + rng_range(s, 0.0f, 0.06f);
                s->biofilm[bio_idx(bx, by)] = clampf(base, 0.0f, 0.45f);
            }
        }
    }

    /* Seed initial rooted plants in natural clumps */
    int num_init_plants = 16;
    for (int i = 0; i < num_init_plants; i++) {
        float x;
        if (i < 6) {
            x = rng_range(s, 18.0f, 95.0f);
        } else if (i < 11) {
            x = rng_range(s, 130.0f, 205.0f);
        } else {
            x = rng_range(s, 225.0f, 302.0f);
        }
        PlantKind kind = (i % 2 == 0) ? PLANT_VAL : PLANT_STEM;
        spawn_plant(s, kind, x, rng_range(s, 26.0f, 78.0f), rng_range(s, 0.6f, 0.9f));
    }

    /* Seed floating duckweed patches */
    for (int i = 0; i < 16; i++) {
        float cluster = (i < 8) ? rng_range(s, 20.0f, 110.0f) : rng_range(s, 200.0f, 295.0f);
        spawn_duckweed(s, cluster, rng_range(s, 1.5f, 2.4f), rng_range(s, 0.6f, 0.9f));
    }

    /* Seed cleanup crew: detritus worms in substrate */
    for (int i = 0; i < 14; i++) {
        spawn_worm(s, rng_range(s, 16.0f, (float)TANK_W - 16.0f), rng_range(s, 0.55f, 0.9f));
    }

    /* Seed glass-grazing snails */
    for (int i = 0; i < 7; i++) {
        float sx = rng_range(s, 20.0f, (float)TANK_W - 20.0f);
        float sy = rng_range(s, (float)WATERLINE_Y + 18.0f, sim_substrate_y_at(s, sx) - 8.0f);
        spawn_snail(s, sx, sy, rng_range(s, 0.85f, 1.2f), rng_range(s, 0.65f, 0.95f));
    }

    /* Seed dwarf shrimp */
    for (int i = 0; i < 6; i++) {
        float sx = rng_range(s, 24.0f, (float)TANK_W - 24.0f);
        float sy = sim_substrate_y_at(s, sx) - rng_range(s, 4.0f, 36.0f);
        spawn_shrimp(s, sx, sy, rng_range(s, 0.65f, 0.95f));
    }

    /* Seed zooplankton / seed shrimp */
    for (int i = 0; i < 28; i++) {
        float mx = rng_range(s, 12.0f, (float)TANK_W - 12.0f);
        float my = rng_range(s, (float)WATERLINE_Y + 10.0f, sim_substrate_y_at(s, mx) - 6.0f);
        spawn_micro(s, mx, my, rng_range(s, 0.55f, 0.95f));
    }

    /* Seed a few top-trophic hydra polyps anchored on stems */
    for (int i = 0; i < 4; i++) {
        int pidx = (i * 3 + 1) % num_init_plants;
        Plant *p = &s->plants[pidx];
        float sy = sim_substrate_y_at(s, p->x);
        float frac = rng_range(s, 0.45f, 0.78f);
        spawn_hydra(s, p->x, sy - p->height * frac, pidx, frac, rng_range(s, 0.65f, 0.95f));
    }

    /* Ambient drifting micro-motes */
    for (int i = 0; i < MAX_MOTES; i++) {
        s->motes[i].active = true;
        s->motes[i].x = rng_range(s, 4.0f, (float)TANK_W - 4.0f);
        s->motes[i].y = rng_range(s, (float)WATERLINE_Y + 4.0f, 140.0f);
        s->motes[i].vx = rng_range(s, -0.8f, 0.8f);
        s->motes[i].vy = rng_range(s, -0.2f, 0.5f);
        s->motes[i].alpha = rng_range(s, 0.2f, 0.65f);
    }
}

/* --- Sub-step: Light propagation, chemistry, diffusion & biofilm growth --- */
static void step_environment(Sim *s, float dt) {
    /* Compute surface shading from floating duckweed */
    memset(s->surface_shade, 0, sizeof(s->surface_shade));
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (!s->duckweed[i].active) continue;
        int gx = px_to_gx(s->duckweed[i].x);
        s->surface_shade[gx] = clampf(s->surface_shade[gx] + 0.16f * s->duckweed[i].size, 0.0f, 0.68f);
    }

    /* Downward light attenuation through water column */
    for (int gx = 0; gx < GRID_W; gx++) {
        float light = s->ambient_light * (1.0f - s->surface_shade[gx]);
        for (int gy = 0; gy < GRID_H; gy++) {
            Cell *c = &s->grid[grid_idx(gx, gy)];
            if (cell_is_air(gy)) {
                c->light = s->ambient_light;
            } else if (cell_is_substrate(s, gx, gy)) {
                light *= 0.25f;
                c->light = light;
            } else {
                c->light = light;
                /* Water absorption + suspended algae turbidity */
                float atten = 0.032f + 0.18f * c->water_algae;
                light *= (1.0f - atten);
                if (light < 0.01f) light = 0.01f;
            }
        }
    }

    /* Local biological chemistry per cell */
    for (int gy = 0; gy < GRID_H; gy++) {
        for (int gx = 0; gx < GRID_W; gx++) {
            Cell *c = &s->grid[grid_idx(gx, gy)];
            if (cell_is_air(gy)) {
                c->o2 = 0.90f;
                continue;
            }

            bool is_sub = cell_is_substrate(s, gx, gy);

            /* Microbial decomposition: detritus -> dissolved nutrients (uses O2) */
            float o2_factor = 0.35f + 0.65f * clampf(c->o2 / 0.6f, 0.0f, 1.0f);
            float min_rate = (is_sub ? 0.0014f : 0.0009f) * o2_factor * dt;
            float mineralized = c->detritus * min_rate;
            c->detritus = clampf(c->detritus - mineralized, 0.0f, 2.0f);
            c->nutrients = clampf(c->nutrients + mineralized * 0.90f, 0.0f, 1.5f);
            c->o2 = clampf(c->o2 - mineralized * 0.30f, 0.05f, 1.4f);

            if (!is_sub) {
                /* Surface gas exchange near waterline */
                if ((gy * GRID_CELL) <= WATERLINE_Y + GRID_CELL) {
                    c->o2 += (0.85f - c->o2) * (0.065f * dt);
                }

                /* Suspended microalgae (phytoplankton) growth & turnover */
                float n_lim = c->nutrients / (c->nutrients + 0.20f);
                float growth = 0.016f * c->light * n_lim * (c->water_algae + 0.014f)
                             * (1.0f - c->water_algae) * dt;
                float uptake = growth * 0.75f;
                if (uptake > c->nutrients) {
                    uptake = c->nutrients;
                    growth = uptake / 0.75f;
                }
                c->nutrients -= uptake;
                c->water_algae += growth;
                c->o2 = clampf(c->o2 + growth * 0.65f, 0.05f, 1.4f);

                /* Natural mortality/sinking of suspended algae */
                float decay = c->water_algae * (0.0040f + 0.0045f * c->water_algae) * dt;
                c->water_algae = clampf(c->water_algae - decay, 0.002f, 1.0f);
                c->detritus = clampf(c->detritus + decay * 0.80f, 0.0f, 2.0f);
                c->o2 = clampf(c->o2 - c->water_algae * 0.0012f * dt, 0.05f, 1.4f);
            }
        }
    }

    /* Diffusion & gravity settling of detritus */
    memcpy(s->grid_tmp, s->grid, sizeof(s->grid));
    float diff_water = clampf(0.14f * dt, 0.0f, 0.20f);
    float diff_sub   = clampf(0.03f * dt, 0.0f, 0.08f);
    float settle     = clampf(0.12f * dt, 0.0f, 0.22f);

    for (int gy = 0; gy < GRID_H; gy++) {
        if (cell_is_air(gy)) continue;
        for (int gx = 0; gx < GRID_W; gx++) {
            int idx = grid_idx(gx, gy);
            bool is_sub = cell_is_substrate(s, gx, gy);
            float d = is_sub ? diff_sub : diff_water;

            Cell *dst = &s->grid[idx];
            const Cell *src = &s->grid_tmp[idx];

            float sum_o2 = 0.0f, sum_n = 0.0f, sum_a = 0.0f;
            int nb = 0;
            const int dirs[4][2] = {{-1,0}, {1,0}, {0,-1}, {0,1}};
            for (int k = 0; k < 4; k++) {
                int nx = gx + dirs[k][0];
                int ny = gy + dirs[k][1];
                if (nx < 0 || nx >= GRID_W || ny < 0 || ny >= GRID_H) continue;
                if (cell_is_air(ny)) continue;
                const Cell *nc = &s->grid_tmp[grid_idx(nx, ny)];
                sum_o2 += nc->o2;
                sum_n  += nc->nutrients;
                if (!is_sub && !cell_is_substrate(s, nx, ny)) {
                    sum_a += nc->water_algae;
                } else {
                    sum_a += src->water_algae;
                }
                nb++;
            }
            if (nb > 0) {
                float inv = 1.0f / (float)nb;
                dst->o2 = clampf(src->o2 + (sum_o2 * inv - src->o2) * d, 0.05f, 1.4f);
                dst->nutrients = clampf(src->nutrients + (sum_n * inv - src->nutrients) * d, 0.0f, 1.5f);
                if (!is_sub) {
                    dst->water_algae = clampf(src->water_algae + (sum_a * inv - src->water_algae) * (d * 0.7f), 0.004f, 1.0f);
                }
            }

            /* Detritus slowly sinks through water column onto substrate top */
            if (!is_sub && gy + 1 < GRID_H) {
                float fallen = src->detritus * settle;
                dst->detritus = clampf(dst->detritus - fallen, 0.0f, 2.0f);
                s->grid[grid_idx(gx, gy + 1)].detritus =
                    clampf(s->grid[grid_idx(gx, gy + 1)].detritus + fallen, 0.0f, 2.0f);
            }
        }
    }

    /* Front-glass biofilm growth (periphyton / glass algae) */
    for (int by = 0; by < BIO_H; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        if (y < WATERLINE_Y + 2) continue;
        int gy = px_to_gy(y);
        for (int bx = 0; bx < BIO_W; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            if (y > sim_substrate_y_at(s, x) + 1.0f) {
                s->biofilm[bio_idx(bx, by)] = 0.0f;
                continue;
            }
            int gx = px_to_gx(x);
            Cell *c = &s->grid[grid_idx(gx, gy)];
            float *bf = &s->biofilm[bio_idx(bx, by)];

            /* Biofilm grows when light + nutrients are present, slightly self-limiting */
            float n_lim = c->nutrients / (c->nutrients + 0.14f);
            float l_lim = c->light / (c->light + 0.25f);
            float grow = 0.0125f * l_lim * n_lim * (*bf + 0.065f) * (1.0f - *bf) * dt;
            float slough = (*bf) * (*bf) * 0.0016f * dt;
            *bf = clampf(*bf + grow - slough, 0.0f, 1.0f);

            /* Small nutrient consumption & O2 production */
            float uptake = grow * 0.14f;
            if (c->nutrients > uptake) {
                c->nutrients -= uptake;
            }
            c->o2 = clampf(c->o2 + grow * 0.10f, 0.05f, 1.4f);
            c->detritus = clampf(c->detritus + slough * 0.18f, 0.0f, 2.0f);
        }
    }
}

/* --- Sub-step: Rooted plants & floating duckweed --- */
static void step_plants(Sim *s, float dt) {
    int active_plants = 0;
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (s->plants[i].active) active_plants++;
    }

    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;

        float sy = sim_substrate_y_at(s, p->x);
        int gx = px_to_gx(p->x);
        int gy_root = px_to_gy(sy + 4.0f);
        int gy_mid  = px_to_gy(sy - p->height * 0.55f);
        int gy_top  = px_to_gy(sy - p->height * 0.90f);

        Cell *c_root = &s->grid[grid_idx(gx, gy_root)];
        Cell *c_mid  = &s->grid[grid_idx(gx, gy_mid)];
        Cell *c_top  = &s->grid[grid_idx(gx, gy_top)];

        /* Average light across upper half of plant with hyperbolic P-I saturation */
        float light = 0.45f * c_mid->light + 0.55f * c_top->light;
        float l_curve = light / (light + 0.26f);
        /* Rooted plants pull nutrients primarily from substrate + slightly from water */
        float avail_n = 0.72f * c_root->nutrients + 0.28f * c_mid->nutrients;
        float n_factor = avail_n / (avail_n + 0.16f);

        float photo = 0.0135f * l_curve * n_factor * dt;
        float resp  = (0.0021f + 0.0020f * (p->height / 110.0f)) * dt;

        /* Nutrient uptake & O2 production */
        float n_take = photo * 0.52f;
        float from_root = fminf(c_root->nutrients, n_take * 0.75f);
        float from_mid  = fminf(c_mid->nutrients,  n_take - from_root);
        c_root->nutrients -= from_root;
        c_mid->nutrients  -= from_mid;

        float actual_photo = (n_take > 1e-6f) ? photo * ((from_root + from_mid) / n_take) : 0.0f;
        c_mid->o2  = clampf(c_mid->o2  + actual_photo * 0.55f - resp * 0.95f, 0.05f, 1.4f);
        c_top->o2  = clampf(c_top->o2  + actual_photo * 0.38f - resp * 0.30f, 0.05f, 1.4f);
        /* Roots slightly oxygenate the substrate around them */
        c_root->o2 = clampf(c_root->o2 + actual_photo * 0.22f, 0.05f, 1.4f);

        /* Continuous minor leaf turnover feeds the detritus/cleanup cycle */
        float turnover = (0.0025f + 0.0025f * (p->height / 110.0f)) * dt;
        c_root->detritus = clampf(c_root->detritus + turnover * 0.85f, 0.0f, 2.0f);

        p->energy = clampf(p->energy + (actual_photo - resp) * 1.4f, 0.0f, 1.0f);

        /* Growth or dieback */
        if (p->energy > 0.52f) {
            float grow_px = (p->energy - 0.48f) * 0.22f * dt;
            if (p->height < p->max_height) {
                p->height = fminf(p->max_height, p->height + grow_px);
                p->energy -= grow_px * 0.006f;
            }
            p->health = clampf(p->health + 0.015f * dt, 0.0f, 1.0f);
        } else if (p->energy < 0.26f) {
            float shed = (0.28f - p->energy) * 0.18f * dt;
            p->height -= shed;
            p->health = clampf(p->health - 0.012f * dt, 0.0f, 1.0f);
            /* Shedding leaves become detritus */
            c_mid->detritus = clampf(c_mid->detritus + shed * 0.045f, 0.0f, 2.0f);
        }

        /* O2 pearling bubbles when photosynthesis is vigorous */
        if (actual_photo > resp * 1.30f && light > 0.42f && p->height > 18.0f) {
            p->pearling += (actual_photo - resp) * 18.0f;
            if (p->pearling >= 1.0f) {
                p->pearling = 0.0f;
                float by = sy - p->height * rng_range(s, 0.45f, 0.92f);
                spawn_bubble(s, p->x + rng_range(s, -4.0f, 4.0f), by, rng_range(s, 0.7f, 1.3f));
            }
        }

        /* Vegetative propagation (runners) when thriving and not overcrowded */
        if (p->energy > 0.84f && p->height > 34.0f && active_plants < 26 && rng_f(s) < 0.0035f * dt) {
            float nx = p->x + rng_range(s, -26.0f, 26.0f);
            if (nx > 14.0f && nx < (float)TANK_W - 14.0f) {
                bool too_close = false;
                for (int j = 0; j < MAX_PLANTS; j++) {
                    if (s->plants[j].active && fabsf(s->plants[j].x - nx) < 7.5f) {
                        too_close = true;
                        break;
                    }
                }
                if (!too_close) {
                    spawn_plant(s, p->kind, nx, rng_range(s, 10.0f, 16.0f), 0.55f);
                    p->energy -= 0.28f;
                    active_plants++;
                }
            }
        }

        /* Plant death returns biomass to substrate detritus */
        if (p->height < 4.5f) {
            c_root->detritus = clampf(c_root->detritus + 0.24f, 0.0f, 2.0f);
            p->active = false;
            active_plants--;
        }
    }

    /* Dormant rhizome sprouting if plants drop very low */
    if (active_plants < 6) {
        s->dormant_plant += dt;
        if (s->dormant_plant > 35.0f && s->ambient_light > 0.16f) {
            s->dormant_plant = 0.0f;
            spawn_plant(s, (rng_f(s) < 0.5f) ? PLANT_VAL : PLANT_STEM,
                        rng_range(s, 22.0f, (float)TANK_W - 22.0f), 12.0f, 0.58f);
        }
    } else {
        s->dormant_plant = 0.0f;
    }

    /* Floating duckweed */
    int active_dw = 0;
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (s->duckweed[i].active) active_dw++;
    }
    int gy_surf = px_to_gy((float)WATERLINE_Y + 3.0f);
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;

        /* Gentle surface drift */
        d->vx += sinf((float)s->sim_time * 0.22f + d->phase) * 0.18f * dt;
        d->vx *= expf(-1.2f * dt);
        d->x += d->vx * dt;
        if (d->x < 5.0f) { d->x = 5.0f; d->vx = fabsf(d->vx); }
        if (d->x > (float)TANK_W - 5.0f) { d->x = (float)TANK_W - 5.0f; d->vx = -fabsf(d->vx); }

        int gx = px_to_gx(d->x);
        Cell *c = &s->grid[grid_idx(gx, gy_surf)];
        float n_fac = c->nutrients / (c->nutrients + 0.20f);
        float l_fac = s->ambient_light / (s->ambient_light + 0.25f);
        float crowd = 1.0f - clampf(s->surface_shade[gx] * 1.25f, 0.0f, 0.88f);
        float photo = 0.017f * l_fac * n_fac * crowd * dt;
        float resp  = 0.0022f * dt;

        float take = fminf(c->nutrients, photo * 0.50f);
        c->nutrients -= take;
        c->detritus = clampf(c->detritus + resp * 0.35f, 0.0f, 2.0f);
        d->energy = clampf(d->energy + (photo - resp) * 1.2f, 0.0f, 1.0f);

        if (d->energy > 0.85f && active_dw < 28 && rng_f(s) < 0.0045f * dt) {
            float nx = d->x + rng_range(s, -10.0f, 10.0f);
            spawn_duckweed(s, nx, rng_range(s, 1.3f, 2.2f), 0.50f);
            d->energy -= 0.35f;
            active_dw++;
        } else if (d->energy <= 0.03f) {
            c->detritus = clampf(c->detritus + 0.08f, 0.0f, 2.0f);
            d->active = false;
            active_dw--;
        }
    }

    if (active_dw < 4) {
        s->dormant_duckweed += dt;
        if (s->dormant_duckweed > 45.0f && s->ambient_light > 0.20f) {
            s->dormant_duckweed = 0.0f;
            spawn_duckweed(s, rng_range(s, 16.0f, (float)TANK_W - 16.0f), 1.5f, 0.55f);
        }
    } else {
        s->dormant_duckweed = 0.0f;
    }
}

/* --- Sub-step: Cleanup crew (detritus worms) --- */
static void step_worms(Sim *s, float dt) {
    int active = 0;
    for (int i = 0; i < MAX_WORMS; i++) {
        if (s->worms[i].active) active++;
    }

    for (int i = 0; i < MAX_WORMS; i++) {
        Worm *w = &s->worms[i];
        if (!w->active) continue;

        int gx = px_to_gx(w->x);
        float sy = sim_substrate_y_at(s, w->x);
        int gy_sub = px_to_gy(sy + 4.0f);
        int gy_wat = px_to_gy(sy - 4.0f);

        Cell *c_sub = &s->grid[grid_idx(gx, gy_sub)];
        Cell *c_wat = &s->grid[grid_idx(gx, gy_wat)];

        /* Worms slowly crawl horizontally toward richer detritus */
        float best_dx = 0.0f;
        if (gx > 0 && gx < GRID_W - 1) {
            float dl = s->grid[grid_idx(gx - 1, gy_sub)].detritus;
            float dr = s->grid[grid_idx(gx + 1, gy_sub)].detritus;
            best_dx = (dr - dl) * 2.5f;
        }
        w->x = clampf(w->x + (best_dx + sinf((float)s->sim_time * 0.4f + w->phase) * 0.4f) * dt,
                      8.0f, (float)TANK_W - 8.0f);
        sy = sim_substrate_y_at(s, w->x);
        w->y = clampf(w->y, sy + 2.0f, (float)TANK_H - 5.0f);

        /* Real tubifex behavior: poke tail higher out of substrate when O2 is low */
        float target_emerge = clampf(0.18f + (0.78f - c_wat->o2) * 1.1f, 0.08f, 0.95f);
        w->emerge += (target_emerge - w->emerge) * clampf(0.4f * dt, 0.0f, 1.0f);

        /* Consume substrate detritus and accelerate mineralization -> nutrients */
        float eat = fminf(c_sub->detritus, 0.0045f * dt);
        c_sub->detritus -= eat;
        c_sub->nutrients = clampf(c_sub->nutrients + eat * 0.85f, 0.0f, 1.5f);
        c_wat->o2 = clampf(c_wat->o2 - eat * 0.25f, 0.05f, 1.4f);

        float met = 0.0020f * dt;
        w->energy = clampf(w->energy + eat * 1.35f - met, 0.0f, 1.0f);

        if (w->energy > 0.84f && active < 22 && rng_f(s) < 0.005f * dt) {
            spawn_worm(s, w->x + rng_range(s, -14.0f, 14.0f), 0.50f);
            w->energy -= 0.34f;
            active++;
        } else if (w->energy <= 0.02f) {
            c_sub->detritus = clampf(c_sub->detritus + 0.08f, 0.0f, 2.0f);
            w->active = false;
            active--;
        }
    }

    if (active < 5) {
        s->dormant_worm += dt;
        if (s->dormant_worm > 40.0f) {
            s->dormant_worm = 0.0f;
            spawn_worm(s, rng_range(s, 18.0f, (float)TANK_W - 18.0f), 0.55f);
        }
    } else {
        s->dormant_worm = 0.0f;
    }
}

/* --- Sub-step: Glass-grazing snails & egg clutches --- */
static void step_snails(Sim *s, float dt) {
    int active_snails = 0;
    for (int i = 0; i < MAX_SNAILS; i++) {
        if (s->snails[i].active) active_snails++;
    }

    /* Incubate snail egg clutches */
    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        e->timer -= dt;
        if (e->timer <= 0.0f) {
            int hatch = (active_snails < 11) ? 2 : 1;
            for (int k = 0; k < hatch && active_snails < 14; k++) {
                if (spawn_snail(s, e->x + rng_range(s, -4.0f, 4.0f),
                                e->y + rng_range(s, -4.0f, 4.0f),
                                0.65f, 0.55f) >= 0) {
                    active_snails++;
                }
            }
            e->active = false;
        }
    }

    for (int i = 0; i < MAX_SNAILS; i++) {
        Snail *sn = &s->snails[i];
        if (!sn->active) continue;

        int bx = px_to_bx(sn->x);
        int by = px_to_by(sn->y);
        int gx = px_to_gx(sn->x);
        int gy = px_to_gy(sn->y);
        Cell *c = &s->grid[grid_idx(gx, gy)];

        /* Sample nearby glass biofilm to steer gently toward greener algae patches */
        float best_val = s->biofilm[bio_idx(bx, by)];
        float steer_x = cosf(sn->heading);
        float steer_y = sinf(sn->heading);

        for (int k = 0; k < 5; k++) {
            float ang = sn->heading + (k - 2) * 0.55f;
            float sx = sn->x + cosf(ang) * 7.0f;
            float sy = sn->y + sinf(ang) * 7.0f;
            if (sx < 6.0f || sx > (float)TANK_W - 6.0f) continue;
            if (sy < (float)WATERLINE_Y + 4.0f || sy > sim_substrate_y_at(s, sx) - 1.0f) continue;
            float v = s->biofilm[bio_idx(px_to_bx(sx), px_to_by(sy))];
            if (v > best_val + 0.015f) {
                best_val = v;
                steer_x = cosf(ang);
                steer_y = sinf(ang);
            }
        }

        /* Smooth wandering heading */
        float target_h = atan2f(steer_y, steer_x) + rng_range(s, -0.35f, 0.35f) * sqrtf(dt);
        float dh = target_h - sn->heading;
        while (dh > (float)M_PI) dh -= (float)(2.0 * M_PI);
        while (dh < -(float)M_PI) dh += (float)(2.0 * M_PI);
        sn->heading += dh * clampf(1.4f * dt, 0.0f, 1.0f);

        /* Slow, hypnotic glass crawling speed (1.3..2.3 px/s) */
        float speed = (1.3f + 0.8f * sn->energy) * (c->o2 < 0.25f ? 0.5f : 1.0f);
        sn->vx = cosf(sn->heading) * speed;
        sn->vy = sinf(sn->heading) * speed;

        sn->x += sn->vx * dt;
        sn->y += sn->vy * dt;

        /* Keep inside submerged glass pane */
        float sub_y = sim_substrate_y_at(s, sn->x);
        if (sn->x < 6.0f) { sn->x = 6.0f; sn->heading = rng_range(s, -1.0f, 1.0f); }
        if (sn->x > (float)TANK_W - 6.0f) { sn->x = (float)TANK_W - 6.0f; sn->heading = (float)M_PI + rng_range(s, -1.0f, 1.0f); }
        if (sn->y < (float)WATERLINE_Y + 4.0f) { sn->y = (float)WATERLINE_Y + 4.0f; sn->heading = rng_range(s, 0.3f, 2.8f); }
        if (sn->y > sub_y + 1.0f) { sn->y = sub_y + 1.0f; sn->heading = -rng_range(s, 0.3f, 2.8f); }

        /* Graze narrow crisp trail right under the snail's foot */
        bx = px_to_bx(sn->x);
        by = px_to_by(sn->y);
        float *center_bf = &s->biofilm[bio_idx(bx, by)];
        float grazed = fminf(*center_bf, 0.24f * dt);
        *center_bf -= grazed;

        /* Can also nibble substrate detritus if crawling along the bottom */
        if (sn->y >= sub_y - 4.0f && c->detritus > 0.02f) {
            float dtake = fminf(c->detritus, 0.008f * dt);
            c->detritus -= dtake;
            grazed += dtake * 0.5f;
        }

        /* Grow slowly, metabolize, excrete detritus */
        sn->size = clampf(sn->size + 0.0010f * dt, 0.65f, 1.32f);
        float met = (0.0042f + (c->o2 < 0.22f ? 0.004f : 0.0f)) * dt;
        sn->energy = clampf(sn->energy + grazed * 0.42f - met, 0.0f, 1.0f);
        c->o2 = clampf(c->o2 - met * 0.30f, 0.05f, 1.4f);
        c->detritus = clampf(c->detritus + grazed * 0.22f, 0.0f, 2.0f);

        /* Lay egg clutch when well-fed */
        sn->egg_timer -= dt;
        if (sn->energy > 0.82f && sn->size > 0.90f && sn->egg_timer <= 0.0f && active_snails < 12) {
            spawn_eggs(s, sn->x, sn->y);
            sn->energy -= 0.34f;
            sn->egg_timer = rng_range(s, 90.0f, 160.0f);
        }

        if (sn->energy <= 0.02f) {
            c->detritus = clampf(c->detritus + 0.16f, 0.0f, 2.0f);
            sn->active = false;
            active_snails--;
        }
    }

    if (active_snails < 3) {
        s->dormant_snail += dt;
        if (s->dormant_snail > 55.0f && s->stats.avg_biofilm > 0.08f) {
            s->dormant_snail = 0.0f;
            float sx = rng_range(s, 20.0f, (float)TANK_W - 20.0f);
            spawn_snail(s, sx, sim_substrate_y_at(s, sx) - 10.0f, 0.68f, 0.65f);
        }
    } else {
        s->dormant_snail = 0.0f;
    }
}

/* --- Sub-step: Dwarf shrimp scavengers --- */
static void step_shrimp(Sim *s, float dt) {
    int active = 0;
    for (int i = 0; i < MAX_SHRIMP; i++) {
        if (s->shrimp[i].active) active++;
    }

    for (int i = 0; i < MAX_SHRIMP; i++) {
        Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;

        sh->anim_phase += dt * (sh->swimming ? 12.0f : 4.5f);
        sh->state_timer -= dt;

        float sy = sim_substrate_y_at(s, sh->x);
        if (sh->state_timer <= 0.0f) {
            sh->swimming = !sh->swimming;
            if (sh->swimming) {
                sh->state_timer = rng_range(s, 1.8f, 5.0f);
                sh->vx = rng_range(s, -15.0f, 15.0f);
                if (fabsf(sh->vx) < 5.0f) sh->vx = (sh->facing >= 0) ? 9.0f : -9.0f;
                sh->vy = rng_range(s, -8.0f, 5.0f);
                sh->facing = (sh->vx >= 0.0f) ? 1 : -1;
            } else {
                sh->state_timer = rng_range(s, 3.5f, 11.0f);
                sh->vx = rng_range(s, -2.5f, 2.5f);
                sh->vy = 0.0f;
                if (fabsf(sh->vx) > 0.3f) sh->facing = (sh->vx >= 0.0f) ? 1 : -1;
            }
        }

        if (sh->swimming) {
            /* Gentle gliding swim */
            sh->vy += sinf(sh->anim_phase * 0.5f) * 3.0f * dt;
            sh->x += sh->vx * dt;
            sh->y += sh->vy * dt;
        } else {
            /* Settle to substrate or cling gently near a plant */
            sh->x += sh->vx * dt;
            float target_y = sy - 2.5f;
            /* Check if near a plant stem to perch on */
            for (int p = 0; p < MAX_PLANTS; p++) {
                if (!s->plants[p].active) continue;
                if (fabsf(s->plants[p].x - sh->x) < 5.0f) {
                    float py_top = sy - s->plants[p].height * 0.8f;
                    if (sh->y >= py_top && sh->y <= sy - 4.0f) {
                        target_y = sh->y;
                        sh->vx *= 0.5f;
                        break;
                    }
                }
            }
            sh->y += (target_y - sh->y) * clampf(2.2f * dt, 0.0f, 1.0f);
        }

        /* Tank walls */
        sy = sim_substrate_y_at(s, sh->x);
        if (sh->x < 8.0f) { sh->x = 8.0f; sh->vx = fabsf(sh->vx); sh->facing = 1; }
        if (sh->x > (float)TANK_W - 8.0f) { sh->x = (float)TANK_W - 8.0f; sh->vx = -fabsf(sh->vx); sh->facing = -1; }
        if (sh->y < (float)WATERLINE_Y + 8.0f) { sh->y = (float)WATERLINE_Y + 8.0f; sh->vy = fabsf(sh->vy); }
        if (sh->y > sy - 2.0f) { sh->y = sy - 2.0f; sh->vy = -fabsf(sh->vy) * 0.5f; }

        int gx = px_to_gx(sh->x);
        int gy = px_to_gy(sh->y);
        int gy_sub = px_to_gy(sy + 2.0f);
        Cell *c = &s->grid[grid_idx(gx, gy)];
        Cell *c_sub = &s->grid[grid_idx(gx, gy_sub)];

        /* Scavenge detritus + nibble biofilm & suspended algae */
        float food = 0.0f;
        if (!sh->swimming) {
            float d1 = fminf(c->detritus, 0.008f * dt);
            c->detritus -= d1;
            food += d1;

            if (sh->y > sy - 10.0f) {
                float d2 = fminf(c_sub->detritus, 0.010f * dt);
                c_sub->detritus -= d2;
                food += d2;
            }

            float *bf = &s->biofilm[bio_idx(px_to_bx(sh->x), px_to_by(sh->y))];
            float btake = fminf(*bf, 0.018f * dt);
            *bf -= btake;
            food += btake * 0.35f;
        }

        float met = (0.0034f + (sh->swimming ? 0.0012f : 0.0f) + (c->o2 < 0.28f ? 0.006f : 0.0f)) * dt;
        sh->energy = clampf(sh->energy + food * 1.15f - met, 0.0f, 1.0f);
        c->o2 = clampf(c->o2 - met * 0.4f, 0.05f, 1.4f);
        c->nutrients = clampf(c->nutrients + food * 0.30f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.25f, 0.0f, 2.0f);

        if (sh->energy > 0.85f && c->o2 > 0.45f && active < 10 && rng_f(s) < 0.0035f * dt) {
            spawn_shrimp(s, sh->x + rng_range(s, -6.0f, 6.0f), sh->y - 2.0f, 0.55f);
            sh->energy -= 0.35f;
            active++;
        } else if (sh->energy <= 0.02f) {
            c->detritus = clampf(c->detritus + 0.16f, 0.0f, 2.0f);
            sh->active = false;
            active--;
        }
    }

    if (active < 2) {
        s->dormant_shrimp += dt;
        if (s->dormant_shrimp > 75.0f && s->stats.avg_o2 > 0.45f) {
            s->dormant_shrimp = 0.0f;
            float sx = rng_range(s, 30.0f, (float)TANK_W - 30.0f);
            spawn_shrimp(s, sx, sim_substrate_y_at(s, sx) - 8.0f, 0.65f);
        }
    } else {
        s->dormant_shrimp = 0.0f;
    }
}

/* --- Sub-step: Microfauna (ostracods & copepods) --- */
static void step_microfauna(Sim *s, float dt) {
    int active = 0;
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        if (s->microfauna[i].active) active++;
    }

    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;

        m->hop_timer -= dt;
        if (m->hop_timer <= 0.0f) {
            if (m->kind == MICRO_COPEPOD) {
                /* Jerky characteristic copepod dart */
                m->vx = rng_range(s, -16.0f, 16.0f);
                m->vy = rng_range(s, -11.0f, 9.0f);
                m->hop_timer = rng_range(s, 0.35f, 1.4f);
            } else {
                /* Smooth tumbling ostracod cruise */
                m->vx = rng_range(s, -8.0f, 8.0f);
                m->vy = rng_range(s, -5.0f, 5.0f);
                m->hop_timer = rng_range(s, 0.8f, 2.5f);
            }
        }

        /* Water drag */
        float drag = (m->kind == MICRO_COPEPOD) ? 2.4f : 0.7f;
        m->vx *= expf(-drag * dt);
        m->vy *= expf(-drag * dt);
        m->vy += 0.35f * dt; /* Slight gravity */

        m->x += m->vx * dt;
        m->y += m->vy * dt;

        float sy = sim_substrate_y_at(s, m->x);
        if (m->x < 5.0f) { m->x = 5.0f; m->vx = fabsf(m->vx); }
        if (m->x > (float)TANK_W - 5.0f) { m->x = (float)TANK_W - 5.0f; m->vx = -fabsf(m->vx); }
        if (m->y < (float)WATERLINE_Y + 4.0f) { m->y = (float)WATERLINE_Y + 4.0f; m->vy = fabsf(m->vy); }
        if (m->y > sy - 2.0f) { m->y = sy - 2.0f; m->vy = -fabsf(m->vy) - 1.0f; }

        int gx = px_to_gx(m->x);
        int gy = px_to_gy(m->y);
        Cell *c = &s->grid[grid_idx(gx, gy)];

        /* Graze suspended microalgae & fine detritus proportionally to density */
        float avail_a = fmaxf(0.0f, c->water_algae - 0.005f);
        float eat_a = fminf(avail_a, (0.045f * avail_a) * dt);
        c->water_algae -= eat_a;
        float eat_d = fminf(c->detritus, (0.020f * c->detritus) * dt);
        c->detritus -= eat_d;
        float food = eat_a + eat_d * 0.7f;

        float met = (0.0022f + (c->o2 < 0.22f ? 0.005f : 0.0f)) * dt;
        m->energy = clampf(m->energy + food * 2.4f - met, 0.0f, 1.0f);
        c->o2 = clampf(c->o2 - met * 0.15f, 0.05f, 1.4f);
        c->nutrients = clampf(c->nutrients + food * 0.25f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.20f, 0.0f, 2.0f);

        if (m->energy > 0.80f && active < 56 && rng_f(s) < 0.012f * dt) {
            spawn_micro(s, m->x + rng_range(s, -4.0f, 4.0f), m->y + rng_range(s, -4.0f, 4.0f), 0.50f);
            m->energy -= 0.36f;
            active++;
        } else if (m->energy <= 0.02f) {
            c->detritus = clampf(c->detritus + 0.04f, 0.0f, 2.0f);
            m->active = false;
            active--;
        }
    }

    /* Resting ephippia / eggs hatch when microalgae or detritus is present */
    if (active < 10) {
        s->dormant_micro += dt;
        if (s->dormant_micro > 24.0f) {
            s->dormant_micro = 0.0f;
            float mx = rng_range(s, 14.0f, (float)TANK_W - 14.0f);
            spawn_micro(s, mx, rng_range(s, (float)WATERLINE_Y + 14.0f, sim_substrate_y_at(s, mx) - 10.0f), 0.62f);
        }
    } else {
        s->dormant_micro = 0.0f;
    }
}

/* --- Sub-step: Top trophic layer (Hydra micro-predators) --- */
static void step_hydra(Sim *s, float dt) {
    int active = 0;
    for (int i = 0; i < MAX_HYDRA; i++) {
        if (s->hydra[i].active) active++;
    }

    for (int i = 0; i < MAX_HYDRA; i++) {
        Hydra *h = &s->hydra[i];
        if (!h->active) continue;

        /* Stay attached to host plant stem if still tall enough, otherwise anchor on glass */
        if (h->plant_idx >= 0 && h->plant_idx < MAX_PLANTS && s->plants[h->plant_idx].active) {
            Plant *p = &s->plants[h->plant_idx];
            float sy = sim_substrate_y_at(s, p->x);
            float sway = sinf((float)s->sim_time * 0.9f + p->phase) * (2.5f * h->plant_frac);
            h->x = p->x + sway;
            h->y = sy - p->height * h->plant_frac;
        } else {
            h->plant_idx = -1;
        }

        if (h->digest_flash > 0.0f) {
            h->digest_flash = fmaxf(0.0f, h->digest_flash - dt * 0.8f);
        }

        /* Tip of tentacles position */
        float sway_ang = h->angle + 0.25f * sinf((float)s->sim_time * 1.1f + h->phase);
        float tip_x = h->x + cosf(sway_ang) * (h->length + 3.0f);
        float tip_y = h->y + sinf(sway_ang) * (h->length + 3.0f);

        /* Hunt passing microfauna within tentacle reach */
        if (h->energy < 0.94f) {
            float reach2 = 12.5f * 12.5f;
            for (int m = 0; m < MAX_MICROFAUNA; m++) {
                Microfauna *prey = &s->microfauna[m];
                if (!prey->active) continue;
                float dx = prey->x - tip_x;
                float dy = prey->y - tip_y;
                if (dx * dx + dy * dy <= reach2) {
                    prey->active = false;
                    h->energy = clampf(h->energy + 0.36f, 0.0f, 1.0f);
                    h->digest_flash = 1.0f;
                    break;
                }
            }
        }

        int gx = px_to_gx(h->x);
        int gy = px_to_gy(h->y);
        Cell *c = &s->grid[grid_idx(gx, gy)];

        float met = (0.00085f + (c->o2 < 0.25f ? 0.003f : 0.0f)) * dt;
        h->energy = clampf(h->energy - met, 0.0f, 1.0f);
        h->length = 4.2f + 4.0f * h->energy;
        c->nutrients = clampf(c->nutrients + met * 0.15f, 0.0f, 1.5f);

        /* Budding new polyp when well-fed */
        if (h->energy > 0.86f && active < 9 && rng_f(s) < 0.0035f * dt) {
            spawn_hydra(s, h->x + rng_range(s, -12.0f, 12.0f),
                        h->y + rng_range(s, -10.0f, 10.0f),
                        h->plant_idx, clampf(h->plant_frac + rng_range(s, -0.18f, 0.18f), 0.35f, 0.85f),
                        0.55f);
            h->energy -= 0.38f;
            active++;
        } else if (h->energy <= 0.02f) {
            c->detritus = clampf(c->detritus + 0.06f, 0.0f, 2.0f);
            h->active = false;
            active--;
        }
    }

    /* Dormant hydra cysts re-emerge if zooplankton prey is abundant */
    if (active < 2) {
        s->dormant_hydra += dt;
        if (s->dormant_hydra > 70.0f && s->stats.microfauna >= 14) {
            s->dormant_hydra = 0.0f;
            int pidx = -1;
            for (int i = 0; i < MAX_PLANTS; i++) {
                if (s->plants[i].active && s->plants[i].height > 26.0f) {
                    pidx = i;
                    break;
                }
            }
            float hx = (pidx >= 0) ? s->plants[pidx].x : rng_range(s, 30.0f, (float)TANK_W - 30.0f);
            float hy = sim_substrate_y_at(s, hx) - 35.0f;
            spawn_hydra(s, hx, hy, pidx, 0.6f, 0.65f);
        }
    } else {
        s->dormant_hydra = 0.0f;
    }
}

/* --- Sub-step: Bubbles & gentle water motes --- */
static void step_particles(Sim *s, float dt) {
    for (int i = 0; i < MAX_BUBBLES; i++) {
        Bubble *b = &s->bubbles[i];
        if (!b->active) continue;
        b->wobble += dt * 4.5f;
        b->x += sinf(b->wobble) * 3.0f * dt;
        b->y += b->vy * dt;
        if (b->y <= (float)WATERLINE_Y + 1.0f) {
            b->active = false;
        }
    }

    for (int i = 0; i < MAX_MOTES; i++) {
        Mote *m = &s->motes[i];
        if (!m->active) continue;
        float drift_x = 0.6f * sinf((float)s->sim_time * 0.25f + m->y * 0.06f);
        m->x += (m->vx + drift_x) * dt;
        m->y += m->vy * dt;
        float sy = sim_substrate_y_at(s, m->x);
        if (m->x < 2.0f) m->x = (float)TANK_W - 3.0f;
        if (m->x > (float)TANK_W - 2.0f) m->x = 3.0f;
        if (m->y > sy - 2.0f) {
            m->y = (float)WATERLINE_Y + 4.0f;
            m->x = rng_range(s, 6.0f, (float)TANK_W - 6.0f);
        }
        if (m->y < (float)WATERLINE_Y + 2.0f) {
            m->y = (float)WATERLINE_Y + 2.0f;
            m->vy = fabsf(m->vy);
        }
    }
}

static void update_stats(Sim *s) {
    SimStats st;
    memset(&st, 0, sizeof(st));

    int water_cells = 0;
    int sub_cells = 0;
    for (int gy = 0; gy < GRID_H; gy++) {
        if (cell_is_air(gy)) continue;
        for (int gx = 0; gx < GRID_W; gx++) {
            const Cell *c = &s->grid[grid_idx(gx, gy)];
            if (cell_is_substrate(s, gx, gy)) {
                st.avg_detritus += c->detritus;
                sub_cells++;
            } else {
                st.avg_o2 += c->o2;
                st.avg_nutrients += c->nutrients;
                st.avg_water_algae += c->water_algae;
                water_cells++;
            }
        }
    }
    if (water_cells > 0) {
        st.avg_o2 /= (float)water_cells;
        st.avg_nutrients /= (float)water_cells;
        st.avg_water_algae /= (float)water_cells;
    }
    if (sub_cells > 0) {
        st.avg_detritus /= (float)sub_cells;
    }

    int bio_cells = 0;
    for (int by = 0; by < BIO_H; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        if (y < WATERLINE_Y + 2) continue;
        for (int bx = 0; bx < BIO_W; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            if (y <= sim_substrate_y_at(s, x)) {
                st.avg_biofilm += s->biofilm[bio_idx(bx, by)];
                bio_cells++;
            }
        }
    }
    if (bio_cells > 0) {
        st.avg_biofilm /= (float)bio_cells;
    }

    for (int i = 0; i < MAX_PLANTS; i++) {
        if (s->plants[i].active) {
            st.plants++;
            st.total_plant_biomass += s->plants[i].height;
        }
    }
    for (int i = 0; i < MAX_DUCKWEED; i++)   if (s->duckweed[i].active) st.duckweed++;
    for (int i = 0; i < MAX_WORMS; i++)      if (s->worms[i].active) st.worms++;
    for (int i = 0; i < MAX_SNAILS; i++)     if (s->snails[i].active) st.snails++;
    for (int i = 0; i < MAX_EGGS; i++)       if (s->eggs[i].active) st.eggs++;
    for (int i = 0; i < MAX_SHRIMP; i++)     if (s->shrimp[i].active) st.shrimp++;
    for (int i = 0; i < MAX_MICROFAUNA; i++) if (s->microfauna[i].active) st.microfauna++;
    for (int i = 0; i < MAX_HYDRA; i++)      if (s->hydra[i].active) st.hydra++;
    for (int i = 0; i < MAX_BUBBLES; i++)    if (s->bubbles[i].active) st.bubbles++;

    s->stats = st;
}

void sim_step_coarse(Sim *s, float dt, float ambient_light, float season_temp, float max_substep) {
    s->ambient_light = clampf(ambient_light, 0.05f, 1.0f);
    s->season_temp = clampf(season_temp, 0.0f, 1.0f);
    if (max_substep < 0.05f) max_substep = 0.05f;
    if (max_substep > 4.0f) max_substep = 4.0f;

    /* Mild Q10 seasonal metabolic scaling: cooler winter water slows turnover (~0.78x),
     * warmer summer water accelerates growth and cycling (~1.16x). */
    float bio_scale = 0.78f + 0.38f * s->season_temp;

    /* Sub-step if dt is large (e.g., fast-forward or offline catch-up) to keep math rock-solid */
    float remaining = dt;
    while (remaining > 0.0f) {
        float step = (remaining > max_substep) ? max_substep : remaining;
        remaining -= step;
        s->sim_time += (double)step;

        float bio_step = step * bio_scale;
        step_environment(s, bio_step);
        step_plants(s, bio_step);
        step_worms(s, bio_step);
        step_snails(s, bio_step);
        step_shrimp(s, bio_step);
        step_microfauna(s, bio_step);
        step_hydra(s, bio_step);
        step_particles(s, step);
    }

    update_stats(s);
}

void sim_step(Sim *s, float dt, float ambient_light, float season_temp) {
    sim_step_coarse(s, dt, ambient_light, season_temp, 0.25f);
}
