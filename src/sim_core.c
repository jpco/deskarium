#include "sim_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

const PlantSpec PLANT_SPECS[PLANT_KIND_COUNT] = {
    [PLANT_VAL] = {
        .is_understory    = false,
        .use_hill_light   = false,
        .propagule        = PROP_RHIZOME_VAL,
        .k_light          = 0.26f,
        .photo_max        = 0.0138f,
        .resp_base        = 0.0019f,
        .resp_h           = 0.0019f,
        .root_w           = 0.78f,
        .nh3_aff          = 0.35f,
        .no3_aff          = 0.85f,
        .k_n              = 0.15f,
        .canopy_shade_mul = 1.0f,
        .grow_rate        = 0.22f,
        .min_h            = 4.5f,
        .size_wt          = 0.78f,
        .repro_rate       = 0.0032f,
        .min_repro_h      = 22.0f,
        .repro_spread     = 36.0f,
        .min_sep          = 9.5f,
        .child_h_min      = 9.0f,
        .child_h_max      = 15.0f,
        .germ_min_light   = 0.18f,
        .germ_rate        = 0.0030f,
        .germ_h_min       = 8.0f,
        .germ_h_max       = 13.0f,
        .glass_shade_peak = 40.0f
    },
    [PLANT_STEM] = {
        .is_understory    = false,
        .use_hill_light   = true,
        .propagule        = PROP_RHIZOME_STEM,
        .k_light          = 0.40f,
        .photo_max        = 0.0275f,
        .resp_base        = 0.0021f,
        .resp_h           = 0.0020f,
        .root_w           = 0.58f,
        .nh3_aff          = 0.65f,
        .no3_aff          = 0.85f,
        .k_n              = 0.15f,
        .canopy_shade_mul = 1.0f,
        .grow_rate        = 0.38f,
        .min_h            = 4.5f,
        .size_wt          = 0.78f,
        .repro_rate       = 0.0068f,
        .min_repro_h      = 22.0f,
        .repro_spread     = 36.0f,
        .min_sep          = 9.5f,
        .child_h_min      = 9.0f,
        .child_h_max      = 15.0f,
        .germ_min_light   = 0.22f,
        .germ_rate        = 0.0060f,
        .germ_h_min       = 8.0f,
        .germ_h_max       = 13.0f,
        .glass_shade_peak = 56.0f
    },
    [PLANT_CRYPT] = {
        .is_understory    = true,
        .use_hill_light   = false,
        .propagule        = PROP_RHIZOME_CRYPT,
        .k_light          = 0.10f,
        .photo_max        = 0.0112f,
        .resp_base        = 0.0012f,
        .resp_h           = 0.0012f,
        .root_w           = 0.88f,
        .nh3_aff          = 0.30f,
        .no3_aff          = 0.90f,
        .k_n              = 0.15f,
        .canopy_shade_mul = 0.35f,
        .grow_rate        = 0.14f,
        .min_h            = 3.5f,
        .size_wt          = 0.36f,
        .repro_rate       = 0.0022f,
        .min_repro_h      = 9.0f,
        .repro_spread     = 24.0f,
        .min_sep          = 13.0f,
        .child_h_min      = 5.5f,
        .child_h_max      = 8.0f,
        .germ_min_light   = 0.07f,
        .germ_rate        = 0.0030f,
        .germ_h_min       = 5.5f,
        .germ_h_max       = 8.5f,
        .glass_shade_peak = 160.0f
    },
    [PLANT_MOSS] = {
        .is_understory    = true,
        .use_hill_light   = false,
        .propagule        = PROP_MOSS_SPORE,
        .k_light          = 0.08f,
        .photo_max        = 0.0102f,
        .resp_base        = 0.0010f,
        .resp_h           = 0.0010f,
        .root_w           = 0.15f,
        .nh3_aff          = 0.80f,
        .no3_aff          = 0.80f,
        .k_n              = 0.06f,
        .canopy_shade_mul = 0.20f,
        .grow_rate        = 0.10f,
        .min_h            = 2.8f,
        .size_wt          = 0.22f,
        .repro_rate       = 0.0026f,
        .min_repro_h      = 4.5f,
        .repro_spread     = 18.0f,
        .min_sep          = 13.0f,
        .child_h_min      = 3.5f,
        .child_h_max      = 5.0f,
        .germ_min_light   = 0.05f,
        .germ_rate        = 0.0030f,
        .germ_h_min       = 3.5f,
        .germ_h_max       = 5.0f,
        .glass_shade_peak = 148.0f
    }
};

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

float sim_substrate_y_at(const Sim *s, float x) {
    if (!s || !s->substrate_y || s->width <= 0) return 148.0f;
    int ix = clampi((int)x, 0, s->width - 1);
    return s->substrate_y[ix];
}

/* --- Hardscape geometry queries (shared by simulation physics, migration & renderer) --- */

