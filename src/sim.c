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

/* --- Hardscape geometry queries (shared by simulation physics & renderer) --- */

float sim_rock_top_y(const Rock *r, float x) {
    if (!r || !r->active || r->rx < 1.0f) return 1e6f;
    float u = (x - r->x) / r->rx;
    if (u <= -1.0f || u >= 1.0f) return 1e6f;
    float dome = sqrtf(fmaxf(0.0f, 1.0f - u * u));
    /* Subtle ridge tilt & deterministic multi-facet rock silhouette */
    float s0 = (float)r->seed * 0.73f;
    float facet = 1.0f + 0.11f * sinf(u * 4.4f + s0) + 0.07f * cosf(u * 7.8f + s0 * 1.9f);
    float ridge = clampf(dome * (1.0f + r->tilt * u) * facet, 0.0f, 1.15f);
    return r->base_y - r->ry * ridge;
}

bool sim_point_in_rock(const Sim *s, float x, float y) {
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        const Rock *r = &s->rocks[i];
        if (!r->active) continue;
        if (fabsf(x - r->x) >= r->rx) continue;
        float top_y = sim_rock_top_y(r, x);
        float bot_y = r->base_y + r->ry * 0.35f;
        if (y >= top_y && y <= bot_y) return true;
    }
    return false;
}

bool sim_rock_blocks_root(const Sim *s, float x) {
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        const Rock *r = &s->rocks[i];
        if (!r->active) continue;
        if (fabsf(x - r->x) < r->rx * 0.86f) return true;
    }
    return false;
}

static inline void bezier_pt(const WoodSeg *w, float t, float *ox, float *oy) {
    float omt = 1.0f - t;
    *ox = omt * omt * w->x0 + 2.0f * omt * t * w->cx + t * t * w->x1;
    *oy = omt * omt * w->y0 + 2.0f * omt * t * w->cy + t * t * w->y1;
}

float sim_wood_seg_dist(const WoodSeg *w, float x, float y, float *t_out, float *r_out) {
    if (!w || !w->active) return 1e6f;
    /* Fast AABB reject */
    float pad = fmaxf(w->r0, w->r1) + 4.0f;
    float minx = fminf(w->x0, fminf(w->cx, w->x1)) - pad;
    float maxx = fmaxf(w->x0, fmaxf(w->cx, w->x1)) + pad;
    float miny = fminf(w->y0, fminf(w->cy, w->y1)) - pad;
    float maxy = fmaxf(w->y0, fmaxf(w->cy, w->y1)) + pad;
    if (x < minx || x > maxx || y < miny || y > maxy) return 1e6f;

    float best_d2 = 1e12f;
    float best_t = 0.0f;
    const int N = 10;
    float px = w->x0, py = w->y0;
    for (int k = 1; k <= N; k++) {
        float t1 = (float)k / (float)N;
        float t0 = (float)(k - 1) / (float)N;
        float qx, qy;
        bezier_pt(w, t1, &qx, &qy);
        float vx = qx - px, vy = qy - py;
        float len2 = vx * vx + vy * vy;
        float u = (len2 > 1e-5f) ? clampf(((x - px) * vx + (y - py) * vy) / len2, 0.0f, 1.0f) : 0.0f;
        float cx = px + vx * u, cy = py + vy * u;
        float dx = x - cx, dy = y - cy;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_t = t0 + (t1 - t0) * u;
        }
        px = qx;
        py = qy;
    }
    if (t_out) *t_out = best_t;
    if (r_out) *r_out = w->r0 + (w->r1 - w->r0) * best_t;
    return sqrtf(best_d2);
}

bool sim_point_on_wood(const Sim *s, float x, float y, int *seg_idx) {
    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        const WoodSeg *w = &s->wood[i];
        if (!w->active) continue;
        float t, r;
        float d = sim_wood_seg_dist(w, x, y, &t, &r);
        if (d <= r) {
            if (seg_idx) *seg_idx = i;
            return true;
        }
    }
    return false;
}

float sim_surface_y_at(const Sim *s, float x, bool *on_hardscape) {
    float best_y = sim_substrate_y_at(s, x);
    bool hard = false;

    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        float ry = sim_rock_top_y(&s->rocks[i], x);
        if (ry < best_y && ry > (float)s->waterline_y + 8.0f) {
            best_y = ry;
            hard = true;
        }
    }

    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        const WoodSeg *w = &s->wood[i];
        if (!w->active) continue;
        float pad = fmaxf(w->r0, w->r1) + 2.0f;
        float minx = fminf(w->x0, fminf(w->cx, w->x1)) - pad;
        float maxx = fmaxf(w->x0, fmaxf(w->cx, w->x1)) + pad;
        if (x < minx || x > maxx) continue;

        /* Only anchor moss/shrimp on substantial boughs (r >= 1.5), not vertical 1px twig tips */
        for (int k = 0; k <= 12; k++) {
            float t = (float)k / 12.0f;
            float bx, by;
            bezier_pt(w, t, &bx, &by);
            float r = w->r0 + (w->r1 - w->r0) * t;
            if (r < 1.5f) continue;
            if (fabsf(bx - x) <= r + 1.2f) {
                float top = by - r * 0.85f;
                if (top < best_y && top > (float)s->waterline_y + 10.0f) {
                    best_y = top;
                    hard = true;
                }
            }
        }
    }

    if (on_hardscape) *on_hardscape = hard;
    return best_y;
}

static void add_rock(Sim *s, float x, float rx, float ry, float tilt, uint8_t shade) {
    if (s->num_rocks >= MAX_ROCKS) return;
    x = clampf(x, rx + 6.0f, (float)s->width - rx - 6.0f);
    float sy = sim_substrate_y_at(s, x);
    Rock *r = &s->rocks[s->num_rocks++];
    r->active = true;
    r->x = x;
    r->base_y = sy + clampf(ry * 0.25f, 2.5f, 5.5f);
    r->rx = rx;
    r->ry = ry;
    r->tilt = clampf(tilt, -0.32f, 0.32f);
    r->biofilm = rng_range(s, 0.08f, 0.22f);
    r->shade = shade;
    r->seed = (uint8_t)(rng_u64(s) & 255U);

    /* Gently mound substrate around the base of embedded boulders */
    int x0 = clampi((int)floorf(x - rx * 1.25f), 0, s->width - 1);
    int x1 = clampi((int)ceilf(x + rx * 1.25f), 0, s->width - 1);
    float sub_min = (float)s->height * 0.72f;
    for (int ix = x0; ix <= x1; ix++) {
        float u = ((float)ix - x) / fmaxf(1.0f, rx * 1.25f);
        float w = fmaxf(0.0f, 1.0f - u * u);
        s->substrate_y[ix] = fmaxf(sub_min, s->substrate_y[ix] - 2.2f * w * w);
    }
}

static void add_wood_seg(Sim *s, float x0, float y0, float cx, float cy,
                         float x1, float y1, float r0, float r1, uint8_t shade) {
    if (s->num_wood >= MAX_WOOD_SEGS) return;
    float wl_lim = (float)s->waterline_y + 10.0f;
    WoodSeg *w = &s->wood[s->num_wood++];
    w->active = true;
    w->x0 = clampf(x0, 6.0f, (float)s->width - 6.0f);
    w->y0 = fmaxf(wl_lim, y0);
    w->cx = clampf(cx, 6.0f, (float)s->width - 6.0f);
    w->cy = fmaxf(wl_lim, cy);
    w->x1 = clampf(x1, 6.0f, (float)s->width - 6.0f);
    w->y1 = fmaxf(wl_lim, y1);
    w->r0 = r0;
    w->r1 = r1;
    w->biofilm = rng_range(s, 0.14f, 0.30f);
    w->shade = shade;
}

