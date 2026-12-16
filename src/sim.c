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

    float down = 1.0f;
    if (fw > (float)MAX_TANK_W) down = fminf(down, (float)MAX_TANK_W / fw);
    if (fh > (float)MAX_TANK_H) down = fminf(down, (float)MAX_TANK_H / fh);
    fw *= down;
    fh *= down;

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

static bool plant_is_understory(PlantKind k) {
    return (k == PLANT_CRYPT || k == PLANT_MOSS);
}

static PropaguleKind plant_to_propagule(PlantKind k) {
    switch (k) {
        case PLANT_VAL:   return PROP_RHIZOME_VAL;
        case PLANT_STEM:  return PROP_RHIZOME_STEM;
        case PLANT_CRYPT: return PROP_RHIZOME_CRYPT;
        case PLANT_MOSS:  return PROP_MOSS_SPORE;
        default:          return PROP_RHIZOME_VAL;
    }
}

static int spawn_plant(Sim *s, PlantKind kind, float x, float height, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (!s->plants[i].active) {
            Plant *p = &s->plants[i];
            p->active = true;
            p->kind = kind;
            p->x = clampf(x, 10.0f, (float)s->width - 10.0f);
            float sy = sim_substrate_y_at(s, p->x);
            float depth = fmaxf(28.0f, sy - (float)s->waterline_y - 6.0f);
            float sub_thick = fmaxf(12.0f, (float)s->height - sy);

            if (kind == PLANT_VAL) {
                p->max_height = rng_range(s, depth * 0.56f, depth * 0.88f);
                p->height = clampf(height, 6.0f, p->max_height);
                p->max_age = rng_range(s, 4200.0f, 8600.0f);
                p->root_depth = rng_range(s, sub_thick * 0.34f, sub_thick * 0.70f);
            } else if (kind == PLANT_STEM) {
                p->max_height = rng_range(s, depth * 0.52f, depth * 0.92f);
                p->height = clampf(height, 6.0f, p->max_height);
                p->max_age = rng_range(s, 3600.0f, 7200.0f);
                p->root_depth = rng_range(s, sub_thick * 0.22f, sub_thick * 0.50f);
            } else if (kind == PLANT_CRYPT) {
                p->max_height = clampf(rng_range(s, depth * 0.12f, depth * 0.22f), 11.0f, 26.0f);
                p->height = clampf(height, 5.0f, p->max_height);
                p->max_age = rng_range(s, 6200.0f, 13000.0f);
                p->root_depth = rng_range(s, sub_thick * 0.42f, sub_thick * 0.80f);
            } else { /* PLANT_MOSS */
                p->max_height = clampf(rng_range(s, depth * 0.055f, depth * 0.105f), 5.5f, 13.0f);
                p->height = clampf(height, 3.5f, p->max_height);
                p->max_age = rng_range(s, 7000.0f, 15000.0f);
                p->root_depth = rng_range(s, 2.0f, 3.5f);
            }
            p->energy = clampf(energy, 0.25f, 1.0f);
            p->health = 0.88f;
            p->age = clampf(init_age_frac, 0.0f, 0.75f) * p->max_age;
            p->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            p->pearling = 0.0f;
            p->variant = (uint8_t)(rng_u64(s) & 3U);
            return i;
        }
    }
    return -1;
}

static int spawn_duckweed(Sim *s, float x, float size, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (!s->duckweed[i].active) {
            Duckweed *d = &s->duckweed[i];
            d->active = true;
            d->x = clampf(x, 6.0f, (float)s->width - 6.0f);
            d->vx = rng_range(s, -0.6f, 0.6f);
            d->size = clampf(size, 1.2f, 2.8f);
            d->energy = clampf(energy, 0.3f, 1.0f);
            d->max_age = rng_range(s, 1100.0f, 2800.0f);
            d->age = clampf(init_age_frac, 0.0f, 0.7f) * d->max_age;
            d->root_len = rng_range(s, 4.0f, 11.0f);
            d->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            return i;
        }
    }
    return -1;
}

static int spawn_worm(Sim *s, float x, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_WORMS; i++) {
        if (!s->worms[i].active) {
            Worm *w = &s->worms[i];
            w->active = true;
            w->x = clampf(x, 8.0f, (float)s->width - 8.0f);
            float sy = sim_substrate_y_at(s, w->x);
            w->y = rng_range(s, sy + 2.0f, (float)s->height - 4.0f);
            w->emerge = rng_range(s, 0.05f, 0.35f);
            w->energy = clampf(energy, 0.3f, 1.0f);
            w->max_age = rng_range(s, 2200.0f, 5200.0f);
            w->age = clampf(init_age_frac, 0.0f, 0.7f) * w->max_age;
            w->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            w->speed = rng_range(s, 1.4f, 2.8f);
            w->length = rng_range(s, 6.0f, 11.0f);
            return i;
        }
    }
    return -1;
}

static int spawn_snail(Sim *s, float x, float y, float size, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_SNAILS; i++) {
        if (!s->snails[i].active) {
            Snail *sn = &s->snails[i];
            sn->active = true;
            sn->x = clampf(x, 6.0f, (float)s->width - 6.0f);
            float sy = sim_substrate_y_at(s, sn->x);
            sn->y = clampf(y, (float)s->waterline_y + 4.0f, sy - 2.0f);
            sn->heading = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            sn->vx = cosf(sn->heading) * 1.0f;
            sn->vy = sinf(sn->heading) * 1.0f;
            sn->energy = clampf(energy, 0.35f, 1.0f);
            sn->size = clampf(size, 0.50f, 1.32f);
            sn->max_age = rng_range(s, 2600.0f, 6200.0f);
            sn->age = clampf(init_age_frac, 0.0f, 0.7f) * sn->max_age;
            sn->egg_timer = rng_range(s, 45.0f, 110.0f);
            sn->on_glass = true;
            sn->estivating = false;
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
            e->y = clampf(y, (float)s->waterline_y + 6.0f, sim_substrate_y_at(s, e->x) - 6.0f);
            e->timer = rng_range(s, 140.0f, 240.0f);
            e->count = (uint8_t)(1 + (rng_u64(s) % 3U));
            return i;
        }
    }
    return -1;
}

static int spawn_shrimp(Sim *s, float x, float y, float size, float energy, float init_age_frac) {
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
            sh->size = clampf(size, 0.58f, 1.05f);
            sh->max_age = rng_range(s, 7200.0f, 14000.0f);
            sh->age = clampf(init_age_frac, 0.0f, 0.7f) * sh->max_age;
            sh->state_timer = rng_range(s, 2.0f, 8.0f);
            sh->anim_phase = rng_range(s, 0.0f, 6.28f);
            sh->berried_timer = 0.0f;
            sh->facing = (rng_f(s) < 0.5f) ? -1 : 1;
            sh->swimming = (rng_f(s) < 0.35f);
            sh->hiding = false;
            sh->tint = (uint8_t)(rng_u64(s) % 3U);
            return i;
        }
    }
    return -1;
}

static int spawn_micro(Sim *s, float x, float y, float energy, float init_age_frac) {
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
            m->max_age = rng_range(s, 700.0f, 1800.0f);
            m->age = clampf(init_age_frac, 0.0f, 0.65f) * m->max_age;
            m->hop_timer = rng_range(s, 0.2f, 1.5f);
            return i;
        }
    }
    return -1;
}

static int spawn_hydra(Sim *s, float x, float y, int plant_idx, float plant_frac, float energy, float init_age_frac) {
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
            h->max_age = rng_range(s, 1800.0f, 4400.0f);
            h->age = clampf(init_age_frac, 0.0f, 0.65f) * h->max_age;
            h->phase = rng_range(s, 0.0f, 6.28f);
            h->digest_flash = 0.0f;
            h->plant_idx = plant_idx;
            h->plant_frac = clampf(plant_frac, 0.35f, 0.85f);
            return i;
        }
    }
    return -1;
}

static void spawn_bubble(Sim *s, float x, float y, float radius, bool from_soil) {
    for (int i = 0; i < MAX_BUBBLES; i++) {
        if (!s->bubbles[i].active) {
            Bubble *b = &s->bubbles[i];
            b->active = true;
            b->x = x;
            b->y = y;
            b->vy = from_soil ? -rng_range(s, 15.0f, 24.0f) : -rng_range(s, 10.0f, 19.0f);
            b->wobble = rng_range(s, 0.0f, 6.28f);
            b->radius = radius;
            b->from_soil = from_soil;
            return;
        }
    }
}

/* Deposit a physical resting stage (rhizome, turion, cocoon, ephippium, or cyst).
 * Enforces a fair per-kind share of the 200-slot propagule pool purely for memory fairness. */