bool sim_rock_top_y(const Rock *r, float x, float *y_out) {
    if (!r || !r->active || r->rx < 1.0f) return false;
    float u = (x - r->x) / r->rx;
    if (u <= -1.0f || u >= 1.0f) return false;
    float dome = sqrtf(fmaxf(0.0f, 1.0f - u * u));
    float s0 = (float)r->seed * 0.73f;
    float facet = 1.0f + 0.11f * sinf(u * 4.4f + s0) + 0.07f * cosf(u * 7.8f + s0 * 1.9f);
    float ridge = clampf(dome * (1.0f + r->tilt * u) * facet, 0.0f, 1.15f);
    if (y_out) *y_out = r->base_y - r->ry * ridge;
    return true;
}

bool sim_point_in_rock(const Sim *s, float x, float y) {
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        const Rock *r = &s->rocks[i];
        float top_y;
        if (!sim_rock_top_y(r, x, &top_y)) continue;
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

bool sim_rock_push_out_x(const Sim *s, float *x_io, float min_x, float max_x, float pad) {
    if (!s || !x_io) return false;
    float orig_x = *x_io;
    if (!sim_rock_blocks_root(s, orig_x)) return true;

    for (int attempt = 0; attempt < 2; attempt++) {
        float x = orig_x;
        float fallback_dir = (attempt == 0) ? 1.0f : -1.0f;
        for (int step = 0; step < MAX_ROCKS; step++) {
            bool moved = false;
            for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
                const Rock *rk = &s->rocks[r];
                if (rk->active && fabsf(x - rk->x) < rk->rx * 0.86f) {
                    float dir = (attempt == 0) ? ((x >= rk->x) ? 1.0f : -1.0f) : fallback_dir;
                    x = clampf(rk->x + dir * (rk->rx + pad), min_x, max_x);
                    moved = true;
                    break;
                }
            }
            if (!moved) break;
        }
        if (!sim_rock_blocks_root(s, x)) {
            *x_io = x;
            return true;
        }
    }
    return false;
}

bool sim_wood_seg_dist(const WoodSeg *w, float x, float y,
                       float *dist_out, float *t_out, float *r_out) {
    if (!w || !w->active) return false;
    float pad = fmaxf(w->r0, w->r1) + 4.0f;
    float minx = fminf(w->x0, fminf(w->cx, w->x1)) - pad;
    float maxx = fmaxf(w->x0, fmaxf(w->cx, w->x1)) + pad;
    float miny = fminf(w->y0, fminf(w->cy, w->y1)) - pad;
    float maxy = fmaxf(w->y0, fmaxf(w->cy, w->y1)) + pad;
    if (x < minx || x > maxx || y < miny || y > maxy) return false;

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
        float u = (len2 > 1e-5f) ? clamp01(((x - px) * vx + (y - py) * vy) / len2) : 0.0f;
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
    if (dist_out) *dist_out = sqrtf(best_d2);
    if (t_out) *t_out = best_t;
    if (r_out) *r_out = w->r0 + (w->r1 - w->r0) * best_t;
    return true;
}