void sim_generate_hardscape(Sim *s) {
    memset(s->rocks, 0, sizeof(s->rocks));
    memset(s->wood, 0, sizeof(s->wood));
    s->num_rocks = 0;
    s->num_wood = 0;

    float W = (float)s->width;
    float H = (float)s->height;
    float hscale = clampf(H / (float)DEFAULT_TANK_H, 0.65f, 1.75f);
    float wscale = clampf(W / (float)DEFAULT_TANK_W, 0.38f, 2.2f);

    /* Rule-of-thirds Nature Aquarium focal composition */
    bool left_focus = ((rng_u64(s) & 1U) == 0);
    float dir = left_focus ? 1.0f : -1.0f;
    float focal_x = left_focus ? rng_range(s, W * 0.24f, W * 0.36f)
                               : rng_range(s, W * 0.64f, W * 0.76f);
    float counter_x = left_focus ? rng_range(s, W * 0.72f, W * 0.85f)
                                 : rng_range(s, W * 0.15f, W * 0.28f);

    /* Primary river boulder + companion framing stone */
    float r1_rx = rng_range(s, 19.0f, 26.0f) * hscale;
    float r1_ry = rng_range(s, 18.0f, 26.0f) * hscale;
    uint8_t base_stone = (uint8_t)(rng_u64(s) % 3U);
    add_rock(s, focal_x, r1_rx, r1_ry, dir * rng_range(s, 0.12f, 0.28f), base_stone);

    float r2_rx = rng_range(s, 11.0f, 16.0f) * hscale;
    float r2_ry = rng_range(s, 10.0f, 15.0f) * hscale;
    add_rock(s, focal_x - dir * (r1_rx * 0.72f + r2_rx * 0.45f), r2_rx, r2_ry,
             -dir * rng_range(s, 0.08f, 0.22f), (uint8_t)((base_stone + 1) % 3));

    /* Counterweight accent boulder on opposite third */
    float r3_rx = rng_range(s, 14.0f, 21.0f) * hscale;
    float r3_ry = rng_range(s, 13.0f, 19.0f) * hscale;
    add_rock(s, counter_x, r3_rx, r3_ry, -dir * rng_range(s, 0.10f, 0.26f), base_stone);

    /* Extra flanking stone on wide monitors */
    if (s->width >= 440) {
        float r4_rx = rng_range(s, 9.0f, 14.0f) * hscale;
        float r4_ry = rng_range(s, 8.0f, 12.0f) * hscale;
        add_rock(s, counter_x + dir * (r3_rx * 0.85f + r4_rx * 0.40f), r4_rx, r4_ry,
                 dir * 0.15f, (uint8_t)((base_stone + 2) % 3));
    }

    /* Gnarled bogwood centerpiece arching out from primary stone cluster */
    float sy_base = sim_substrate_y_at(s, focal_x);
    float depth = fmaxf(44.0f, sy_base - (float)s->waterline_y - 12.0f);
    float span = clampf(rng_range(s, 64.0f, 92.0f) * clampf(wscale, 0.75f, 1.35f), 42.0f, W * 0.34f);
    float arch_h = clampf(rng_range(s, depth * 0.24f, depth * 0.36f), 18.0f, 44.0f);
    uint8_t wshade = (uint8_t)(rng_u64(s) % 3U);

    /* Seg 0: thick main root-arch spanning outward (creates shaded cave underneath!) */
    float wx0 = focal_x + dir * (r1_rx * 0.25f);
    float wy0 = sy_base + 1.5f;
    float wcx = wx0 + dir * span * 0.44f;
    float wcy = sy_base - arch_h * 1.18f;
    float wx1 = wx0 + dir * span;
    float wy1 = sim_substrate_y_at(s, wx1) - arch_h * 0.28f;
    add_wood_seg(s, wx0, wy0, wcx, wcy, wx1, wy1, 4.8f * hscale, 2.0f * hscale, wshade);

    /* Seg 1: dramatic upper sweeping bough forking from arch crest */
    float fx1, fy1;
    bezier_pt(&s->wood[0], 0.42f, &fx1, &fy1);
    float ux1 = fx1 + dir * span * rng_range(s, 0.42f, 0.62f);
    float uy1 = sy_base - clampf(depth * rng_range(s, 0.46f, 0.64f), 32.0f, depth * 0.72f);
    float ucx = fx1 + dir * span * 0.24f;
    float ucy = fy1 - arch_h * 0.65f;
    add_wood_seg(s, fx1, fy1, ucx, ucy, ux1, uy1, 3.2f * hscale, 1.0f * hscale, wshade);

    /* Seg 2: secondary anchoring root descending into sand near the primary stone */
    float fx2, fy2;
    bezier_pt(&s->wood[0], 0.28f, &fx2, &fy2);
    float rx_end = fx2 - dir * rng_range(s, 18.0f, 28.0f) * hscale;
    float ry_end = sim_substrate_y_at(s, rx_end) + 1.5f;
    add_wood_seg(s, fx2, fy2, (fx2 + rx_end) * 0.5f, fy2 + 4.0f, rx_end, ry_end,
                 2.8f * hscale, 1.4f * hscale, wshade);

    /* Seg 3: delicate upper fork twig branching off upper bough */
    float fx3, fy3;
    bezier_pt(&s->wood[1], 0.52f, &fx3, &fy3);
    float tx1 = fx3 - dir * rng_range(s, 14.0f, 24.0f) * hscale;
    float ty1 = fmaxf((float)s->waterline_y + 14.0f, fy3 - rng_range(s, 14.0f, 22.0f) * hscale);
    add_wood_seg(s, fx3, fy3, (fx3 + tx1) * 0.5f - dir * 2.0f, fy3 - 6.0f * hscale,
                 tx1, ty1, 1.8f * hscale, 0.8f * hscale, wshade);

    /* On wide monitors, add a smaller secondary root branch near the counterweight stone */
    if (s->width >= 440) {
        float sy_c = sim_substrate_y_at(s, counter_x);
        float cspan = rng_range(s, 36.0f, 52.0f) * hscale;
        float cx0 = counter_x - dir * (r3_rx * 0.25f);
        float cy0 = sy_c + 1.0f;
        float cx1 = cx0 - dir * cspan;
        float cy1 = sy_c - clampf(depth * 0.34f, 22.0f, 44.0f);
        add_wood_seg(s, cx0, cy0, (cx0 + cx1) * 0.5f, sy_c - 18.0f * hscale,
                     cx1, cy1, 3.0f * hscale, 1.1f * hscale, (uint8_t)((wshade + 1) % 3));
    }

    s->tannin_level = 0.16f;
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
    float cx = clampf(x, 10.0f, (float)s->width - 10.0f);
    /* Rooted species cannot sprout through solid river boulders; Java moss is an epiphyte & can! */
    if (kind != PLANT_MOSS && sim_rock_blocks_root(s, cx)) {
        return -1;
    }
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (!s->plants[i].active) {
            Plant *p = &s->plants[i];
            p->active = true;
            p->kind = kind;
            p->x = cx;
            float sy = (kind == PLANT_MOSS) ? sim_surface_y_at(s, p->x, NULL) : sim_substrate_y_at(s, p->x);
            float depth = fmaxf(28.0f, sy - (float)s->waterline_y - 6.0f);
            float sub_thick = fmaxf(12.0f, (float)s->height - sy);

            if (kind == PLANT_VAL) {
                p->max_height = rng_range(s, depth * 0.56f, depth * 0.88f);
                p->height = clampf(height, 6.0f, p->max_height);
                p->max_age = rng_range(s, 14000.0f, 26000.0f);
                p->root_depth = rng_range(s, sub_thick * 0.34f, sub_thick * 0.70f);
            } else if (kind == PLANT_STEM) {
                p->max_height = rng_range(s, depth * 0.52f, depth * 0.92f);
                p->height = clampf(height, 6.0f, p->max_height);
                p->max_age = rng_range(s, 11000.0f, 21000.0f);
                p->root_depth = rng_range(s, sub_thick * 0.22f, sub_thick * 0.50f);
            } else if (kind == PLANT_CRYPT) {
                p->max_height = clampf(rng_range(s, depth * 0.12f, depth * 0.22f), 11.0f, 26.0f);
                p->height = clampf(height, 5.0f, p->max_height);
                p->max_age = rng_range(s, 18000.0f, 34000.0f);
                p->root_depth = rng_range(s, sub_thick * 0.42f, sub_thick * 0.80f);
            } else { /* PLANT_MOSS */
                p->max_height = clampf(rng_range(s, depth * 0.055f, depth * 0.105f), 5.5f, 13.0f);
                p->height = clampf(height, 3.5f, p->max_height);
                p->max_age = rng_range(s, 20000.0f, 38000.0f);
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

static int spawn_clam(Sim *s, float x, float size, float energy, float init_age_frac) {
    float cx = clampf(x, 12.0f, (float)s->width - 12.0f);
    /* Steer spawning clams out of solid river boulders into open sand */
    if (sim_rock_blocks_root(s, cx)) {
        for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
            const Rock *rk = &s->rocks[r];
            if (rk->active && fabsf(cx - rk->x) < rk->rx * 0.86f) {
                float dir = (cx >= rk->x) ? 1.0f : -1.0f;
                cx = clampf(rk->x + dir * (rk->rx + 4.0f), 12.0f, (float)s->width - 12.0f);
                break;
            }
        }
        if (sim_rock_blocks_root(s, cx)) return -1;
    }
    for (int i = 0; i < MAX_CLAMS; i++) {
        if (!s->clams[i].active) {
            Clam *cl = &s->clams[i];
            cl->active = true;
            cl->x = cx;
            cl->y = sim_substrate_y_at(s, cl->x) + 1.5f;
            cl->energy = clampf(energy, 0.35f, 1.0f);
            cl->size = clampf(size, 0.55f, 1.15f);
            cl->max_age = rng_range(s, 16000.0f, 32000.0f);
            cl->age = clampf(init_age_frac, 0.0f, 0.65f) * cl->max_age;
            cl->siphon = 0.7f;
            cl->brood_timer = 0.0f;
            cl->move_timer = rng_range(s, 30.0f, 120.0f);
            cl->phase = rng_range(s, 0.0f, (float)(2.0 * M_PI));
            cl->closed = false;
            cl->tint = (uint8_t)(rng_u64(s) % 3U);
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
    float hx = clampf(x, 10.0f, (float)s->width - 10.0f);
    float sy = sim_substrate_y_at(s, hx);
    float pfrac = clampf(plant_frac, 0.35f, 0.85f);
    float hy;
    if (plant_idx <= -2) {
        int di = -(plant_idx + 2);
        if (di >= 0 && di < MAX_DUCKWEED && s->duckweed[di].active) {
            hx = s->duckweed[di].x;
            hy = (float)s->waterline_y + s->duckweed[di].root_len * pfrac;
        } else {
            plant_idx = -1;
            hy = clampf(y, (float)s->waterline_y + 14.0f, sy - 8.0f);
        }
    } else if (plant_idx >= 0 && plant_idx < MAX_PLANTS && s->plants[plant_idx].active) {
        hx = s->plants[plant_idx].x;
        sy = sim_substrate_y_at(s, hx);
        hy = clampf(sy - s->plants[plant_idx].height * pfrac, (float)s->waterline_y + 10.0f, sy - 6.0f);
    } else {
        hy = clampf(y, (float)s->waterline_y + 14.0f, sy - 8.0f);
    }

    /* Physical sessile polyp spacing: prevent multiple Hydra from stacking on the same spot
     * (and cap at 1 polyp per drifting duckweed frond root) */
    for (int i = 0; i < MAX_HYDRA; i++) {
        const Hydra *o = &s->hydra[i];
        if (!o->active) continue;
        if (plant_idx <= -2 && o->plant_idx == plant_idx) return -1;
        if (plant_idx >= 0 && o->plant_idx == plant_idx && fabsf(o->plant_frac - pfrac) < 0.14f) return -1;
        float dx = o->x - hx, dy = o->y - hy;
        if (dx * dx + dy * dy < 49.0f) return -1; /* 7 px minimum polyp separation */
    }

    for (int i = 0; i < MAX_HYDRA; i++) {
        if (!s->hydra[i].active) {
            Hydra *h = &s->hydra[i];
            h->active = true;
            h->x = hx;
            h->y = hy;
            h->angle = (plant_idx <= -2)
                ? ((float)(M_PI * 0.5) + rng_range(s, -0.35f, 0.35f))
                : (rng_range(s, -1.1f, 1.1f) - (float)(M_PI * 0.5));
            h->length = rng_range(s, 5.0f, 8.0f);
            h->energy = clampf(energy, 0.4f, 1.0f);
            h->max_age = rng_range(s, 1800.0f, 4400.0f);
            h->age = clampf(init_age_frac, 0.0f, 0.65f) * h->max_age;
            h->phase = rng_range(s, 0.0f, 6.28f);
            h->digest_flash = 0.0f;
            h->plant_idx = plant_idx;
            h->plant_frac = pfrac;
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

    /* Generate natural river-boulder & driftwood hardscape (mounds sand gently at bases) */
    sim_generate_hardscape(s);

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
        PlantKind kind = (i % 2 == 0) ? PLANT_VAL : PLANT_STEM;
        for (int tries = 0; tries < 8; tries++) {
            float x = rng_range(s, (float)s->width * lo, (float)s->width * hi);
            if (sim_rock_blocks_root(s, x)) continue;
            float depth = fmaxf(28.0f, sim_substrate_y_at(s, x) - (float)s->waterline_y);
            if (spawn_plant(s, kind, x, rng_range(s, depth * 0.22f, depth * 0.66f),
                            rng_range(s, 0.55f, 0.9f), rng_range(s, 0.05f, 0.70f)) >= 0) {
                break;
            }
        }
    }
    int num_init_under = scaled_cap(10, wscale, MAX_PLANTS / 4);
    for (int i = 0; i < num_init_under; i++) {
        PlantKind kind = (i % 2 == 0) ? PLANT_CRYPT : PLANT_MOSS;
        float init_h = (kind == PLANT_CRYPT) ? rng_range(s, 9.0f, 18.0f) : rng_range(s, 4.5f, 9.5f);
        /* Seed the first couple moss cushions directly onto driftwood/boulders as natural epiphytes */
        if (kind == PLANT_MOSS && i <= 3 && s->num_wood > 0 && s->num_rocks > 0) {
            float hx;
            if (i == 1) {
                float mx, my;
                bezier_pt(&s->wood[0], rng_range(s, 0.35f, 0.68f), &mx, &my);
                hx = mx;
            } else {
                hx = s->rocks[0].x + rng_range(s, -s->rocks[0].rx * 0.45f, s->rocks[0].rx * 0.45f);
            }
            spawn_plant(s, PLANT_MOSS, hx, init_h, rng_range(s, 0.65f, 0.92f), rng_range(s, 0.05f, 0.45f));
            continue;
        }
        for (int tries = 0; tries < 8; tries++) {
            float x = rng_range(s, (float)s->width * 0.06f, (float)s->width * 0.94f);
            if (spawn_plant(s, kind, x, init_h, rng_range(s, 0.55f, 0.9f), rng_range(s, 0.05f, 0.60f)) >= 0) {
                break;
            }
        }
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

    int num_init_clams = scaled_cap(4, wscale, MAX_CLAMS / 3);
    for (int i = 0; i < num_init_clams; i++) {
        float cx = 24.0f + ((float)i + 0.5f) * ((float)(s->width - 48) / (float)num_init_clams)
                 + rng_range(s, -14.0f, 14.0f);
        spawn_clam(s, cx, rng_range(s, 0.72f, 1.05f), rng_range(s, 0.60f, 0.92f), rng_range(s, 0.0f, 0.55f));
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

    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        Rock *r = &s->rocks[i];
        if (!r->active) continue;
        r->rx = clampf(r->rx * sx, 7.0f, (float)new_w * 0.18f);
        r->ry = clampf(r->ry * sy_ratio, 7.0f, (float)new_h * 0.24f);
        r->x = clampf(r->x * sx, r->rx + 4.0f, (float)new_w - r->rx - 4.0f);
        r->base_y = sim_substrate_y_at(s, r->x) + clampf(r->ry * 0.25f, 2.0f, 5.5f);
    }

    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        WoodSeg *w = &s->wood[i];
        if (!w->active) continue;
        float ox0 = w->x0, ocx = w->cx, ox1 = w->x1;
        w->x0 = clampf(ox0 * sx, 6.0f, (float)new_w - 6.0f);
        w->cx = clampf(ocx * sx, 6.0f, (float)new_w - 6.0f);
        w->x1 = clampf(ox1 * sx, 6.0f, (float)new_w - 6.0f);
        REMAP_WATER_Y(ox0, w->y0, w->x0);
        REMAP_WATER_Y(ocx, w->cy, w->cx);
        REMAP_WATER_Y(ox1, w->y1, w->x1);
        w->r0 = clampf(w->r0 * sy_ratio, 1.0f, 9.0f);
        w->r1 = clampf(w->r1 * sy_ratio, 0.7f, 6.0f);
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

    for (int i = 0; i < MAX_CLAMS; i++) {
        Clam *cl = &s->clams[i];
        if (!cl->active) continue;
        cl->x = clampf(cl->x * sx, 12.0f, (float)new_w - 12.0f);
        cl->y = sim_substrate_y_at(s, cl->x) + (cl->closed ? 2.2f : 1.5f);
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
        } else if (h->plant_idx <= -2) {
            int di = -(h->plant_idx + 2);
            if (di >= 0 && di < MAX_DUCKWEED && s->duckweed[di].active) {
                const Duckweed *d = &s->duckweed[di];
                h->x = d->x;
                h->y = (float)s->waterline_y + d->root_len * h->plant_frac;
            } else {
                h->plant_idx = -1;
            }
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

    /* Downward light attenuation through water column (including hardscape shade & subtle tannins) */
    float hard_min_y = (float)s->height;
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        if (s->rocks[i].active) hard_min_y = fminf(hard_min_y, s->rocks[i].base_y - s->rocks[i].ry * 1.15f);
    }
    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        const WoodSeg *w = &s->wood[i];
        if (w->active) {
            float m = fminf(w->y0, fminf(w->cy, w->y1)) - fmaxf(w->r0, w->r1) - 1.0f;
            hard_min_y = fminf(hard_min_y, m);
        }
    }
    float tannin_atten = 0.008f * s->tannin_level;
    for (int gx = 0; gx < s->grid_w; gx++) {
        float light = s->ambient_light * (1.0f - s->surface_shade[gx]);
        float cx = (gx + 0.5f) * GRID_CELL;
        for (int gy = 0; gy < s->grid_h; gy++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
                c->light = s->ambient_light;
            } else if (cell_is_substrate(s, gx, gy)) {
                light *= 0.25f;
                c->light = light;
            } else {
                float cy = (gy + 0.5f) * GRID_CELL;
                if (cy >= hard_min_y) {
                    if (sim_point_in_rock(s, cx, cy)) {
                        light *= 0.22f;
                    } else if (sim_point_on_wood(s, cx, cy, NULL)) {
                        /* Driftwood arches cast real shadow pockets underneath */
                        light *= 0.55f;
                    }
                }
                c->light = light;
                /* Water absorption + suspended algae turbidity + gentle driftwood tannins */
                float atten = 0.030f + 0.22f * c->water_algae + tannin_atten;
                light *= (1.0f - atten);
                if (light < 0.01f) light = 0.01f;
            }
        }
    }

    /* Hardscape biogeochemistry: driftwood tannins, trace carbon leaching, & wood/rock aufwuchs */
    float wood_len = 0.0f;
    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        WoodSeg *w = &s->wood[i];
        if (!w->active) continue;
        float dx = w->x1 - w->x0, dy = w->y1 - w->y0;
        wood_len += sqrtf(dx * dx + dy * dy);
        float mx, my;
        bezier_pt(w, 0.5f, &mx, &my);
        int gx = px_to_gx(s, mx);
        int gy = px_to_gy(s, my);
        while (gy > 0 && cell_is_substrate(s, gx, gy)) gy--;
        Cell *c = &s->grid[grid_idx(s, gx, gy)];
        float eff_n = 1.4f * c->ammonia + 0.8f * c->nitrate;
        /* Driftwood carbon + light + dissolved N foster rich grazing biofilm/aufwuchs */
        float w_grow = (0.0011f + 0.0045f * (c->light / (c->light + 0.25f)) * (eff_n / (eff_n + 0.16f)))
                     * (1.0f - w->biofilm) * dt;
        float w_slough = w->biofilm * w->biofilm * 0.0006f * dt;
        w->biofilm = clampf(w->biofilm + w_grow - w_slough, 0.0f, 1.0f);
        /* Trace organic shedding at wood base feeds local detritus gently without creating NH3 spikes */
        int bgx = px_to_gx(s, w->x0);
        int bgy = px_to_gy(s, sim_substrate_y_at(s, w->x0) + 3.0f);
        Cell *cb = &s->grid[grid_idx(s, bgx, bgy)];
        cb->detritus = clampf(cb->detritus + (0.00006f + w_slough * 0.08f) * dt, 0.0f, 2.0f);
    }
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        Rock *r = &s->rocks[i];
        if (!r->active) continue;
        int gx = px_to_gx(s, r->x);
        int gy = px_to_gy(s, sim_rock_top_y(r, r->x) - 2.0f);
        while (gy > 0 && cell_is_substrate(s, gx, gy)) gy--;
        Cell *c = &s->grid[grid_idx(s, gx, gy)];
        float eff_n = 1.4f * c->ammonia + 0.8f * c->nitrate;
        float r_grow = 0.0040f * (c->light / (c->light + 0.25f)) * (eff_n / (eff_n + 0.16f))
                     * (1.0f - r->biofilm) * dt;
        float r_slough = r->biofilm * r->biofilm * 0.0007f * dt;
        r->biofilm = clampf(r->biofilm + r_grow - r_slough, 0.0f, 1.0f);
    }
    float target_tannin = clampf(wood_len * 0.0012f, 0.0f, 0.22f);
    s->tannin_level += (target_tannin - s->tannin_level) * clampf(0.0008f * dt, 0.0f, 0.05f);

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
            c->ammonia  = clampf(c->ammonia  + mineralized * 0.98f, 0.0f, 1.5f);
            c->o2       = clampf(c->o2       - mineralized * 0.28f, 0.05f, 1.4f);

            /* Stage 2: Aerobic nitrification (ammonia -> nitrate, lagged via nitrifiers pool;
             * porous soil + hardscape biofilter stays active at normal nighttime O2 levels) */
            float nit_o2 = clampf((c->o2 - 0.08f) / 0.35f, 0.0f, 1.0f);
            float nit_base = is_sub ? 0.032f : 0.016f;
            float nitrified = fminf(c->ammonia, c->ammonia * nit_base * c->nitrifiers * nit_o2 * dt);
            c->ammonia -= nitrified;
            c->nitrate = clampf(c->nitrate + nitrified * 0.99f, 0.0f, 1.5f);
            c->o2      = clampf(c->o2      - nitrified * 0.16f, 0.05f, 1.4f);

            /* Slow nitrifying bacteria growth/decay creates real cycling lag after die-offs */
            float n_grow  = 0.0095f * c->ammonia * nit_o2 * (1.0f - c->nitrifiers) * dt;
            float n_decay = 0.00028f * (c->nitrifiers - 0.18f) * dt;
            c->nitrifiers = clampf(c->nitrifiers + n_grow - n_decay, 0.18f, 1.0f);

            if (is_sub) {
                /* Buried Walstad organic soil (beneath the aerobic sand cap): trace humic
                 * organic breakdown balances N2 denitrification, while deep soil (2+ cells down)
                 * exhibits gentle sediment oxygen demand (SOD) forming a real anaerobic zone */
                if (gy > 0 && cell_is_substrate(s, gx, gy - 1)) {
                    if (c->detritus < 0.30f) {
                        c->detritus = clampf(c->detritus + 0.00005f * (0.30f - c->detritus) * dt, 0.0f, 2.0f);
                    }
                    if (gy > 1 && cell_is_substrate(s, gx, gy - 2)) {
                        float sod = (0.0009f + 0.0022f * c->detritus) * (c->o2 / (c->o2 + 0.08f)) * dt;
                        c->o2 = clampf(c->o2 - sod, 0.05f, 1.4f);
                    }
                }

                /* Stage 3: Deep-soil anaerobic denitrification (excess NO3- + organic C -> N2 gas):
                 * Walstad nitrogen pressure-relief valve that vents excess nitrate (>0.35) in anoxic
                 * deep soil without stripping baseline nutrients needed by plants, biofilm & algae */
                float anoxic = clampf((0.30f - c->o2) / 0.22f, 0.0f, 1.0f);
                float excess_no3 = fmaxf(0.0f, c->nitrate - 0.35f);
                if (anoxic > 0.01f && excess_no3 > 0.001f) {
                    float c_lim = (c->detritus + 0.08f) / (c->detritus + 0.24f);
                    float denit = fminf(excess_no3, excess_no3 * 0.0065f * anoxic * c_lim * dt);
                    c->nitrate -= denit;
                    c->detritus = clampf(c->detritus - denit * 0.28f, 0.0f, 2.0f);
                    if (denit > 1e-5f && rng_f(s) < denit * 0.14f) {
                        float bx = (gx + rng_range(s, 0.15f, 0.85f)) * GRID_CELL;
                        float bsy = sim_substrate_y_at(s, bx);
                        spawn_bubble(s, bx, bsy - 1.0f, rng_range(s, 0.75f, 1.15f), true);
                    }
                }
            } else {
                /* Surface gas exchange near waterline: boosted by CPU-load ripples,
                 * damped locally by thick floating duckweed mats (real air-water blanket effect) */
                if ((gy * GRID_CELL) <= s->waterline_y + GRID_CELL) {
                    float mat_open = 1.0f - 0.72f * s->surface_shade[gx];
                    float exch = (0.055f + 0.045f * s->env_agitation) * mat_open;
                    c->o2 += (0.88f - c->o2) * (exch * dt);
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

    /* Symmetric pairwise diffusion & gravity settling of detritus (mass-conserving across water/sand) */
    memcpy(s->grid_tmp, s->grid, (size_t)(s->grid_w * s->grid_h) * sizeof(Cell));
    float diff_water  = clampf((0.24f + 0.06f * s->env_heat + 0.03f * s->env_agitation) * dt, 0.0f, 0.28f);
    float diff_iface  = clampf(0.14f * dt, 0.0f, 0.22f); /* Bioturbated sand-water solute exchange */
    float diff_sub    = clampf(0.055f * dt, 0.0f, 0.11f);
    float diff_sub_o2 = clampf(0.012f * dt, 0.0f, 0.035f);
    float settle      = clampf(0.12f * dt, 0.0f, 0.22f);

    for (int gy = 0; gy < s->grid_h; gy++) {
        if (cell_is_air(s, gy)) continue;
        for (int gx = 0; gx < s->grid_w; gx++) {
            int idx = grid_idx(s, gx, gy);
            bool is_sub = cell_is_substrate(s, gx, gy);

            Cell *dst = &s->grid[idx];
            const Cell *src = &s->grid_tmp[idx];

            float do2 = 0.0f, dnh3 = 0.0f, dno3 = 0.0f, dalg = 0.0f;
            const int dirs[4][2] = {{-1,0}, {1,0}, {0,-1}, {0,1}};
            for (int k = 0; k < 4; k++) {
                int nx = gx + dirs[k][0];
                int ny = gy + dirs[k][1];
                if (nx < 0 || nx >= s->grid_w || ny < 0 || ny >= s->grid_h) continue;
                if (cell_is_air(s, ny)) continue;
                bool nb_sub = cell_is_substrate(s, nx, ny);
                const Cell *nc = &s->grid_tmp[grid_idx(s, nx, ny)];
                /* Symmetric edge conductance: exact Fick's-law mass conservation across water-sand interface */
                float ed = (is_sub && nb_sub) ? diff_sub
                         : ((is_sub || nb_sub) ? diff_iface : diff_water);
                float ed_o2 = (is_sub || nb_sub) ? diff_sub_o2 : diff_water;
                do2  += (nc->o2      - src->o2)      * (ed_o2 * 0.25f);
                dnh3 += (nc->ammonia - src->ammonia) * (ed    * 0.25f);
                dno3 += (nc->nitrate - src->nitrate) * (ed    * 0.25f);
                if (!is_sub && !nb_sub) {
                    dalg += (nc->water_algae - src->water_algae) * (diff_water * 0.7f * 0.25f);
                }
            }
            dst->o2      = clampf(src->o2      + do2,  0.05f, 1.4f);
            dst->ammonia = clampf(src->ammonia + dnh3, 0.0f, 1.5f);
            dst->nitrate = clampf(src->nitrate + dno3, 0.0f, 1.5f);
            if (!is_sub) {
                dst->water_algae = clampf(src->water_algae + dalg, 0.002f, 1.0f);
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

    /* Mass-conserving horizontal dispersion of suspended floc & benthic surface detritus:
     * gentle tank currents & bioturbation spread organic detritus across the floor rather
     * than trapping it in isolated 1-column spikes beside bare sand deserts. */
    float floc_spread = clampf((0.10f + 0.05f * s->env_agitation) * dt, 0.0f, 0.22f);
    float surf_spread = clampf((0.045f + 0.020f * s->env_agitation) * dt, 0.0f, 0.14f);
    for (int gy = 0; gy < s->grid_h; gy++) {
        if (cell_is_air(s, gy)) continue;
        for (int gx = 0; gx + 1 < s->grid_w; gx++) {
            bool sub_l = cell_is_substrate(s, gx, gy);
            bool sub_r = cell_is_substrate(s, gx + 1, gy);
            float k = 0.0f;
            if (!sub_l && !sub_r) {
                k = floc_spread;
            } else if (sub_l && sub_r && gy > 0 &&
                       !cell_is_substrate(s, gx, gy - 1) && !cell_is_substrate(s, gx + 1, gy - 1)) {
                k = surf_spread;
            }
            if (k > 0.0f) {
                Cell *cl = &s->grid[grid_idx(s, gx, gy)];
                Cell *cr = &s->grid[grid_idx(s, gx + 1, gy)];
                float flux = (cl->detritus - cr->detritus) * k;
                cl->detritus = clampf(cl->detritus - flux, 0.0f, 2.0f);
                cr->detritus = clampf(cr->detritus + flux, 0.0f, 2.0f);
            }
        }
    }

    /* Mass-conserving vertical convective overturn in the open water column:
     * thermal convection, rising bubbles & swimming fauna gently mix dissolved O2/NH3/NO3
     * vertically regardless of tank height, while stagnant substrate keeps its real redox gradient. */
    float conv = clampf((0.016f + 0.014f * s->env_heat + 0.010f * s->env_agitation) * dt, 0.0f, 0.18f);
    for (int gx = 0; gx < s->grid_w; gx++) {
        float sum_o2 = 0.0f, sum_nh3 = 0.0f, sum_no3 = 0.0f;
        int n_wat = 0;
        for (int gy = 0; gy < s->grid_h; gy++) {
            if (cell_is_air(s, gy) || cell_is_substrate(s, gx, gy)) continue;
            const Cell *c = &s->grid[grid_idx(s, gx, gy)];
            sum_o2  += c->o2;
            sum_nh3 += c->ammonia;
            sum_no3 += c->nitrate;
            n_wat++;
        }
        if (n_wat > 1) {
            float inv = 1.0f / (float)n_wat;
            float mean_o2  = sum_o2  * inv;
            float mean_nh3 = sum_nh3 * inv;
            float mean_no3 = sum_no3 * inv;
            for (int gy = 0; gy < s->grid_h; gy++) {
                if (cell_is_air(s, gy) || cell_is_substrate(s, gx, gy)) continue;
                Cell *c = &s->grid[grid_idx(s, gx, gy)];
                c->o2      = clampf(c->o2      + (mean_o2  - c->o2)      * conv, 0.05f, 1.4f);
                c->ammonia = clampf(c->ammonia + (mean_nh3 - c->ammonia) * conv, 0.0f, 1.5f);
                c->nitrate = clampf(c->nitrate + (mean_no3 - c->nitrate) * conv, 0.0f, 1.5f);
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
    /* Nocturnal dark-phase quiescence: real aquatic plants conserve starch and slow senescence
     * overnight instead of melting to zero every night, while multi-day winter/shade starvation still thins them. */
    float diurnal_pace = 0.22f + 0.78f * clampf((s->ambient_light - 0.22f) / 0.14f, 0.0f, 1.0f);

    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;

        p->age += dt * diurnal_pace;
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

        float sy = (p->kind == PLANT_MOSS) ? sim_surface_y_at(s, p->x, NULL)
                                           : sim_substrate_y_at(s, p->x);
        int gx = px_to_gx(s, p->x);
        int gy_root = px_to_gy(s, sim_substrate_y_at(s, p->x) + 4.0f);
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
            /* Sun-loving fast canopy pioneer: thrives in summer (even on dim screens), yields in winter */
            k_light = 0.40f; photo_max = 0.0275f; resp_base = 0.0021f; resp_h = 0.0020f;
            root_w = 0.58f; nh3_aff = 0.65f; no3_aff = 0.85f;
            grow_rate = 0.38f; min_h = 4.5f; size_wt = 0.78f; repro_rate = 0.0068f;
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
            /* Sun-plant Hill curve (n=1.75, K=0.40): Val wins winter/shade, Rotala shines in summer */
            float lp = powf(fmaxf(0.0f, light), 1.75f);
            l_curve = lp / (lp + 0.201f); /* 0.40^1.75 = 0.201 */
        } else {
            l_curve = light / (light + k_light);
        }

        float root_n = no3_aff * c_root->nitrate + nh3_aff * c_root->ammonia;
        float mid_n  = no3_aff * c_mid->nitrate  + nh3_aff * c_mid->ammonia;
        float avail_n = root_w * root_n + (1.0f - root_w) * mid_n;
        float n_factor = avail_n / (avail_n + k_n);

        float rel_h = p->height / fmaxf(8.0f, p->max_height);
        float photo = photo_max * l_curve * n_factor * sen_factor * dt;
        float resp_raw = (resp_base + resp_h * rel_h) * dt;
        /* Starch-conserving dark-phase respiration: full maintenance in daytime, gentler drawdown at night */
        float resp  = resp_raw * (0.28f + 0.72f * p->energy) * (0.35f + 0.65f * diurnal_pace);

        /* Pull nitrate & ammonia scaled by physical plant mass (size_wt), with mass-balanced
         * root/leaf exudate recycling so mature canopies don't act as an unphysical N sink */
        float n_take = photo * 0.24f * size_wt;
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
        c_mid->o2  = clampf(c_mid->o2  + flux_photo * 0.55f - flux_resp * 0.62f, 0.05f, 1.4f);
        c_top->o2  = clampf(c_top->o2  + flux_photo * 0.38f - flux_resp * 0.22f, 0.05f, 1.4f);
        if (root_w > 0.30f) {
            c_root->o2 = clampf(c_root->o2 + flux_photo * 0.22f, 0.05f, 1.4f);
        }

        float turnover = size_wt * (0.0015f + 0.0017f * rel_h + (1.0f - sen_factor) * 0.0050f) * dt;
        float recycle  = (p->height >= p->max_height * 0.92f) ? 0.80f : 0.45f;
        c_root->detritus = clampf(c_root->detritus + turnover * 0.85f + taken * recycle * 0.70f, 0.0f, 2.0f);
        c_mid->detritus  = clampf(c_mid->detritus  + taken * recycle * 0.30f, 0.0f, 2.0f);

        p->energy = clampf(p->energy + (actual_photo - resp) * 1.4f, 0.0f, 1.0f);

        if (age_frac > 0.72f) {
            /* Visible senescence yellowing & gradual stem thinning */
            p->health = clampf(p->health - 0.004f * (1.2f - sen_factor) * diurnal_pace * dt, 0.12f, 1.0f);
            float dieback = (is_under ? 0.018f : 0.040f) * (1.0f - sen_factor) * diurnal_pace * dt;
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
            /* Gradual multi-hour starvation melt: canopies survive normal nights and thin over winter/shade days */
            float shed = (0.30f - p->energy) * (is_under ? 0.014f : 0.024f) * diurnal_pace * dt;
            p->height -= shed;
            p->health = clampf(p->health - 0.005f * diurnal_pace * dt, 0.10f, 1.0f);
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
                float min_sep = is_under ? 13.0f : 9.5f;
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
        float l_fac = s->ambient_light / (s->ambient_light + 0.26f);
        float crowd = 1.0f - clampf(s->surface_shade[gx] * 0.92f, 0.0f, 0.86f);
        float photo = 0.022f * l_fac * n_fac * crowd * dt;
        float resp  = 0.0025f * dt;

        /* Duckweed acts as an aggressive surface N sponge (competing with upper-water algae)
         * and pumps assimilated surface nutrients downward as settling root-exudate floc */
        float take = photo * 0.42f;
        float t_nh3 = fminf(c->ammonia, take * 0.45f);
        c->ammonia -= t_nh3;
        float t_nh3_2 = fminf(c2->ammonia, take * 0.25f);
        c2->ammonia -= t_nh3_2;
        float rem_take = take - (t_nh3 + t_nh3_2);
        float t_no3 = fminf(c->nitrate, rem_take * 0.55f);
        c->nitrate -= t_no3;
        float t_no3_2 = fminf(c2->nitrate, rem_take - t_no3);
        c2->nitrate -= t_no3_2;
        float dw_taken = t_nh3 + t_nh3_2 + t_no3 + t_no3_2;
        float actual_p = (take > 1e-6f) ? photo * (dw_taken / take) : 0.0f;

        c->detritus = clampf(c->detritus + resp * 0.35f + dw_taken * 0.55f, 0.0f, 2.0f);
        d->energy = clampf(d->energy + (actual_p - resp) * 1.25f, 0.0f, 1.0f);
        float target_root = 4.2f + 6.5f * d->energy;
        d->root_len = clampf(d->root_len + (target_root - d->root_len) * clampf(0.012f * dt, 0.0f, 0.2f), 3.0f, 11.5f);

        /* Bud only into open physical water surface (monolayer space check, no artificial cap) */
        if (d->energy > 0.78f && rng_f(s) < 0.0095f * dt) {
            float side = (rng_f(s) < 0.5f) ? -1.0f : 1.0f;
            float nx = d->x + side * (d->size + rng_range(s, 2.8f, 6.2f));
            if (nx > 8.0f && nx < (float)s->width - 8.0f) {
                bool blocked = false;
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    if (s->duckweed[j].active && fabsf(s->duckweed[j].x - nx) < 5.8f) {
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
            c->detritus = clampf(c->detritus + 0.14f, 0.0f, 2.0f);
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
        /* Steer worms out of solid rock interiors into open sand crevices around boulder bases */
        for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
            const Rock *rk = &s->rocks[r];
            if (!rk->active) continue;
            if (fabsf(w->x - rk->x) < rk->rx * 0.85f && w->y < rk->base_y + rk->ry * 0.35f) {
                w->x = clampf(w->x + (w->x >= rk->x ? 1.0f : -1.0f) * 3.5f * dt,
                              8.0f, (float)s->width - 8.0f);
            }
        }
        sy = sim_substrate_y_at(s, w->x);
        w->y = clampf(w->y, sy + 2.0f, (float)s->height - 4.0f);

        float target_emerge = clampf(0.18f + (0.78f - c_wat->o2) * 1.1f, 0.08f, 0.95f);
        w->emerge += (target_emerge - w->emerge) * clampf(0.4f * dt, 0.0f, 1.0f);

        /* Niche-partitioned bioturbation: worms feed from the richer of burrow depth or top sediment
         * Break-even R*_worms = 0.18 (below shrimp's 0.22 sand-skim floor -> guaranteed soil refuge!) */
        Cell *c_feed = (c_sub->detritus >= c_top->detritus) ? c_sub : c_top;
        float eat = fminf(c_feed->detritus, (0.020f * (c_feed->detritus / (c_feed->detritus + 0.18f))) * dt);
        c_feed->detritus -= eat;
        /* Mass-balanced detritivore excretion: worms mineralize detritus -> NH3 + soil castings */
        c_top->ammonia  = clampf(c_top->ammonia  + eat * 0.55f, 0.0f, 1.5f);
        c_sub->detritus = clampf(c_sub->detritus + eat * 0.30f, 0.0f, 2.0f);
        c_wat->o2       = clampf(c_wat->o2       - eat * 0.045f, 0.05f, 1.4f);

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

        /* Check for reachable overhead duckweed rafts with actual root periphyton or senescing tissue */
        int near_dw_idx = -1;
        float best_dw_dx = 22.0f;
        for (int j = 0; j < MAX_DUCKWEED; j++) {
            const Duckweed *dw = &s->duckweed[j];
            if (!dw->active) continue;
            if (dw->root_len <= 4.8f && dw->age <= dw->max_age * 0.72f) continue;
            float adx = fabsf(dw->x - sn->x);
            if (adx < best_dw_dx) {
                best_dw_dx = adx;
                near_dw_idx = j;
            }
        }
        bool near_surface = (sn->y <= (float)s->waterline_y + 18.0f);
        bool dw_reachable = (near_dw_idx >= 0 && sn->y <= (float)s->waterline_y + 14.0f);

        /* Check if snail is right on encrusted hardscape aufwuchs or a senescing submerged plant */
        bool alt_food_here = dw_reachable;
        if (!alt_food_here) {
            int wseg = -1;
            if (sim_point_on_wood(s, sn->x, sn->y, &wseg) && wseg >= 0 && s->wood[wseg].biofilm > 0.12f) {
                alt_food_here = true;
            } else {
                for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
                    const Rock *rk = &s->rocks[r];
                    if (!rk->active || rk->biofilm <= 0.12f) continue;
                    float rtop = sim_rock_top_y(rk, sn->x);
                    if (rtop < 1e5f && sn->y >= rtop - 4.0f && sn->y <= rk->base_y + 2.0f) {
                        alt_food_here = true;
                        break;
                    }
                }
            }
        }
        if (!alt_food_here) {
            for (int p = 0; p < MAX_PLANTS; p++) {
                const Plant *pl = &s->plants[p];
                if (!pl->active || pl->height <= 4.5f) continue;
                if (pl->age <= pl->max_age * 0.75f && pl->health >= 0.30f) continue;
                if (fabsf(pl->x - sn->x) < 6.5f) {
                    float psy = (pl->kind == PLANT_MOSS) ? sim_surface_y_at(s, pl->x, NULL)
                                                         : sim_substrate_y_at(s, pl->x);
                    if (sn->y >= psy - pl->height - 2.0f && sn->y <= psy) {
                        alt_food_here = true;
                        break;
                    }
                }
            }
        }

        if (!alt_food_here) {
            float sub_here = sim_substrate_y_at(s, sn->x);
            if (sn->y >= sub_here - 7.0f) {
                const Cell *cs_here = &s->grid[grid_idx(s, gx, px_to_gy(s, sub_here + 3.0f))];
                if (cs_here->detritus > 0.34f || c->detritus > 0.11f) {
                    alt_food_here = true;
                }
            }
        }

        /* Enter estivation (sealed shell) on genuine local famine, OR if even upper water is toxic.
         * In deep bottom pockets of low O2 / high NH3, snails instead climb upward to escape! */
        bool bad_water = (c->ammonia > 0.42f || c->o2 < 0.22f);
        if (!sn->estivating) {
            if ((bad_water && near_surface) || (sn->energy < 0.16f && near_bf < 0.035f && !alt_food_here)) {
                sn->estivating = true;
                sn->vx = 0.0f;
                sn->vy = 0.0f;
            }
        } else {
            if (c->o2 > 0.30f && c->ammonia < 0.34f &&
                (near_bf > 0.095f || alt_food_here || sn->energy > 0.28f)) {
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

        /* Real aquarium snail oxy-/chemotaxis: climb upward out of low-O2 or ammonia-rich bottom water;
         * when genuinely hungry on bare glass, adaptively steer toward nearby duckweed roots,
         * encrusted driftwood/rock aufwuchs, or senescing submerged plant leaves */
        if (c->ammonia > 0.24f || c->o2 < 0.32f) {
            steer_x *= 0.25f;
            steer_y = -2.2f;
        } else {
            bool steered_alt = false;
            if (sn->energy < 0.45f && near_bf < 0.045f) {
                float best_d2 = 28.0f * 28.0f;
                float tx = sn->x, ty = sn->y;
                if (near_dw_idx >= 0 && sn->y <= (float)s->waterline_y + 30.0f) {
                    const Duckweed *dw = &s->duckweed[near_dw_idx];
                    float dx = dw->x - sn->x;
                    float dy = ((float)s->waterline_y + fminf(dw->root_len * 0.6f, 6.0f)) - sn->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) { best_d2 = d2; tx = dw->x; ty = sn->y + dy; steered_alt = true; }
                }
                for (int p = 0; p < MAX_PLANTS; p++) {
                    const Plant *pl = &s->plants[p];
                    if (!pl->active || pl->height <= 5.0f) continue;
                    if (pl->age <= pl->max_age * 0.75f && pl->health >= 0.30f) continue;
                    float psy = (pl->kind == PLANT_MOSS) ? sim_surface_y_at(s, pl->x, NULL)
                                                         : sim_substrate_y_at(s, pl->x);
                    float py = psy - pl->height * 0.5f;
                    float dx = pl->x - sn->x, dy = py - sn->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) { best_d2 = d2; tx = pl->x; ty = py; steered_alt = true; }
                }
                for (int w = 0; w < s->num_wood && w < MAX_WOOD_SEGS; w++) {
                    const WoodSeg *ws = &s->wood[w];
                    if (!ws->active || ws->biofilm <= 0.22f) continue;
                    float wx, wy;
                    bezier_pt(ws, 0.5f, &wx, &wy);
                    float dx = wx - sn->x, dy = wy - sn->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) { best_d2 = d2; tx = wx; ty = wy; steered_alt = true; }
                }
                for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
                    const Rock *rk = &s->rocks[r];
                    if (!rk->active || rk->biofilm <= 0.22f) continue;
                    float ry = rk->base_y - rk->ry * 0.65f;
                    float dx = rk->x - sn->x, dy = ry - sn->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) { best_d2 = d2; tx = rk->x; ty = ry; steered_alt = true; }
                }
                /* Also scavenge nearby rich bottom carrion/detritus hotspots (well above worm/shrimp refuges) */
                float sub_loc = sim_substrate_y_at(s, sn->x);
                if (sn->y >= sub_loc - 24.0f) {
                    const Cell *cs_loc = &s->grid[grid_idx(s, gx, px_to_gy(s, sub_loc + 3.0f))];
                    const Cell *cw_loc = &s->grid[grid_idx(s, gx, px_to_gy(s, sub_loc - 3.0f))];
                    if (cs_loc->detritus > 0.38f || cw_loc->detritus > 0.12f) {
                        float dy = (sub_loc - 2.5f) - sn->y;
                        float d2 = dy * dy;
                        if (d2 < best_d2) { best_d2 = d2; tx = sn->x; ty = sub_loc - 2.5f; steered_alt = true; }
                    }
                }
                if (steered_alt) {
                    float dx = tx - sn->x, dy = ty - sn->y;
                    float dlen = sqrtf(dx * dx + dy * dy);
                    if (dlen > 0.5f) {
                        steer_x = dx / dlen;
                        steer_y = dy / dlen;
                    }
                }
            }
            if (!steered_alt) {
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

        /* Crepuscular/nocturnal boldness: snails crawl calmly at midday (0.94x) and livelier at twilight/night (1.08x) */
        float dim_bold_sn = clampf((0.45f - s->ambient_light) / 0.25f, 0.0f, 1.0f);
        float speed = (1.3f + 0.8f * sn->energy) * (0.94f + 0.14f * dim_bold_sn)
                    * (c->o2 < 0.25f ? 0.5f : 1.0f);
        sn->vx = cosf(sn->heading) * speed;
        sn->vy = sinf(sn->heading) * speed;

        sn->x += sn->vx * dt;
        sn->y += sn->vy * dt;

        float sub_y = sim_substrate_y_at(s, sn->x);
        if (sn->x < 1.5f) { sn->x = 1.5f; sn->heading = rng_range(s, -1.0f, 1.0f); }
        if (sn->x > (float)s->width - 1.5f) { sn->x = (float)s->width - 1.5f; sn->heading = (float)M_PI + rng_range(s, -1.0f, 1.0f); }
        if (sn->y < (float)s->waterline_y + 2.0f) { sn->y = (float)s->waterline_y + 2.0f; sn->heading = rng_range(s, 0.45f, 2.65f); }
        if (sn->y > sub_y - 2.0f) { sn->y = sub_y - 2.0f; sn->heading = -rng_range(s, 0.45f, 2.65f); }

        /* Graze biofilm right under foot (clear trail!) + duckweed roots/undersides at waterline */
        bx = px_to_bx(s, sn->x);
        by = px_to_by(s, sn->y);
        float *center_bf = &s->biofilm[bio_idx(s, bx, by)];
        float grazed = fminf(*center_bf, 0.18f * dt);
        *center_bf -= grazed;

        if (sn->y <= (float)s->waterline_y + 13.0f) {
            for (int j = 0; j < MAX_DUCKWEED; j++) {
                Duckweed *dw = &s->duckweed[j];
                if (!dw->active) continue;
                if (fabsf(dw->x - sn->x) < 6.0f && sn->y <= (float)s->waterline_y + dw->root_len + 3.5f) {
                    /* Strictly finite, depletable root-periphyton grazing + senescent frond cleanup */
                    float avail_root = fmaxf(0.0f, dw->root_len - 3.8f);
                    float take_root = fminf(avail_root, 0.35f * dt);
                    dw->root_len -= take_root;
                    grazed += take_root * 0.18f;

                    bool senescing = (dw->age > dw->max_age * 0.72f);
                    bool crowded = (s->surface_shade[px_to_gx(s, dw->x)] > 0.50f);
                    if (senescing && dw->energy > 0.0f) {
                        float take_e = fminf(dw->energy, 0.016f * dt);
                        dw->energy -= take_e;
                        grazed += take_e * 3.5f;
                    } else if (crowded && dw->energy > 0.30f) {
                        float take_e = fminf(dw->energy - 0.30f, 0.004f * dt);
                        dw->energy -= take_e;
                        grazed += take_e * 2.5f;
                    }
                    break;
                }
            }
        }

        /* Rasp finite aufwuchs biofilm off driftwood limbs & river boulders when passing across hardscape */
        int wseg = -1;
        if (sim_point_on_wood(s, sn->x, sn->y, &wseg) && wseg >= 0) {
            float avail_hb = fmaxf(0.0f, s->wood[wseg].biofilm - 0.04f);
            float htake = fminf(avail_hb, 0.065f * dt);
            s->wood[wseg].biofilm -= htake;
            grazed += htake * 1.4f;
        } else {
            for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
                Rock *rk = &s->rocks[r];
                if (!rk->active) continue;
                float rtop = sim_rock_top_y(rk, sn->x);
                if (rtop < 1e5f && sn->y >= rtop - 4.0f && sn->y <= rk->base_y + 2.0f) {
                    float avail_hb = fmaxf(0.0f, rk->biofilm - 0.04f);
                    float htake = fminf(avail_hb, 0.065f * dt);
                    rk->biofilm -= htake;
                    grazed += htake * 1.4f;
                    break;
                }
            }
        }

        /* Nibble yellowing/senescing submerged plant foliage (finite height removal -> faster turnover) */
        for (int p = 0; p < MAX_PLANTS; p++) {
            Plant *pl = &s->plants[p];
            if (!pl->active || pl->height <= 4.5f) continue;
            if (pl->age <= pl->max_age * 0.75f && pl->health >= 0.30f) continue;
            if (fabsf(pl->x - sn->x) < 6.5f) {
                float psy = (pl->kind == PLANT_MOSS) ? sim_surface_y_at(s, pl->x, NULL)
                                                     : sim_substrate_y_at(s, pl->x);
                if (sn->y >= psy - pl->height - 2.0f && sn->y <= psy) {
                    float nibble_px = fminf(pl->height - 4.0f, 0.18f * dt);
                    pl->height -= nibble_px;
                    grazed += nibble_px * 0.40f;
                    break;
                }
            }
        }

        /* Scavenge rich bottom detritus / fresh carrion hotspots along the sand line,
         * strictly above worm (0.18), shrimp (0.22), and baseline water-floc (0.11) niches,
         * with mass-conserving nitrogen/detritus recycling */
        float scav = 0.0f;
        if (sn->y >= sub_y - 7.0f) {
            Cell *c_sub_sn = &s->grid[grid_idx(s, px_to_gx(s, sn->x), px_to_gy(s, sub_y + 3.0f))];
            float avail_sd = fmaxf(0.0f, c_sub_sn->detritus - 0.34f);
            float dtake = fminf(avail_sd, 0.012f * dt);
            c_sub_sn->detritus -= dtake;
            float avail_wd = fmaxf(0.0f, c->detritus - 0.11f);
            float wdtake = fminf(avail_wd, 0.012f * dt);
            c->detritus -= wdtake;
            scav = dtake + wdtake;
        }

        sn->size = clampf(sn->size + (0.00045f + 0.00065f * sn->energy) * dt, 0.50f, 1.32f);
        float nh3_stress = (c->ammonia > 0.35f) ? (c->ammonia - 0.35f) * 0.012f : 0.0f;
        float met = (0.0052f + (c->o2 < 0.22f ? 0.003f : 0.0f) + nh3_stress) * dt;
        sn->energy = clampf(sn->energy + grazed * 0.135f + scav * 0.42f - met, 0.0f, 1.0f);
        c->o2       = clampf(c->o2       - met * 0.25f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + grazed * 0.08f + scav * 0.40f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + grazed * 0.20f + scav * 0.48f, 0.0f, 2.0f);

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

        /* Behavioral refuge: shelter in cover during lean spells; climb out only on severe bottom toxicity */
        bool toxic_bottom = (c->ammonia > 0.38f || c->o2 < 0.18f);
        if (!sh->hiding) {
            bool lean_floor = (sh->energy < 0.22f && c->detritus < 0.065f && c_sub->detritus < 0.26f)
                           || (sh->energy < 0.14f);
            bool severe_mid = (sh->y < sy - 18.0f && (c->ammonia > 0.42f || c->o2 < 0.18f));
            if (lean_floor || severe_mid) {
                sh->hiding = true;
                sh->swimming = false;
                sh->vx = 0.0f;
                sh->vy = 0.0f;
            }
        } else {
            bool food_back = (c_sub->detritus > 0.29f || c->detritus > 0.085f || sh->energy > 0.36f);
            if (!toxic_bottom && food_back) {
                sh->hiding = false;
            }
        }

        if (sh->hiding) {
            sh->age += dt * 0.18f;
            sh->anim_phase += dt * 1.2f;
            /* Drift gently toward nearest driftwood arch / boulder shelter when seeking cover */
            if (!toxic_bottom && s->num_wood > 0) {
                float shelter_x = 0.5f * (s->wood[0].x0 + s->wood[0].x1);
                if (fabsf(shelter_x - sh->x) < 42.0f) {
                    sh->x += clampf((shelter_x - sh->x) * 0.25f, -1.6f, 1.6f) * dt;
                }
            }
            /* Escape upward into clean mid-water foliage if bottom water is toxic; otherwise rest near moss/sand */
            float target_y = toxic_bottom ? fmaxf((float)s->waterline_y + 16.0f, sy - 38.0f) : (sy - 3.0f);
            sh->y += (target_y - sh->y) * clampf(1.8f * dt, 0.0f, 1.0f);
            float nh3_stress = (c->ammonia > 0.32f) ? (c->ammonia - 0.32f) * 0.006f : 0.0f;
            float met = (0.000045f + (c->o2 < 0.24f ? 0.002f : 0.0f) + nh3_stress) * dt;
            /* Light surface floc/biofilm nibble while sheltered, respecting worm soil refuge (>0.20) */
            if (!toxic_bottom) {
                float avail_hide = fmaxf(0.0f, c_sub->detritus - 0.20f);
                float nibble = fminf(avail_hide, 0.0025f * dt);
                c_sub->detritus -= nibble;
                float w_nib = fminf(c->detritus, 0.0035f * dt);
                c->detritus -= w_nib;
                float *hbf = &s->biofilm[bio_idx(s, px_to_bx(s, sh->x), px_to_by(s, sh->y))];
                float b_nib = fminf(*hbf, 0.0014f * dt);
                *hbf -= b_nib;
                sh->energy = clampf(sh->energy + (nibble + w_nib + b_nib * 0.55f) * 0.52f - met, 0.0f, 1.0f);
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

        /* Active avoidance: swim upward out of severely toxic/anoxic bottom pockets */
        if (toxic_bottom && sh->y > sy - 12.0f) {
            sh->swimming = true;
            sh->state_timer = fmaxf(sh->state_timer, 1.0f);
            sh->vy = -5.5f;
        }

        if (sh->state_timer <= 0.0f) {
            /* Crepuscular/nocturnal boldness: dwarf shrimp walk & forage more actively in dim
             * twilight/night (more bottom-foraging time, brisker stride) vs. daytime swims/perching */
            float dim_bold = clampf((0.45f - s->ambient_light) / 0.25f, 0.0f, 1.0f);
            sh->swimming = !sh->swimming;
            if (sh->swimming) {
                sh->state_timer = rng_range(s, 1.8f, 5.0f) * (1.06f - 0.14f * dim_bold);
                sh->vx = rng_range(s, -15.0f, 15.0f);
                if (fabsf(sh->vx) < 5.0f) sh->vx = (sh->facing >= 0) ? 9.0f : -9.0f;
                /* Well-fed shrimp occasionally swim upward to explore overhead duckweed roots */
                bool seek_surface = (sh->energy > 0.62f && s->stats.duckweed > 4 && rng_f(s) < 0.16f);
                sh->vy = seek_surface ? rng_range(s, -14.0f, -8.0f) : rng_range(s, -8.0f, 5.0f);
                sh->facing = (sh->vx >= 0.0f) ? 1 : -1;
            } else {
                sh->state_timer = rng_range(s, 3.5f, 11.0f) * (1.0f - 0.30f * s->env_agitation)
                                * (0.92f + 0.18f * dim_bold);
                sh->vx = rng_range(s, -2.5f, 2.5f) * (0.90f + 0.25f * dim_bold);
                sh->vy = 0.0f;
                if (fabsf(sh->vx) > 0.3f) sh->facing = (sh->vx >= 0.0f) ? 1 : -1;
            }
        }

        if (sh->swimming) {
            sh->vy += sinf(sh->anim_phase * 0.5f) * 3.0f * dt;
            sh->x += sh->vx * dt;
            sh->y += sh->vy * dt;
            /* Swimming shrimp brushing lush duckweed roots can cling upside-down to forage when well-fed */
            if (sh->energy > 0.55f && sh->y < (float)s->waterline_y + 18.0f && rng_f(s) < 0.75f * dt) {
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    const Duckweed *dw = &s->duckweed[j];
                    if (dw->active && dw->root_len > 4.6f && fabsf(dw->x - sh->x) < 7.5f &&
                        sh->y <= (float)s->waterline_y + dw->root_len + 6.0f) {
                        sh->swimming = false;
                        sh->state_timer = rng_range(s, 4.0f, 9.0f);
                        sh->vx = dw->vx;
                        sh->vy = 0.0f;
                        break;
                    }
                }
            }
        } else {
            bool on_duckweed = false;
            if (sh->energy > 0.48f && sh->y < (float)s->waterline_y + 18.0f) {
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    const Duckweed *dw = &s->duckweed[j];
                    if (dw->active && dw->root_len > 4.1f && fabsf(dw->x - sh->x) < 7.0f) {
                        on_duckweed = true;
                        sh->x += (dw->vx + (dw->x - sh->x) * 0.6f) * dt;
                        float root_y = (float)s->waterline_y + clampf(dw->root_len * 0.72f, 4.5f, 10.0f);
                        sh->y += (root_y - sh->y) * clampf(3.0f * dt, 0.0f, 1.0f);
                        break;
                    }
                }
            }
            if (!on_duckweed) {
                sh->x += sh->vx * dt;
                bool on_hard = false;
                float surf_y = sim_surface_y_at(s, sh->x, &on_hard);
                /* Well-fed shrimp perch on driftwood & river boulders; hungry ones return to sand floor */
                float target_y = ((on_hard && sh->energy > 0.42f) ? surf_y : sy) - 2.2f;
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
        }

        sy = sim_substrate_y_at(s, sh->x);
        if (sh->x < 8.0f) { sh->x = 8.0f; sh->vx = fabsf(sh->vx); sh->facing = 1; }
        if (sh->x > (float)s->width - 8.0f) { sh->x = (float)s->width - 8.0f; sh->vx = -fabsf(sh->vx); sh->facing = -1; }
        if (sh->y < (float)s->waterline_y + 4.5f) { sh->y = (float)s->waterline_y + 4.5f; sh->vy = fabsf(sh->vy); }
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
                /* Perched on duckweed roots or plant foliage: graze root aufwuchs & settled microalgae */
                bool grazed_dw = false;
                if (sh->y < (float)s->waterline_y + 16.0f) {
                    for (int j = 0; j < MAX_DUCKWEED; j++) {
                        Duckweed *dw = &s->duckweed[j];
                        if (dw->active && fabsf(dw->x - sh->x) < 7.5f) {
                            /* Finite depletable root-periphyton & senescing frond grazing */
                            float avail_root = fmaxf(0.0f, dw->root_len - 3.8f);
                            float take_root = fminf(avail_root, 0.14f * crowd_eff * dt);
                            dw->root_len -= take_root;
                            food += take_root * 0.045f;
                            if (dw->age > dw->max_age * 0.72f && dw->energy > 0.0f) {
                                float take_e = fminf(dw->energy, 0.008f * crowd_eff * dt);
                                dw->energy -= take_e;
                                food += take_e * 0.35f;
                            }
                            float avail_a = fmaxf(0.0f, c->water_algae - 0.012f);
                            float atake = fminf(avail_a, 0.0050f * crowd_eff * dt);
                            c->water_algae -= atake;
                            food += atake * 0.75f;
                            grazed_dw = true;
                            break;
                        }
                    }
                }
                if (!grazed_dw) {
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
            }

            /* Nibble senescing/decaying submerged plant foliage (finite height removal) */
            for (int p = 0; p < MAX_PLANTS; p++) {
                Plant *pl = &s->plants[p];
                if (!pl->active || pl->height <= 4.5f) continue;
                if (pl->age <= pl->max_age * 0.75f && pl->health >= 0.30f) continue;
                if (fabsf(pl->x - sh->x) < 7.5f) {
                    float psy = (pl->kind == PLANT_MOSS) ? sim_surface_y_at(s, pl->x, NULL)
                                                         : sim_substrate_y_at(s, pl->x);
                    if (sh->y >= psy - pl->height - 3.0f && sh->y <= psy) {
                        float nibble_px = fminf(pl->height - 4.0f, 0.12f * crowd_eff * dt);
                        pl->height -= nibble_px;
                        food += nibble_px * 0.036f;
                        break;
                    }
                }
            }

            float *bf = &s->biofilm[bio_idx(s, px_to_bx(s, sh->x), px_to_by(s, sh->y))];
            float btake = fminf(*bf, 0.0095f * crowd_eff * dt);
            *bf -= btake;
            food += btake * 0.55f;

            /* Graze driftwood & river-rock aufwuchs biofilm gently (supplement, not overshoot subsidy) */
            int wseg = -1;
            if (sim_point_on_wood(s, sh->x, sh->y + 3.5f, &wseg) && wseg >= 0) {
                float wtake = fminf(s->wood[wseg].biofilm, 0.0055f * crowd_eff * dt);
                s->wood[wseg].biofilm = clampf(s->wood[wseg].biofilm - wtake * 0.35f, 0.0f, 1.0f);
                food += wtake * 0.50f;
            } else {
                for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
                    Rock *rk = &s->rocks[r];
                    if (!rk->active) continue;
                    float rtop = sim_rock_top_y(rk, sh->x);
                    if (rtop < 1e5f && fabsf(sh->y - rtop) < 6.5f) {
                        float rtake = fminf(rk->biofilm, 0.0045f * crowd_eff * dt);
                        rk->biofilm = clampf(rk->biofilm - rtake * 0.35f, 0.0f, 1.0f);
                        food += rtake * 0.45f;
                        break;
                    }
                }
            }
        }

        float nh3_stress = (c->ammonia > 0.36f) ? (c->ammonia - 0.36f) * 0.008f : 0.0f;
        float met = (0.0023f + (sh->swimming ? 0.0007f : 0.0f)
                   + (c->o2 < 0.20f ? 0.005f : 0.0f) + nh3_stress) * dt;
        sh->energy = clampf(sh->energy + food * 0.54f - met, 0.0f, 1.0f);
        c->o2       = clampf(c->o2       - met * 0.35f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + food * 0.42f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.42f, 0.0f, 2.0f);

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

/* --- Sub-step: Fingernail clams (Sphaeriidae — pelagic->benthic filter-feeding bridge) --- */
static void step_clams(Sim *s, float dt) {
    for (int i = 0; i < MAX_CLAMS; i++) {
        Clam *cl = &s->clams[i];
        if (!cl->active) continue;

        float sy = sim_substrate_y_at(s, cl->x);
        int gx = px_to_gx(s, cl->x);
        int gy_w1 = px_to_gy(s, sy - 4.0f);
        while (gy_w1 > 0 && cell_is_substrate(s, gx, gy_w1)) gy_w1--;
        int gy_w2 = (gy_w1 > 0 && !cell_is_air(s, gy_w1 - 1)) ? (gy_w1 - 1) : gy_w1;
        int gy_sub = px_to_gy(s, sy + 3.0f);

        Cell *c_w1  = &s->grid[grid_idx(s, gx, gy_w1)];
        Cell *c_w2  = &s->grid[grid_idx(s, gx, gy_w2)];
        Cell *c_sub = &s->grid[grid_idx(s, gx, gy_sub)];

        float avail_a1 = fmaxf(0.0f, c_w1->water_algae - 0.006f);
        float avail_a2 = fmaxf(0.0f, c_w2->water_algae - 0.006f);
        float avail_a  = 0.55f * avail_a1 + 0.45f * avail_a2;

        /* Shell closure (dormancy) during toxic bottom water or clear low-algae spells */
        bool bad_water = (c_w1->ammonia > 0.36f || c_w1->o2 < 0.20f);
        if (!cl->closed) {
            bool lean_water = (cl->energy < 0.28f && avail_a < 0.010f && c_w1->detritus < 0.048f)
                           || (cl->energy < 0.16f);
            if (bad_water || lean_water) {
                cl->closed = true;
            }
        } else {
            bool ok_water = (c_w1->o2 > 0.28f && c_w1->ammonia < 0.30f);
            bool seston_back = (avail_a > 0.014f || c_w1->detritus > 0.056f || cl->energy > 0.44f);
            if (ok_water && seston_back) {
                cl->closed = false;
            }
        }

        /* Smoothly retract/extend twin siphons & adjust burial depth */
        float target_siphon = cl->closed ? 0.0f : clampf(0.45f + 0.55f * cl->energy, 0.35f, 1.0f);
        cl->siphon += (target_siphon - cl->siphon) * clampf(0.9f * dt, 0.0f, 1.0f);
        float target_y = sy + (cl->closed ? 2.2f : 1.5f);
        cl->y += (target_y - cl->y) * clampf(1.2f * dt, 0.0f, 1.0f);

        if (cl->closed) {
            /* Real clamped-shut bivalves enter deep metabolic torpor, surviving long clear nights */
            cl->age += dt * 0.05f;
            float met = 0.000004f * dt;
            cl->energy = clampf(cl->energy - met, 0.0f, 1.0f);
            c_w1->o2 = clampf(c_w1->o2 - met * 0.20f, 0.05f, 1.4f);
            if (cl->energy <= 0.01f || cl->age >= cl->max_age) {
                c_sub->detritus = clampf(c_sub->detritus + 0.14f, 0.0f, 2.0f);
                cl->active = false;
            }
            continue;
        }

        cl->age += dt;
        cl->size = clampf(cl->size + (0.00008f + 0.00014f * cl->energy) * dt, 0.55f, 1.15f);

        /* Occasional slow muscular foot crawl out of crowded beds or rock edges */
        cl->move_timer -= dt;
        if (cl->move_timer <= 0.0f) {
            cl->move_timer = rng_range(s, 35.0f, 110.0f);
            float step_dx = rng_range(s, -6.0f, 6.0f);
            for (int j = 0; j < MAX_CLAMS; j++) {
                if (j == i || !s->clams[j].active) continue;
                float dx = cl->x - s->clams[j].x;
                if (fabsf(dx) < 14.0f) {
                    step_dx += (dx >= 0.0f ? 4.0f : -4.0f);
                }
            }
            float nx = clampf(cl->x + step_dx, 12.0f, (float)s->width - 12.0f);
            if (!sim_rock_blocks_root(s, nx)) {
                cl->x = nx;
                sy = sim_substrate_y_at(s, cl->x);
                cl->y = sy + 1.5f;
            }
        }

        /* Local filtration-plume overlap interference (dense beds naturally self-limit) */
        int near_clams = 0;
        for (int j = 0; j < MAX_CLAMS; j++) {
            if (j == i || !s->clams[j].active || s->clams[j].closed) continue;
            if (fabsf(cl->x - s->clams[j].x) < 28.0f) near_clams++;
        }
        float crowd_eff = 1.0f / (1.0f + 0.35f * (float)near_clams);

        /* Filter suspended phytoplankton (primary niche) & excess water floc strictly above 0.032 */
        float take_a1 = fminf(avail_a1, (0.085f * cl->size * crowd_eff * avail_a1) * dt);
        float take_a2 = fminf(avail_a2, (0.065f * cl->size * crowd_eff * avail_a2) * dt);
        c_w1->water_algae -= take_a1;
        c_w2->water_algae -= take_a2;
        float take_a = take_a1 + take_a2;

        float avail_d = fmaxf(0.0f, c_w1->detritus - 0.022f);
        float take_d = fminf(avail_d,
                             (0.0065f * cl->size * crowd_eff * (avail_d / (avail_d + 0.06f))) * dt);
        c_w1->detritus -= take_d;

        float food = take_a + take_d;
        /* Pelagic->benthic biodeposition (pseudofeces) feeds worms & shrimp on the sand floor */
        c_sub->detritus = clampf(c_sub->detritus + take_a * 0.55f + take_d * 0.45f, 0.0f, 2.0f);

        float nh3_stress = (c_w1->ammonia > 0.32f) ? (c_w1->ammonia - 0.32f) * 0.008f : 0.0f;
        float met = (0.00080f + (c_w1->o2 < 0.22f ? 0.003f : 0.0f) + nh3_stress) * dt;
        cl->energy = clampf(cl->energy + take_a * 0.72f + take_d * 0.42f - met, 0.0f, 1.0f);
        c_w1->o2      = clampf(c_w1->o2      - met * 0.25f, 0.05f, 1.4f);
        c_w1->ammonia = clampf(c_w1->ammonia + food * 0.35f, 0.0f, 1.5f);

        /* Live-bearing gill brooding (Sphaeriidae): slow K-selected release of shelled juveniles */
        if (cl->brood_timer > 0.0f) {
            cl->brood_timer -= dt;
            if (cl->brood_timer <= 0.0f) {
                cl->brood_timer = 0.0f;
                if (c_w1->o2 > 0.26f && c_w1->ammonia < 0.30f) {
                    float dir = (rng_f(s) < 0.5f) ? -1.0f : 1.0f;
                    spawn_clam(s, cl->x + dir * rng_range(s, 8.0f, 22.0f), 0.56f, 0.58f, 0.0f);
                }
            }
        } else if (cl->energy > 0.86f && cl->size > 0.84f && c_w1->o2 > 0.30f &&
                   c_w1->ammonia < 0.26f && rng_f(s) < 0.00045f * dt) {
            cl->brood_timer = rng_range(s, 550.0f, 900.0f);
            cl->energy -= 0.36f;
        }

        if (cl->energy <= 0.02f || cl->age >= cl->max_age) {
            if (cl->age >= cl->max_age && cl->brood_timer > 0.0f && cl->brood_timer < 240.0f &&
                c_w1->o2 > 0.26f && c_w1->ammonia < 0.30f) {
                spawn_clam(s, cl->x + rng_range(s, -12.0f, 12.0f), 0.56f, 0.55f, 0.0f);
            }
            c_sub->detritus = clampf(c_sub->detritus + 0.16f, 0.0f, 2.0f);
            cl->active = false;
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
            /* Positive daytime phototaxis: microfauna rise gently toward sunlit upper-water algae
             * during the day and hop more calmly/deeper in dark nighttime hours */
            float day_photo = clampf((s->ambient_light - 0.30f) / 0.35f, 0.0f, 1.0f);
            float night_calm = 1.0f + 0.35f * (1.0f - day_photo);
            float up_bias = (day_photo > 0.05f && m->y > (float)s->waterline_y + 22.0f)
                ? (-2.8f * day_photo) : (0.6f * (1.0f - day_photo));
            if (m->kind == MICRO_COPEPOD) {
                m->vx = rng_range(s, -16.0f, 16.0f);
                m->vy = rng_range(s, -11.0f, 9.0f) + up_bias * 1.2f;
                m->hop_timer = rng_range(s, 0.35f, 1.4f) * night_calm;
            } else {
                m->vx = rng_range(s, -8.0f, 8.0f);
                m->vy = rng_range(s, -5.0f, 5.0f) + up_bias * 0.7f;
                m->hop_timer = rng_range(s, 0.8f, 2.5f) * night_calm;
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
        c->ammonia  = clampf(c->ammonia  + food * 0.40f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.45f, 0.0f, 2.0f);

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
        } else if (h->plant_idx <= -2) {
            /* Hanging downward from a drifting duckweed frond's dangling roots! */
            int di = -(h->plant_idx + 2);
            if (di >= 0 && di < MAX_DUCKWEED && s->duckweed[di].active) {
                const Duckweed *dw = &s->duckweed[di];
                float sway = sinf((float)s->sim_time * 1.1f + dw->phase) * 1.2f;
                h->x = dw->x + sway;
                h->y = (float)s->waterline_y + dw->root_len * clampf(h->plant_frac, 0.35f, 0.90f);
                h->angle = (float)(M_PI * 0.5) + 0.25f * sinf(h->phase);
            } else {
                h->plant_idx = -1;
            }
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
            int child_anchor = h->plant_idx;
            float child_frac = clampf(h->plant_frac + (rng_f(s) < 0.5f ? -1.0f : 1.0f) * rng_range(s, 0.16f, 0.28f),
                                      0.35f, 0.85f);
            if ((child_anchor <= -2 || h->y < (float)s->waterline_y + 36.0f) && rng_f(s) < 0.45f) {
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    const Duckweed *dw = &s->duckweed[j];
                    if (dw->active && dw->root_len >= 5.0f && fabsf(dw->x - h->x) < 28.0f &&
                        -(j + 2) != h->plant_idx) {
                        child_anchor = -(j + 2);
                        break;
                    }
                }
            } else if (child_anchor >= 0 && rng_f(s) < 0.35f) {
                /* Budding stem polyps can colonize an adjacent tall stem instead of crowding one stalk */
                for (int p = 0; p < MAX_PLANTS; p++) {
                    if (p != child_anchor && s->plants[p].active && s->plants[p].height > 20.0f &&
                        fabsf(s->plants[p].x - h->x) < 28.0f) {
                        child_anchor = p;
                        child_frac = rng_range(s, 0.38f, 0.82f);
                        break;
                    }
                }
            }
            if (spawn_hydra(s, h->x + rng_range(s, -16.0f, 16.0f),
                            h->y + rng_range(s, -14.0f, 14.0f),
                            child_anchor, child_frac,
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
            float min_l = (pk == PLANT_STEM) ? 0.22f
                        : ((pk == PLANT_VAL) ? 0.18f
                        : ((pk == PLANT_CRYPT) ? 0.07f : 0.05f));
            float germ_rate = (pk == PLANT_STEM) ? 0.0060f : 0.0030f;
            bool has_n = (pk == PLANT_MOSS)
                ? ((c_wat->nitrate + c_wat->ammonia) > 0.05f)
                : (c_sub->nitrate > 0.12f);

            if (c_wat->light > min_l && has_n && rng_f(s) < germ_rate * dt) {
                float min_sep = is_under ? 13.0f : 9.5f;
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
            if (s->ambient_light > 0.34f && eff_n > 0.10f && rng_f(s) < 0.0055f * dt) {
                bool blocked = false;
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    if (s->duckweed[j].active && fabsf(s->duckweed[j].x - pr->x) < 6.0f) {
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
                    /* Hydra also happily anchor onto overhead duckweed roots or submerged driftwood */
                    if (pidx < 0 || rng_f(s) < 0.26f) {
                        for (int j = 0; j < MAX_DUCKWEED; j++) {
                            const Duckweed *dw = &s->duckweed[j];
                            if (dw->active && dw->root_len >= 5.5f && fabsf(dw->x - pr->x) < 34.0f) {
                                pidx = -(j + 2);
                                hx = dw->x;
                                hy = (float)s->waterline_y + dw->root_len * 0.65f;
                                break;
                            }
                        }
                    }
                    if (pidx == -1 && s->num_wood > 0) {
                        for (int w = 0; w < s->num_wood && w < MAX_WOOD_SEGS; w++) {
                            float wx, wy;
                            bezier_pt(&s->wood[w], rng_range(s, 0.25f, 0.85f), &wx, &wy);
                            if (fabsf(wx - pr->x) < 38.0f && wy > (float)s->waterline_y + 12.0f) {
                                hx = wx;
                                hy = wy - s->wood[w].r0 * 0.5f;
                                break;
                            }
                        }
                    }
                    int hi = spawn_hydra(s, hx, hy, pidx, rng_range(s, 0.38f, 0.82f), 0.60f, 0.0f);
                    if (hi >= 0) {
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
    for (int i = 0; i < MAX_CLAMS; i++)      if (s->clams[i].active) st.clams++;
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
        step_clams(s, bio_step);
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
    bool matched = all;
    int added = 0;

    if (all || strcmp(guild, "plants") == 0) {
        matched = true;
        const PlantKind kinds[4] = { PLANT_VAL, PLANT_STEM, PLANT_CRYPT, PLANT_MOSS };
        for (int i = 0; i < 6; i++) {
            PlantKind pk = kinds[i & 3];
            float x = rng_range(s, 18.0f, (float)s->width - 18.0f);
            float h = (pk == PLANT_MOSS) ? 5.5f : ((pk == PLANT_CRYPT) ? 10.0f : 14.0f);
            if (spawn_plant(s, pk, x, h, 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "duckweed") == 0) {
        matched = true;
        for (int i = 0; i < 6; i++) {
            float x = rng_range(s, 18.0f, (float)s->width - 18.0f);
            if (spawn_duckweed(s, x, rng_range(s, 1.5f, 2.2f), 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "worms") == 0) {
        matched = true;
        for (int i = 0; i < 6; i++) {
            if (spawn_worm(s, rng_range(s, 16.0f, (float)s->width - 16.0f), 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "snails") == 0) {
        matched = true;
        for (int i = 0; i < 4; i++) {
            float x = rng_range(s, 18.0f, (float)s->width - 18.0f);
            float y = rng_range(s, (float)s->waterline_y + 12.0f, sim_substrate_y_at(s, x) - 8.0f);
            if (spawn_snail(s, x, y, 0.85f, 0.75f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "shrimp") == 0) {
        matched = true;
        for (int i = 0; i < 5; i++) {
            float x = rng_range(s, 20.0f, (float)s->width - 20.0f);
            float y = sim_substrate_y_at(s, x) - rng_range(s, 8.0f, 26.0f);
            if (spawn_shrimp(s, x, y, 0.86f, 0.78f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "clams") == 0) {
        matched = true;
        for (int i = 0; i < 4; i++) {
            float x = rng_range(s, 20.0f, (float)s->width - 20.0f);
            if (spawn_clam(s, x, rng_range(s, 0.75f, 1.0f), 0.78f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "micro") == 0) {
        matched = true;
        for (int i = 0; i < 12; i++) {
            float x = rng_range(s, 12.0f, (float)s->width - 12.0f);
            float y = rng_range(s, (float)s->waterline_y + 10.0f, sim_substrate_y_at(s, x) - 8.0f);
            if (spawn_micro(s, x, y, 0.72f, 0.0f) >= 0) added++;
        }
    }
    if (all || strcmp(guild, "hydra") == 0) {
        matched = true;
        for (int i = 0; i < 3; i++) {
            float x = rng_range(s, 20.0f, (float)s->width - 20.0f);
            float y = sim_substrate_y_at(s, x) - rng_range(s, 20.0f, 50.0f);
            if (spawn_hydra(s, x, y, -1, 0.5f, 0.75f, 0.0f) >= 0) added++;
        }
    }
    if (!matched) return -1;
    update_stats(s);
    return added;
}