static int spawn_propagule(Sim *s, PropaguleKind kind, float x, float y,
                           float min_dormancy, float max_age) {
    int same_kind = 0;
    int free_idx = -1;
    for (int i = 0; i < MAX_PROPAGULES; i++) {
        if (s->propagules[i].active) {
            if (s->propagules[i].kind == kind) same_kind++;
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }
    if (free_idx < 0 || same_kind >= 30) return -1;

    Propagule *pr = &s->propagules[free_idx];
    pr->active = true;
    pr->kind = kind;
    pr->x = clampf(x, 8.0f, (float)s->width - 8.0f);
    pr->y = clampf(y, (float)s->waterline_y + 2.0f, (float)s->height - 3.0f);
    pr->vy = (y < sim_substrate_y_at(s, pr->x)) ? rng_range(s, 5.5f, 9.5f) : 0.0f;
    pr->age = 0.0f;
    pr->max_age = max_age;
    pr->min_dormancy = min_dormancy;
    pr->rising = false;
    return free_idx;
}

void sim_init_sized(Sim *s, int width, int height, uint64_t seed) {
    sim_destroy(s);
    memset(s, 0, sizeof(*s));
    s->rng_state = seed ? seed : 0x5eedcafe12345678ULL;
    s->ambient_light = 0.65f;
    s->season_temp = 0.5f;
    s->env_heat = 0.0f;
    s->env_agitation = 0.0f;
    s->env_on_ac = true;
    s->weather_cloud = rng_range(s, 0.05f, 0.30f);
    s->weather_target = rng_range(s, 0.0f, 0.45f);
    s->weather_timer = rng_range(s, 900.0f, 2400.0f);
    s->soil_pulse_timer = rng_range(s, 90.0f, 240.0f);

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

    /* Initialize water and substrate two-stage nitrogen & chemistry fields */
    for (int gy = 0; gy < s->grid_h; gy++) {
        for (int gx = 0; gx < s->grid_w; gx++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
                c->light = s->ambient_light;
                c->o2 = 0.90f;
                c->ammonia = 0.0f;
                c->nitrate = 0.0f;
                c->nitrifiers = 0.0f;
                c->detritus = 0.0f;
                c->water_algae = 0.0f;
            } else if (cell_is_substrate(s, gx, gy)) {
                c->light = 0.02f;
                c->o2 = 0.38f;
                c->ammonia = rng_range(s, 0.14f, 0.28f);
                c->nitrate = rng_range(s, 0.35f, 0.65f);
                c->nitrifiers = rng_range(s, 0.45f, 0.70f);
                c->detritus = rng_range(s, 0.40f, 0.85f);
                c->water_algae = 0.0f;
            } else {
                c->light = s->ambient_light * 0.8f;
                c->o2 = 0.82f;
                c->ammonia = rng_range(s, 0.04f, 0.10f);
                c->nitrate = rng_range(s, 0.18f, 0.32f);
                c->nitrifiers = rng_range(s, 0.25f, 0.45f);
                c->detritus = rng_range(s, 0.02f, 0.06f);
                c->water_algae = rng_range(s, 0.04f, 0.10f);
            }
        }
    }

    /* Initial patchy biofilm dusting on front glass */
    for (int by = 0; by < s->bio_h; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        for (int bx = 0; bx < s->bio_w; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            float sy = sim_substrate_y_at(s, x);
            if (y < s->waterline_y + 2 || y > sy + 2) {
                s->biofilm[bio_idx(s, bx, by)] = 0.0f;
            } else {
                float patch = 0.5f + 0.5f * sinf(x * 0.05f + p1) * cosf(y * 0.07f + p2);
                float edge = fabsf(x / (float)s->width - 0.5f) * 2.0f;
                float base = 0.06f + 0.14f * patch + 0.10f * edge * edge + rng_range(s, 0.0f, 0.06f);
                s->biofilm[bio_idx(s, bx, by)] = clampf(base, 0.0f, 0.48f);
            }
        }
    }

    /* Seed staggered-age initial cohorts across canopy (Val/Stem) + understory (Crypt/Moss) */
    int num_init_canopy = scaled_cap(14, wscale, MAX_PLANTS / 3);
    for (int i = 0; i < num_init_canopy; i++) {
        float band = (float)(i % 3);
        float lo = (band == 0.0f) ? 0.06f : ((band == 1.0f) ? 0.38f : 0.70f);
        float hi = (band == 0.0f) ? 0.30f : ((band == 1.0f) ? 0.64f : 0.94f);
        float x = rng_range(s, (float)s->width * lo, (float)s->width * hi);
        float depth = fmaxf(28.0f, sim_substrate_y_at(s, x) - (float)s->waterline_y);
        PlantKind kind = (i % 2 == 0) ? PLANT_VAL : PLANT_STEM;
        spawn_plant(s, kind, x, rng_range(s, depth * 0.22f, depth * 0.66f),
                    rng_range(s, 0.55f, 0.9f), rng_range(s, 0.05f, 0.70f));
    }
    int num_init_under = scaled_cap(10, wscale, MAX_PLANTS / 4);
    for (int i = 0; i < num_init_under; i++) {
        float x = rng_range(s, (float)s->width * 0.06f, (float)s->width * 0.94f);
        PlantKind kind = (i % 2 == 0) ? PLANT_CRYPT : PLANT_MOSS;
        float init_h = (kind == PLANT_CRYPT) ? rng_range(s, 9.0f, 18.0f) : rng_range(s, 4.5f, 9.5f);
        spawn_plant(s, kind, x, init_h, rng_range(s, 0.55f, 0.9f), rng_range(s, 0.05f, 0.60f));
    }
    int num_init_plants = num_init_canopy;

    int num_init_dw = scaled_cap(14, wscale, MAX_DUCKWEED / 2);
    for (int i = 0; i < num_init_dw; i++) {
        float x = (i < num_init_dw / 2)
            ? rng_range(s, (float)s->width * 0.08f, (float)s->width * 0.36f)
            : rng_range(s, (float)s->width * 0.62f, (float)s->width * 0.90f);
        spawn_duckweed(s, x, rng_range(s, 1.5f, 2.4f), rng_range(s, 0.6f, 0.9f), rng_range(s, 0.0f, 0.6f));
    }

    int num_init_worms = scaled_cap(14, wscale, MAX_WORMS / 2);
    for (int i = 0; i < num_init_worms; i++) {
        spawn_worm(s, rng_range(s, 14.0f, (float)s->width - 14.0f),
                   rng_range(s, 0.55f, 0.9f), rng_range(s, 0.0f, 0.65f));
    }

    int num_init_snails = scaled_cap(7, ascale, MAX_SNAILS / 2);
    for (int i = 0; i < num_init_snails; i++) {
        float sx = rng_range(s, 16.0f, (float)s->width - 16.0f);
        float sy = rng_range(s, (float)s->waterline_y + 14.0f, sim_substrate_y_at(s, sx) - 8.0f);
        spawn_snail(s, sx, sy, rng_range(s, 0.75f, 1.2f), rng_range(s, 0.60f, 0.95f), rng_range(s, 0.0f, 0.65f));
    }

    int num_init_shrimp = scaled_cap(6, ascale, MAX_SHRIMP / 2);
    for (int i = 0; i < num_init_shrimp; i++) {
        float sx = rng_range(s, 18.0f, (float)s->width - 18.0f);
        float sy = sim_substrate_y_at(s, sx) - rng_range(s, 4.0f, 32.0f);
        spawn_shrimp(s, sx, sy, rng_range(s, 0.78f, 1.02f), rng_range(s, 0.60f, 0.95f), rng_range(s, 0.0f, 0.65f));
    }

    int num_init_micro = scaled_cap(28, ascale, MAX_MICROFAUNA / 2);
    for (int i = 0; i < num_init_micro; i++) {
        float mx = rng_range(s, 10.0f, (float)s->width - 10.0f);
        float my = rng_range(s, (float)s->waterline_y + 8.0f, sim_substrate_y_at(s, mx) - 6.0f);
        spawn_micro(s, mx, my, rng_range(s, 0.55f, 0.95f), rng_range(s, 0.0f, 0.60f));
    }

    int num_init_hydra = scaled_cap(4, ascale, MAX_HYDRA / 2);
    for (int i = 0; i < num_init_hydra && num_init_plants > 0; i++) {
        int pidx = (i * 3 + 1) % num_init_plants;
        Plant *p = &s->plants[pidx];
        float sy = sim_substrate_y_at(s, p->x);
        float frac = rng_range(s, 0.45f, 0.78f);
        spawn_hydra(s, p->x, sy - p->height * frac, pidx, frac,
                    rng_range(s, 0.60f, 0.95f), rng_range(s, 0.0f, 0.60f));
    }

    int num_motes = scaled_cap(48, ascale, MAX_MOTES);
    for (int i = 0; i < num_motes; i++) {
        s->motes[i].active = true;
        s->motes[i].x = rng_range(s, 4.0f, (float)s->width - 4.0f);
        s->motes[i].y = rng_range(s, (float)s->waterline_y + 4.0f, sim_substrate_y_at(s, s->motes[i].x) - 4.0f);
        s->motes[i].vx = rng_range(s, -0.8f, 0.8f);
        s->motes[i].vy = rng_range(s, -0.2f, 0.5f);
        s->motes[i].alpha = rng_range(s, 0.2f, 0.65f);
    }

    /* Initial finite "pond-mud" resting seed bank baked into fresh substrate */
    int n_rhiz = scaled_cap(8, wscale, 20);
    const PropaguleKind plant_props[4] = {
        PROP_RHIZOME_VAL, PROP_RHIZOME_STEM, PROP_RHIZOME_CRYPT, PROP_MOSS_SPORE
    };
    for (int i = 0; i < n_rhiz; i++) {
        float px = rng_range(s, 14.0f, (float)s->width - 14.0f);
        float sy = sim_substrate_y_at(s, px);
        PropaguleKind pk = plant_props[i & 3];
        float py = (pk == PROP_MOSS_SPORE) ? sy + rng_range(s, 0.0f, 2.0f) : sy + rng_range(s, 2.0f, 6.0f);
        spawn_propagule(s, pk, px, py,
                        rng_range(s, 120.0f, 420.0f), rng_range(s, 22000.0f, 52000.0f));
    }
    int n_tur = scaled_cap(6, wscale, 16);
    for (int i = 0; i < n_tur; i++) {
        float px = rng_range(s, 16.0f, (float)s->width - 16.0f);
        float sy = sim_substrate_y_at(s, px);
        spawn_propagule(s, PROP_TURION, px, sy + rng_range(s, 0.0f, 2.5f),
                        rng_range(s, 180.0f, 600.0f), rng_range(s, 16000.0f, 42000.0f));
    }
    int n_coc = scaled_cap(5, wscale, 14);
    for (int i = 0; i < n_coc; i++) {
        float px = rng_range(s, 14.0f, (float)s->width - 14.0f);
        float sy = sim_substrate_y_at(s, px);
        spawn_propagule(s, PROP_WORM_COCOON, px, sy + rng_range(s, 3.0f, 9.0f),
                        rng_range(s, 120.0f, 400.0f), rng_range(s, 16000.0f, 40000.0f));
    }
    int n_eph = scaled_cap(8, ascale, 20);
    for (int i = 0; i < n_eph; i++) {
        float px = rng_range(s, 12.0f, (float)s->width - 12.0f);
        float sy = sim_substrate_y_at(s, px);
        spawn_propagule(s, PROP_EPHIPPIUM, px, sy + rng_range(s, 0.0f, 3.0f),
                        rng_range(s, 90.0f, 320.0f), rng_range(s, 14000.0f, 36000.0f));
    }
    int n_cys = scaled_cap(3, ascale, 10);
    for (int i = 0; i < n_cys; i++) {
        float px = rng_range(s, 18.0f, (float)s->width - 18.0f);
        float sy = sim_substrate_y_at(s, px);
        spawn_propagule(s, PROP_HYDRA_CYST, px, sy + rng_range(s, 0.0f, 2.5f),
                        rng_range(s, 180.0f, 540.0f), rng_range(s, 18000.0f, 44000.0f));
    }
}