bool sim_point_on_wood(const Sim *s, float x, float y, int *seg_idx) {
    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        const WoodSeg *w = &s->wood[i];
        float d, t, r;
        if (sim_wood_seg_dist(w, x, y, &d, &t, &r) && d <= r) {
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
        float ry;
        if (sim_rock_top_y(&s->rocks[i], x, &ry) &&
            ry < best_y && ry > (float)s->waterline_y + 8.0f) {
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

    /* Seg 0: thick main root-arch spanning outward (creates shaded cave underneath) */
    float wx0 = focal_x + dir * (r1_rx * 0.25f);
    float wy0 = sy_base + 1.5f;
    float wcx = wx0 + dir * span * 0.44f;
    float wcy = sy_base - arch_h * 1.18f;
    float wx1 = wx0 + dir * span;
    float wy1 = sim_substrate_y_at(s, wx1) - arch_h * 0.28f;
    add_wood_seg(s, wx0, wy0, wcx, wcy, wx1, wy1, 4.8f * hscale, 2.0f * hscale, wshade);

    /* Seg 1: upper sweeping bough forking from arch crest */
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

    /* Secondary root branch on wide monitors */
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

static float sim_width_scale(const Sim *s) {
    return clampf((float)s->width / (float)DEFAULT_TANK_W, 0.38f, 2.2f);
}

static float sim_area_scale(const Sim *s) {
    float ref = (float)(DEFAULT_TANK_W * DEFAULT_TANK_H);
    return clampf(((float)s->width * (float)s->height) / ref, 0.35f, 2.8f);
}

static int scaled_cap(int base, float scale, int hard_max) {
    int v = (int)roundf((float)base * scale);
    return clampi(v, 2, hard_max);
}

static bool alloc_fields(Sim *s, int w, int h) {
    int gw = (w + GRID_CELL - 1) / GRID_CELL;
    int gh = (h + GRID_CELL - 1) / GRID_CELL;
    int bw = (w + BIO_CELL - 1) / BIO_CELL;
    int bh = (h + BIO_CELL - 1) / BIO_CELL;

    float   *sub_y  = calloc((size_t)w, sizeof(float));
    float   *strata = calloc((size_t)w, sizeof(float));
    Cell    *grid   = calloc((size_t)(gw * gh), sizeof(Cell));
    Cell    *gtmp   = calloc((size_t)(gw * gh), sizeof(Cell));
    float   *bio    = calloc((size_t)(bw * bh), sizeof(float));
    uint8_t *fshade = calloc((size_t)(bw * bh), sizeof(uint8_t));
    float   *shade  = calloc((size_t)gw, sizeof(float));

    if (!sub_y || !strata || !grid || !gtmp || !bio || !fshade || !shade) {
        free(sub_y); free(strata); free(grid); free(gtmp);
        free(bio); free(fshade); free(shade);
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
    s->foliage_shade = fshade;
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
    free(s->foliage_shade);
    free(s->surface_shade);
    s->substrate_y = NULL;
    s->strata_offset = NULL;
    s->grid = NULL;
    s->grid_tmp = NULL;
    s->biofilm = NULL;
    s->foliage_shade = NULL;
    s->surface_shade = NULL;
    s->width = 0;
    s->height = 0;
}

/* --- Spawners --- */

int spawn_plant(Sim *s, PlantKind kind, float x, float height, float energy, float init_age_frac) {
    float cx = clampf(x, 10.0f, (float)s->width - 10.0f);
    if (kind != PLANT_MOSS && sim_rock_blocks_root(s, cx)) {
        return -1;
    }
    for (int i = 0; i < MAX_PLANTS; i++) {
        if (s->plants[i].active) continue;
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
        p->phase = rng_range(s, 0.0f, TWO_PI_F);
        p->pearling = 0.0f;
        p->variant = (uint8_t)(rng_u64(s) & 3U);
        return i;
    }
    return -1;
}

int spawn_duckweed(Sim *s, float x, float size, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (s->duckweed[i].active) continue;
        Duckweed *d = &s->duckweed[i];
        d->active = true;
        d->x = clampf(x, 6.0f, (float)s->width - 6.0f);
        d->vx = rng_range(s, -0.6f, 0.6f);
        d->size = clampf(size, 1.2f, 2.8f);
        d->energy = clampf(energy, 0.3f, 1.0f);
        d->max_age = rng_range(s, 1100.0f, 2800.0f);
        d->age = clampf(init_age_frac, 0.0f, 0.7f) * d->max_age;
        d->root_len = rng_range(s, 4.0f, 11.0f);
        d->phase = rng_range(s, 0.0f, TWO_PI_F);
        return i;
    }
    return -1;
}

int spawn_worm(Sim *s, float x, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_WORMS; i++) {
        if (s->worms[i].active) continue;
        Worm *w = &s->worms[i];
        w->active = true;
        w->x = clampf(x, 8.0f, (float)s->width - 8.0f);
        float sy = sim_substrate_y_at(s, w->x);
        w->y = rng_range(s, sy + 2.0f, (float)s->height - 4.0f);
        w->emerge = rng_range(s, 0.05f, 0.35f);
        w->energy = clampf(energy, 0.3f, 1.0f);
        w->max_age = rng_range(s, 2200.0f, 5200.0f);
        w->age = clampf(init_age_frac, 0.0f, 0.7f) * w->max_age;
        w->phase = rng_range(s, 0.0f, TWO_PI_F);
        w->speed = rng_range(s, 1.4f, 2.8f);
        w->length = rng_range(s, 6.0f, 11.0f);
        return i;
    }
    return -1;
}

int spawn_snail(Sim *s, float x, float y, float size, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_SNAILS; i++) {
        if (s->snails[i].active) continue;
        Snail *sn = &s->snails[i];
        sn->active = true;
        sn->x = clampf(x, 6.0f, (float)s->width - 6.0f);
        float sy = sim_substrate_y_at(s, sn->x);
        sn->y = clampf(y, (float)s->waterline_y + 4.0f, sy - 2.0f);
        sn->heading = rng_range(s, 0.0f, TWO_PI_F);
        sn->vx = cosf(sn->heading);
        sn->vy = sinf(sn->heading);
        sn->energy = clampf(energy, 0.35f, 1.0f);
        sn->size = clampf(size, 0.50f, 1.32f);
        sn->max_age = rng_range(s, 2600.0f, 6200.0f);
        sn->age = clampf(init_age_frac, 0.0f, 0.7f) * sn->max_age;
        sn->egg_timer = rng_range(s, 45.0f, 110.0f);
        sn->estivating = false;
        sn->shell_tint = (uint8_t)(rng_u64(s) % 3U);
        return i;
    }
    return -1;
}

int spawn_eggs(Sim *s, float x, float y) {
    for (int i = 0; i < MAX_EGGS; i++) {
        if (s->eggs[i].active) continue;
        EggClutch *e = &s->eggs[i];
        e->active = true;
        e->x = clampf(x, 6.0f, (float)s->width - 6.0f);
        e->y = clampf(y, (float)s->waterline_y + 6.0f, sim_substrate_y_at(s, e->x) - 6.0f);
        e->timer = rng_range(s, 140.0f, 240.0f);
        e->count = (uint8_t)(1 + (rng_u64(s) % 3U));
        return i;
    }
    return -1;
}

int spawn_shrimp(Sim *s, float x, float y, float size, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_SHRIMP; i++) {
        if (s->shrimp[i].active) continue;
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
        sh->anim_phase = rng_range(s, 0.0f, TWO_PI_F);
        sh->berried_timer = 0.0f;
        sh->facing = (rng_f(s) < 0.5f) ? -1 : 1;
        sh->swimming = (rng_f(s) < 0.35f);
        sh->hiding = false;
        sh->tint = (uint8_t)(rng_u64(s) % 3U);
        return i;
    }
    return -1;
}

