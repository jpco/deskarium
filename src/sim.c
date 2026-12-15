#include "sim.h"

#include <math.h>
#include <stdlib.h>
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

static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int calc_waterline_y(int height) {
    return clampi((int)roundf((float)height * 0.078f), 10, 18);
}

void sim_compute_dims(int out_w, int out_h, int pixel_size, int *tw_out, int *th_out) {
    if (out_w < 16) out_w = 16;
    if (out_h < 16) out_h = 16;
    if (pixel_size < 1) pixel_size = 1;

    float fw = (float)out_w / (float)pixel_size;
    float fh = (float)out_h / (float)pixel_size;

    /* Scale uniformly if larger than max bounds to preserve exact aspect ratio */
    float down = 1.0f;
    if (fw > (float)MAX_TANK_W) down = fminf(down, (float)MAX_TANK_W / fw);
    if (fh > (float)MAX_TANK_H) down = fminf(down, (float)MAX_TANK_H / fh);
    fw *= down;
    fh *= down;

    /* Scale uniformly up if smaller than min bounds (still clamped to max) */
    float up = 1.0f;
    if (fw < (float)MIN_TANK_W) up = fmaxf(up, (float)MIN_TANK_W / fw);
    if (fh < (float)MIN_TANK_H) up = fmaxf(up, (float)MIN_TANK_H / fh);
    fw *= up;
    fh *= up;

    int tw = clampi((int)roundf(fw), MIN_TANK_W, MAX_TANK_W);
    int th = clampi((int)roundf(fh), MIN_TANK_H, MAX_TANK_H);
    if (tw_out) *tw_out = tw;
    if (th_out) *th_out = th;
}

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

float sim_substrate_y_at(const Sim *s, float x) {
    if (!s || !s->substrate_y || s->width <= 0) return 148.0f;
    int ix = clampi((int)x, 0, s->width - 1);
    return s->substrate_y[ix];
}

static bool cell_is_substrate(const Sim *s, int gx, int gy) {
    float cx = (gx + 0.5f) * GRID_CELL;
    float cy = (gy + 0.5f) * GRID_CELL;
    return cy >= sim_substrate_y_at(s, cx);
}

static bool cell_is_air(const Sim *s, int gy) {
    return (gy + 0.5f) * GRID_CELL < (float)s->waterline_y;
}

/* Scaling helpers relative to the canonical 320x180 reference tank */
static float sim_width_scale(const Sim *s) {
    return clampf((float)s->width / (float)DEFAULT_TANK_W, 0.38f, 2.2f);
}

static float sim_area_scale(const Sim *s) {
    float ref = (float)(DEFAULT_TANK_W * DEFAULT_TANK_H);
    return clampf(((float)s->width * (float)s->height) / ref, 0.35f, 2.8f);
}

static int scaled_cap(int base, float scale, int hard_max) {
    int v = (int)roundf((float)base * scale);
    if (v < 2) v = 2;
    if (v > hard_max) v = hard_max;
    return v;
}

static bool alloc_fields(Sim *s, int w, int h) {
    int gw = (w + GRID_CELL - 1) / GRID_CELL;
    int gh = (h + GRID_CELL - 1) / GRID_CELL;
    int bw = (w + BIO_CELL - 1) / BIO_CELL;
    int bh = (h + BIO_CELL - 1) / BIO_CELL;

    float *sub_y  = calloc((size_t)w, sizeof(float));
    float *strata = calloc((size_t)w, sizeof(float));
    Cell  *grid   = calloc((size_t)(gw * gh), sizeof(Cell));
    Cell  *gtmp   = calloc((size_t)(gw * gh), sizeof(Cell));
    float *bio    = calloc((size_t)(bw * bh), sizeof(float));
    float *shade  = calloc((size_t)gw, sizeof(float));

    if (!sub_y || !strata || !grid || !gtmp || !bio || !shade) {
        free(sub_y); free(strata); free(grid); free(gtmp); free(bio); free(shade);
        return false;
    }

    s->width = w;
    s->height = h;
    s->waterline_y = calc_waterline_y(h);
    s->grid_w = gw;
    s->grid_h = gh;
    s->bio_w = bw;
    s->bio_h = bh;

    s->substrate_y = sub_y;
    s->strata_offset = strata;
    s->grid = grid;
    s->grid_tmp = gtmp;
    s->biofilm = bio;
    s->surface_shade = shade;
    return true;
}

void sim_destroy(Sim *s) {
    if (!s) return;
    free(s->substrate_y);
    free(s->strata_offset);
    free(s->grid);
    free(s->grid_tmp);
    free(s->biofilm);
    free(s->surface_shade);
    s->substrate_y = NULL;
    s->strata_offset = NULL;
    s->grid = NULL;
    s->grid_tmp = NULL;
    s->biofilm = NULL;
    s->surface_shade = NULL;
    s->width = 0;
    s->height = 0;
}

/* --- Spawners --- */