void sim_init(Sim *s, uint64_t seed) {
    sim_init_sized(s, DEFAULT_TANK_W, DEFAULT_TANK_H, seed);
}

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
    out.ammonia     = c00->ammonia     * w00 + c10->ammonia     * w10 + c01->ammonia     * w01 + c11->ammonia     * w11;
    out.nitrate     = c00->nitrate     * w00 + c10->nitrate     * w10 + c01->nitrate     * w01 + c11->nitrate     * w11;
    out.nitrifiers  = c00->nitrifiers  * w00 + c10->nitrifiers  * w10 + c01->nitrifiers  * w01 + c11->nitrifiers  * w11;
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
        s->width = old_w; s->height = old_h; s->waterline_y = old_wl;
        s->grid_w = old_gw; s->grid_h = old_gh; s->bio_w = old_bw; s->bio_h = old_bh;
        s->substrate_y = old_sub; s->strata_offset = old_str;
        s->grid = old_grid; s->grid_tmp = old_gtmp;
        s->biofilm = old_bio; s->surface_shade = old_shade;
        return false;
    }

    float sx = (float)new_w / (float)old_w;
    float sy_ratio = (float)new_h / (float)old_h;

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

    for (int gy = 0; gy < s->grid_h; gy++) {
        float v = (s->grid_h > 1) ? ((float)gy / (float)(s->grid_h - 1)) : 0.0f;
        for (int gx = 0; gx < s->grid_w; gx++) {
            float u = (s->grid_w > 1) ? ((float)gx / (float)(s->grid_w - 1)) : 0.0f;
            s->grid[grid_idx(s, gx, gy)] = bilerp_cell(old_grid, old_gw, old_gh, u, v);
        }
    }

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

    #define OLD_SUB_AT(ox_val) (old_sub[clampi((int)(ox_val), 0, old_w - 1)])
    #define REMAP_WATER_Y(ox_val, oy_val, nx_val) do { \
        float osub = OLD_SUB_AT(ox_val); \
        float nsub = sim_substrate_y_at(s, (nx_val)); \
        float frac = ((oy_val) - (float)old_wl) / fmaxf(12.0f, osub - (float)old_wl); \
        frac = clampf(frac, 0.04f, 0.98f); \
        (oy_val) = (float)s->waterline_y + frac * fmaxf(12.0f, nsub - (float)s->waterline_y); \
    } while (0)

    for (int i = 0; i < s->num_pebbles; i++) {
        Pebble *pb = &s->pebbles[i];
        float osub = OLD_SUB_AT(pb->x);
        float dfrac = (pb->y - osub) / fmaxf(8.0f, (float)old_h - osub);
        pb->x = clampf(pb->x * sx, 4.0f, (float)new_w - 4.0f);
        float nsub = sim_substrate_y_at(s, pb->x);
        pb->y = clampf(nsub + clampf(dfrac, 0.05f, 0.92f) * fmaxf(8.0f, (float)new_h - nsub),
                       nsub + 1.0f, (float)new_h - 3.0f);
    }

    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;
        p->x = clampf(p->x * sx, 10.0f, (float)new_w - 10.0f);
        float nsub = sim_substrate_y_at(s, p->x);
        float ndepth = fmaxf(24.0f, nsub - (float)s->waterline_y - 6.0f);
        float sub_thick = fmaxf(10.0f, (float)new_h - nsub);
        if (p->kind == PLANT_CRYPT) {
            p->max_height = clampf(p->max_height * sy_ratio, 10.0f, fminf(28.0f, ndepth * 0.30f));
            p->height = clampf(p->height * sy_ratio, 4.5f, p->max_height);
            p->root_depth = clampf(p->root_depth * sy_ratio, 5.0f, sub_thick * 0.80f);
        } else if (p->kind == PLANT_MOSS) {
            p->max_height = clampf(p->max_height * sy_ratio, 5.0f, fminf(14.0f, ndepth * 0.16f));
            p->height = clampf(p->height * sy_ratio, 3.0f, p->max_height);
            p->root_depth = clampf(p->root_depth, 2.0f, 3.5f);
        } else {
            p->max_height = clampf(p->max_height * sy_ratio, ndepth * 0.35f, ndepth * 0.92f);
            p->height = clampf(p->height * sy_ratio, 6.0f, p->max_height);
            p->root_depth = clampf(p->root_depth * sy_ratio, 5.0f, sub_thick * 0.72f);
        }
    }

    for (int i = 0; i < MAX_DUCKWEED; i++) {
        Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;
        d->x = clampf(d->x * sx, 6.0f, (float)new_w - 6.0f);
    }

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

    for (int i = 0; i < MAX_SNAILS; i++) {
        Snail *sn = &s->snails[i];
        if (!sn->active) continue;
        float ox = sn->x;
        sn->x = clampf(sn->x * sx, 6.0f, (float)new_w - 6.0f);
        REMAP_WATER_Y(ox, sn->y, sn->x);
    }

    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        float ox = e->x;
        e->x = clampf(e->x * sx, 6.0f, (float)new_w - 6.0f);
        REMAP_WATER_Y(ox, e->y, e->x);
    }

    for (int i = 0; i < MAX_SHRIMP; i++) {
        Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;
        float ox = sh->x;
        sh->x = clampf(sh->x * sx, 8.0f, (float)new_w - 8.0f);
        REMAP_WATER_Y(ox, sh->y, sh->x);
    }

    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;
        float ox = m->x;
        m->x = clampf(m->x * sx, 5.0f, (float)new_w - 5.0f);
        REMAP_WATER_Y(ox, m->y, m->x);
    }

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
    for (int i = 0; i < MAX_PROPAGULES; i++) {
        Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;
        float ox = pr->x;
        float osub = OLD_SUB_AT(ox);
        pr->x = clampf(pr->x * sx, 8.0f, (float)new_w - 8.0f);
        float nsub = sim_substrate_y_at(s, pr->x);
        if (pr->y < osub) {
            REMAP_WATER_Y(ox, pr->y, pr->x);
        } else {
            float dfrac = (pr->y - osub) / fmaxf(6.0f, (float)old_h - osub);
            pr->y = clampf(nsub + clampf(dfrac, 0.0f, 0.85f) * fmaxf(6.0f, (float)new_h - nsub),
                           nsub, (float)new_h - 3.0f);
        }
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

/* --- Sub-step: Weather drift, soil pulses, light, two-stage N cycle, diffusion & biofilm --- */
static void step_environment(Sim *s, float dt) {
    /* Slow stochastic overcast / sunny weather regimes (hours-scale drift) */
    s->weather_timer -= dt;
    if (s->weather_timer <= 0.0f) {
        /* Skewed slightly toward clear/partly-cloudy with occasional deep overcast stretches */
        float u = rng_f(s);
        s->weather_target = (u < 0.45f) ? rng_range(s, 0.0f, 0.18f)
                          : ((u < 0.80f) ? rng_range(s, 0.18f, 0.48f)
                                         : rng_range(s, 0.48f, 0.74f));
        s->weather_timer = rng_range(s, 1800.0f, 7200.0f);
    }
    s->weather_cloud += (s->weather_target - s->weather_cloud) * clampf(0.0012f * dt, 0.0f, 0.25f);
    s->weather_cloud = clampf(s->weather_cloud, 0.0f, 0.75f);

    /* Occasional deep Walstad soil pocket upwelling + rising anaerobic gas bubble */
    s->soil_pulse_timer -= dt * (1.0f + 0.55f * s->env_heat);
    if (s->soil_pulse_timer <= 0.0f) {
        s->soil_pulse_timer = rng_range(s, 220.0f, 480.0f);
        float px = rng_range(s, 16.0f, (float)s->width - 16.0f);
        float sy = sim_substrate_y_at(s, px);
        int gx = px_to_gx(s, px);
        int gy_sub = px_to_gy(s, sy + 4.0f);
        int gy_wat = px_to_gy(s, sy - 4.0f);
        Cell *c_sub = &s->grid[grid_idx(s, gx, gy_sub)];
        Cell *c_wat = &s->grid[grid_idx(s, gx, gy_wat)];
        c_sub->detritus = clampf(c_sub->detritus + rng_range(s, 0.16f, 0.32f), 0.0f, 2.0f);
        c_sub->ammonia  = clampf(c_sub->ammonia  + rng_range(s, 0.05f, 0.12f), 0.0f, 1.5f);
        c_wat->ammonia  = clampf(c_wat->ammonia  + rng_range(s, 0.02f, 0.05f), 0.0f, 1.5f);
        spawn_bubble(s, px, sy - 1.0f, rng_range(s, 1.1f, 1.6f), true);
    }

    /* Compute surface shading from floating duckweed rafts */
    memset(s->surface_shade, 0, (size_t)s->grid_w * sizeof(float));
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (!s->duckweed[i].active) continue;
        int gx = px_to_gx(s, s->duckweed[i].x);
        s->surface_shade[gx] = clampf(s->surface_shade[gx] + 0.18f * s->duckweed[i].size, 0.0f, 0.78f);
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
                float atten = 0.030f + 0.22f * c->water_algae;
                light *= (1.0f - atten);
                if (light < 0.01f) light = 0.01f;
            }
        }
    }

    /* Local biological chemistry per cell: two-stage nitrogen cycle + phytoplankton */
    for (int gy = 0; gy < s->grid_h; gy++) {
        for (int gx = 0; gx < s->grid_w; gx++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
                c->o2 = 0.90f;
                continue;
            }

            bool is_sub = cell_is_substrate(s, gx, gy);
            float o2_factor = 0.30f + 0.70f * clampf(c->o2 / 0.6f, 0.0f, 1.0f);

            /* Stage 1: Heterotrophic mineralization (detritus -> ammonia, uses O2) */
            float min_rate = (is_sub ? 0.0014f : 0.0009f) * o2_factor * dt;
            float mineralized = c->detritus * min_rate;
            c->detritus = clampf(c->detritus - mineralized, 0.0f, 2.0f);
            c->ammonia  = clampf(c->ammonia  + mineralized * 0.88f, 0.0f, 1.5f);
            c->o2       = clampf(c->o2       - mineralized * 0.28f, 0.05f, 1.4f);

            /* Stage 2: Aerobic nitrification (ammonia -> nitrate, lagged via nitrifiers pool) */
            float nit_o2 = clampf((c->o2 - 0.12f) / 0.50f, 0.0f, 1.0f);
            float nit_base = is_sub ? 0.026f : 0.011f;
            float nitrified = fminf(c->ammonia, c->ammonia * nit_base * c->nitrifiers * nit_o2 * dt);
            c->ammonia -= nitrified;
            c->nitrate = clampf(c->nitrate + nitrified * 0.94f, 0.0f, 1.5f);
            c->o2      = clampf(c->o2      - nitrified * 0.20f, 0.05f, 1.4f);

            /* Slow nitrifying bacteria growth/decay creates real cycling lag after die-offs */
            float n_grow  = 0.0085f * c->ammonia * nit_o2 * (1.0f - c->nitrifiers) * dt;
            float n_decay = 0.00032f * (c->nitrifiers - 0.10f) * dt;
            c->nitrifiers = clampf(c->nitrifiers + n_grow - n_decay, 0.10f, 1.0f);

            if (!is_sub) {
                /* Surface gas exchange near waterline (boosted by CPU-load surface ripples) */
                if ((gy * GRID_CELL) <= s->waterline_y + GRID_CELL) {
                    float exch = 0.065f + 0.045f * s->env_agitation;
                    c->o2 += (0.85f - c->o2) * (exch * dt);
                }

                /* Suspended microalgae (opportunistically thrives on ammonia spikes + nitrate) */
                float eff_n = 1.65f * c->ammonia + 0.85f * c->nitrate;
                float n_lim = eff_n / (eff_n + 0.22f);
                float growth = 0.024f * c->light * n_lim * (c->water_algae + 0.014f)
                             * (1.0f - c->water_algae) * dt;
                float uptake = growth * 0.75f;
                float take_nh3 = fminf(c->ammonia, uptake * 0.65f);
                float take_no3 = fminf(c->nitrate, uptake - take_nh3);
                float actual_u = take_nh3 + take_no3;
                c->ammonia -= take_nh3;
                c->nitrate -= take_no3;
                if (uptake > 1e-6f) growth *= (actual_u / uptake);

                c->water_algae += growth;
                c->o2 = clampf(c->o2 + growth * 0.65f, 0.05f, 1.4f);

                /* Natural mortality/sinking of suspended algae */
                float decay = c->water_algae * (0.0038f + 0.0050f * c->water_algae) * dt;
                c->water_algae = clampf(c->water_algae - decay, 0.002f, 1.0f);
                c->detritus = clampf(c->detritus + decay * 0.82f, 0.0f, 2.0f);
                c->o2 = clampf(c->o2 - c->water_algae * 0.0014f * dt, 0.05f, 1.4f);
            }
        }
    }

    /* Diffusion & gravity settling of detritus (warm CPU gently boosts thermal convection) */
    memcpy(s->grid_tmp, s->grid, (size_t)(s->grid_w * s->grid_h) * sizeof(Cell));
    float diff_water = clampf((0.18f + 0.06f * s->env_heat + 0.03f * s->env_agitation) * dt, 0.0f, 0.28f);
    float diff_sub   = clampf(0.025f * dt, 0.0f, 0.07f);
    float settle     = clampf(0.12f * dt, 0.0f, 0.22f);

    for (int gy = 0; gy < s->grid_h; gy++) {
        if (cell_is_air(s, gy)) continue;
        for (int gx = 0; gx < s->grid_w; gx++) {
            int idx = grid_idx(s, gx, gy);
            bool is_sub = cell_is_substrate(s, gx, gy);
            float d = is_sub ? diff_sub : diff_water;

            Cell *dst = &s->grid[idx];
            const Cell *src = &s->grid_tmp[idx];

            float sum_o2 = 0.0f, sum_nh3 = 0.0f, sum_no3 = 0.0f, sum_a = 0.0f;
            int nb = 0;
            const int dirs[4][2] = {{-1,0}, {1,0}, {0,-1}, {0,1}};
            for (int k = 0; k < 4; k++) {
                int nx = gx + dirs[k][0];
                int ny = gy + dirs[k][1];
                if (nx < 0 || nx >= s->grid_w || ny < 0 || ny >= s->grid_h) continue;
                if (cell_is_air(s, ny)) continue;
                const Cell *nc = &s->grid_tmp[grid_idx(s, nx, ny)];
                sum_o2  += nc->o2;
                sum_nh3 += nc->ammonia;
                sum_no3 += nc->nitrate;
                if (!is_sub && !cell_is_substrate(s, nx, ny)) {
                    sum_a += nc->water_algae;
                } else {
                    sum_a += src->water_algae;
                }
                nb++;
            }
            if (nb > 0) {
                float inv = 1.0f / (float)nb;
                dst->o2      = clampf(src->o2      + (sum_o2  * inv - src->o2)      * d, 0.05f, 1.4f);
                dst->ammonia = clampf(src->ammonia + (sum_nh3 * inv - src->ammonia) * d, 0.0f, 1.5f);
                dst->nitrate = clampf(src->nitrate + (sum_no3 * inv - src->nitrate) * d, 0.0f, 1.5f);
                if (!is_sub) {
                    dst->water_algae = clampf(src->water_algae + (sum_a * inv - src->water_algae) * (d * 0.7f), 0.002f, 1.0f);
                }
            }

            if (!is_sub && gy + 1 < s->grid_h) {
                float fallen = src->detritus * settle;
                dst->detritus = clampf(dst->detritus - fallen, 0.0f, 2.0f);
                s->grid[grid_idx(s, gx, gy + 1)].detritus =
                    clampf(s->grid[grid_idx(s, gx, gy + 1)].detritus + fallen, 0.0f, 2.0f);
            } else if (is_sub && gy + 1 < s->grid_h) {
                /* Gentle soil percolation/bioturbation moves organic detritus down into deep worm burrows */
                const Cell *below_src = &s->grid_tmp[grid_idx(s, gx, gy + 1)];
                if (src->detritus > below_src->detritus) {
                    float perc = (src->detritus - below_src->detritus) * clampf(0.006f * dt, 0.0f, 0.02f);
                    dst->detritus = clampf(dst->detritus - perc, 0.0f, 2.0f);
                    s->grid[grid_idx(s, gx, gy + 1)].detritus =
                        clampf(s->grid[grid_idx(s, gx, gy + 1)].detritus + perc, 0.0f, 2.0f);
                }
            }
        }
    }

    /* Local foliage shading onto front glass (dense foreground rosettes/moss shade & brush glass) */
    uint8_t foliage_shade[(MAX_TANK_W / BIO_CELL + 2) * (MAX_TANK_H / BIO_CELL + 2)];
    int bio_n = s->bio_w * s->bio_h;
    memset(foliage_shade, 0, (size_t)bio_n);
    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active || p->height < 3.0f) continue;
        float sy = sim_substrate_y_at(s, p->x);
        float rx, peak;
        if (p->kind == PLANT_CRYPT) {
            rx = p->height * 0.80f + 3.0f;
            peak = 160.0f;
        } else if (p->kind == PLANT_MOSS) {
            rx = p->height * 1.45f + 2.0f;
            peak = 148.0f;
        } else if (p->kind == PLANT_STEM) {
            rx = 5.5f;
            peak = 56.0f;
        } else { /* PLANT_VAL */
            rx = 4.5f;
            peak = 40.0f;
        }
        int bx0 = clampi((int)floorf((p->x - rx) / BIO_CELL), 0, s->bio_w - 1);
        int bx1 = clampi((int)ceilf((p->x + rx) / BIO_CELL), 0, s->bio_w - 1);
        int by0 = clampi((int)floorf((sy - p->height - 2.0f) / BIO_CELL), 0, s->bio_h - 1);
        int by1 = clampi((int)ceilf(sy / BIO_CELL), 0, s->bio_h - 1);
        float inv_rx = 1.0f / fmaxf(1.0f, rx);
        for (int by = by0; by <= by1; by++) {
            float cy = (by + 0.5f) * BIO_CELL;
            if (cy < (float)s->waterline_y + 2.0f || cy > sy) continue;
            int row_off = by * s->bio_w;
            for (int bx = bx0; bx <= bx1; bx++) {
                float dx = ((bx + 0.5f) * BIO_CELL - p->x) * inv_rx;
                float w = 1.0f - dx * dx;
                if (w <= 0.0f) continue;
                int v = (int)foliage_shade[row_off + bx] + (int)(peak * w);
                foliage_shade[row_off + bx] = (uint8_t)(v > 192 ? 192 : v);
            }
        }
    }

    /* Front-glass biofilm growth (thrives on ammonia + nitrate + light, shaded by nearby foliage) */
    for (int by = 0; by < s->bio_h; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        if (y < s->waterline_y + 2) continue;
        int gy = px_to_gy(s, y);
        int bio_row = by * s->bio_w;
        for (int bx = 0; bx < s->bio_w; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            int bidx = bio_row + bx;
            if (y > sim_substrate_y_at(s, x) - 0.5f) {
                s->biofilm[bidx] = 0.0f;
                continue;
            }
            int gx = px_to_gx(s, x);
            int gy_w = gy;
            while (gy_w > 0 && cell_is_substrate(s, gx, gy_w)) gy_w--;
            Cell *c = &s->grid[grid_idx(s, gx, gy_w)];
            float *bf = &s->biofilm[bidx];

            float fshade = (float)foliage_shade[bidx] * (1.0f / 255.0f);
            float bf_light = c->light * (1.0f - fshade);
            float eff_n = 1.55f * c->ammonia + 0.85f * c->nitrate;
            float n_lim = eff_n / (eff_n + 0.16f);
            float l_lim = bf_light / (bf_light + 0.24f);
            float grow = 0.0110f * l_lim * n_lim * (*bf + 0.045f) * (1.0f - *bf) * dt;
            float slough = (*bf) * (*bf) * (0.0012f + 0.0022f * fshade) * dt;
            *bf = clampf(*bf + grow - slough, 0.0f, 1.0f);

            float uptake = grow * 0.14f;
            float t_nh3 = fminf(c->ammonia, uptake * 0.6f);
            c->ammonia -= t_nh3;
            float t_no3 = fminf(c->nitrate, uptake - t_nh3);
            c->nitrate -= t_no3;

            c->o2 = clampf(c->o2 + grow * 0.10f, 0.05f, 1.4f);
            c->detritus = clampf(c->detritus + slough * 0.22f, 0.0f, 2.0f);
        }
    }
}