int spawn_clam(Sim *s, float x, float size, float energy, float init_age_frac) {
    float cx = clampf(x, 12.0f, (float)s->width - 12.0f);
    if (!sim_rock_push_out_x(s, &cx, 12.0f, (float)s->width - 12.0f, 4.0f)) {
        return -1;
    }
    for (int i = 0; i < MAX_CLAMS; i++) {
        if (s->clams[i].active) continue;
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
        cl->phase = rng_range(s, 0.0f, TWO_PI_F);
        cl->closed = false;
        cl->tint = (uint8_t)(rng_u64(s) % 3U);
        return i;
    }
    return -1;
}

int spawn_micro(Sim *s, float x, float y, float energy, float init_age_frac) {
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        if (s->microfauna[i].active) continue;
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
    return -1;
}

int spawn_hydra(Sim *s, float x, float y, HydraAnchor anchor_kind, int anchor_idx,
                float anchor_frac, float energy, float init_age_frac) {
    float hx = clampf(x, 10.0f, (float)s->width - 10.0f);
    float sy = sim_substrate_y_at(s, hx);
    float afrac = clampf(anchor_frac, 0.35f, 0.85f);
    float hy;

    if (anchor_kind == HYDRA_ANCHOR_DUCKWEED &&
        anchor_idx >= 0 && anchor_idx < MAX_DUCKWEED && s->duckweed[anchor_idx].active) {
        hx = s->duckweed[anchor_idx].x;
        hy = (float)s->waterline_y + s->duckweed[anchor_idx].root_len * afrac;
    } else if (anchor_kind == HYDRA_ANCHOR_PLANT &&
               anchor_idx >= 0 && anchor_idx < MAX_PLANTS && s->plants[anchor_idx].active) {
        hx = s->plants[anchor_idx].x;
        sy = sim_substrate_y_at(s, hx);
        hy = clampf(sy - s->plants[anchor_idx].height * afrac, (float)s->waterline_y + 10.0f, sy - 6.0f);
    } else {
        anchor_kind = HYDRA_ANCHOR_GLASS;
        anchor_idx = -1;
        hy = clampf(y, (float)s->waterline_y + 14.0f, sy - 8.0f);
    }

    /* Physical sessile polyp spacing (and at most 1 polyp per drifting duckweed frond root) */
    for (int i = 0; i < MAX_HYDRA; i++) {
        const Hydra *o = &s->hydra[i];
        if (!o->active) continue;
        if (anchor_kind == HYDRA_ANCHOR_DUCKWEED &&
            o->anchor_kind == HYDRA_ANCHOR_DUCKWEED && o->anchor_idx == anchor_idx) {
            return -1;
        }
        if (anchor_kind == HYDRA_ANCHOR_PLANT &&
            o->anchor_kind == HYDRA_ANCHOR_PLANT && o->anchor_idx == anchor_idx &&
            fabsf(o->anchor_frac - afrac) < 0.14f) {
            return -1;
        }
        float dx = o->x - hx, dy = o->y - hy;
        if (dx * dx + dy * dy < 49.0f) return -1;
    }

    for (int i = 0; i < MAX_HYDRA; i++) {
        if (s->hydra[i].active) continue;
        Hydra *h = &s->hydra[i];
        h->active = true;
        h->x = hx;
        h->y = hy;
        h->angle = (anchor_kind == HYDRA_ANCHOR_DUCKWEED)
            ? ((float)(M_PI * 0.5) + rng_range(s, -0.35f, 0.35f))
            : (rng_range(s, -1.1f, 1.1f) - (float)(M_PI * 0.5));
        h->length = rng_range(s, 5.0f, 8.0f);
        h->energy = clampf(energy, 0.4f, 1.0f);
        h->max_age = rng_range(s, 1800.0f, 4400.0f);
        h->age = clampf(init_age_frac, 0.0f, 0.65f) * h->max_age;
        h->phase = rng_range(s, 0.0f, TWO_PI_F);
        h->digest_flash = 0.0f;
        h->anchor_kind = anchor_kind;
        h->anchor_idx = anchor_idx;
        h->anchor_frac = afrac;
        return i;
    }
    return -1;
}