static int spawn_plant(Sim *s, PlantKind kind, float x, float height, float energy) {
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (!s->plants[i].active) {
            Plant *p = &s->plants[i];
            p->active = true;
            p->kind = kind;
            p->x = clampf(x, 10.0f, (float)s->width - 10.0f);
            float sy = sim_substrate_y_at(s, p->x);
            float depth = fmaxf(28.0f, sy - (float)s->waterline_y - 6.0f);
            p->max_height = (kind == PLANT_VAL)
                ? rng_range(s, depth * 0.56f, depth * 0.90f)
                : rng_range(s, depth * 0.42f, depth * 0.78f);
            p->height = clampf(height, 6.0f, p->max_height);
            p->energy = clampf(energy, 0.25f, 1.0f);
            p->health = 0.85f;
            float sub_thick = fmaxf(12.0f, (float)s->height - sy);
            p->root_depth = rng_range(s, sub_thick * 0.28f, sub_thick * 0.65f);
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
            d->x = clampf(x, 6.0f, (float)s->width - 6.0f);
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
            w->x = clampf(x, 8.0f, (float)s->width - 8.0f);
            float sy = sim_substrate_y_at(s, w->x);
            w->y = rng_range(s, sy + 2.0f, (float)s->height - 4.0f);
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
            sn->x = clampf(x, 6.0f, (float)s->width - 6.0f);
            float sy = sim_substrate_y_at(s, sn->x);
            sn->y = clampf(y, (float)s->waterline_y + 4.0f, sy + 1.0f);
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
            e->x = clampf(x, 6.0f, (float)s->width - 6.0f);
            e->y = clampf(y, (float)s->waterline_y + 6.0f, sim_substrate_y_at(s, e->x) - 4.0f);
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
            sh->x = clampf(x, 8.0f, (float)s->width - 8.0f);
            float sy = sim_substrate_y_at(s, sh->x);
            sh->y = clampf(y, (float)s->waterline_y + 10.0f, sy - 2.0f);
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
            m->x = clampf(x, 5.0f, (float)s->width - 5.0f);
            float sy = sim_substrate_y_at(s, m->x);
            m->y = clampf(y, (float)s->waterline_y + 4.0f, sy - 2.0f);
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
            h->x = clampf(x, 10.0f, (float)s->width - 10.0f);
            float sy = sim_substrate_y_at(s, h->x);
            h->y = clampf(y, (float)s->waterline_y + 14.0f, sy - 8.0f);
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

void sim_init_sized(Sim *s, int width, int height, uint64_t seed) {
    sim_destroy(s);
    memset(s, 0, sizeof(*s));
    s->rng_state = seed ? seed : 0x5eedcafe12345678ULL;
    s->ambient_light = 0.65f;
    s->season_temp = 0.5f;

    width = clampi(width, MIN_TANK_W, MAX_TANK_W);
    height = clampi(height, MIN_TANK_H, MAX_TANK_H);
    if (!alloc_fields(s, width, height)) {
        return;
    }

    float wscale = sim_width_scale(s);
    float ascale = sim_area_scale(s);

    /* Natural sloped/rolling substrate bed (~18% of tank height at bottom) */
    float sub_base = (float)s->height * 0.822f;
    float sub_min  = (float)s->height * 0.74f;
    float sub_max  = (float)s->height * 0.88f;
    float amp_scale = clampf((float)s->height / 180.0f, 0.6f, 1.5f);

    float p1 = rng_range(s, 0.0f, 6.28f);
    float p2 = rng_range(s, 0.0f, 6.28f);
    float slope = rng_range(s, -5.0f, 5.0f) * amp_scale;
    for (int x = 0; x < s->width; x++) {
        float u = (float)x / (float)s->width;
        float h = sub_base
                + slope * (u - 0.5f)
                + 4.5f * amp_scale * sinf(u * 2.0f * (float)M_PI + p1)
                + 2.2f * amp_scale * sinf(u * 5.0f * (float)M_PI + p2);
        s->substrate_y[x] = clampf(h, sub_min, sub_max);
        s->strata_offset[x] = (9.0f + 3.0f * sinf(u * 3.0f * (float)M_PI + p2 * 0.7f)) * amp_scale;
    }

    /* Decorative pebbles embedded in substrate cross-section */
    s->num_pebbles = scaled_cap(38, wscale, MAX_PEBBLES);
    for (int i = 0; i < s->num_pebbles; i++) {
        float px = rng_range(s, 6.0f, (float)s->width - 6.0f);
        float sy = sim_substrate_y_at(s, px);
        s->pebbles[i].x = px;
        s->pebbles[i].y = rng_range(s, sy + 1.0f, (float)s->height - 4.0f);
        s->pebbles[i].rx = rng_range(s, 2.0f, 5.5f);
        s->pebbles[i].ry = rng_range(s, 1.3f, 3.2f);
        s->pebbles[i].shade = (uint8_t)(rng_u64(s) % 4U);
    }

    /* Initialize water and substrate chemistry fields */
    for (int gy = 0; gy < s->grid_h; gy++) {
        for (int gx = 0; gx < s->grid_w; gx++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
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
    for (int by = 0; by < s->bio_h; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        for (int bx = 0; bx < s->bio_w; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            float sy = sim_substrate_y_at(s, x);
            if (y < s->waterline_y + 2 || y > sy + 2) {
                s->biofilm[bio_idx(s, bx, by)] = 0.0f;
            } else {
                float edge = fabsf(x / (float)s->width - 0.5f) * 2.0f;
                float depth = clampf((y - (float)s->waterline_y) / fmaxf(20.0f, sy - (float)s->waterline_y), 0.0f, 1.0f);
                float base = 0.08f + 0.14f * edge * edge + 0.10f * depth + rng_range(s, 0.0f, 0.06f);
                s->biofilm[bio_idx(s, bx, by)] = clampf(base, 0.0f, 0.45f);
            }
        }
    }

    /* Seed initial rooted plants in natural clumps */
    int num_init_plants = scaled_cap(16, wscale, MAX_PLANTS / 2);
    for (int i = 0; i < num_init_plants; i++) {
        float band = (float)(i % 3);
        float lo = (band == 0.0f) ? 0.06f : ((band == 1.0f) ? 0.38f : 0.70f);
        float hi = (band == 0.0f) ? 0.30f : ((band == 1.0f) ? 0.64f : 0.94f);
        float x = rng_range(s, (float)s->width * lo, (float)s->width * hi);
        float depth = fmaxf(28.0f, sim_substrate_y_at(s, x) - (float)s->waterline_y);
        PlantKind kind = (i % 2 == 0) ? PLANT_VAL : PLANT_STEM;
        spawn_plant(s, kind, x, rng_range(s, depth * 0.22f, depth * 0.62f), rng_range(s, 0.6f, 0.9f));
    }

    /* Seed floating duckweed patches */
    int num_init_dw = scaled_cap(16, wscale, MAX_DUCKWEED / 2);
    for (int i = 0; i < num_init_dw; i++) {
        float x = (i < num_init_dw / 2)
            ? rng_range(s, (float)s->width * 0.06f, (float)s->width * 0.35f)
            : rng_range(s, (float)s->width * 0.62f, (float)s->width * 0.92f);
        spawn_duckweed(s, x, rng_range(s, 1.5f, 2.4f), rng_range(s, 0.6f, 0.9f));
    }

    /* Seed cleanup crew: detritus worms in substrate */
    int num_init_worms = scaled_cap(14, wscale, MAX_WORMS / 2);
    for (int i = 0; i < num_init_worms; i++) {
        spawn_worm(s, rng_range(s, 14.0f, (float)s->width - 14.0f), rng_range(s, 0.55f, 0.9f));
    }

    /* Seed glass-grazing snails */
    int num_init_snails = scaled_cap(7, ascale, MAX_SNAILS / 2);
    for (int i = 0; i < num_init_snails; i++) {
        float sx = rng_range(s, 16.0f, (float)s->width - 16.0f);
        float sy = rng_range(s, (float)s->waterline_y + 14.0f, sim_substrate_y_at(s, sx) - 8.0f);
        spawn_snail(s, sx, sy, rng_range(s, 0.85f, 1.2f), rng_range(s, 0.65f, 0.95f));
    }

    /* Seed dwarf shrimp */
    int num_init_shrimp = scaled_cap(6, ascale, MAX_SHRIMP / 2);
    for (int i = 0; i < num_init_shrimp; i++) {
        float sx = rng_range(s, 18.0f, (float)s->width - 18.0f);
        float sy = sim_substrate_y_at(s, sx) - rng_range(s, 4.0f, 32.0f);
        spawn_shrimp(s, sx, sy, rng_range(s, 0.65f, 0.95f));
    }

    /* Seed zooplankton / seed shrimp */
    int num_init_micro = scaled_cap(28, ascale, MAX_MICROFAUNA / 2);
    for (int i = 0; i < num_init_micro; i++) {
        float mx = rng_range(s, 10.0f, (float)s->width - 10.0f);
        float my = rng_range(s, (float)s->waterline_y + 8.0f, sim_substrate_y_at(s, mx) - 6.0f);
        spawn_micro(s, mx, my, rng_range(s, 0.55f, 0.95f));
    }

    /* Seed top-trophic hydra polyps anchored on stems */
    int num_init_hydra = scaled_cap(4, ascale, MAX_HYDRA / 2);
    for (int i = 0; i < num_init_hydra && num_init_plants > 0; i++) {
        int pidx = (i * 3 + 1) % num_init_plants;
        Plant *p = &s->plants[pidx];
        float sy = sim_substrate_y_at(s, p->x);
        float frac = rng_range(s, 0.45f, 0.78f);
        spawn_hydra(s, p->x, sy - p->height * frac, pidx, frac, rng_range(s, 0.65f, 0.95f));
    }

    /* Ambient drifting micro-motes */
    int num_motes = scaled_cap(48, ascale, MAX_MOTES);
    for (int i = 0; i < num_motes; i++) {
        s->motes[i].active = true;
        s->motes[i].x = rng_range(s, 4.0f, (float)s->width - 4.0f);
        s->motes[i].y = rng_range(s, (float)s->waterline_y + 4.0f, sim_substrate_y_at(s, s->motes[i].x) - 4.0f);
        s->motes[i].vx = rng_range(s, -0.8f, 0.8f);
        s->motes[i].vy = rng_range(s, -0.2f, 0.5f);
        s->motes[i].alpha = rng_range(s, 0.2f, 0.65f);
    }
}

void sim_init(Sim *s, uint64_t seed) {
    sim_init_sized(s, DEFAULT_TANK_W, DEFAULT_TANK_H, seed);
}

/* Bilinear helper for resampling a 2D scalar array during resize */
static float bilerp_float(const float *arr, int ow, int oh, float u, float v) {
    float fx = clampf(u, 0.0f, 1.0f) * (float)(ow - 1);
    float fy = clampf(v, 0.0f, 1.0f) * (float)(oh - 1);
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    int x1 = (x0 + 1 < ow) ? x0 + 1 : ow - 1;
    int y1 = (y0 + 1 < oh) ? y0 + 1 : oh - 1;
    float tx = fx - (float)x0, ty = fy - (float)y0;
    float a = arr[y0 * ow + x0] * (1.0f - tx) + arr[y0 * ow + x1] * tx;
    float b = arr[y1 * ow + x0] * (1.0f - tx) + arr[y1 * ow + x1] * tx;
    return a * (1.0f - ty) + b * ty;
}

static Cell bilerp_cell(const Cell *arr, int ow, int oh, float u, float v) {
    float fx = clampf(u, 0.0f, 1.0f) * (float)(ow - 1);
    float fy = clampf(v, 0.0f, 1.0f) * (float)(oh - 1);
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    int x1 = (x0 + 1 < ow) ? x0 + 1 : ow - 1;
    int y1 = (y0 + 1 < oh) ? y0 + 1 : oh - 1;
    float tx = fx - (float)x0, ty = fy - (float)y0;

    const Cell *c00 = &arr[y0 * ow + x0];
    const Cell *c10 = &arr[y0 * ow + x1];
    const Cell *c01 = &arr[y1 * ow + x0];
    const Cell *c11 = &arr[y1 * ow + x1];

    float w00 = (1.0f - tx) * (1.0f - ty);
    float w10 = tx * (1.0f - ty);
    float w01 = (1.0f - tx) * ty;
    float w11 = tx * ty;

    Cell out;
    out.light       = c00->light       * w00 + c10->light       * w10 + c01->light       * w01 + c11->light       * w11;
    out.o2          = c00->o2          * w00 + c10->o2          * w10 + c01->o2          * w01 + c11->o2          * w11;
    out.nutrients   = c00->nutrients   * w00 + c10->nutrients   * w10 + c01->nutrients   * w01 + c11->nutrients   * w11;
    out.detritus    = c00->detritus    * w00 + c10->detritus    * w10 + c01->detritus    * w01 + c11->detritus    * w11;
    out.water_algae = c00->water_algae * w00 + c10->water_algae * w10 + c01->water_algae * w01 + c11->water_algae * w11;
    return out;
}

static void update_stats(Sim *s);

bool sim_resize(Sim *s, int new_w, int new_h) {
    if (!s || !s->substrate_y) return false;
    new_w = clampi(new_w, MIN_TANK_W, MAX_TANK_W);
    new_h = clampi(new_h, MIN_TANK_H, MAX_TANK_H);
    if (new_w == s->width && new_h == s->height) return true;

    int old_w = s->width, old_h = s->height, old_wl = s->waterline_y;
    int old_gw = s->grid_w, old_gh = s->grid_h;
    int old_bw = s->bio_w, old_bh = s->bio_h;

    float *old_sub = s->substrate_y;
    float *old_str = s->strata_offset;
    Cell  *old_grid = s->grid;
    Cell  *old_gtmp = s->grid_tmp;
    float *old_bio = s->biofilm;
    float *old_shade = s->surface_shade;

    if (!alloc_fields(s, new_w, new_h)) {
        /* Restore pointers on OOM */
        s->width = old_w; s->height = old_h; s->waterline_y = old_wl;
        s->grid_w = old_gw; s->grid_h = old_gh; s->bio_w = old_bw; s->bio_h = old_bh;
        s->substrate_y = old_sub; s->strata_offset = old_str;
        s->grid = old_grid; s->grid_tmp = old_gtmp;
        s->biofilm = old_bio; s->surface_shade = old_shade;
        return false;
    }

    float sx = (float)new_w / (float)old_w;
    float sy_ratio = (float)new_h / (float)old_h;

    /* Resample substrate profile smoothly to preserve relative contour */
    for (int x = 0; x < new_w; x++) {
        float ox = ((float)x + 0.5f) / (float)new_w * (float)(old_w - 1);
        int x0 = clampi((int)floorf(ox), 0, old_w - 1);
        int x1 = (x0 + 1 < old_w) ? x0 + 1 : old_w - 1;
        float t = ox - (float)x0;
        float y_old = old_sub[x0] * (1.0f - t) + old_sub[x1] * t;
        float str_old = old_str[x0] * (1.0f - t) + old_str[x1] * t;
        s->substrate_y[x] = clampf(y_old * sy_ratio, (float)new_h * 0.72f, (float)new_h * 0.90f);
        s->strata_offset[x] = clampf(str_old * sy_ratio, 4.0f, (float)new_h * 0.14f);
    }

    /* Resample coarse chemistry grid */
    for (int gy = 0; gy < s->grid_h; gy++) {
        float v = (s->grid_h > 1) ? ((float)gy / (float)(s->grid_h - 1)) : 0.0f;
        for (int gx = 0; gx < s->grid_w; gx++) {
            float u = (s->grid_w > 1) ? ((float)gx / (float)(s->grid_w - 1)) : 0.0f;
            s->grid[grid_idx(s, gx, gy)] = bilerp_cell(old_grid, old_gw, old_gh, u, v);
        }
    }

    /* Resample front-glass biofilm grid */
    for (int by = 0; by < s->bio_h; by++) {
        float v = (s->bio_h > 1) ? ((float)by / (float)(s->bio_h - 1)) : 0.0f;
        float py = (by + 0.5f) * BIO_CELL;
        for (int bx = 0; bx < s->bio_w; bx++) {
            float px = (bx + 0.5f) * BIO_CELL;
            if (py < (float)s->waterline_y + 2.0f || py > sim_substrate_y_at(s, px) + 1.0f) {
                s->biofilm[bio_idx(s, bx, by)] = 0.0f;
            } else {
                float u = (s->bio_w > 1) ? ((float)bx / (float)(s->bio_w - 1)) : 0.0f;
                s->biofilm[bio_idx(s, bx, by)] = clampf(bilerp_float(old_bio, old_bw, old_bh, u, v), 0.0f, 1.0f);
            }
        }
    }

    /* Helper lambda-style macro to remap water-column y smoothly */
    #define OLD_SUB_AT(ox_val) (old_sub[clampi((int)(ox_val), 0, old_w - 1)])
    #define REMAP_WATER_Y(ox_val, oy_val, nx_val) do { \
        float osub = OLD_SUB_AT(ox_val); \
        float nsub = sim_substrate_y_at(s, (nx_val)); \
        float frac = ((oy_val) - (float)old_wl) / fmaxf(12.0f, osub - (float)old_wl); \
        frac = clampf(frac, 0.04f, 0.98f); \
        (oy_val) = (float)s->waterline_y + frac * fmaxf(12.0f, nsub - (float)s->waterline_y); \
    } while (0)

    /* Remap pebbles */
    for (int i = 0; i < s->num_pebbles; i++) {
        Pebble *pb = &s->pebbles[i];
        float osub = OLD_SUB_AT(pb->x);
        float dfrac = (pb->y - osub) / fmaxf(8.0f, (float)old_h - osub);
        pb->x = clampf(pb->x * sx, 4.0f, (float)new_w - 4.0f);
        float nsub = sim_substrate_y_at(s, pb->x);
        pb->y = clampf(nsub + clampf(dfrac, 0.05f, 0.92f) * fmaxf(8.0f, (float)new_h - nsub),
                       nsub + 1.0f, (float)new_h - 3.0f);
    }

    /* Remap rooted plants */
    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;
        p->x = clampf(p->x * sx, 10.0f, (float)new_w - 10.0f);
        float nsub = sim_substrate_y_at(s, p->x);
        float ndepth = fmaxf(24.0f, nsub - (float)s->waterline_y - 6.0f);
        p->max_height = clampf(p->max_height * sy_ratio, ndepth * 0.35f, ndepth * 0.92f);
        p->height = clampf(p->height * sy_ratio, 6.0f, p->max_height);
        float sub_thick = fmaxf(10.0f, (float)new_h - nsub);
        p->root_depth = clampf(p->root_depth * sy_ratio, 5.0f, sub_thick * 0.72f);
    }

    /* Remap duckweed */
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;
        d->x = clampf(d->x * sx, 6.0f, (float)new_w - 6.0f);
    }

    /* Remap worms */
    for (int i = 0; i < MAX_WORMS; i++) {
        Worm *w = &s->worms[i];
        if (!w->active) continue;
        float osub = OLD_SUB_AT(w->x);
        float dfrac = (w->y - osub) / fmaxf(6.0f, (float)old_h - osub);
        w->x = clampf(w->x * sx, 8.0f, (float)new_w - 8.0f);
        float nsub = sim_substrate_y_at(s, w->x);
        w->y = clampf(nsub + clampf(dfrac, 0.1f, 0.85f) * fmaxf(6.0f, (float)new_h - nsub),
                      nsub + 2.0f, (float)new_h - 4.0f);
    }

    /* Remap snails */
    for (int i = 0; i < MAX_SNAILS; i++) {
        Snail *sn = &s->snails[i];
        if (!sn->active) continue;
        float ox = sn->x;
        sn->x = clampf(sn->x * sx, 6.0f, (float)new_w - 6.0f);
        REMAP_WATER_Y(ox, sn->y, sn->x);
    }

    /* Remap snail eggs */
    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        float ox = e->x;
        e->x = clampf(e->x * sx, 6.0f, (float)new_w - 6.0f);
        REMAP_WATER_Y(ox, e->y, e->x);
    }

    /* Remap shrimp */
    for (int i = 0; i < MAX_SHRIMP; i++) {
        Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;
        float ox = sh->x;
        sh->x = clampf(sh->x * sx, 8.0f, (float)new_w - 8.0f);
        REMAP_WATER_Y(ox, sh->y, sh->x);
    }

    /* Remap microfauna */
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;
        float ox = m->x;
        m->x = clampf(m->x * sx, 5.0f, (float)new_w - 5.0f);
        REMAP_WATER_Y(ox, m->y, m->x);
    }

    /* Remap hydra */
    for (int i = 0; i < MAX_HYDRA; i++) {
        Hydra *h = &s->hydra[i];
        if (!h->active) continue;
        if (h->plant_idx >= 0 && h->plant_idx < MAX_PLANTS && s->plants[h->plant_idx].active) {
            Plant *p = &s->plants[h->plant_idx];
            h->x = p->x;
            h->y = sim_substrate_y_at(s, p->x) - p->height * h->plant_frac;
        } else {
            float ox = h->x;
            h->x = clampf(h->x * sx, 10.0f, (float)new_w - 10.0f);
            REMAP_WATER_Y(ox, h->y, h->x);
        }
    }

    /* Remap bubbles and motes */
    for (int i = 0; i < MAX_BUBBLES; i++) {
        Bubble *b = &s->bubbles[i];
        if (!b->active) continue;
        float ox = b->x;
        b->x = clampf(b->x * sx, 4.0f, (float)new_w - 4.0f);
        REMAP_WATER_Y(ox, b->y, b->x);
    }
    for (int i = 0; i < MAX_MOTES; i++) {
        Mote *m = &s->motes[i];
        if (!m->active) continue;
        float ox = m->x;
        m->x = clampf(m->x * sx, 3.0f, (float)new_w - 3.0f);
        REMAP_WATER_Y(ox, m->y, m->x);
    }

    #undef OLD_SUB_AT
    #undef REMAP_WATER_Y

    free(old_sub);
    free(old_str);
    free(old_grid);
    free(old_gtmp);
    free(old_bio);
    free(old_shade);

    update_stats(s);
    return true;
}