/* --- Sub-step: Diversified plants (sun canopy, mid ribbons, shade understory, moss) + duckweed --- */
static void step_plants(Sim *s, float dt) {
    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;

        p->age += dt;
        float age_frac = p->age / fmaxf(600.0f, p->max_age);
        /* Senescence begins past 72% of lifespan: vigor declines & leaves yellow */
        float sen_factor = (age_frac > 0.72f)
            ? clampf(1.0f - (age_frac - 0.72f) / 0.30f, 0.10f, 1.0f)
            : 1.0f;

        bool is_under = plant_is_understory(p->kind);

        /* Canopy competition: taller nearby plants cast shade on shorter neighbors */
        float canopy_shade = 0.0f;
        for (int j = 0; j < MAX_PLANTS; j++) {
            if (j == i || !s->plants[j].active) continue;
            float dx = fabsf(s->plants[j].x - p->x);
            if (dx < 15.0f && s->plants[j].height > p->height + 8.0f) {
                /* Tall bushy Rotala stems cast slightly thicker canopy shade than thin Val ribbons */
                float shade_w = (s->plants[j].kind == PLANT_STEM) ? 0.28f : 0.20f;
                canopy_shade += shade_w * (1.0f - dx / 15.0f);
            }
        }
        canopy_shade = clampf(canopy_shade, 0.0f, 0.62f);

        float sy = sim_substrate_y_at(s, p->x);
        int gx = px_to_gx(s, p->x);
        int gy_root = px_to_gy(s, sy + 4.0f);
        int gy_mid  = px_to_gy(s, sy - p->height * 0.55f);
        int gy_top  = px_to_gy(s, sy - p->height * 0.90f);
        while (gy_mid > 0 && cell_is_substrate(s, gx, gy_mid)) gy_mid--;
        while (gy_top > 0 && cell_is_substrate(s, gx, gy_top)) gy_top--;

        Cell *c_root = &s->grid[grid_idx(s, gx, gy_root)];
        Cell *c_mid  = &s->grid[grid_idx(s, gx, gy_mid)];
        Cell *c_top  = &s->grid[grid_idx(s, gx, gy_top)];

        /* Species-specific light saturation, nutrient pathway, & metabolic pacing */
        float k_light, photo_max, resp_base, resp_h, root_w, nh3_aff, no3_aff;
        float grow_rate, min_h, size_wt, repro_rate, k_n = 0.15f;
        if (p->kind == PLANT_STEM) {
            /* Sun-loving fast canopy pioneer: shoots in bright summer, genuinely loses vigor in winter nights */
            k_light = 0.50f; photo_max = 0.0265f; resp_base = 0.0025f; resp_h = 0.0023f;
            root_w = 0.58f; nh3_aff = 0.65f; no3_aff = 0.85f;
            grow_rate = 0.36f; min_h = 4.5f; size_wt = 0.78f; repro_rate = 0.0058f;
        } else if (p->kind == PLANT_CRYPT) {
            /* Shade-tolerant understory rosette: thrives beneath canopies, heavy root-feeder */
            k_light = 0.10f; photo_max = 0.0112f; resp_base = 0.0012f; resp_h = 0.0012f;
            root_w = 0.88f; nh3_aff = 0.30f; no3_aff = 0.90f;
            grow_rate = 0.14f; min_h = 3.5f; size_wt = 0.36f; repro_rate = 0.0022f;
            canopy_shade *= 0.35f;
        } else if (p->kind == PLANT_MOSS) {
            /* Ultra-low-light oligotrophic benthic moss: water-column epiphyte thriving even in lean N */
            k_light = 0.08f; photo_max = 0.0102f; resp_base = 0.0010f; resp_h = 0.0010f;
            root_w = 0.15f; nh3_aff = 0.80f; no3_aff = 0.80f; k_n = 0.06f;
            grow_rate = 0.10f; min_h = 2.8f; size_wt = 0.22f; repro_rate = 0.0026f;
            canopy_shade *= 0.20f;
        } else { /* PLANT_VAL */
            /* Mid-light resilient ribbon grass: balanced light curve, strong winter backbone */
            k_light = 0.26f; photo_max = 0.0138f; resp_base = 0.0019f; resp_h = 0.0019f;
            root_w = 0.78f; nh3_aff = 0.35f; no3_aff = 0.85f;
            grow_rate = 0.22f; min_h = 4.5f; size_wt = 0.78f; repro_rate = 0.0032f;
        }

        float light = (0.45f * c_mid->light + 0.55f * c_top->light) * (1.0f - canopy_shade);
        float l_curve;
        if (p->kind == PLANT_STEM) {
            /* Steep sun-plant Hill curve (n=2.0, K=0.50): Val-vs-Rotala crossover at light ~0.44 */
            float l2 = light * light;
            l_curve = l2 / (l2 + k_light * k_light);
        } else {
            l_curve = light / (light + k_light);
        }

        float root_n = no3_aff * c_root->nitrate + nh3_aff * c_root->ammonia;
        float mid_n  = no3_aff * c_mid->nitrate  + nh3_aff * c_mid->ammonia;
        float avail_n = root_w * root_n + (1.0f - root_w) * mid_n;
        float n_factor = avail_n / (avail_n + k_n);

        float rel_h = p->height / fmaxf(8.0f, p->max_height);
        float photo = photo_max * l_curve * n_factor * sen_factor * dt;
        float resp  = (resp_base + resp_h * rel_h) * dt;

        /* Pull nitrate & ammonia scaled by physical plant mass (size_wt) */
        float n_take = photo * 0.56f * size_wt;
        float root_share = n_take * root_w;
        float r_no3 = fminf(c_root->nitrate, root_share * 0.72f);
        c_root->nitrate -= r_no3;
        float r_nh3 = fminf(c_root->ammonia, root_share - r_no3);
        c_root->ammonia -= r_nh3;
        float rem_n = n_take - (r_no3 + r_nh3);
        float m_no3 = fminf(c_mid->nitrate, rem_n * 0.65f);
        c_mid->nitrate -= m_no3;
        float m_nh3 = fminf(c_mid->ammonia, rem_n - m_no3);
        c_mid->ammonia -= m_nh3;
        float taken = r_no3 + r_nh3 + m_no3 + m_nh3;

        float actual_photo = (n_take > 1e-6f) ? photo * (taken / n_take) : 0.0f;
        float flux_photo = actual_photo * size_wt;
        float flux_resp  = resp * size_wt;
        c_mid->o2  = clampf(c_mid->o2  + flux_photo * 0.55f - flux_resp * 0.95f, 0.05f, 1.4f);
        c_top->o2  = clampf(c_top->o2  + flux_photo * 0.38f - flux_resp * 0.30f, 0.05f, 1.4f);
        if (root_w > 0.30f) {
            c_root->o2 = clampf(c_root->o2 + flux_photo * 0.22f, 0.05f, 1.4f);
        }

        float turnover = size_wt * (0.0015f + 0.0017f * rel_h + (1.0f - sen_factor) * 0.0050f) * dt;
        c_root->detritus = clampf(c_root->detritus + turnover * 0.85f, 0.0f, 2.0f);

        p->energy = clampf(p->energy + (actual_photo - resp) * 1.4f, 0.0f, 1.0f);

        if (age_frac > 0.72f) {
            /* Visible senescence yellowing & gradual stem thinning */
            p->health = clampf(p->health - 0.008f * (1.2f - sen_factor) * dt, 0.12f, 1.0f);
            float dieback = (is_under ? 0.035f : 0.08f) * (1.0f - sen_factor) * dt;
            p->height -= dieback;
            c_mid->detritus = clampf(c_mid->detritus + dieback * 0.05f * size_wt, 0.0f, 2.0f);
        } else if (p->energy > 0.50f) {
            float grow_px = (p->energy - 0.46f) * grow_rate * dt;
            if (p->height < p->max_height) {
                p->height = fminf(p->max_height, p->height + grow_px);
                p->energy -= grow_px * 0.006f;
            }
            p->health = clampf(p->health + 0.015f * dt, 0.0f, 1.0f);
        } else if (p->energy < 0.28f) {
            float shed = (0.30f - p->energy) * (is_under ? 0.10f : 0.22f) * dt;
            p->height -= shed;
            p->health = clampf(p->health - 0.014f * dt, 0.10f, 1.0f);
            c_mid->detritus = clampf(c_mid->detritus + shed * 0.04f * size_wt, 0.0f, 2.0f);
        }

        if (actual_photo > resp * 1.25f && light > (is_under ? 0.26f : 0.40f) && p->height > (is_under ? 7.0f : 18.0f)) {
            p->pearling += (actual_photo - resp) * (is_under ? 12.0f : 18.0f);
            if (p->pearling >= 1.0f) {
                p->pearling = 0.0f;
                float by = sy - p->height * rng_range(s, 0.45f, 0.92f);
                spawn_bubble(s, p->x + rng_range(s, -4.0f, 4.0f), by, rng_range(s, 0.7f, 1.3f), false);
            }
        }

        /* Vegetative runner / stolon propagation within each plant's own vertical stratum */
        float min_repro_h = (p->kind == PLANT_MOSS) ? 4.5f : ((p->kind == PLANT_CRYPT) ? 9.0f : 22.0f);
        float spread = (p->kind == PLANT_MOSS) ? 18.0f : ((p->kind == PLANT_CRYPT) ? 24.0f : 36.0f);
        if (age_frac < 0.75f && p->energy > 0.80f && p->height > min_repro_h && rng_f(s) < repro_rate * dt) {
            float nx = p->x + rng_range(s, -spread, spread);
            if (nx > 12.0f && nx < (float)s->width - 12.0f) {
                float min_sep = is_under ? 14.0f : 11.0f;
                bool too_close = false;
                for (int j = 0; j < MAX_PLANTS; j++) {
                    if (s->plants[j].active &&
                        plant_is_understory(s->plants[j].kind) == is_under &&
                        fabsf(s->plants[j].x - nx) < min_sep) {
                        too_close = true;
                        break;
                    }
                }
                if (!too_close) {
                    float child_h = (p->kind == PLANT_MOSS) ? rng_range(s, 3.5f, 5.0f)
                                  : ((p->kind == PLANT_CRYPT) ? rng_range(s, 5.5f, 8.0f)
                                                              : rng_range(s, 9.0f, 15.0f));
                    if (spawn_plant(s, p->kind, nx, child_h, 0.55f, 0.0f) >= 0) {
                        p->energy -= 0.30f;
                    }
                }
            }
        }

        /* Senescence collapse or starvation returns detritus + deposits a finite species-specific resting stage */
        if (p->height < min_h || p->age >= p->max_age) {
            float biomass_ret = size_wt * (0.28f + 0.38f * (p->height / fmaxf(12.0f, p->max_height)));
            c_root->detritus = clampf(c_root->detritus + biomass_ret, 0.0f, 2.0f);
            c_mid->detritus  = clampf(c_mid->detritus  + biomass_ret * 0.25f, 0.0f, 2.0f);
            if (p->age > 650.0f && rng_f(s) < 0.78f) {
                PropaguleKind rk = plant_to_propagule(p->kind);
                float py = (rk == PROP_MOSS_SPORE) ? sy + rng_range(s, 0.0f, 2.0f) : sy + rng_range(s, 2.0f, 6.0f);
                spawn_propagule(s, rk, p->x + rng_range(s, -6.0f, 6.0f), py,
                                rng_range(s, 180.0f, 480.0f), rng_range(s, 95000.0f, 190000.0f));
            }
            p->active = false;
        }
    }

    /* Floating duckweed forming physical-monolayer drifting rafts (no artificial cap) */
    int gy_surf = px_to_gy(s, (float)s->waterline_y + 3.0f);

    for (int i = 0; i < MAX_DUCKWEED; i++) {
        Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;

        d->age += dt;

        /* Gentle spatially varying convection eddies (livened by host thermal heat & load) */
        float eddy_mul = 1.0f + 0.75f * s->env_heat + 0.45f * s->env_agitation;
        float eddy = eddy_mul * (0.28f * sinf(d->x * 0.032f + (float)s->sim_time * 0.0045f)
                               + 0.16f * cosf(d->x * 0.015f - (float)s->sim_time * 0.0022f));

        /* Soft wall repulsion prevents rafts from piling into a single corner cell */
        float wall_push = 0.0f;
        if (d->x < 18.0f) {
            wall_push = (18.0f - d->x) * 0.12f;
        } else if (d->x > (float)s->width - 18.0f) {
            wall_push = -((d->x - ((float)s->width - 18.0f)) * 0.12f);
        }

        /* Real side-by-side packing repulsion + mild capillary attraction */
        float coh = 0.0f;
        for (int j = 0; j < MAX_DUCKWEED; j++) {
            if (j == i || !s->duckweed[j].active) continue;
            const Duckweed *o = &s->duckweed[j];
            float dx = o->x - d->x;
            float adx = fabsf(dx);
            float min_sep = d->size + o->size + 1.4f;
            if (adx < min_sep) {
                float dir = (adx > 0.05f) ? (dx > 0.0f ? -1.0f : 1.0f) : (i < j ? -1.0f : 1.0f);
                coh += dir * (min_sep - adx) * 3.2f;
            } else if (adx < min_sep + 14.0f) {
                float dir = (dx > 0.0f) ? 1.0f : -1.0f;
                coh += dir * 0.14f * (1.0f - (adx - min_sep) / 14.0f);
            }
        }

        d->vx += (eddy + wall_push + coh + sinf((float)s->sim_time * 0.20f + d->phase) * 0.10f) * dt;
        d->vx *= expf(-1.8f * dt);
        d->vx = clampf(d->vx, -8.0f, 8.0f);
        d->x += d->vx * dt;
        if (d->x < 5.0f) { d->x = 5.0f; d->vx = fabsf(d->vx) * 0.5f; }
        if (d->x > (float)s->width - 5.0f) { d->x = (float)s->width - 5.0f; d->vx = -fabsf(d->vx) * 0.5f; }

        int gx = px_to_gx(s, d->x);
        int gy_surf2 = clampi(gy_surf + 1, 0, s->grid_h - 1);
        Cell *c  = &s->grid[grid_idx(s, gx, gy_surf)];
        Cell *c2 = &s->grid[grid_idx(s, gx, gy_surf2)];
        /* Duckweed roots dangle 4..11 px into top two water cells; overlapping fronds self-shade */
        float nh3_avail = 0.55f * c->ammonia + 0.45f * c2->ammonia;
        float no3_avail = 0.55f * c->nitrate + 0.45f * c2->nitrate;
        float eff_n = 1.75f * nh3_avail + 0.95f * no3_avail;
        float n_fac = eff_n / (eff_n + 0.065f);
        float l_fac = s->ambient_light / (s->ambient_light + 0.20f);
        float crowd = 1.0f - clampf(s->surface_shade[gx] * 0.92f, 0.0f, 0.86f);
        float photo = 0.021f * l_fac * n_fac * crowd * dt;
        float resp  = 0.0025f * dt;

        float take = photo * 0.46f;
        float t_nh3 = fminf(c->ammonia, take * 0.45f);
        c->ammonia -= t_nh3;
        float t_nh3_2 = fminf(c2->ammonia, take * 0.25f);
        c2->ammonia -= t_nh3_2;
        float rem_take = take - (t_nh3 + t_nh3_2);
        float t_no3 = fminf(c->nitrate, rem_take * 0.55f);
        c->nitrate -= t_no3;
        float t_no3_2 = fminf(c2->nitrate, rem_take - t_no3);
        c2->nitrate -= t_no3_2;
        float actual_p = (take > 1e-6f) ? photo * ((t_nh3 + t_nh3_2 + t_no3 + t_no3_2) / take) : 0.0f;

        c->detritus = clampf(c->detritus + resp * 0.35f, 0.0f, 2.0f);
        d->energy = clampf(d->energy + (actual_p - resp) * 1.25f, 0.0f, 1.0f);

        /* Bud only into open physical water surface (monolayer space check, no artificial cap) */
        if (d->energy > 0.82f && rng_f(s) < 0.0065f * dt) {
            float side = (rng_f(s) < 0.5f) ? -1.0f : 1.0f;
            float nx = d->x + side * (d->size + rng_range(s, 3.0f, 7.0f));
            if (nx > 8.0f && nx < (float)s->width - 8.0f) {
                bool blocked = false;
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    if (s->duckweed[j].active && fabsf(s->duckweed[j].x - nx) < 6.5f) {
                        blocked = true;
                        break;
                    }
                }
                if (!blocked) {
                    if (spawn_duckweed(s, nx, rng_range(s, 1.3f, 2.2f), 0.50f, 0.0f) >= 0) {
                        d->energy -= 0.38f;
                    }
                }
            }
        } else if (d->energy <= 0.03f || d->age >= d->max_age) {
            c->detritus = clampf(c->detritus + 0.10f, 0.0f, 2.0f);
            /* Stressed or senescing duckweed sheds starch-dense sinking turions */
            if (d->age > 240.0f && rng_f(s) < 0.65f) {
                spawn_propagule(s, PROP_TURION, d->x, (float)s->waterline_y + 3.0f,
                                rng_range(s, 180.0f, 520.0f), rng_range(s, 85000.0f, 170000.0f));
            }
            d->active = false;
        }
    }
}