void spawn_bubble(Sim *s, float x, float y, float radius, bool from_soil) {
    for (int i = 0; i < MAX_BUBBLES; i++) {
        if (s->bubbles[i].active) continue;
        Bubble *b = &s->bubbles[i];
        b->active = true;
        b->x = x;
        b->y = y;
        b->vy = from_soil ? -rng_range(s, 15.0f, 24.0f) : -rng_range(s, 10.0f, 19.0f);
        b->wobble = rng_range(s, 0.0f, TWO_PI_F);
        b->radius = radius;
        b->from_soil = from_soil;
        return;
    }
}

/* Deposit a physical resting stage (rhizome, turion, cocoon, ephippium, or cyst).
 * Enforces a fair per-kind share (30 slots) of the 240-slot propagule pool for memory fairness. */
int spawn_propagule(Sim *s, PropaguleKind kind, float x, float y,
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

/* --- Initialization --- */

static void init_substrate_and_fields(Sim *s, float wscale, float p1, float p2) {
    float sub_base = (float)s->height * 0.822f;
    float sub_min  = (float)s->height * 0.74f;
    float sub_max  = (float)s->height * 0.88f;
    float amp_scale = clampf((float)s->height / 180.0f, 0.6f, 1.5f);

    float slope = rng_range(s, -5.0f, 5.0f) * amp_scale;
    for (int x = 0; x < s->width; x++) {
        float u = (float)x / (float)s->width;
        float h = sub_base
                + slope * (u - 0.5f)
                + 4.5f * amp_scale * sinf(u * TWO_PI_F + p1)
                + 2.2f * amp_scale * sinf(u * 5.0f * (float)M_PI + p2);
        s->substrate_y[x] = clampf(h, sub_min, sub_max);
        s->strata_offset[x] = (9.0f + 3.0f * sinf(u * 3.0f * (float)M_PI + p2 * 0.7f)) * amp_scale;
    }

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

    /* Two-stage nitrogen & chemistry grid */
    for (int gy = 0; gy < s->grid_h; gy++) {
        for (int gx = 0; gx < s->grid_w; gx++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
                c->light = s->ambient_light;
                c->o2 = 0.90f;
            } else if (cell_is_substrate(s, gx, gy)) {
                c->light = 0.02f;
                c->o2 = 0.38f;
                c->ammonia = rng_range(s, 0.14f, 0.28f);
                c->nitrate = rng_range(s, 0.35f, 0.65f);
                c->nitrifiers = rng_range(s, 0.45f, 0.70f);
                c->detritus = rng_range(s, 0.40f, 0.85f);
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
}

static void init_seed_bank(Sim *s, float wscale, float ascale) {
    static const PropaguleKind plant_props[4] = {
        PROP_RHIZOME_VAL, PROP_RHIZOME_STEM, PROP_RHIZOME_CRYPT, PROP_MOSS_SPORE
    };
    int n_rhiz = scaled_cap(8, wscale, 20);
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

void sim_init_sized(Sim *s, int width, int height, uint64_t seed) {
    if (!s) return;
    sim_destroy(s);
    memset(s, 0, sizeof(*s));
    s->rng_state = seed ? seed : 0x5eedcafe12345678ULL;
    s->ambient_light = 0.65f;
    s->season_temp = 0.5f;
    s->env_on_ac = true;
    s->weather_cloud = rng_range(s, 0.05f, 0.30f);
    s->weather_target = rng_range(s, 0.0f, 0.45f);
    s->weather_timer = rng_range(s, 900.0f, 2400.0f);
    s->soil_pulse_timer = rng_range(s, 90.0f, 240.0f);

    width = clampi(width, MIN_TANK_W, MAX_TANK_W);
    height = clampi(height, MIN_TANK_H, MAX_TANK_H);
    if (!alloc_fields(s, width, height)) return;

    float wscale = sim_width_scale(s);
    float ascale = sim_area_scale(s);
    float p1 = rng_range(s, 0.0f, TWO_PI_F);
    float p2 = rng_range(s, 0.0f, TWO_PI_F);

    init_substrate_and_fields(s, wscale, p1, p2);

    /* Seed staggered-age initial cohorts across canopy (Val/Stem) + understory (Crypt/Moss) */
    int num_init_canopy = scaled_cap(14, wscale, MAX_PLANTS / 3);
    for (int i = 0; i < num_init_canopy; i++) {
        int band = i % 3;
        float lo = (band == 0) ? 0.06f : ((band == 1) ? 0.38f : 0.70f);
        float hi = (band == 0) ? 0.30f : ((band == 1) ? 0.64f : 0.94f);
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
    for (int i = 0; i < num_init_hydra && num_init_canopy > 0; i++) {
        int pidx = (i * 3 + 1) % num_init_canopy;
        Plant *p = &s->plants[pidx];
        float sy = sim_substrate_y_at(s, p->x);
        float frac = rng_range(s, 0.45f, 0.78f);
        spawn_hydra(s, p->x, sy - p->height * frac, HYDRA_ANCHOR_PLANT, pidx, frac,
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

    init_seed_bank(s, wscale, ascale);
}

/* --- Dynamic tank resizing --- */

static float bilerp_float(const float *arr, int ow, int oh, float u, float v) {
    float fx = clamp01(u) * (float)(ow - 1);
    float fy = clamp01(v) * (float)(oh - 1);
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    int x1 = (x0 + 1 < ow) ? x0 + 1 : ow - 1;
    int y1 = (y0 + 1 < oh) ? y0 + 1 : oh - 1;
    float tx = fx - (float)x0, ty = fy - (float)y0;
    float a = arr[y0 * ow + x0] * (1.0f - tx) + arr[y0 * ow + x1] * tx;
    float b = arr[y1 * ow + x0] * (1.0f - tx) + arr[y1 * ow + x1] * tx;
    return a * (1.0f - ty) + b * ty;
}

static Cell bilerp_cell(const Cell *arr, int ow, int oh, float u, float v) {
    float fx = clamp01(u) * (float)(ow - 1);
    float fy = clamp01(v) * (float)(oh - 1);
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

typedef struct {
    const float *old_sub;
    int old_w;
    int old_h;
    int old_wl;
    float sx;
    float sy_ratio;
} ResizeCtx;

static float resize_old_sub(const ResizeCtx *rc, float ox) {
    return rc->old_sub[clampi((int)ox, 0, rc->old_w - 1)];
}

static float resize_remap_water_y(const Sim *s, const ResizeCtx *rc,
                                  float ox, float oy, float nx) {
    float osub = resize_old_sub(rc, ox);
    float nsub = sim_substrate_y_at(s, nx);
    float frac = clampf((oy - (float)rc->old_wl) / fmaxf(12.0f, osub - (float)rc->old_wl),
                        0.04f, 0.98f);
    return (float)s->waterline_y + frac * fmaxf(12.0f, nsub - (float)s->waterline_y);
}

static float resize_remap_sub_y(const Sim *s, const ResizeCtx *rc,
                                float ox, float oy, float nx,
                                float frac_lo, float frac_hi, float min_off, float bot_pad) {
    float osub = resize_old_sub(rc, ox);
    float dfrac = (oy - osub) / fmaxf(6.0f, (float)rc->old_h - osub);
    float nsub = sim_substrate_y_at(s, nx);
    float ny = nsub + clampf(dfrac, frac_lo, frac_hi) * fmaxf(6.0f, (float)s->height - nsub);
    return clampf(ny, nsub + min_off, (float)s->height - bot_pad);
}

static void resize_remap_entities(Sim *s, const ResizeCtx *rc) {
    float sx = rc->sx;
    float sy_ratio = rc->sy_ratio;
    float nw = (float)s->width;
    float nh = (float)s->height;

    for (int i = 0; i < s->num_pebbles; i++) {
        Pebble *pb = &s->pebbles[i];
        float ox = pb->x;
        pb->x = clampf(ox * sx, 4.0f, nw - 4.0f);
        pb->y = resize_remap_sub_y(s, rc, ox, pb->y, pb->x, 0.05f, 0.92f, 1.0f, 3.0f);
    }

    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        Rock *r = &s->rocks[i];
        if (!r->active) continue;
        r->rx = clampf(r->rx * sx, 7.0f, nw * 0.18f);
        r->ry = clampf(r->ry * sy_ratio, 7.0f, nh * 0.24f);
        r->x = clampf(r->x * sx, r->rx + 4.0f, nw - r->rx - 4.0f);
        r->base_y = sim_substrate_y_at(s, r->x) + clampf(r->ry * 0.25f, 2.0f, 5.5f);
    }

    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        WoodSeg *w = &s->wood[i];
        if (!w->active) continue;
        float ox0 = w->x0, ocx = w->cx, ox1 = w->x1;
        w->x0 = clampf(ox0 * sx, 6.0f, nw - 6.0f);
        w->cx = clampf(ocx * sx, 6.0f, nw - 6.0f);
        w->x1 = clampf(ox1 * sx, 6.0f, nw - 6.0f);
        w->y0 = resize_remap_water_y(s, rc, ox0, w->y0, w->x0);
        w->cy = resize_remap_water_y(s, rc, ocx, w->cy, w->cx);
        w->y1 = resize_remap_water_y(s, rc, ox1, w->y1, w->x1);
        w->r0 = clampf(w->r0 * sy_ratio, 1.0f, 9.0f);
        w->r1 = clampf(w->r1 * sy_ratio, 0.7f, 6.0f);
    }

    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;
        p->x = clampf(p->x * sx, 10.0f, nw - 10.0f);
        float nsub = sim_substrate_y_at(s, p->x);
        float ndepth = fmaxf(24.0f, nsub - (float)s->waterline_y - 6.0f);
        float sub_thick = fmaxf(10.0f, nh - nsub);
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
        if (s->duckweed[i].active) {
            s->duckweed[i].x = clampf(s->duckweed[i].x * sx, 6.0f, nw - 6.0f);
        }
    }

    for (int i = 0; i < MAX_WORMS; i++) {
        Worm *w = &s->worms[i];
        if (!w->active) continue;
        float ox = w->x;
        w->x = clampf(ox * sx, 8.0f, nw - 8.0f);
        w->y = resize_remap_sub_y(s, rc, ox, w->y, w->x, 0.1f, 0.85f, 2.0f, 4.0f);
    }

    for (int i = 0; i < MAX_SNAILS; i++) {
        Snail *sn = &s->snails[i];
        if (!sn->active) continue;
        float ox = sn->x;
        sn->x = clampf(ox * sx, 6.0f, nw - 6.0f);
        sn->y = resize_remap_water_y(s, rc, ox, sn->y, sn->x);
    }

    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        float ox = e->x;
        e->x = clampf(ox * sx, 6.0f, nw - 6.0f);
        e->y = resize_remap_water_y(s, rc, ox, e->y, e->x);
    }

    for (int i = 0; i < MAX_SHRIMP; i++) {
        Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;
        float ox = sh->x;
        sh->x = clampf(ox * sx, 8.0f, nw - 8.0f);
        sh->y = resize_remap_water_y(s, rc, ox, sh->y, sh->x);
    }

    for (int i = 0; i < MAX_CLAMS; i++) {
        Clam *cl = &s->clams[i];
        if (!cl->active) continue;
        cl->x = clampf(cl->x * sx, 12.0f, nw - 12.0f);
        cl->y = sim_substrate_y_at(s, cl->x) + (cl->closed ? 2.2f : 1.5f);
    }

    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;
        float ox = m->x;
        m->x = clampf(ox * sx, 5.0f, nw - 5.0f);
        m->y = resize_remap_water_y(s, rc, ox, m->y, m->x);
    }

    for (int i = 0; i < MAX_HYDRA; i++) {
        Hydra *h = &s->hydra[i];
        if (!h->active) continue;
        if (h->anchor_kind == HYDRA_ANCHOR_PLANT &&
            h->anchor_idx >= 0 && h->anchor_idx < MAX_PLANTS && s->plants[h->anchor_idx].active) {
            const Plant *p = &s->plants[h->anchor_idx];
            h->x = p->x;
            h->y = sim_substrate_y_at(s, p->x) - p->height * h->anchor_frac;
        } else if (h->anchor_kind == HYDRA_ANCHOR_DUCKWEED &&
                   h->anchor_idx >= 0 && h->anchor_idx < MAX_DUCKWEED && s->duckweed[h->anchor_idx].active) {
            const Duckweed *d = &s->duckweed[h->anchor_idx];
            h->x = d->x;
            h->y = (float)s->waterline_y + d->root_len * h->anchor_frac;
        } else {
            h->anchor_kind = HYDRA_ANCHOR_GLASS;
            h->anchor_idx = -1;
            float ox = h->x;
            h->x = clampf(ox * sx, 10.0f, nw - 10.0f);
            h->y = resize_remap_water_y(s, rc, ox, h->y, h->x);
        }
    }

    for (int i = 0; i < MAX_BUBBLES; i++) {
        Bubble *b = &s->bubbles[i];
        if (!b->active) continue;
        float ox = b->x;
        b->x = clampf(ox * sx, 4.0f, nw - 4.0f);
        b->y = resize_remap_water_y(s, rc, ox, b->y, b->x);
    }

    for (int i = 0; i < MAX_MOTES; i++) {
        Mote *m = &s->motes[i];
        if (!m->active) continue;
        float ox = m->x;
        m->x = clampf(ox * sx, 3.0f, nw - 3.0f);
        m->y = resize_remap_water_y(s, rc, ox, m->y, m->x);
    }

    for (int i = 0; i < MAX_PROPAGULES; i++) {
        Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;
        float ox = pr->x;
        float osub = resize_old_sub(rc, ox);
        pr->x = clampf(ox * sx, 8.0f, nw - 8.0f);
        if (pr->y < osub) {
            pr->y = resize_remap_water_y(s, rc, ox, pr->y, pr->x);
        } else {
            pr->y = resize_remap_sub_y(s, rc, ox, pr->y, pr->x, 0.0f, 0.85f, 0.0f, 3.0f);
        }
    }
}

bool sim_resize(Sim *s, int new_w, int new_h) {
    if (!s || !s->substrate_y) return false;
    new_w = clampi(new_w, MIN_TANK_W, MAX_TANK_W);
    new_h = clampi(new_h, MIN_TANK_H, MAX_TANK_H);
    if (new_w == s->width && new_h == s->height) return true;

    int old_w = s->width, old_h = s->height, old_wl = s->waterline_y;
    int old_gw = s->grid_w, old_gh = s->grid_h;
    int old_bw = s->bio_w, old_bh = s->bio_h;

    float   *old_sub    = s->substrate_y;
    float   *old_str    = s->strata_offset;
    Cell    *old_grid   = s->grid;
    Cell    *old_gtmp   = s->grid_tmp;
    float   *old_bio    = s->biofilm;
    uint8_t *old_fshade = s->foliage_shade;
    float   *old_shade  = s->surface_shade;

    if (!alloc_fields(s, new_w, new_h)) {
        s->width = old_w; s->height = old_h; s->waterline_y = old_wl;
        s->grid_w = old_gw; s->grid_h = old_gh; s->bio_w = old_bw; s->bio_h = old_bh;
        s->substrate_y = old_sub; s->strata_offset = old_str;
        s->grid = old_grid; s->grid_tmp = old_gtmp;
        s->biofilm = old_bio; s->foliage_shade = old_fshade;
        s->surface_shade = old_shade;
        return false;
    }

    ResizeCtx rc = {
        .old_sub  = old_sub,
        .old_w    = old_w,
        .old_h    = old_h,
        .old_wl   = old_wl,
        .sx       = (float)new_w / (float)old_w,
        .sy_ratio = (float)new_h / (float)old_h
    };

    for (int x = 0; x < new_w; x++) {
        float ox = ((float)x + 0.5f) / (float)new_w * (float)(old_w - 1);
        int x0 = clampi((int)floorf(ox), 0, old_w - 1);
        int x1 = (x0 + 1 < old_w) ? x0 + 1 : old_w - 1;
        float t = ox - (float)x0;
        float y_old = old_sub[x0] * (1.0f - t) + old_sub[x1] * t;
        float str_old = old_str[x0] * (1.0f - t) + old_str[x1] * t;
        s->substrate_y[x] = clampf(y_old * rc.sy_ratio, (float)new_h * 0.72f, (float)new_h * 0.90f);
        s->strata_offset[x] = clampf(str_old * rc.sy_ratio, 4.0f, (float)new_h * 0.14f);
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
                s->biofilm[bio_idx(s, bx, by)] = clamp01(bilerp_float(old_bio, old_bw, old_bh, u, v));
            }
        }
    }

    resize_remap_entities(s, &rc);

    free(old_sub);
    free(old_str);
    free(old_grid);
    free(old_gtmp);
    free(old_bio);
    free(old_fshade);
    free(old_shade);

    sim_update_stats(s);
    return true;
}

/* --- Stats, stepping driver & manual restock --- */

void sim_update_stats(Sim *s) {
    SimStats st;
    memset(&st, 0, sizeof(st));

    int water_cells = 0, sub_cells = 0;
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

    for (int i = 0; i < MAX_PLANTS; i++)     if (s->plants[i].active) st.plants++;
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
    s->env_heat = clamp01(heat);
    s->env_agitation = clamp01(agitation);
    s->env_on_ac = on_ac;
}

void sim_step_coarse(Sim *s, float dt, float ambient_light, float season_temp, float max_substep) {
    if (!s || !s->grid) return;
    s->ambient_light = clampf(ambient_light, 0.05f, 1.0f);
    s->season_temp = clamp01(season_temp);
    max_substep = clampf(max_substep, 0.05f, 4.0f);

    float eff_temp = clampf(s->season_temp + 0.25f * s->env_heat, 0.0f, 1.25f);
    float bio_scale = 0.78f + 0.38f * eff_temp;

    float remaining = dt;
    while (remaining > 0.0f) {
        float step = (remaining > max_substep) ? max_substep : remaining;
        remaining -= step;
        s->sim_time += (double)step;

        float bio_step = step * bio_scale;
        sim_step_environment(s, bio_step);
        sim_step_plants(s, bio_step);
        sim_step_duckweed(s, bio_step);
        sim_step_worms(s, bio_step);
        sim_step_snails(s, bio_step);
        sim_step_shrimp(s, bio_step);
        sim_step_clams(s, bio_step);
        sim_step_microfauna(s, bio_step);
        sim_step_hydra(s, bio_step);
        sim_step_propagules(s, bio_step);
        sim_step_particles(s, step);
    }

    sim_update_stats(s);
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
        static const PlantKind kinds[4] = { PLANT_VAL, PLANT_STEM, PLANT_CRYPT, PLANT_MOSS };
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
            if (spawn_hydra(s, x, y, HYDRA_ANCHOR_GLASS, -1, 0.5f, 0.75f, 0.0f) >= 0) added++;
        }
    }
    if (!matched) return -1;
    sim_update_stats(s);
    return added;
}