/* --- Sub-step: Light propagation, chemistry, diffusion & biofilm growth --- */
static void step_environment(Sim *s, float dt) {
    /* Compute surface shading from floating duckweed */
    memset(s->surface_shade, 0, (size_t)s->grid_w * sizeof(float));
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (!s->duckweed[i].active) continue;
        int gx = px_to_gx(s, s->duckweed[i].x);
        s->surface_shade[gx] = clampf(s->surface_shade[gx] + 0.16f * s->duckweed[i].size, 0.0f, 0.68f);
    }

    /* Downward light attenuation through water column */
    for (int gx = 0; gx < s->grid_w; gx++) {
        float light = s->ambient_light * (1.0f - s->surface_shade[gx]);
        for (int gy = 0; gy < s->grid_h; gy++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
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
    for (int gy = 0; gy < s->grid_h; gy++) {
        for (int gx = 0; gx < s->grid_w; gx++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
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
                if ((gy * GRID_CELL) <= s->waterline_y + GRID_CELL) {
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
    memcpy(s->grid_tmp, s->grid, (size_t)(s->grid_w * s->grid_h) * sizeof(Cell));
    float diff_water = clampf(0.14f * dt, 0.0f, 0.20f);
    float diff_sub   = clampf(0.03f * dt, 0.0f, 0.08f);
    float settle     = clampf(0.12f * dt, 0.0f, 0.22f);

    for (int gy = 0; gy < s->grid_h; gy++) {
        if (cell_is_air(s, gy)) continue;
        for (int gx = 0; gx < s->grid_w; gx++) {
            int idx = grid_idx(s, gx, gy);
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
                if (nx < 0 || nx >= s->grid_w || ny < 0 || ny >= s->grid_h) continue;
                if (cell_is_air(s, ny)) continue;
                const Cell *nc = &s->grid_tmp[grid_idx(s, nx, ny)];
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
            if (!is_sub && gy + 1 < s->grid_h) {
                float fallen = src->detritus * settle;
                dst->detritus = clampf(dst->detritus - fallen, 0.0f, 2.0f);
                s->grid[grid_idx(s, gx, gy + 1)].detritus =
                    clampf(s->grid[grid_idx(s, gx, gy + 1)].detritus + fallen, 0.0f, 2.0f);
            }
        }
    }

    /* Front-glass biofilm growth (periphyton / glass algae) */
    for (int by = 0; by < s->bio_h; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        if (y < s->waterline_y + 2) continue;
        int gy = px_to_gy(s, y);
        for (int bx = 0; bx < s->bio_w; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            if (y > sim_substrate_y_at(s, x) + 1.0f) {
                s->biofilm[bio_idx(s, bx, by)] = 0.0f;
                continue;
            }
            int gx = px_to_gx(s, x);
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            float *bf = &s->biofilm[bio_idx(s, bx, by)];

            float n_lim = c->nutrients / (c->nutrients + 0.14f);
            float l_lim = c->light / (c->light + 0.25f);
            float grow = 0.0125f * l_lim * n_lim * (*bf + 0.065f) * (1.0f - *bf) * dt;
            float slough = (*bf) * (*bf) * 0.0016f * dt;
            *bf = clampf(*bf + grow - slough, 0.0f, 1.0f);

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
    float wscale = sim_width_scale(s);
    int plant_cap = scaled_cap(26, wscale, MAX_PLANTS);
    int plant_min = scaled_cap(6, wscale, MAX_PLANTS / 2);

    int active_plants = 0;
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (s->plants[i].active) active_plants++;
    }

    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;

        float sy = sim_substrate_y_at(s, p->x);
        int gx = px_to_gx(s, p->x);
        int gy_root = px_to_gy(s, sy + 4.0f);
        int gy_mid  = px_to_gy(s, sy - p->height * 0.55f);
        int gy_top  = px_to_gy(s, sy - p->height * 0.90f);

        Cell *c_root = &s->grid[grid_idx(s, gx, gy_root)];
        Cell *c_mid  = &s->grid[grid_idx(s, gx, gy_mid)];
        Cell *c_top  = &s->grid[grid_idx(s, gx, gy_top)];

        float light = 0.45f * c_mid->light + 0.55f * c_top->light;
        float l_curve = light / (light + 0.26f);
        float avail_n = 0.72f * c_root->nutrients + 0.28f * c_mid->nutrients;
        float n_factor = avail_n / (avail_n + 0.16f);

        float rel_h = p->height / fmaxf(40.0f, p->max_height);
        float photo = 0.0135f * l_curve * n_factor * dt;
        float resp  = (0.0021f + 0.0020f * rel_h) * dt;

        float n_take = photo * 0.52f;
        float from_root = fminf(c_root->nutrients, n_take * 0.75f);
        float from_mid  = fminf(c_mid->nutrients,  n_take - from_root);
        c_root->nutrients -= from_root;
        c_mid->nutrients  -= from_mid;

        float actual_photo = (n_take > 1e-6f) ? photo * ((from_root + from_mid) / n_take) : 0.0f;
        c_mid->o2  = clampf(c_mid->o2  + actual_photo * 0.55f - resp * 0.95f, 0.05f, 1.4f);
        c_top->o2  = clampf(c_top->o2  + actual_photo * 0.38f - resp * 0.30f, 0.05f, 1.4f);
        c_root->o2 = clampf(c_root->o2 + actual_photo * 0.22f, 0.05f, 1.4f);

        float turnover = (0.0025f + 0.0025f * rel_h) * dt;
        c_root->detritus = clampf(c_root->detritus + turnover * 0.85f, 0.0f, 2.0f);

        p->energy = clampf(p->energy + (actual_photo - resp) * 1.4f, 0.0f, 1.0f);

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
            c_mid->detritus = clampf(c_mid->detritus + shed * 0.045f, 0.0f, 2.0f);
        }

        if (actual_photo > resp * 1.30f && light > 0.42f && p->height > 18.0f) {
            p->pearling += (actual_photo - resp) * 18.0f;
            if (p->pearling >= 1.0f) {
                p->pearling = 0.0f;
                float by = sy - p->height * rng_range(s, 0.45f, 0.92f);
                spawn_bubble(s, p->x + rng_range(s, -4.0f, 4.0f), by, rng_range(s, 0.7f, 1.3f));
            }
        }

        if (p->energy > 0.84f && p->height > 26.0f && active_plants < plant_cap && rng_f(s) < 0.0035f * dt) {
            float nx = p->x + rng_range(s, -26.0f, 26.0f);
            if (nx > 12.0f && nx < (float)s->width - 12.0f) {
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

        if (p->height < 4.5f) {
            c_root->detritus = clampf(c_root->detritus + 0.24f, 0.0f, 2.0f);
            p->active = false;
            active_plants--;
        }
    }

    if (active_plants < plant_min) {
        s->dormant_plant += dt;
        if (s->dormant_plant > 35.0f && s->ambient_light > 0.16f) {
            s->dormant_plant = 0.0f;
            spawn_plant(s, (rng_f(s) < 0.5f) ? PLANT_VAL : PLANT_STEM,
                        rng_range(s, 16.0f, (float)s->width - 16.0f), 12.0f, 0.58f);
        }
    } else {
        s->dormant_plant = 0.0f;
    }

    /* Floating duckweed */
    int dw_cap = scaled_cap(28, wscale, MAX_DUCKWEED);
    int dw_min = scaled_cap(4, wscale, MAX_DUCKWEED / 2);
    int active_dw = 0;
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (s->duckweed[i].active) active_dw++;
    }
    int gy_surf = px_to_gy(s, (float)s->waterline_y + 3.0f);
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;

        d->vx += sinf((float)s->sim_time * 0.22f + d->phase) * 0.18f * dt;
        d->vx *= expf(-1.2f * dt);
        d->x += d->vx * dt;
        if (d->x < 5.0f) { d->x = 5.0f; d->vx = fabsf(d->vx); }
        if (d->x > (float)s->width - 5.0f) { d->x = (float)s->width - 5.0f; d->vx = -fabsf(d->vx); }

        int gx = px_to_gx(s, d->x);
        Cell *c = &s->grid[grid_idx(s, gx, gy_surf)];
        float n_fac = c->nutrients / (c->nutrients + 0.20f);
        float l_fac = s->ambient_light / (s->ambient_light + 0.25f);
        float crowd = 1.0f - clampf(s->surface_shade[gx] * 1.25f, 0.0f, 0.88f);
        float photo = 0.017f * l_fac * n_fac * crowd * dt;
        float resp  = 0.0022f * dt;

        float take = fminf(c->nutrients, photo * 0.50f);
        c->nutrients -= take;
        c->detritus = clampf(c->detritus + resp * 0.35f, 0.0f, 2.0f);
        d->energy = clampf(d->energy + (photo - resp) * 1.2f, 0.0f, 1.0f);

        if (d->energy > 0.85f && active_dw < dw_cap && rng_f(s) < 0.0045f * dt) {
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

    if (active_dw < dw_min) {
        s->dormant_duckweed += dt;
        if (s->dormant_duckweed > 45.0f && s->ambient_light > 0.20f) {
            s->dormant_duckweed = 0.0f;
            spawn_duckweed(s, rng_range(s, 12.0f, (float)s->width - 12.0f), 1.5f, 0.55f);
        }
    } else {
        s->dormant_duckweed = 0.0f;
    }
}

/* --- Sub-step: Cleanup crew (detritus worms) --- */
static void step_worms(Sim *s, float dt) {
    float wscale = sim_width_scale(s);
    int worm_cap = scaled_cap(22, wscale, MAX_WORMS);
    int worm_min = scaled_cap(5, wscale, MAX_WORMS / 2);

    int active = 0;
    for (int i = 0; i < MAX_WORMS; i++) {
        if (s->worms[i].active) active++;
    }

    for (int i = 0; i < MAX_WORMS; i++) {
        Worm *w = &s->worms[i];
        if (!w->active) continue;

        int gx = px_to_gx(s, w->x);
        float sy = sim_substrate_y_at(s, w->x);
        int gy_sub = px_to_gy(s, sy + 4.0f);
        int gy_wat = px_to_gy(s, sy - 4.0f);

        Cell *c_sub = &s->grid[grid_idx(s, gx, gy_sub)];
        Cell *c_wat = &s->grid[grid_idx(s, gx, gy_wat)];

        float best_dx = 0.0f;
        if (gx > 0 && gx < s->grid_w - 1) {
            float dl = s->grid[grid_idx(s, gx - 1, gy_sub)].detritus;
            float dr = s->grid[grid_idx(s, gx + 1, gy_sub)].detritus;
            best_dx = (dr - dl) * 2.5f;
        }
        w->x = clampf(w->x + (best_dx + sinf((float)s->sim_time * 0.4f + w->phase) * 0.4f) * dt,
                      8.0f, (float)s->width - 8.0f);
        sy = sim_substrate_y_at(s, w->x);
        w->y = clampf(w->y, sy + 2.0f, (float)s->height - 4.0f);

        float target_emerge = clampf(0.18f + (0.78f - c_wat->o2) * 1.1f, 0.08f, 0.95f);
        w->emerge += (target_emerge - w->emerge) * clampf(0.4f * dt, 0.0f, 1.0f);

        float eat = fminf(c_sub->detritus, 0.0045f * dt);
        c_sub->detritus -= eat;
        c_sub->nutrients = clampf(c_sub->nutrients + eat * 0.85f, 0.0f, 1.5f);
        c_wat->o2 = clampf(c_wat->o2 - eat * 0.25f, 0.05f, 1.4f);

        float met = 0.0020f * dt;
        w->energy = clampf(w->energy + eat * 1.35f - met, 0.0f, 1.0f);

        if (w->energy > 0.84f && active < worm_cap && rng_f(s) < 0.005f * dt) {
            spawn_worm(s, w->x + rng_range(s, -14.0f, 14.0f), 0.50f);
            w->energy -= 0.34f;
            active++;
        } else if (w->energy <= 0.02f) {
            c_sub->detritus = clampf(c_sub->detritus + 0.08f, 0.0f, 2.0f);
            w->active = false;
            active--;
        }
    }

    if (active < worm_min) {
        s->dormant_worm += dt;
        if (s->dormant_worm > 40.0f) {
            s->dormant_worm = 0.0f;
            spawn_worm(s, rng_range(s, 14.0f, (float)s->width - 14.0f), 0.55f);
        }
    } else {
        s->dormant_worm = 0.0f;
    }
}

/* --- Sub-step: Glass-grazing snails & egg clutches --- */
static void step_snails(Sim *s, float dt) {
    float ascale = sim_area_scale(s);
    int snail_hatch_cap = scaled_cap(14, ascale, MAX_SNAILS);
    int snail_lay_cap   = scaled_cap(12, ascale, MAX_SNAILS - 2);
    int snail_min       = scaled_cap(3, ascale, MAX_SNAILS / 2);

    int active_snails = 0;
    for (int i = 0; i < MAX_SNAILS; i++) {
        if (s->snails[i].active) active_snails++;
    }

    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        e->timer -= dt;
        if (e->timer <= 0.0f) {
            int hatch = (active_snails < snail_lay_cap) ? 2 : 1;
            for (int k = 0; k < hatch && active_snails < snail_hatch_cap; k++) {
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

        int bx = px_to_bx(s, sn->x);
        int by = px_to_by(s, sn->y);
        int gx = px_to_gx(s, sn->x);
        int gy = px_to_gy(s, sn->y);
        Cell *c = &s->grid[grid_idx(s, gx, gy)];

        float best_val = s->biofilm[bio_idx(s, bx, by)];
        float steer_x = cosf(sn->heading);
        float steer_y = sinf(sn->heading);

        for (int k = 0; k < 5; k++) {
            float ang = sn->heading + (k - 2) * 0.55f;
            float sx = sn->x + cosf(ang) * 7.0f;
            float sy = sn->y + sinf(ang) * 7.0f;
            if (sx < 6.0f || sx > (float)s->width - 6.0f) continue;
            if (sy < (float)s->waterline_y + 4.0f || sy > sim_substrate_y_at(s, sx) - 1.0f) continue;
            float v = s->biofilm[bio_idx(s, px_to_bx(s, sx), px_to_by(s, sy))];
            if (v > best_val + 0.015f) {
                best_val = v;
                steer_x = cosf(ang);
                steer_y = sinf(ang);
            }
        }

        float target_h = atan2f(steer_y, steer_x) + rng_range(s, -0.35f, 0.35f) * sqrtf(dt);
        float dh = target_h - sn->heading;
        while (dh > (float)M_PI) dh -= (float)(2.0 * M_PI);
        while (dh < -(float)M_PI) dh += (float)(2.0 * M_PI);
        sn->heading += dh * clampf(1.4f * dt, 0.0f, 1.0f);

        float speed = (1.3f + 0.8f * sn->energy) * (c->o2 < 0.25f ? 0.5f : 1.0f);
        sn->vx = cosf(sn->heading) * speed;
        sn->vy = sinf(sn->heading) * speed;

        sn->x += sn->vx * dt;
        sn->y += sn->vy * dt;

        float sub_y = sim_substrate_y_at(s, sn->x);
        if (sn->x < 6.0f) { sn->x = 6.0f; sn->heading = rng_range(s, -1.0f, 1.0f); }
        if (sn->x > (float)s->width - 6.0f) { sn->x = (float)s->width - 6.0f; sn->heading = (float)M_PI + rng_range(s, -1.0f, 1.0f); }
        if (sn->y < (float)s->waterline_y + 4.0f) { sn->y = (float)s->waterline_y + 4.0f; sn->heading = rng_range(s, 0.3f, 2.8f); }
        if (sn->y > sub_y + 1.0f) { sn->y = sub_y + 1.0f; sn->heading = -rng_range(s, 0.3f, 2.8f); }

        bx = px_to_bx(s, sn->x);
        by = px_to_by(s, sn->y);
        float *center_bf = &s->biofilm[bio_idx(s, bx, by)];
        float grazed = fminf(*center_bf, 0.24f * dt);
        *center_bf -= grazed;

        if (sn->y >= sub_y - 4.0f && c->detritus > 0.02f) {
            float dtake = fminf(c->detritus, 0.008f * dt);
            c->detritus -= dtake;
            grazed += dtake * 0.5f;
        }

        sn->size = clampf(sn->size + 0.0010f * dt, 0.65f, 1.32f);
        float met = (0.0042f + (c->o2 < 0.22f ? 0.004f : 0.0f)) * dt;
        sn->energy = clampf(sn->energy + grazed * 0.42f - met, 0.0f, 1.0f);
        c->o2 = clampf(c->o2 - met * 0.30f, 0.05f, 1.4f);
        c->detritus = clampf(c->detritus + grazed * 0.22f, 0.0f, 2.0f);

        sn->egg_timer -= dt;
        if (sn->energy > 0.82f && sn->size > 0.90f && sn->egg_timer <= 0.0f && active_snails < snail_lay_cap) {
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

    if (active_snails < snail_min) {
        s->dormant_snail += dt;
        if (s->dormant_snail > 55.0f && s->stats.avg_biofilm > 0.08f) {
            s->dormant_snail = 0.0f;
            float sx = rng_range(s, 14.0f, (float)s->width - 14.0f);
            spawn_snail(s, sx, sim_substrate_y_at(s, sx) - 10.0f, 0.68f, 0.65f);
        }
    } else {
        s->dormant_snail = 0.0f;
    }
}

/* --- Sub-step: Dwarf shrimp scavengers --- */
static void step_shrimp(Sim *s, float dt) {
    float ascale = sim_area_scale(s);
    int shrimp_cap = scaled_cap(10, ascale, MAX_SHRIMP);
    int shrimp_min = scaled_cap(2, ascale, MAX_SHRIMP / 2);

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
            sh->vy += sinf(sh->anim_phase * 0.5f) * 3.0f * dt;
            sh->x += sh->vx * dt;
            sh->y += sh->vy * dt;
        } else {
            sh->x += sh->vx * dt;
            float target_y = sy - 2.5f;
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

        sy = sim_substrate_y_at(s, sh->x);
        if (sh->x < 8.0f) { sh->x = 8.0f; sh->vx = fabsf(sh->vx); sh->facing = 1; }
        if (sh->x > (float)s->width - 8.0f) { sh->x = (float)s->width - 8.0f; sh->vx = -fabsf(sh->vx); sh->facing = -1; }
        if (sh->y < (float)s->waterline_y + 8.0f) { sh->y = (float)s->waterline_y + 8.0f; sh->vy = fabsf(sh->vy); }
        if (sh->y > sy - 2.0f) { sh->y = sy - 2.0f; sh->vy = -fabsf(sh->vy) * 0.5f; }

        int gx = px_to_gx(s, sh->x);
        int gy = px_to_gy(s, sh->y);
        int gy_sub = px_to_gy(s, sy + 2.0f);
        Cell *c = &s->grid[grid_idx(s, gx, gy)];
        Cell *c_sub = &s->grid[grid_idx(s, gx, gy_sub)];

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

            float *bf = &s->biofilm[bio_idx(s, px_to_bx(s, sh->x), px_to_by(s, sh->y))];
            float btake = fminf(*bf, 0.018f * dt);
            *bf -= btake;
            food += btake * 0.35f;
        }

        float met = (0.0034f + (sh->swimming ? 0.0012f : 0.0f) + (c->o2 < 0.28f ? 0.006f : 0.0f)) * dt;
        sh->energy = clampf(sh->energy + food * 1.15f - met, 0.0f, 1.0f);
        c->o2 = clampf(c->o2 - met * 0.4f, 0.05f, 1.4f);
        c->nutrients = clampf(c->nutrients + food * 0.30f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.25f, 0.0f, 2.0f);

        if (sh->energy > 0.85f && c->o2 > 0.45f && active < shrimp_cap && rng_f(s) < 0.0035f * dt) {
            spawn_shrimp(s, sh->x + rng_range(s, -6.0f, 6.0f), sh->y - 2.0f, 0.55f);
            sh->energy -= 0.35f;
            active++;
        } else if (sh->energy <= 0.02f) {
            c->detritus = clampf(c->detritus + 0.16f, 0.0f, 2.0f);
            sh->active = false;
            active--;
        }
    }

    if (active < shrimp_min) {
        s->dormant_shrimp += dt;
        if (s->dormant_shrimp > 75.0f && s->stats.avg_o2 > 0.45f) {
            s->dormant_shrimp = 0.0f;
            float sx = rng_range(s, 18.0f, (float)s->width - 18.0f);
            spawn_shrimp(s, sx, sim_substrate_y_at(s, sx) - 8.0f, 0.65f);
        }
    } else {
        s->dormant_shrimp = 0.0f;
    }
}

/* --- Sub-step: Microfauna (ostracods & copepods) --- */
static void step_microfauna(Sim *s, float dt) {
    float ascale = sim_area_scale(s);
    int micro_cap = scaled_cap(56, ascale, MAX_MICROFAUNA);
    int micro_min = scaled_cap(10, ascale, MAX_MICROFAUNA / 2);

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
                m->vx = rng_range(s, -16.0f, 16.0f);
                m->vy = rng_range(s, -11.0f, 9.0f);
                m->hop_timer = rng_range(s, 0.35f, 1.4f);
            } else {
                m->vx = rng_range(s, -8.0f, 8.0f);
                m->vy = rng_range(s, -5.0f, 5.0f);
                m->hop_timer = rng_range(s, 0.8f, 2.5f);
            }
        }

        float drag = (m->kind == MICRO_COPEPOD) ? 2.4f : 0.7f;
        m->vx *= expf(-drag * dt);
        m->vy *= expf(-drag * dt);
        m->vy += 0.35f * dt;

        m->x += m->vx * dt;
        m->y += m->vy * dt;

        float sy = sim_substrate_y_at(s, m->x);
        if (m->x < 5.0f) { m->x = 5.0f; m->vx = fabsf(m->vx); }
        if (m->x > (float)s->width - 5.0f) { m->x = (float)s->width - 5.0f; m->vx = -fabsf(m->vx); }
        if (m->y < (float)s->waterline_y + 4.0f) { m->y = (float)s->waterline_y + 4.0f; m->vy = fabsf(m->vy); }
        if (m->y > sy - 2.0f) { m->y = sy - 2.0f; m->vy = -fabsf(m->vy) - 1.0f; }

        int gx = px_to_gx(s, m->x);
        int gy = px_to_gy(s, m->y);
        Cell *c = &s->grid[grid_idx(s, gx, gy)];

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

        if (m->energy > 0.80f && active < micro_cap && rng_f(s) < 0.012f * dt) {
            spawn_micro(s, m->x + rng_range(s, -4.0f, 4.0f), m->y + rng_range(s, -4.0f, 4.0f), 0.50f);
            m->energy -= 0.36f;
            active++;
        } else if (m->energy <= 0.02f) {
            c->detritus = clampf(c->detritus + 0.04f, 0.0f, 2.0f);
            m->active = false;
            active--;
        }
    }

    if (active < micro_min) {
        s->dormant_micro += dt;
        if (s->dormant_micro > 24.0f) {
            s->dormant_micro = 0.0f;
            float mx = rng_range(s, 12.0f, (float)s->width - 12.0f);
            spawn_micro(s, mx, rng_range(s, (float)s->waterline_y + 12.0f, sim_substrate_y_at(s, mx) - 10.0f), 0.62f);
        }
    } else {
        s->dormant_micro = 0.0f;
    }
}

/* --- Sub-step: Top trophic layer (Hydra micro-predators) --- */
static void step_hydra(Sim *s, float dt) {
    float ascale = sim_area_scale(s);
    int hydra_cap = scaled_cap(9, ascale, MAX_HYDRA);
    int hydra_min = scaled_cap(2, ascale, MAX_HYDRA / 2);

    int active = 0;
    for (int i = 0; i < MAX_HYDRA; i++) {
        if (s->hydra[i].active) active++;
    }

    for (int i = 0; i < MAX_HYDRA; i++) {
        Hydra *h = &s->hydra[i];
        if (!h->active) continue;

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

        float sway_ang = h->angle + 0.25f * sinf((float)s->sim_time * 1.1f + h->phase);
        float tip_x = h->x + cosf(sway_ang) * (h->length + 3.0f);
        float tip_y = h->y + sinf(sway_ang) * (h->length + 3.0f);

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

        int gx = px_to_gx(s, h->x);
        int gy = px_to_gy(s, h->y);
        Cell *c = &s->grid[grid_idx(s, gx, gy)];

        float met = (0.00085f + (c->o2 < 0.25f ? 0.003f : 0.0f)) * dt;
        h->energy = clampf(h->energy - met, 0.0f, 1.0f);
        h->length = 4.2f + 4.0f * h->energy;
        c->nutrients = clampf(c->nutrients + met * 0.15f, 0.0f, 1.5f);

        if (h->energy > 0.86f && active < hydra_cap && rng_f(s) < 0.0035f * dt) {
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

    if (active < hydra_min) {
        s->dormant_hydra += dt;
        int prey_gate = scaled_cap(14, ascale, MAX_MICROFAUNA / 2);
        if (s->dormant_hydra > 70.0f && s->stats.microfauna >= prey_gate) {
            s->dormant_hydra = 0.0f;
            int pidx = -1;
            for (int i = 0; i < MAX_PLANTS; i++) {
                if (s->plants[i].active && s->plants[i].height > 20.0f) {
                    pidx = i;
                    break;
                }
            }
            float hx = (pidx >= 0) ? s->plants[pidx].x : rng_range(s, 20.0f, (float)s->width - 20.0f);
            float hy = sim_substrate_y_at(s, hx) - 28.0f;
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
        if (b->y <= (float)s->waterline_y + 1.0f) {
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
        if (m->x < 2.0f) m->x = (float)s->width - 3.0f;
        if (m->x > (float)s->width - 2.0f) m->x = 3.0f;
        if (m->y > sy - 2.0f) {
            m->y = (float)s->waterline_y + 4.0f;
            m->x = rng_range(s, 6.0f, (float)s->width - 6.0f);
        }
        if (m->y < (float)s->waterline_y + 2.0f) {
            m->y = (float)s->waterline_y + 2.0f;
            m->vy = fabsf(m->vy);
        }
    }
}

static void update_stats(Sim *s) {
    SimStats st;
    memset(&st, 0, sizeof(st));

    int water_cells = 0;
    int sub_cells = 0;
    for (int gy = 0; gy < s->grid_h; gy++) {
        if (cell_is_air(s, gy)) continue;
        for (int gx = 0; gx < s->grid_w; gx++) {
            const Cell *c = &s->grid[grid_idx(s, gx, gy)];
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
    for (int by = 0; by < s->bio_h; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        if (y < s->waterline_y + 2) continue;
        for (int bx = 0; bx < s->bio_w; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            if (y <= sim_substrate_y_at(s, x)) {
                st.avg_biofilm += s->biofilm[bio_idx(s, bx, by)];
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
    if (!s || !s->grid) return;
    s->ambient_light = clampf(ambient_light, 0.05f, 1.0f);
    s->season_temp = clampf(season_temp, 0.0f, 1.0f);
    if (max_substep < 0.05f) max_substep = 0.05f;
    if (max_substep > 4.0f) max_substep = 4.0f;

    /* Mild Q10 seasonal metabolic scaling: cooler winter water slows turnover (~0.78x),
     * warmer summer water accelerates growth and cycling (~1.16x). */
    float bio_scale = 0.78f + 0.38f * s->season_temp;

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