/* --- Sub-step: Cleanup crew (detritus worms — purely resource-regulated) --- */
static void step_worms(Sim *s, float dt) {
    for (int i = 0; i < MAX_WORMS; i++) {
        Worm *w = &s->worms[i];
        if (!w->active) continue;

        w->age += dt;
        int gx = px_to_gx(s, w->x);
        float sy = sim_substrate_y_at(s, w->x);
        int gy_sub = px_to_gy(s, w->y);
        int gy_top = px_to_gy(s, sy + 4.0f);
        int gy_wat = px_to_gy(s, sy - 4.0f);

        Cell *c_sub = &s->grid[grid_idx(s, gx, gy_sub)];
        Cell *c_top = &s->grid[grid_idx(s, gx, gy_top)];
        Cell *c_wat = &s->grid[grid_idx(s, gx, gy_wat)];

        float best_dx = 0.0f;
        if (gx > 0 && gx < s->grid_w - 1) {
            float dl = s->grid[grid_idx(s, gx - 1, gy_sub)].detritus;
            float dr = s->grid[grid_idx(s, gx + 1, gy_sub)].detritus;
            best_dx = (dr - dl) * 3.0f;
        }
        w->x = clampf(w->x + (best_dx + sinf((float)s->sim_time * 0.4f + w->phase) * 0.45f) * dt,
                      8.0f, (float)s->width - 8.0f);
        sy = sim_substrate_y_at(s, w->x);
        w->y = clampf(w->y, sy + 2.0f, (float)s->height - 4.0f);

        float target_emerge = clampf(0.18f + (0.78f - c_wat->o2) * 1.1f, 0.08f, 0.95f);
        w->emerge += (target_emerge - w->emerge) * clampf(0.4f * dt, 0.0f, 1.0f);

        /* Niche-partitioned bioturbation: worms feed from the richer of burrow depth or top sediment
         * Break-even R*_worms = 0.18 (below shrimp's 0.22 sand-skim floor -> guaranteed soil refuge!) */
        Cell *c_feed = (c_sub->detritus >= c_top->detritus) ? c_sub : c_top;
        float eat = fminf(c_feed->detritus, (0.020f * (c_feed->detritus / (c_feed->detritus + 0.18f))) * dt);
        c_feed->detritus -= eat;
        c_top->ammonia = clampf(c_top->ammonia + eat * 0.075f, 0.0f, 1.5f);
        c_wat->o2      = clampf(c_wat->o2      - eat * 0.045f, 0.05f, 1.4f);

        float met = 0.0038f * dt;
        w->energy = clampf(w->energy + eat * 0.38f - met, 0.0f, 1.0f);

        if (w->energy > 0.88f && rng_f(s) < 0.0011f * dt) {
            if (spawn_worm(s, w->x + rng_range(s, -14.0f, 14.0f), 0.45f, 0.0f) >= 0) {
                w->energy -= 0.56f;
            }
        } else if (w->energy > 0.65f && w->age > 600.0f && rng_f(s) < 0.0008f * dt) {
            /* Mature worms deposit resistant egg cocoons into deep soil (bet-hedging dormancy) */
            if (spawn_propagule(s, PROP_WORM_COCOON, w->x, sy + rng_range(s, 3.0f, 9.0f),
                                rng_range(s, 400.0f, 3600.0f), rng_range(s, 90000.0f, 180000.0f)) >= 0) {
                w->energy -= 0.16f;
            }
        } else if (w->energy <= 0.02f || w->age >= w->max_age) {
            c_sub->detritus = clampf(c_sub->detritus + 0.10f, 0.0f, 2.0f);
            if (w->age >= w->max_age * 0.70f && rng_f(s) < 0.50f) {
                spawn_propagule(s, PROP_WORM_COCOON, w->x, sy + rng_range(s, 3.0f, 8.0f),
                                rng_range(s, 400.0f, 3600.0f), rng_range(s, 90000.0f, 180000.0f));
            }
            w->active = false;
        }
    }
}

/* --- Sub-step: Glass-grazing snails (with real estivation) & egg clutches --- */
static void step_snails(Sim *s, float dt) {
    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        Cell *ec = &s->grid[grid_idx(s, px_to_gx(s, e->x), px_to_gy(s, e->y))];
        /* Harsh water slows embryonic development instead of hatching into lethal conditions */
        float dev_rate = (ec->o2 < 0.30f || ec->ammonia > 0.34f) ? 0.20f : 1.0f;
        e->timer -= dt * dev_rate;
        if (e->timer <= 0.0f) {
            for (int k = 0; k < (int)e->count; k++) {
                spawn_snail(s, e->x + rng_range(s, -4.0f, 4.0f),
                            e->y + rng_range(s, -4.0f, 4.0f),
                            0.52f, 0.52f, 0.0f);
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
        while (gy > 0 && cell_is_substrate(s, gx, gy)) gy--;
        Cell *c = &s->grid[grid_idx(s, gx, gy)];
        float local_bf = s->biofilm[bio_idx(s, bx, by)];

        /* Check biofilm in a small 3x3 neighborhood so snails don't seal up just because
         * the exact cell under their own radula is freshly grazed clean */
        float near_bf = local_bf;
        for (int dy = -1; dy <= 1; dy++) {
            int nby = clampi(by + dy, 0, s->bio_h - 1);
            for (int dx = -1; dx <= 1; dx++) {
                int nbx = clampi(bx + dx, 0, s->bio_w - 1);
                float v = s->biofilm[bio_idx(s, nbx, nby)];
                if (v > near_bf) near_bf = v;
            }
        }

        /* Enter estivation (sealed shell) on genuine local famine, OR if even upper water is toxic.
         * In deep bottom pockets of low O2 / high NH3, snails instead climb upward to escape! */
        bool bad_water = (c->ammonia > 0.42f || c->o2 < 0.22f);
        bool near_surface = (sn->y <= (float)s->waterline_y + 18.0f);
        if (!sn->estivating) {
            if ((bad_water && near_surface) || (sn->energy < 0.16f && near_bf < 0.035f)) {
                sn->estivating = true;
                sn->vx = 0.0f;
                sn->vy = 0.0f;
            }
        } else {
            if (c->o2 > 0.30f && c->ammonia < 0.34f && (near_bf > 0.095f || sn->energy > 0.28f)) {
                sn->estivating = false;
            }
        }

        if (sn->estivating) {
            sn->age += dt * 0.14f;
            float met = 0.00018f * dt;
            sn->energy = clampf(sn->energy - met, 0.0f, 1.0f);
            c->o2 = clampf(c->o2 - met * 0.20f, 0.05f, 1.4f);
            if (sn->energy <= 0.01f || sn->age >= sn->max_age) {
                c->detritus = clampf(c->detritus + 0.18f, 0.0f, 2.0f);
                sn->active = false;
            }
            continue;
        }

        sn->age += dt;
        float best_val = local_bf;
        float steer_x = cosf(sn->heading);
        float steer_y = sinf(sn->heading);

        /* Real aquarium snail oxy-/chemotaxis: climb upward out of low-O2 or ammonia-rich bottom water */
        if (c->ammonia > 0.24f || c->o2 < 0.32f) {
            steer_x *= 0.25f;
            steer_y = -2.2f;
        } else {
            for (int k = 0; k < 5; k++) {
                float ang = sn->heading + (k - 2) * 0.55f;
                float sx = sn->x + cosf(ang) * 8.0f;
                float sy = sn->y + sinf(ang) * 8.0f;
                if (sx < 1.0f || sx > (float)s->width - 1.0f) continue;
                if (sy < (float)s->waterline_y + 2.0f || sy > sim_substrate_y_at(s, sx) - 2.0f) continue;
                float v = s->biofilm[bio_idx(s, px_to_bx(s, sx), px_to_by(s, sy))];
                if (v > best_val + 0.015f) {
                    best_val = v;
                    steer_x = cosf(ang);
                    steer_y = sinf(ang);
                }
            }
        }

        /* Gentle short-range repulsion keeps snails spread across the pane instead of piling up */
        for (int j = 0; j < MAX_SNAILS; j++) {
            if (j == i || !s->snails[j].active) continue;
            float dx = sn->x - s->snails[j].x;
            float dy = sn->y - s->snails[j].y;
            float d2 = dx * dx + dy * dy;
            if (d2 > 0.01f && d2 < 64.0f) {
                float d = sqrtf(d2);
                float push = (8.0f - d) * 0.14f;
                steer_x += (dx / d) * push;
                steer_y += (dy / d) * push;
            }
        }

        float target_h = atan2f(steer_y, steer_x) + rng_range(s, -0.35f, 0.35f) * sqrtf(dt);
        float dh = target_h - sn->heading;
        while (dh > (float)M_PI) dh -= (float)(2.0 * M_PI);
        while (dh < -(float)M_PI) dh += (float)(2.0 * M_PI);
        sn->heading += dh * clampf(1.4f * dt, 0.0f, 1.0f);
        while (sn->heading > (float)M_PI) sn->heading -= (float)(2.0 * M_PI);
        while (sn->heading < -(float)M_PI) sn->heading += (float)(2.0 * M_PI);

        float speed = (1.3f + 0.8f * sn->energy) * (c->o2 < 0.25f ? 0.5f : 1.0f);
        sn->vx = cosf(sn->heading) * speed;
        sn->vy = sinf(sn->heading) * speed;

        sn->x += sn->vx * dt;
        sn->y += sn->vy * dt;

        float sub_y = sim_substrate_y_at(s, sn->x);
        if (sn->x < 1.5f) { sn->x = 1.5f; sn->heading = rng_range(s, -1.0f, 1.0f); }
        if (sn->x > (float)s->width - 1.5f) { sn->x = (float)s->width - 1.5f; sn->heading = (float)M_PI + rng_range(s, -1.0f, 1.0f); }
        if (sn->y < (float)s->waterline_y + 2.0f) { sn->y = (float)s->waterline_y + 2.0f; sn->heading = rng_range(s, 0.45f, 2.65f); }
        if (sn->y > sub_y - 2.0f) { sn->y = sub_y - 2.0f; sn->heading = -rng_range(s, 0.45f, 2.65f); }

        /* Graze biofilm right under foot (clear trail!) */
        bx = px_to_bx(s, sn->x);
        by = px_to_by(s, sn->y);
        float *center_bf = &s->biofilm[bio_idx(s, bx, by)];
        float grazed = fminf(*center_bf, 0.18f * dt);
        *center_bf -= grazed;

        sn->size = clampf(sn->size + (0.00045f + 0.00065f * sn->energy) * dt, 0.50f, 1.32f);
        float nh3_stress = (c->ammonia > 0.35f) ? (c->ammonia - 0.35f) * 0.012f : 0.0f;
        float met = (0.0052f + (c->o2 < 0.22f ? 0.003f : 0.0f) + nh3_stress) * dt;
        sn->energy = clampf(sn->energy + grazed * 0.135f - met, 0.0f, 1.0f);
        c->o2       = clampf(c->o2       - met * 0.25f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + grazed * 0.08f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + grazed * 0.20f, 0.0f, 2.0f);

        sn->egg_timer -= dt;
        if (sn->energy > 0.86f && sn->size > 0.96f && sn->egg_timer <= 0.0f && c->ammonia < 0.32f) {
            if (spawn_eggs(s, sn->x, sn->y) >= 0) {
                sn->energy -= 0.52f;
                sn->egg_timer = rng_range(s, 320.0f, 500.0f);
            }
        }

        if (sn->energy <= 0.02f || sn->age >= sn->max_age) {
            c->detritus = clampf(c->detritus + 0.18f, 0.0f, 2.0f);
            sn->active = false;
        }
    }
}

/* --- Sub-step: Dwarf shrimp (with plant-cover hiding refuge & berried egg clutches) --- */
static void step_shrimp(Sim *s, float dt) {
    for (int i = 0; i < MAX_SHRIMP; i++) {
        Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;

        float sy = sim_substrate_y_at(s, sh->x);
        int gx = px_to_gx(s, sh->x);
        int gy = px_to_gy(s, sh->y);
        while (gy > 0 && cell_is_substrate(s, gx, gy)) gy--;
        int gy_sub = px_to_gy(s, sy + 4.0f);
        Cell *c = &s->grid[grid_idx(s, gx, gy)];
        Cell *c_sub = &s->grid[grid_idx(s, gx, gy_sub)];

        /* Behavioral refuge: shelter in cover during lean spells; climb into clean canopy if bottom water sours */
        bool toxic_bottom = (c->ammonia > 0.26f || c->o2 < 0.26f);
        if (!sh->hiding) {
            bool lean_floor = (sh->energy < 0.24f && c->detritus < 0.05f && c_sub->detritus < 0.24f);
            bool severe_mid = (sh->y < sy - 18.0f && (c->ammonia > 0.36f || c->o2 < 0.20f));
            if (lean_floor || severe_mid) {
                sh->hiding = true;
                sh->swimming = false;
                sh->vx = 0.0f;
                sh->vy = 0.0f;
            }
        } else {
            bool food_back = (c_sub->detritus > 0.27f || c->detritus > 0.07f || sh->energy > 0.38f);
            if (!toxic_bottom && food_back) {
                sh->hiding = false;
            }
        }

        if (sh->hiding) {
            sh->age += dt * 0.30f;
            sh->anim_phase += dt * 1.2f;
            /* Escape upward into clean mid-water foliage if bottom water is toxic; otherwise rest near moss/sand */
            float target_y = toxic_bottom ? fmaxf((float)s->waterline_y + 16.0f, sy - 38.0f) : (sy - 3.0f);
            sh->y += (target_y - sh->y) * clampf(1.8f * dt, 0.0f, 1.0f);
            float nh3_stress = (c->ammonia > 0.32f) ? (c->ammonia - 0.32f) * 0.006f : 0.0f;
            float met = (0.00045f + (c->o2 < 0.24f ? 0.002f : 0.0f) + nh3_stress) * dt;
            /* Light surface floc/biofilm nibble while sheltered, respecting worm soil refuge (>0.20) */
            if (!toxic_bottom) {
                float avail_hide = fmaxf(0.0f, c_sub->detritus - 0.20f);
                float nibble = fminf(avail_hide, 0.0025f * dt);
                c_sub->detritus -= nibble;
                float w_nib = fminf(c->detritus, 0.0035f * dt);
                c->detritus -= w_nib;
                sh->energy = clampf(sh->energy + (nibble + w_nib) * 0.52f - met, 0.0f, 1.0f);
                /* Berried females still gently fan and hatch eggs while sheltered in clean cover */
                if (sh->berried_timer > 0.0f) {
                    sh->berried_timer -= dt * 0.5f;
                    if (sh->berried_timer <= 0.0f) {
                        sh->berried_timer = 0.0f;
                        spawn_shrimp(s, sh->x + rng_range(s, -6.0f, 6.0f), sh->y - 2.0f, 0.60f, 0.60f, 0.0f);
                    }
                }
            } else {
                sh->energy = clampf(sh->energy - met, 0.0f, 1.0f);
            }
            c->o2 = clampf(c->o2 - met * 0.25f, 0.05f, 1.4f);

            if (sh->energy <= 0.01f || sh->age >= sh->max_age) {
                c->detritus = clampf(c->detritus + 0.16f, 0.0f, 2.0f);
                sh->active = false;
            }
            continue;
        }

        sh->age += dt;
        sh->size = clampf(sh->size + 0.00024f * dt, 0.58f, 1.05f);
        sh->anim_phase += dt * (sh->swimming ? 12.0f : 4.5f);
        sh->state_timer -= dt;

        /* Active avoidance: swim upward out of ammonia-rich or hypoxic bottom pockets */
        if (toxic_bottom && sh->y > sy - 22.0f) {
            sh->swimming = true;
            sh->state_timer = fmaxf(sh->state_timer, 1.5f);
            sh->vy = -8.5f;
        }

        if (sh->state_timer <= 0.0f) {
            sh->swimming = !sh->swimming;
            if (sh->swimming) {
                sh->state_timer = rng_range(s, 1.8f, 5.0f);
                sh->vx = rng_range(s, -15.0f, 15.0f);
                if (fabsf(sh->vx) < 5.0f) sh->vx = (sh->facing >= 0) ? 9.0f : -9.0f;
                sh->vy = rng_range(s, -8.0f, 5.0f);
                sh->facing = (sh->vx >= 0.0f) ? 1 : -1;
            } else {
                sh->state_timer = rng_range(s, 3.5f, 11.0f) * (1.0f - 0.30f * s->env_agitation);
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
            if (sh->energy > 0.45f) {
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
            }
            sh->y += (target_y - sh->y) * clampf(2.2f * dt, 0.0f, 1.0f);
        }

        sy = sim_substrate_y_at(s, sh->x);
        if (sh->x < 8.0f) { sh->x = 8.0f; sh->vx = fabsf(sh->vx); sh->facing = 1; }
        if (sh->x > (float)s->width - 8.0f) { sh->x = (float)s->width - 8.0f; sh->vx = -fabsf(sh->vx); sh->facing = -1; }
        if (sh->y < (float)s->waterline_y + 8.0f) { sh->y = (float)s->waterline_y + 8.0f; sh->vy = fabsf(sh->vy); }
        if (sh->y > sy - 2.0f) { sh->y = sy - 2.0f; sh->vy = -fabsf(sh->vy) * 0.5f; }

        gx = px_to_gx(s, sh->x);
        gy = px_to_gy(s, sh->y);
        while (gy > 0 && cell_is_substrate(s, gx, gy)) gy--;
        gy_sub = px_to_gy(s, sy + 4.0f);
        c = &s->grid[grid_idx(s, gx, gy)];
        c_sub = &s->grid[grid_idx(s, gx, gy_sub)];

        float food = 0.0f;
        if (!sh->swimming) {
            /* Beddington-DeAngelis local foraging interference: crowded shrimp jostle for grazing space,
             * dampening overshoot limit cycles naturally while preserving full low-density recovery */
            int near_sh = 0;
            for (int j = 0; j < MAX_SHRIMP; j++) {
                if (j == i || !s->shrimp[j].active || s->shrimp[j].hiding) continue;
                float dx = sh->x - s->shrimp[j].x;
                float dy = sh->y - s->shrimp[j].y;
                float d2 = dx * dx + dy * dy;
                if (d2 < 676.0f) { /* 26 px local foraging neighborhood */
                    near_sh++;
                    if (d2 > 0.04f && d2 < 100.0f) {
                        sh->x += (dx / sqrtf(d2)) * 0.8f * dt;
                    }
                }
            }
            float crowd_eff = 1.0f / (1.0f + 0.28f * (float)near_sh);

            /* Exclusive epibenthic / water-column floc grazing (burrowing worms cannot reach water floc) */
            float d1 = fminf(c->detritus, (0.014f * crowd_eff * (c->detritus / (c->detritus + 0.10f))) * dt);
            c->detritus -= d1;
            food += d1;

            if (sh->y > sy - 10.0f) {
                /* Surface sand skim strictly above 0.22 (> R*_worms = 0.18), guaranteeing worm soil refuge */
                float avail_sub = fmaxf(0.0f, c_sub->detritus - 0.22f);
                float d2 = fminf(avail_sub, (0.011f * crowd_eff * (avail_sub / (avail_sub + 0.12f))) * dt);
                c_sub->detritus -= d2;
                food += d2;
            } else {
                /* Perched on plant foliage: graze only excess settled microalgae above microfauna refuge */
                for (int p = 0; p < MAX_PLANTS; p++) {
                    if (!s->plants[p].active) continue;
                    if (fabsf(s->plants[p].x - sh->x) < 7.0f) {
                        float avail_a = fmaxf(0.0f, c->water_algae - 0.012f);
                        float atake = fminf(avail_a, 0.0065f * crowd_eff * dt);
                        c->water_algae -= atake;
                        food += atake * 0.75f;
                        break;
                    }
                }
            }

            float *bf = &s->biofilm[bio_idx(s, px_to_bx(s, sh->x), px_to_by(s, sh->y))];
            float btake = fminf(*bf, 0.0095f * crowd_eff * dt);
            *bf -= btake;
            food += btake * 0.55f;
        }

        float nh3_stress = (c->ammonia > 0.34f) ? (c->ammonia - 0.34f) * 0.012f : 0.0f;
        float met = (0.0023f + (sh->swimming ? 0.0007f : 0.0f)
                   + (c->o2 < 0.20f ? 0.005f : 0.0f) + nh3_stress) * dt;
        sh->energy = clampf(sh->energy + food * 0.54f - met, 0.0f, 1.0f);
        c->o2       = clampf(c->o2       - met * 0.35f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + food * 0.055f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.14f, 0.0f, 2.0f);

        /* Berried egg carriage: mature shrimp carry visible eggs before releasing shrimplets */
        if (sh->berried_timer > 0.0f) {
            if (c->ammonia < 0.34f && c->o2 > 0.24f) {
                sh->berried_timer -= dt;
                if (sh->berried_timer <= 0.0f) {
                    sh->berried_timer = 0.0f;
                    int brood = (sh->energy > 0.90f) ? 2 : 1;
                    for (int k = 0; k < brood; k++) {
                        spawn_shrimp(s, sh->x + rng_range(s, -6.0f, 6.0f),
                                     sh->y - 2.0f, 0.60f, 0.60f, 0.0f);
                    }
                }
            }
        } else if (sh->energy > 0.78f && sh->size > 0.84f && c->o2 > 0.24f && c->ammonia < 0.32f &&
                   rng_f(s) < 0.0011f * dt) {
            sh->berried_timer = rng_range(s, 320.0f, 480.0f);
            sh->energy -= 0.44f;
        }

        if (sh->energy <= 0.02f || sh->age >= sh->max_age) {
            /* Nearly hatched eggs carried by a dying mother can still hatch in substrate/moss */
            if (sh->age >= sh->max_age && sh->berried_timer > 0.0f && sh->berried_timer < 180.0f &&
                c->ammonia < 0.32f && c->o2 > 0.26f) {
                spawn_shrimp(s, sh->x + rng_range(s, -4.0f, 4.0f), sh->y - 2.0f, 0.60f, 0.58f, 0.0f);
            }
            c->detritus = clampf(c->detritus + 0.18f, 0.0f, 2.0f);
            sh->active = false;
        }
    }
}

/* --- Sub-step: Microfauna (ostracods & copepods — purely algae & predator regulated) --- */
static void step_microfauna(Sim *s, float dt) {
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;

        m->age += dt;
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

        /* Strongly density-dependent algae grazing drives real bloom -> swarm -> clear waves */
        float avail_a = fmaxf(0.0f, c->water_algae - 0.005f);
        float eat_a = fminf(avail_a, (0.135f * avail_a) * dt);
        c->water_algae -= eat_a;
        float eat_d = fminf(c->detritus, (0.025f * c->detritus) * dt);
        c->detritus -= eat_d;
        float food = eat_a + eat_d * 0.55f;

        float met = (0.0024f + (c->o2 < 0.22f ? 0.005f : 0.0f)) * dt;
        m->energy = clampf(m->energy + food * 1.65f - met, 0.0f, 1.0f);
        c->o2       = clampf(c->o2       - met * 0.12f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + food * 0.16f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.20f, 0.0f, 2.0f);

        if (m->energy > 0.80f && rng_f(s) < 0.014f * dt) {
            if (spawn_micro(s, m->x + rng_range(s, -4.0f, 4.0f), m->y + rng_range(s, -4.0f, 4.0f), 0.46f, 0.0f) >= 0) {
                m->energy -= 0.42f;
            }
        } else if (m->energy > 0.68f && m->age > 260.0f && rng_f(s) < 0.0007f * dt) {
            /* Mature ostracods/copepods shed bet-hedging resting eggs (ephippia) */
            if (spawn_propagule(s, PROP_EPHIPPIUM, m->x, m->y,
                                rng_range(s, 400.0f, 3600.0f), rng_range(s, 85000.0f, 170000.0f)) >= 0) {
                m->energy -= 0.14f;
            }
        } else if (m->energy <= 0.02f || m->age >= m->max_age) {
            c->detritus = clampf(c->detritus + 0.04f, 0.0f, 2.0f);
            /* Stressed or aging microfauna shed sinking ephippia / resting eggs */
            if (m->age > 220.0f && rng_f(s) < 0.28f) {
                spawn_propagule(s, PROP_EPHIPPIUM, m->x, m->y,
                                rng_range(s, 400.0f, 3600.0f), rng_range(s, 85000.0f, 170000.0f));
            }
            m->active = false;
        }
    }
}

/* --- Sub-step: Top trophic layer (Hydra micro-predators — purely prey regulated) --- */
static void step_hydra(Sim *s, float dt) {
    for (int i = 0; i < MAX_HYDRA; i++) {
        Hydra *h = &s->hydra[i];
        if (!h->active) continue;

        h->age += dt;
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
            float reach2 = 13.0f * 13.0f;
            for (int m = 0; m < MAX_MICROFAUNA; m++) {
                Microfauna *prey = &s->microfauna[m];
                if (!prey->active) continue;
                float dx = prey->x - tip_x;
                float dy = prey->y - tip_y;
                if (dx * dx + dy * dy <= reach2) {
                    prey->active = false;
                    h->energy = clampf(h->energy + 0.38f, 0.0f, 1.0f);
                    h->digest_flash = 1.0f;
                    break;
                }
            }
        }

        int gx = px_to_gx(s, h->x);
        int gy = px_to_gy(s, h->y);
        Cell *c = &s->grid[grid_idx(s, gx, gy)];

        float nh3_stress = (c->ammonia > 0.35f) ? (c->ammonia - 0.35f) * 0.010f : 0.0f;
        float met = (0.00120f + (c->o2 < 0.25f ? 0.003f : 0.0f) + nh3_stress) * dt;
        h->energy = clampf(h->energy - met, 0.0f, 1.0f);
        h->length = 4.2f + 4.0f * h->energy;
        c->ammonia = clampf(c->ammonia + met * 0.18f, 0.0f, 1.5f);

        if (h->energy > 0.86f && rng_f(s) < 0.0038f * dt) {
            if (spawn_hydra(s, h->x + rng_range(s, -12.0f, 12.0f),
                            h->y + rng_range(s, -10.0f, 10.0f),
                            h->plant_idx, clampf(h->plant_frac + rng_range(s, -0.18f, 0.18f), 0.35f, 0.85f),
                            0.52f, 0.0f) >= 0) {
                h->energy -= 0.40f;
            }
        } else if (h->energy > 0.65f && h->age > 500.0f && rng_f(s) < 0.0007f * dt) {
            /* Mature polyps periodically shed hardened thecate resting cysts */
            if (spawn_propagule(s, PROP_HYDRA_CYST, h->x, h->y,
                                rng_range(s, 500.0f, 3800.0f), rng_range(s, 85000.0f, 170000.0f)) >= 0) {
                h->energy -= 0.14f;
            }
        } else if (h->energy <= 0.02f || h->age >= h->max_age) {
            c->detritus = clampf(c->detritus + 0.07f, 0.0f, 2.0f);
            /* Stressed or aging Hydra deposit hardened resting cysts */
            if (h->age > 350.0f && rng_f(s) < 0.55f) {
                spawn_propagule(s, PROP_HYDRA_CYST, h->x, h->y,
                                rng_range(s, 500.0f, 3800.0f), rng_range(s, 85000.0f, 170000.0f));
            }
            h->active = false;
        }
    }
}

/* --- Sub-step: Physical resting propagules (rhizomes, turions, cocoons, ephippia, cysts) --- */
static void step_propagules(Sim *s, float dt) {
    int gy_surf = px_to_gy(s, (float)s->waterline_y + 3.0f);

    for (int i = 0; i < MAX_PROPAGULES; i++) {
        Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;

        pr->age += dt;
        float sy = sim_substrate_y_at(s, pr->x);

        /* Finite viability: ungerminated resting stages eventually decay back to detritus */
        if (pr->age >= pr->max_age) {
            Cell *cd = &s->grid[grid_idx(s, px_to_gx(s, pr->x), px_to_gy(s, sy + 2.0f))];
            cd->detritus = clampf(cd->detritus + 0.03f, 0.0f, 2.0f);
            pr->active = false;
            continue;
        }

        /* Buoyant duckweed turion floating up to the waterline */
        if (pr->kind == PROP_TURION && pr->rising) {
            pr->y += pr->vy * dt;
            if (pr->y <= (float)s->waterline_y + 2.0f) {
                spawn_duckweed(s, pr->x, rng_range(s, 1.3f, 2.0f), 0.56f, 0.0f);
                pr->active = false;
            }
            continue;
        }

        /* Gravity settling onto/into substrate when freshly shed into water */
        float rest_y = sy + ((pr->kind == PROP_RHIZOME_VAL || pr->kind == PROP_RHIZOME_STEM ||
                              pr->kind == PROP_RHIZOME_CRYPT || pr->kind == PROP_WORM_COCOON) ? 4.0f : 1.0f);
        if (pr->y < rest_y) {
            pr->y += fmaxf(4.0f, pr->vy) * dt;
            if (pr->y >= rest_y) {
                pr->y = rest_y;
                pr->vy = 0.0f;
            }
            continue;
        }

        /* Obligate dormancy period before responding to local environmental cues */
        if (pr->age < pr->min_dormancy) continue;

        int gx = px_to_gx(s, pr->x);
        int gy_mid = px_to_gy(s, 0.5f * ((float)s->waterline_y + sy));
        Cell *c_sub = &s->grid[grid_idx(s, gx, px_to_gy(s, sy + 3.0f))];
        Cell *c_wat = &s->grid[grid_idx(s, gx, px_to_gy(s, sy - 4.0f))];
        Cell *c_mid = &s->grid[grid_idx(s, gx, gy_mid)];

        if (pr->kind == PROP_RHIZOME_VAL || pr->kind == PROP_RHIZOME_STEM ||
            pr->kind == PROP_RHIZOME_CRYPT || pr->kind == PROP_MOSS_SPORE) {
            /* Species-specific light & nutrient germination cues drive real ecological succession */
            PlantKind pk = (pr->kind == PROP_RHIZOME_VAL) ? PLANT_VAL
                         : ((pr->kind == PROP_RHIZOME_STEM) ? PLANT_STEM
                         : ((pr->kind == PROP_RHIZOME_CRYPT) ? PLANT_CRYPT : PLANT_MOSS));
            bool is_under = plant_is_understory(pk);
            float min_l = (pk == PLANT_STEM) ? 0.30f
                        : ((pk == PLANT_VAL) ? 0.23f
                        : ((pk == PLANT_CRYPT) ? 0.08f : 0.06f));
            float germ_rate = (pk == PLANT_STEM) ? 0.0055f : 0.0030f;
            bool has_n = (pk == PLANT_MOSS)
                ? ((c_wat->nitrate + c_wat->ammonia) > 0.05f)
                : (c_sub->nitrate > 0.12f);

            if (c_wat->light > min_l && has_n && rng_f(s) < germ_rate * dt) {
                float min_sep = is_under ? 14.0f : 11.0f;
                bool crowded = false;
                for (int j = 0; j < MAX_PLANTS; j++) {
                    if (s->plants[j].active &&
                        plant_is_understory(s->plants[j].kind) == is_under &&
                        fabsf(s->plants[j].x - pr->x) < min_sep) {
                        crowded = true;
                        break;
                    }
                }
                if (!crowded) {
                    float init_h = (pk == PLANT_MOSS) ? rng_range(s, 3.5f, 5.0f)
                                 : ((pk == PLANT_CRYPT) ? rng_range(s, 5.5f, 8.5f)
                                                        : rng_range(s, 8.0f, 13.0f));
                    if (spawn_plant(s, pk, pr->x, init_h, 0.58f, 0.0f) >= 0) {
                        pr->active = false;
                    }
                }
            }
        } else if (pr->kind == PROP_TURION) {
            /* Become buoyant & float up when surface light + upper-column nutrients + open water exist */
            int gy_surf2 = clampi(gy_surf + 1, 0, s->grid_h - 1);
            Cell *c_s1 = &s->grid[grid_idx(s, gx, gy_surf)];
            Cell *c_s2 = &s->grid[grid_idx(s, gx, gy_surf2)];
            float eff_n = 1.75f * (0.5f * (c_s1->ammonia + c_s2->ammonia))
                        + 0.95f * (0.5f * (c_s1->nitrate + c_s2->nitrate));
            if (s->ambient_light > 0.34f && eff_n > 0.10f && rng_f(s) < 0.0025f * dt) {
                bool blocked = false;
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    if (s->duckweed[j].active && fabsf(s->duckweed[j].x - pr->x) < 7.5f) {
                        blocked = true;
                        break;
                    }
                }
                if (!blocked) {
                    pr->rising = true;
                    pr->vy = -rng_range(s, 7.5f, 11.5f);
                }
            }
        } else if (pr->kind == PROP_WORM_COCOON) {
            Cell *c_coc = &s->grid[grid_idx(s, gx, px_to_gy(s, pr->y))];
            if ((c_coc->detritus > 0.22f || c_sub->detritus > 0.22f) && c_wat->o2 > 0.22f && rng_f(s) < 0.0009f * dt) {
                if (spawn_worm(s, pr->x, 0.52f, 0.0f) >= 0) {
                    pr->active = false;
                }
            }
        } else if (pr->kind == PROP_EPHIPPIUM) {
            /* Resting eggs wait for a genuine algal bloom / sunlit food pulse rather than hatching into a dark desert */
            bool bloom = (c_mid->water_algae > 0.068f) ||
                         (c_mid->light > 0.30f && c_mid->water_algae > 0.045f);
            if (c_mid->o2 > 0.34f && bloom && rng_f(s) < 0.0009f * dt) {
                if (spawn_micro(s, pr->x, sy - rng_range(s, 6.0f, 18.0f), 0.60f, 0.0f) >= 0) {
                    pr->active = false;
                }
            }
        } else if (pr->kind == PROP_HYDRA_CYST) {
            if (c_mid->o2 > 0.38f && c_mid->ammonia < 0.28f && rng_f(s) < 0.0009f * dt) {
                bool prey_near = false;
                for (int m = 0; m < MAX_MICROFAUNA; m++) {
                    if (s->microfauna[m].active && fabsf(s->microfauna[m].x - pr->x) < 55.0f) {
                        prey_near = true;
                        break;
                    }
                }
                if (prey_near) {
                    int pidx = -1;
                    float best_dx = 28.0f;
                    for (int p = 0; p < MAX_PLANTS; p++) {
                        if (s->plants[p].active && s->plants[p].height > 20.0f) {
                            float dx = fabsf(s->plants[p].x - pr->x);
                            if (dx < best_dx) { best_dx = dx; pidx = p; }
                        }
                    }
                    float hx = (pidx >= 0) ? s->plants[pidx].x : pr->x;
                    float hy = (pidx >= 0) ? (sim_substrate_y_at(s, hx) - s->plants[pidx].height * 0.55f)
                                           : (sy - rng_range(s, 14.0f, 36.0f));
                    if (spawn_hydra(s, hx, hy, pidx, 0.55f, 0.60f, 0.0f) >= 0) {
                        pr->active = false;
                    }
                }
            }
        }
    }
}

/* --- Sub-step: Bubbles & gentle water motes --- */
static void step_particles(Sim *s, float dt) {
    for (int i = 0; i < MAX_BUBBLES; i++) {
        Bubble *b = &s->bubbles[i];
        if (!b->active) continue;
        b->wobble += dt * (b->from_soil ? 3.2f : 4.5f);
        b->x += sinf(b->wobble) * (b->from_soil ? 2.2f : 3.0f) * dt;
        b->y += b->vy * dt;
        if (b->y <= (float)s->waterline_y + 1.0f) {
            b->active = false;
        }
    }

    for (int i = 0; i < MAX_MOTES; i++) {
        Mote *m = &s->motes[i];
        if (!m->active) continue;
        float drift_mul = 1.0f + 0.85f * s->env_heat + 0.65f * s->env_agitation;
        float drift_x = 0.6f * drift_mul * sinf((float)s->sim_time * 0.25f + m->y * 0.06f);
        m->x += (m->vx + drift_x) * dt;
        m->y += (m->vy - 0.30f * s->env_heat * sinf(m->x * 0.04f)) * dt;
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
                st.avg_ammonia += c->ammonia;
                st.avg_nitrate += c->nitrate;
                st.avg_water_algae += c->water_algae;
                water_cells++;
            }
        }
    }
    if (water_cells > 0) {
        st.avg_o2 /= (float)water_cells;
        st.avg_ammonia /= (float)water_cells;
        st.avg_nitrate /= (float)water_cells;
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
    for (int i = 0; i < MAX_PROPAGULES; i++) if (s->propagules[i].active) st.propagules++;

    s->stats = st;
}

void sim_set_sysenv(Sim *s, float heat, float agitation, bool on_ac) {
    if (!s) return;
    s->env_heat = clampf(heat, 0.0f, 1.0f);
    s->env_agitation = clampf(agitation, 0.0f, 1.0f);
    s->env_on_ac = on_ac;
}

void sim_step_coarse(Sim *s, float dt, float ambient_light, float season_temp, float max_substep) {
    if (!s || !s->grid) return;
    s->ambient_light = clampf(ambient_light, 0.05f, 1.0f);
    s->season_temp = clampf(season_temp, 0.0f, 1.0f);
    if (max_substep < 0.05f) max_substep = 0.05f;
    if (max_substep > 4.0f) max_substep = 4.0f;

    float eff_temp = clampf(s->season_temp + 0.25f * s->env_heat, 0.0f, 1.25f);
    float bio_scale = 0.78f + 0.38f * eff_temp;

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
        step_propagules(s, bio_step);
        step_particles(s, step);
    }

    update_stats(s);
}

void sim_step(Sim *s, float dt, float ambient_light, float season_temp) {
    sim_step_coarse(s, dt, ambient_light, season_temp, 0.25f);
}

int sim_restock(Sim *s, const char *guild) {
    if (!s || !s->grid || !guild) return 0;
    bool all = (strcmp(guild, "all") == 0);
    int added = 0;

    if (all || strcmp(guild, "plants") == 0) {
        const PlantKind kinds[4] = { PLANT_VAL, PLANT_STEM, PLANT_CRYPT, PLANT_MOSS };
        for (int i = 0; i < 6; i++) {
            PlantKind pk = kinds[i & 3];
            float x = rng_range(s, 18.0f, (float)s->width - 18.0f);
            float h = (pk == PLANT_MOSS) ? 5.5f : ((pk == PLANT_CRYPT) ? 10.0f : 14.0f);
            if (spawn_plant(s, pk, x, h, 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "duckweed") == 0) {
        for (int i = 0; i < 6; i++) {
            float x = rng_range(s, 18.0f, (float)s->width - 18.0f);
            if (spawn_duckweed(s, x, rng_range(s, 1.5f, 2.2f), 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "worms") == 0) {
        for (int i = 0; i < 6; i++) {
            if (spawn_worm(s, rng_range(s, 16.0f, (float)s->width - 16.0f), 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "snails") == 0) {
        for (int i = 0; i < 4; i++) {
            float x = rng_range(s, 18.0f, (float)s->width - 18.0f);
            float y = rng_range(s, (float)s->waterline_y + 12.0f, sim_substrate_y_at(s, x) - 8.0f);
            if (spawn_snail(s, x, y, 0.85f, 0.75f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "shrimp") == 0) {
        for (int i = 0; i < 5; i++) {
            float x = rng_range(s, 20.0f, (float)s->width - 20.0f);
            float y = sim_substrate_y_at(s, x) - rng_range(s, 8.0f, 26.0f);
            if (spawn_shrimp(s, x, y, 0.86f, 0.78f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "micro") == 0) {
        for (int i = 0; i < 12; i++) {
            float x = rng_range(s, 12.0f, (float)s->width - 12.0f);
            float y = rng_range(s, (float)s->waterline_y + 10.0f, sim_substrate_y_at(s, x) - 8.0f);
            if (spawn_micro(s, x, y, 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "hydra") == 0) {
        for (int i = 0; i < 3; i++) {
            float x = rng_range(s, 20.0f, (float)s->width - 20.0f);
            float y = sim_substrate_y_at(s, x) - rng_range(s, 20.0f, 50.0f);
            if (spawn_hydra(s, x, y, -1, 0.5f, 0.75f, 0.0f) >= 0) added++;
        }
    }
    update_stats(s);
    return added;
}
