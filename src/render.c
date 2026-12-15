#include "render.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline uint32_t rgb(int r, int g, int b) {
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return 0xFF000000U | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t blend_pixel(uint32_t dst, int sr, int sg, int sb, float a) {
    if (a <= 0.0f) return dst;
    if (a >= 1.0f) return rgb(sr, sg, sb);
    int dr = (int)((dst >> 16) & 0xFF);
    int dg = (int)((dst >> 8)  & 0xFF);
    int db = (int)(dst & 0xFF);
    float inv = 1.0f - a;
    return rgb((int)(dr * inv + sr * a),
               (int)(dg * inv + sg * a),
               (int)(db * inv + sb * a));
}

static inline void put_px(uint32_t *fb, int x, int y, uint32_t c) {
    if (x < 0 || x >= TANK_W || y < 0 || y >= TANK_H) return;
    fb[y * TANK_W + x] = c;
}

static inline void blend_px(uint32_t *fb, int x, int y, int r, int g, int b, float a) {
    if (x < 0 || x >= TANK_W || y < 0 || y >= TANK_H) return;
    fb[y * TANK_W + x] = blend_pixel(fb[y * TANK_W + x], r, g, b, a);
}

static inline float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint32_t hash2d(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393U + (uint32_t)y * 668265263U;
    h = (h ^ (h >> 13)) * 1274126177U;
    return h ^ (h >> 16);
}

/* Ordered 4x4 Bayer matrix normalized [0, 1) for authentic crisp pixel-art shading */
static float bayer4(int x, int y) {
    static const uint8_t m[16] = {
         0,  8,  2, 10,
        12,  4, 14,  6,
         3, 11,  1,  9,
        15,  7, 13,  5
    };
    return (float)m[((y & 3) << 2) | (x & 3)] / 16.0f;
}

static void draw_line_blend(uint32_t *fb, int x0, int y0, int x1, int y1, int r, int g, int b, float a) {
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        blend_px(fb, x0, y0, r, g, b, a);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static float sample_biofilm(const Sim *s, float x, float y) {
    float fx = x / (float)BIO_CELL - 0.5f;
    float fy = y / (float)BIO_CELL - 0.5f;
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;
    int x1 = x0 + 1;
    int y1 = y0 + 1;
    if (x0 < 0) x0 = 0; else if (x0 >= BIO_W) x0 = BIO_W - 1;
    if (x1 < 0) x1 = 0; else if (x1 >= BIO_W) x1 = BIO_W - 1;
    if (y0 < 0) y0 = 0; else if (y0 >= BIO_H) y0 = BIO_H - 1;
    if (y1 < 0) y1 = 0; else if (y1 >= BIO_H) y1 = BIO_H - 1;

    float v00 = s->biofilm[y0 * BIO_W + x0];
    float v10 = s->biofilm[y0 * BIO_W + x1];
    float v01 = s->biofilm[y1 * BIO_W + x0];
    float v11 = s->biofilm[y1 * BIO_W + x1];
    float v0 = v00 + (v10 - v00) * tx;
    float v1 = v01 + (v11 - v01) * tx;
    return v0 + (v1 - v0) * ty;
}

static float sample_water_algae(const Sim *s, int x, int y) {
    int gx = x / GRID_CELL;
    int gy = y / GRID_CELL;
    if (gx < 0) gx = 0; else if (gx >= GRID_W) gx = GRID_W - 1;
    if (gy < 0) gy = 0; else if (gy >= GRID_H) gy = GRID_H - 1;
    return s->grid[gy * GRID_W + gx].water_algae;
}

static float waterline_at(const Sim *s, int x) {
    float t = (float)s->sim_time;
    return (float)WATERLINE_Y
         + 0.85f * sinf((float)x * 0.055f + t * 1.15f)
         + 0.45f * sinf((float)x * 0.13f - t * 0.72f);
}

static float sample_surface_shade(const Sim *s, float x) {
    float fx = x / (float)GRID_CELL - 0.5f;
    int x0 = (int)floorf(fx);
    float tx = fx - (float)x0;
    int x1 = x0 + 1;
    if (x0 < 0) x0 = 0; else if (x0 >= GRID_W) x0 = GRID_W - 1;
    if (x1 < 0) x1 = 0; else if (x1 >= GRID_W) x1 = GRID_W - 1;
    return s->surface_shade[x0] * (1.0f - tx) + s->surface_shade[x1] * tx;
}

/* --- 1. Air gap, water column gradient, and diurnal/seasonal light shafts --- */
static void render_water_and_air(uint32_t *fb, const Sim *s, const LightState *ls) {
    float L = clampf(s->ambient_light, 0.08f, 1.0f);
    float slant = ls ? ls->sun_slant : -0.28f;
    float warm  = ls ? ls->twilight_warmth : 0.0f;
    float night = ls ? ls->night_factor : 0.0f;
    float stemp = ls ? ls->season_temp : 0.5f;
    float t = (float)s->sim_time;

    for (int x = 0; x < TANK_W; x++) {
        float wl = waterline_at(s, x);
        int wl_i = (int)floorf(wl);
        float sub_y = s->substrate_y[x];
        int sub_i = (int)floorf(sub_y);

        /* Smooth horizontally interpolated duckweed surface shade */
        float shade = sample_surface_shade(s, (float)x);

        for (int y = 0; y < TANK_H; y++) {
            if (y < wl_i) {
                /* Above-water air space behind glass: cool indigo at night, warm peach at dawn/dusk */
                float fy = (float)y / (float)WATERLINE_Y;
                float ar = (12.0f + 24.0f * L) + 34.0f * warm * (0.4f + 0.6f * fy) - 4.0f * night;
                float ag = (16.0f + 30.0f * L) + 18.0f * warm * (0.4f + 0.6f * fy) - 2.0f * night;
                float ab = (22.0f + 34.0f * L) + 6.0f * night;
                fb[y * TANK_W + x] = rgb((int)(ar * (0.78f + 0.22f * fy)),
                                         (int)(ag * (0.78f + 0.22f * fy)),
                                         (int)(ab * (0.78f + 0.22f * fy)));
            } else if (y < sub_i) {
                float depth = clampf((float)(y - wl_i) / fmaxf(1.0f, (float)(sub_i - wl_i)), 0.0f, 1.0f);
                float dither = (bayer4(x, y) - 0.5f) * 3.0f;

                /* Base diurnal water palette:
                 * - Night: serene deep slate-indigo (visibly legible on a dark desktop)
                 * - Dawn/dusk: warm amber-teal upper water
                 * - Day: crisp cool teal (winter) to lush sunlit aqua (summer) */
                float top_r = 12.0f + 38.0f * L + 28.0f * warm - 4.0f * night;
                float top_g = 30.0f + 86.0f * L + 14.0f * warm - 8.0f * night + 6.0f * (stemp - 0.5f);
                float top_b = 46.0f + 78.0f * L - 10.0f * warm + 12.0f * night - 4.0f * (stemp - 0.5f);

                float bot_r = 8.0f  + 14.0f * L + 6.0f * warm - 2.0f * night;
                float bot_g = 16.0f + 36.0f * L + 3.0f * warm - 4.0f * night + 3.0f * (stemp - 0.5f);
                float bot_b = 26.0f + 38.0f * L - 3.0f * warm + 6.0f * night;

                float r = top_r + (bot_r - top_r) * powf(depth, 0.85f);
                float g = top_g + (bot_g - top_g) * powf(depth, 0.85f);
                float b = top_b + (bot_b - top_b) * powf(depth, 0.85f);

                /* Angled underwater sunbeams sweeping across the tank with solar hour angle */
                float ray_x = (float)x + (float)(y - wl_i) * slant;
                float ray_open = 1.0f - sample_surface_shade(s, ray_x);
                float wave1 = 0.5f + 0.5f * sinf(ray_x * 0.075f + t * 0.35f);
                float wave2 = 0.5f + 0.5f * sinf(ray_x * 0.16f - t * 0.22f + 1.4f);
                float day_beam = (1.0f - 0.78f * night);
                float shaft = powf(wave1 * 0.65f + wave2 * 0.35f, 2.2f)
                            * ray_open * (1.0f - depth * 0.82f) * L * day_beam;

                /* Subtle caustic ripple right below surface (golden at twilight, silver at night) */
                float caustic = (depth < 0.16f)
                    ? (1.0f - depth / 0.16f)
                      * powf(0.5f + 0.5f * sinf((float)x * 0.19f + t * 1.4f), 3.0f)
                      * (0.28f * night + L * (1.0f - 0.6f * night)) * (1.0f - shade)
                    : 0.0f;

                r += shaft * (18.0f + 26.0f * warm) + caustic * (22.0f + 24.0f * warm);
                g += shaft * (32.0f + 10.0f * warm) + caustic * (32.0f + 10.0f * warm);
                b += shaft * (26.0f - 12.0f * warm + 10.0f * night) + caustic * (30.0f - 8.0f * warm + 14.0f * night);

                /* Green-water phytoplankton turbidity tint */
                float alg = sample_water_algae(s, x, y);
                float alg_vis = clampf((alg - 0.06f) * 1.35f, 0.0f, 0.65f);
                r = r * (1.0f - alg_vis * 0.35f) + 52.0f * alg_vis * L;
                g = g * (1.0f - alg_vis * 0.15f) + 92.0f * alg_vis * L;
                b = b * (1.0f - alg_vis * 0.45f) + 34.0f * alg_vis * L;

                /* Soft ambient darkness directly under thick duckweed */
                float under_shade = 1.0f - shade * 0.20f * (1.0f - depth * 0.6f);
                r *= under_shade;
                g *= under_shade;
                b *= under_shade;

                fb[y * TANK_W + x] = rgb((int)(r + dither), (int)(g + dither), (int)(b + dither));
            }
        }
    }
}

/* --- 2. Rooted aquatic plants (leaves + stems + pale roots in substrate later) --- */
static void render_plants(uint32_t *fb, const Sim *s) {
    float L = clampf(s->ambient_light, 0.20f, 1.0f);
    float t = (float)s->sim_time;

    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active) continue;

        float base_y = sim_substrate_y_at(s, p->x);
        int segs = (int)p->height;
        if (segs < 4) continue;

        /* Color shifts slightly warmer/olive when health dips */
        float h = p->health;
        int dark_r = (int)((20 + (1.0f - h) * 32) * (0.45f + 0.55f * L));
        int dark_g = (int)((64 + (p->variant * 6)) * (0.45f + 0.55f * L));
        int dark_b = (int)((34 + (p->kind == PLANT_VAL ? 8 : 0)) * (0.45f + 0.55f * L));

        int mid_r  = (int)((36 + (1.0f - h) * 44) * (0.48f + 0.52f * L));
        int mid_g  = (int)((108 + (p->variant * 8)) * (0.48f + 0.52f * L));
        int mid_b  = (int)((46 + (p->kind == PLANT_VAL ? 12 : 0)) * (0.48f + 0.52f * L));

        int hi_r   = (int)((78 + (1.0f - h) * 48) * (0.50f + 0.50f * L));
        int hi_g   = (int)((162 + (p->variant * 8)) * (0.50f + 0.50f * L));
        int hi_b   = (int)((64 + (p->kind == PLANT_VAL ? 12 : 4)) * (0.50f + 0.50f * L));

        uint32_t c_dark = rgb(dark_r, dark_g, dark_b);
        uint32_t c_mid  = rgb(mid_r, mid_g, mid_b);
        uint32_t c_hi   = rgb(hi_r, hi_g, hi_b);

        if (p->kind == PLANT_VAL) {
            /* Vallisneria: 2-3 graceful swaying ribbon blades */
            int blades = 2 + (p->variant & 1);
            for (int b = 0; b < blades; b++) {
                float b_frac = (b == 0) ? 1.0f : ((b == 1) ? 0.78f : 0.62f);
                int b_segs = (int)(p->height * b_frac);
                float bx0 = p->x + (float)(b - 1) * 2.0f;
                float curl = (b == 0 ? 1.0f : (b == 1 ? -1.1f : 0.7f));
                for (int k = 0; k < b_segs; k++) {
                    float f = (float)k / fmaxf(1.0f, (float)b_segs);
                    float sway = sinf(t * 0.95f + p->phase + f * 2.2f + b * 0.7f) * (3.8f * f * f)
                               + curl * (3.2f * f * f);
                    int px = (int)roundf(bx0 + sway);
                    int py = (int)roundf(base_y - (float)k);
                    if (py <= WATERLINE_Y + 1) break;

                    uint32_t col = (f > 0.72f) ? c_hi : ((f > 0.25f) ? c_mid : c_dark);
                    put_px(fb, px, py, col);
                    if (f < 0.75f) {
                        put_px(fb, px + 1, py, (f > 0.45f) ? c_mid : c_dark);
                    }
                }
            }
        } else {
            /* Leafy stem plant (Rotala / Elodea style) with opposite pixel leaf pairs */
            for (int k = 0; k < segs; k++) {
                float f = (float)k / fmaxf(1.0f, (float)segs);
                float sway = sinf(t * 0.85f + p->phase + f * 1.8f) * (2.6f * f * f);
                int sx = (int)roundf(p->x + sway);
                int sy = (int)roundf(base_y - (float)k);
                if (sy <= WATERLINE_Y + 1) break;

                put_px(fb, sx, sy, c_dark);

                /* Paired leaves every 4 pixels along the stem */
                if (k >= 4 && (k % 4 == 0)) {
                    int reach = (f > 0.85f) ? 2 : 4;
                    int droop = (k % 8 == 0) ? 1 : 0;
                    uint32_t lc_top = (f > 0.55f) ? c_hi : c_mid;
                    uint32_t lc_bot = (f > 0.55f) ? c_mid : c_dark;

                    for (int d = 1; d <= reach; d++) {
                        int ly = sy - 1 + (d >= 3 ? droop : 0);
                        put_px(fb, sx - d, ly, lc_top);
                        put_px(fb, sx + d, ly, lc_top);
                        if (d <= reach - 1) {
                            put_px(fb, sx - d, ly + 1, lc_bot);
                            put_px(fb, sx + d, ly + 1, lc_bot);
                        }
                    }
                }
            }
            /* Bright growing crown tip */
            float top_sway = sinf(t * 0.85f + p->phase + 1.8f) * 2.6f;
            int tx = (int)roundf(p->x + top_sway);
            int ty = (int)roundf(base_y - (float)segs);
            if (ty > WATERLINE_Y + 2) {
                put_px(fb, tx, ty, c_hi);
                put_px(fb, tx - 1, ty, c_hi);
                put_px(fb, tx + 1, ty, c_hi);
            }
        }
    }
}

/* --- 3. Stratified substrate cross-section, pebbles, roots, and detritus worms --- */
static void render_substrate_and_worms(uint32_t *fb, const Sim *s) {
    float L = clampf(s->ambient_light, 0.18f, 1.0f);
    float light_mul = 0.52f + 0.48f * L;
    float t = (float)s->sim_time;

    for (int x = 0; x < TANK_W; x++) {
        int sub_y = (int)floorf(s->substrate_y[x]);
        int strata_y = sub_y + (int)floorf(s->strata_offset[x]);
        int gx = x / GRID_CELL;
        if (gx >= GRID_W) gx = GRID_W - 1;
        int gy_top = sub_y / GRID_CELL;
        if (gy_top >= GRID_H) gy_top = GRID_H - 1;
        float det = s->grid[gy_top * GRID_W + gx].detritus;

        /* Fluffy organic detritus cap resting right on top of the sand */
        int det_thick = (det > 0.35f) ? (det > 0.85f ? 2 : 1) : 0;

        for (int y = sub_y - det_thick; y < TANK_H; y++) {
            if (y < WATERLINE_Y + 4) continue;
            uint32_t h = hash2d(x, y);
            int grain = (int)(h & 15U) - 7;

            if (y < sub_y) {
                /* Settled detritus fluff */
                if ((h & 3U) != 0) {
                    int r = (int)((64 + grain) * light_mul);
                    int g = (int)((52 + grain) * light_mul);
                    int b = (int)((36 + grain) * light_mul);
                    put_px(fb, x, y, rgb(r, g, b));
                }
            } else if (y == sub_y) {
                /* Lit top edge of sand bed */
                int r = (int)((128 + grain) * light_mul);
                int g = (int)((108 + grain) * light_mul);
                int b = (int)((78 + grain) * light_mul);
                put_px(fb, x, y, rgb(r, g, b));
            } else if (y < strata_y) {
                /* Upper warm river sand / fine gravel cap */
                float f = (float)(y - sub_y) / fmaxf(1.0f, (float)(strata_y - sub_y));
                int speck = ((h & 31U) == 0) ? 18 : (((h & 31U) == 1) ? -18 : 0);
                int r = (int)((110 - 24 * f + grain + speck) * light_mul);
                int g = (int)((92 - 22 * f + grain + speck) * light_mul);
                int b = (int)((66 - 18 * f + grain + speck) * light_mul);
                put_px(fb, x, y, rgb(r, g, b));
            } else {
                /* Lower Walstad dark organic soil layer against the front glass */
                float f = clampf((float)(y - strata_y) / fmaxf(1.0f, (float)(TANK_H - strata_y)), 0.0f, 1.0f);
                int speck = ((h & 23U) == 0) ? 14 : 0;
                int r = (int)((58 - 18 * f + grain * 0.7f + speck) * light_mul);
                int g = (int)((44 - 14 * f + grain * 0.6f + speck) * light_mul);
                int b = (int)((32 - 10 * f + grain * 0.5f + speck) * light_mul);
                put_px(fb, x, y, rgb(r, g, b));
            }
        }
    }

    /* Smooth river pebbles embedded in substrate */
    for (int i = 0; i < MAX_PEBBLES; i++) {
        const Pebble *pb = &s->pebbles[i];
        int minx = (int)floorf(pb->x - pb->rx);
        int maxx = (int)ceilf(pb->x + pb->rx);
        int miny = (int)floorf(pb->y - pb->ry);
        int maxy = (int)ceilf(pb->y + pb->ry);

        int base = 74 + pb->shade * 16;
        for (int py = miny; py <= maxy; py++) {
            for (int px = minx; px <= maxx; px++) {
                float dx = ((float)px - pb->x) / pb->rx;
                float dy = ((float)py - pb->y) / pb->ry;
                if (dx * dx + dy * dy <= 1.0f) {
                    float shade = (dy < -0.25f) ? 1.18f : ((dy > 0.35f) ? 0.72f : 1.0f);
                    int r = (int)((base + 6) * shade * light_mul);
                    int g = (int)((base + 2) * shade * light_mul);
                    int b = (int)((base - 4) * shade * light_mul);
                    put_px(fb, px, py, rgb(r, g, b));
                }
            }
        }
    }

    /* Pale winding plant roots pressed visibly against the front glass */
    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active) continue;
        int sx = (int)roundf(p->x);
        int sy = (int)roundf(sim_substrate_y_at(s, p->x));
        int depth = (int)p->root_depth;
        int branches = 2 + (p->variant & 1);
        for (int b = 0; b < branches; b++) {
            int cx = sx + (b - 1);
            int cy = sy + 1;
            int bias = (b == 0) ? -1 : ((b == 1) ? 1 : 0);
            for (int k = 0; k < depth; k++) {
                if (cy >= TANK_H - 1) break;
                float fade = 0.52f * (1.0f - 0.45f * ((float)k / fmaxf(1.0f, (float)depth)));
                blend_px(fb, cx, cy,
                         (int)(182 * light_mul),
                         (int)(168 * light_mul),
                         (int)(128 * light_mul), fade);
                uint32_t rh = hash2d(i * 19 + b * 7, k);
                if ((rh & 3U) == 0) {
                    cx += bias;
                } else if ((rh & 7U) == 5) {
                    cx += ((rh & 8U) ? 1 : -1);
                }
                if ((rh & 7U) == 3 && k > 2) {
                    /* Tiny root hair side-branch */
                    blend_px(fb, cx + (bias ? bias : 1), cy,
                             (int)(168 * light_mul), (int)(154 * light_mul), (int)(116 * light_mul),
                             fade * 0.65f);
                }
                cy++;
            }
        }
    }

    /* Cleanup crew: detritus worms wriggling inside substrate & poking tails into water */
    for (int i = 0; i < MAX_WORMS; i++) {
        const Worm *w = &s->worms[i];
        if (!w->active) continue;

        float sy = sim_substrate_y_at(s, w->x);
        int segs = (int)w->length;
        int wr = (int)(198 * light_mul);
        int wg = (int)(108 * light_mul);
        int wb = (int)(106 * light_mul);

        /* Head buried in substrate, tail emerges upward */
        float base_y = sy + (1.0f - w->emerge) * (w->length * 0.7f) + 2.0f;
        for (int k = 0; k < segs; k++) {
            float f = (float)k / fmaxf(1.0f, (float)segs);
            float wiggle = sinf(t * (2.5f + w->speed) + w->phase - f * 4.2f) * (1.4f + 1.1f * f);
            int wx = (int)roundf(w->x + wiggle);
            int wy = (int)roundf(base_y - (float)k);
            if (wy < WATERLINE_Y + 4 || wy >= TANK_H - 1) continue;
            float alpha = (wy > (int)sy) ? 0.72f : 0.92f;
            blend_px(fb, wx, wy, wr, wg, wb, alpha);
        }
    }
}

/* --- 4. Water-column organisms: motes, bubbles, microfauna, shrimp, hydra --- */
static void render_water_life(uint32_t *fb, const Sim *s) {
    float L = clampf(s->ambient_light, 0.20f, 1.0f);
    float light_mul = 0.50f + 0.50f * L;
    float t = (float)s->sim_time;

    /* Drifting organic motes */
    for (int i = 0; i < MAX_MOTES; i++) {
        const Mote *m = &s->motes[i];
        if (!m->active) continue;
        blend_px(fb, (int)m->x, (int)m->y,
                 (int)(160 * light_mul), (int)(178 * light_mul), (int)(152 * light_mul),
                 m->alpha * 0.45f);
    }

    /* Hydra polyps anchored on plant stems / glass */
    for (int i = 0; i < MAX_HYDRA; i++) {
        const Hydra *h = &s->hydra[i];
        if (!h->active) continue;

        float ang = h->angle + 0.25f * sinf(t * 1.1f + h->phase);
        float tip_x = h->x + cosf(ang) * h->length;
        float tip_y = h->y + sinf(ang) * h->length;

        int hr = (int)((132 + 55 * h->digest_flash) * light_mul);
        int hg = (int)((204 + 35 * h->digest_flash) * light_mul);
        int hb = (int)((140 + 20 * h->digest_flash) * light_mul);

        /* Slender translucent polyp column */
        draw_line_blend(fb, (int)roundf(h->x), (int)roundf(h->y),
                        (int)roundf(tip_x), (int)roundf(tip_y), hr, hg, hb, 0.85f);

        /* 5 delicate waving tentacles fanning from the oral end */
        for (int k = -2; k <= 2; k++) {
            float tang = ang + (float)k * 0.42f + 0.22f * sinf(t * 2.1f + h->phase + (float)k);
            float tlen = 3.2f + (k == 0 ? 1.2f : 0.4f);
            int tx = (int)roundf(tip_x + cosf(tang) * tlen);
            int ty = (int)roundf(tip_y + sinf(tang) * tlen);
            draw_line_blend(fb, (int)roundf(tip_x), (int)roundf(tip_y),
                            tx, ty, hr + 20, hg + 20, hb + 20, 0.65f);
        }
    }

    /* Microfauna (ostracods & copepods) */
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        const Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;
        int mx = (int)roundf(m->x);
        int my = (int)roundf(m->y);
        if (m->kind == MICRO_OSTRACOD) {
            /* Tiny cream-amber bean-shaped seed shrimp */
            blend_px(fb, mx, my, (int)(228 * light_mul), (int)(214 * light_mul), (int)(168 * light_mul), 0.90f);
            blend_px(fb, mx + 1, my, (int)(192 * light_mul), (int)(178 * light_mul), (int)(136 * light_mul), 0.65f);
        } else {
            /* Tiny pale-cyan darting copepod */
            int dir = (m->vx >= 0.0f) ? 1 : -1;
            blend_px(fb, mx, my, (int)(212 * light_mul), (int)(242 * light_mul), (int)(236 * light_mul), 0.92f);
            blend_px(fb, mx - dir, my, (int)(168 * light_mul), (int)(212 * light_mul), (int)(206 * light_mul), 0.55f);
        }
    }

    /* Dwarf shrimp (Neocaridina-style pixel sprites) */
    for (int i = 0; i < MAX_SHRIMP; i++) {
        const Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;
        int x = (int)roundf(sh->x);
        int y = (int)roundf(sh->y);
        int f = sh->facing;

        int br, bg, bb;
        if (sh->tint == 0) {        /* Translucent wild-type olive-cream */
            br = 186; bg = 192; bb = 166;
        } else if (sh->tint == 1) { /* Warm honey-amber */
            br = 224; bg = 152; bb = 88;
        } else {                    /* Soft cherry-red */
            br = 220; bg = 88;  bb = 84;
        }
        br = (int)(br * light_mul);
        bg = (int)(bg * light_mul);
        bb = (int)(bb * light_mul);

        /* Curved segmented carapace & abdomen */
        blend_px(fb, x + f * 2, y - 1, br, bg, bb, 0.92f); /* head */
        blend_px(fb, x + f * 1, y - 1, br + 15, bg + 12, bb + 10, 0.95f); /* thorax */
        blend_px(fb, x,         y - 1, br, bg, bb, 0.92f);
        blend_px(fb, x - f * 1, y - 1, br - 10, bg - 10, bb - 10, 0.88f);
        blend_px(fb, x - f * 2, y,     br - 15, bg - 15, bb - 15, 0.85f); /* tail bend */
        blend_px(fb, x - f * 3, y + 1, br - 20, bg - 20, bb - 20, 0.72f); /* tail fan */
        blend_px(fb, x - f * 3, y,     br - 20, bg - 20, bb - 20, 0.55f);

        /* Tiny dark eye */
        put_px(fb, x + f * 2, y - 2, rgb(18, 22, 24));

        /* Delicate animated legs / swimmerets */
        int kick = ((int)sh->anim_phase) & 1;
        blend_px(fb, x + f * 1, y + kick, br, bg, bb, 0.65f);
        blend_px(fb, x,         y + (1 - kick), br, bg, bb, 0.65f);
        blend_px(fb, x - f * 1, y + kick, br, bg, bb, 0.55f);

        /* Long sweeping antennae */
        int ant_y = y - 2 - (kick ? 0 : 1);
        blend_px(fb, x + f * 3, y - 2, 220, 224, 212, 0.50f);
        blend_px(fb, x + f * 4, ant_y, 220, 224, 212, 0.35f);
        blend_px(fb, x + f * 5, ant_y, 220, 224, 212, 0.22f);
    }

    /* Rising O2 pearling bubbles */
    for (int i = 0; i < MAX_BUBBLES; i++) {
        const Bubble *b = &s->bubbles[i];
        if (!b->active) continue;
        int bx = (int)roundf(b->x);
        int by = (int)roundf(b->y);
        blend_px(fb, bx, by, 210, 248, 255, 0.78f);
        if (b->radius > 1.0f) {
            blend_px(fb, bx + 1, by, 140, 215, 232, 0.42f);
            blend_px(fb, bx, by + 1, 120, 196, 214, 0.38f);
            blend_px(fb, bx + 1, by + 1, 170, 230, 242, 0.45f);
        }
    }
}

/* --- 5. Waterline meniscus & floating duckweed --- */
static void render_surface_and_duckweed(uint32_t *fb, const Sim *s, const LightState *ls) {
    float L = clampf(s->ambient_light, 0.14f, 1.0f);
    float warm = ls ? ls->twilight_warmth : 0.0f;
    float night = ls ? ls->night_factor : 0.0f;
    float light_mul = 0.48f + 0.52f * L;
    float t = (float)s->sim_time;

    /* Specular water surface meniscus (golden at dawn/dusk, silvery moonlit at night) */
    for (int x = 0; x < TANK_W; x++) {
        int wl = (int)floorf(waterline_at(s, x));
        float glint = 0.5f + 0.5f * sinf((float)x * 0.08f + t * 1.1f);
        blend_px(fb, x, wl,
                 (int)(135 + 75 * L * glint + 65 * warm + 28 * night * glint),
                 (int)(185 + 55 * L * glint + 25 * warm + 34 * night * glint),
                 (int)(205 + 42 * L * glint - 35 * warm + 42 * night * glint),
                 0.62f);
        blend_px(fb, x, wl + 1,
                 (int)(64 + 55 * L + 35 * warm),
                 (int)(122 + 68 * L + 16 * warm),
                 (int)(142 + 56 * L - 18 * warm + 18 * night),
                 0.40f);
    }

    /* Floating duckweed fronds with tiny hanging hair-roots */
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        const Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;
        int x = (int)roundf(d->x);
        int wl = (int)floorf(waterline_at(s, x));

        /* Delicate pale-green hanging roots */
        int rlen = (int)d->root_len;
        for (int k = 1; k <= rlen; k++) {
            float sway = sinf(t * 1.1f + d->phase + (float)k * 0.35f) * 0.7f;
            blend_px(fb, (int)roundf((float)x + sway), wl + k,
                     (int)(120 * light_mul), (int)(155 * light_mul), (int)(92 * light_mul),
                     0.42f * (1.0f - (float)k / (float)(rlen + 2)));
        }

        /* Bright lime-green surface fronds */
        int rad = (int)roundf(d->size);
        for (int dx = -rad; dx <= rad; dx++) {
            int fx = x + dx;
            int fy = (int)floorf(waterline_at(s, fx));
            int hi = (dx == 0) ? 26 : 0;
            put_px(fb, fx, fy, rgb((int)((72 + hi) * light_mul),
                                   (int)((156 + hi) * light_mul),
                                   (int)((54 + hi / 2) * light_mul)));
            if (dx > -rad && dx < rad) {
                put_px(fb, fx, fy - 1, rgb((int)((96 + hi) * light_mul),
                                           (int)((182 + hi) * light_mul),
                                           (int)((66 + hi / 2) * light_mul)));
            }
        }
    }
}

/* --- 6. Front glass pane: biofilm patina (with snail trails!), eggs, snails, sheen --- */
static void render_glass_pane(uint32_t *fb, const Sim *s, bool boost_biofilm) {
    float L = clampf(s->ambient_light, 0.18f, 1.0f);
    float light_mul = 0.50f + 0.50f * L;

    /* Glass algae / biofilm layer — grazed trails by snails appear noticeably clearer */
    for (int y = WATERLINE_Y + 1; y < TANK_H; y++) {
        for (int x = 0; x < TANK_W; x++) {
            if ((float)y > s->substrate_y[x] + 1.0f) continue;
            float bf = sample_biofilm(s, (float)x, (float)y);
            if (bf < 0.04f) continue;

            float strength = boost_biofilm ? clampf(bf * 1.4f, 0.0f, 0.85f)
                                           : clampf((bf - 0.04f) * 0.48f, 0.0f, 0.42f);

            /* Subtle pixel-dithered moss/olive patina so snail trails stand out crisply */
            float d = bayer4(x, y);
            if (bf > 0.12f && d < strength * 1.35f) {
                blend_px(fb, x, y,
                         (int)(96 * light_mul),
                         (int)(134 * light_mul),
                         (int)(64 * light_mul),
                         strength * 0.88f);
            } else {
                blend_px(fb, x, y,
                         (int)(84 * light_mul),
                         (int)(120 * light_mul),
                         (int)(58 * light_mul),
                         strength * 0.40f);
            }
        }
    }

    /* Translucent snail egg clutches stuck on the front glass */
    for (int i = 0; i < MAX_EGGS; i++) {
        const EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        int ex = (int)roundf(e->x);
        int ey = (int)roundf(e->y);
        /* Tiny jelly halo */
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                blend_px(fb, ex + dx, ey + dy, 210, 232, 224, 0.28f);
            }
        }
        /* Individual tiny pearly eggs */
        const int off[4][2] = {{0,0}, {1,0}, {0,1}, {-1,1}};
        for (uint8_t k = 0; k < e->count && k < 4; k++) {
            blend_px(fb, ex + off[k][0], ey + off[k][1], 240, 244, 216, 0.82f);
        }
    }

    /* Snails crawling on the front glass pane */
    for (int i = 0; i < MAX_SNAILS; i++) {
        const Snail *sn = &s->snails[i];
        if (!sn->active) continue;

        int sx = (int)roundf(sn->x);
        int sy = (int)roundf(sn->y);
        float hx = cosf(sn->heading);
        float hy = sinf(sn->heading);

        int sh_r, sh_g, sh_b;
        if (sn->shell_tint == 0) {        /* Classic amber-brown bladder snail */
            sh_r = 152; sh_g = 104; sh_b = 58;
        } else if (sn->shell_tint == 1) { /* Warm chestnut ramshorn */
            sh_r = 166; sh_g = 86;  sh_b = 54;
        } else {                          /* Golden olive-tan */
            sh_r = 148; sh_g = 122; sh_b = 68;
        }
        sh_r = (int)(sh_r * light_mul);
        sh_g = (int)(sh_g * light_mul);
        sh_b = (int)(sh_b * light_mul);

        int ft_r = (int)(206 * light_mul);
        int ft_g = (int)(190 * light_mul);
        int ft_b = (int)(152 * light_mul);

        /* Soft oval snail foot pressed against the front glass */
        int fx = (int)roundf(sn->x + hx * 1.2f);
        int fy = (int)roundf(sn->y + hy * 1.2f);
        blend_px(fb, fx, fy, ft_r, ft_g, ft_b, 0.88f);
        blend_px(fb, sx, sy, ft_r, ft_g, ft_b, 0.85f);

        /* Two tiny sensory antennae reaching ahead */
        float px_perp = -hy;
        float py_perp = hx;
        blend_px(fb, (int)roundf(sn->x + hx * 2.6f + px_perp * 1.1f),
                     (int)roundf(sn->y + hy * 2.6f + py_perp * 1.1f),
                     ft_r, ft_g, ft_b, 0.70f);
        blend_px(fb, (int)roundf(sn->x + hx * 2.6f - px_perp * 1.1f),
                     (int)roundf(sn->y + hy * 2.6f - py_perp * 1.1f),
                     ft_r, ft_g, ft_b, 0.70f);

        /* Spiral shell behind/over the foot */
        int cx = (int)roundf(sn->x - hx * 1.0f);
        int cy = (int)roundf(sn->y - hy * 1.0f);
        int rad = (sn->size > 1.05f) ? 2 : 1;
        for (int dy = -rad; dy <= rad; dy++) {
            for (int dx = -rad; dx <= rad; dx++) {
                int d2 = dx * dx + dy * dy;
                if (d2 <= rad * rad + 1) {
                    int mod = (dx == -rad || dy == -rad) ? 26 : ((dx == rad || dy == rad) ? -28 : 0);
                    put_px(fb, cx + dx, cy + dy, rgb(sh_r + mod, sh_g + mod, sh_b + mod));
                }
            }
        }
        /* Tiny spiral center highlight */
        put_px(fb, cx, cy, rgb(sh_r + 36, sh_g + 28, sh_b + 16));
    }

    /* Subtle glass-pane diagonal reflection streaks & thin aquarium bezel */
    for (int y = 0; y < TANK_H; y++) {
        for (int x = 0; x < TANK_W; x++) {
            /* Two delicate angled glass reflections in upper-left & upper-right */
            int d1 = x + y;
            if ((d1 >= 44 && d1 <= 52 && y < 78) || (d1 >= 60 && d1 <= 63 && y < 58)) {
                blend_px(fb, x, y, 225, 245, 252, 0.045f * (0.4f + 0.6f * L));
            }
            /* Very gentle glass edge vignette on extreme 2px frame */
            if (x == 0 || x == TANK_W - 1 || y == 0 || y == TANK_H - 1) {
                blend_px(fb, x, y, 8, 14, 18, 0.55f);
            } else if (x == 1 || x == TANK_W - 2 || y == 1 || y == TANK_H - 2) {
                blend_px(fb, x, y, 170, 210, 220, 0.09f);
            }
        }
    }
}

/* --- 7. Minimal 3x5 pixel font (MSB=row0 col0 ... LSB=row4 col2) --- */
#define G35(r0, r1, r2, r3, r4) \
    (uint16_t)(((r0) << 12) | ((r1) << 9) | ((r2) << 6) | ((r3) << 3) | (r4))

static uint16_t glyph_3x5(char ch) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    switch (ch) {
        case '0': return G35(7, 5, 5, 5, 7);
        case '1': return G35(2, 6, 2, 2, 7);
        case '2': return G35(7, 1, 7, 4, 7);
        case '3': return G35(7, 1, 7, 1, 7);
        case '4': return G35(5, 5, 7, 1, 1);
        case '5': return G35(7, 4, 7, 1, 7);
        case '6': return G35(7, 4, 7, 5, 7);
        case '7': return G35(7, 1, 2, 2, 2);
        case '8': return G35(7, 5, 7, 5, 7);
        case '9': return G35(7, 5, 7, 1, 7);
        case 'A': return G35(2, 5, 7, 5, 5);
        case 'B': return G35(6, 5, 6, 5, 6);
        case 'C': return G35(7, 4, 4, 4, 7);
        case 'D': return G35(6, 5, 5, 5, 6);
        case 'E': return G35(7, 4, 6, 4, 7);
        case 'F': return G35(7, 4, 6, 4, 4);
        case 'G': return G35(7, 4, 5, 5, 7);
        case 'H': return G35(5, 5, 7, 5, 5);
        case 'I': return G35(7, 2, 2, 2, 7);
        case 'J': return G35(1, 1, 1, 5, 7);
        case 'K': return G35(5, 5, 6, 5, 5);
        case 'L': return G35(4, 4, 4, 4, 7);
        case 'M': return G35(5, 7, 5, 5, 5);
        case 'N': return G35(7, 5, 5, 5, 5);
        case 'O': return G35(2, 5, 5, 5, 2);
        case 'P': return G35(6, 5, 6, 4, 4);
        case 'Q': return G35(2, 5, 5, 7, 3);
        case 'R': return G35(6, 5, 6, 5, 5);
        case 'S': return G35(7, 4, 7, 1, 7);
        case 'T': return G35(7, 2, 2, 2, 2);
        case 'U': return G35(5, 5, 5, 5, 7);
        case 'V': return G35(5, 5, 5, 5, 2);
        case 'W': return G35(5, 5, 5, 7, 5);
        case 'X': return G35(5, 5, 2, 5, 5);
        case 'Y': return G35(5, 5, 2, 2, 2);
        case 'Z': return G35(7, 1, 2, 4, 7);
        case ':': return G35(0, 2, 0, 2, 0);
        case '.': return G35(0, 0, 0, 0, 2);
        case '%': return G35(5, 1, 2, 4, 5);
        case '-': return G35(0, 0, 7, 0, 0);
        case '+': return G35(0, 2, 7, 2, 0);
        case ',': return G35(0, 0, 0, 2, 4);
        case '/': return G35(1, 1, 2, 4, 4);
        case '[': return G35(6, 4, 4, 4, 6);
        case ']': return G35(3, 1, 1, 1, 3);
        case ' ': default: return 0;
    }
}

static void draw_text(uint32_t *fb, int x, int y, const char *str, uint32_t col) {
    int cx = x;
    for (const char *p = str; *p; p++) {
        uint16_t bits = glyph_3x5(*p);
        for (int row = 0; row < 5; row++) {
            for (int col_i = 0; col_i < 3; col_i++) {
                int bit = 14 - (row * 3 + col_i);
                if (bits & (1U << bit)) {
                    put_px(fb, cx + col_i, y + row, col);
                }
            }
        }
        cx += 4;
    }
}

static void render_hud(uint32_t *fb, const Sim *s, const BrightnessSensor *bs,
                       const LightState *ls, const RenderOptions *opt) {
    /* Translucent dark panel in upper-left */
    for (int y = 4; y < 32; y++) {
        for (int x = 4; x < 316; x++) {
            blend_px(fb, x, y, 8, 16, 20, 0.68f);
        }
    }

    char line1[96];
    char line2[96];
    char line3[96];

    const char *src_tag = (bs && bs->override_enabled) ? "MAN"
                        : ((bs && bs->has_sensor) ? "BL+S" : "SUN");

    snprintf(line1, sizeof(line1),
             "LGT:%3d%%[%s] O2:%3d%% NUTR:%2d DETR:%2d BIOF:%2d ALGA:%2d",
             (int)roundf(s->ambient_light * 100.0f), src_tag,
             (int)roundf(s->stats.avg_o2 * 100.0f),
             (int)roundf(s->stats.avg_nutrients * 100.0f),
             (int)roundf(s->stats.avg_detritus * 100.0f),
             (int)roundf(s->stats.avg_biofilm * 100.0f),
             (int)roundf(s->stats.avg_water_algae * 100.0f));

    snprintf(line2, sizeof(line2),
             "PLT:%2d DW:%2d WRM:%2d SNL:%2d EGG:%2d SHR:%2d MIC:%2d HYD:%2d",
             s->stats.plants, s->stats.duckweed, s->stats.worms,
             s->stats.snails, s->stats.eggs, s->stats.shrimp,
             s->stats.microfauna, s->stats.hydra);

    if (ls) {
        int hh = (int)floorf(ls->hour_of_day);
        int mm = (int)floorf((ls->hour_of_day - (float)hh) * 60.0f);
        snprintf(line3, sizeof(line3),
                 "%s %02d %02d:%02d SUN:%3d%% SPD:%.0fX%s [H]HUD [,.]HR [S]MO [C]NOW",
                 light_month_abbrev(ls->month), ls->day_of_month, hh, mm,
                 (int)roundf(ls->solar_irradiance * 100.0f),
                 opt ? opt->sim_speed : 1.0f,
                 (opt && opt->paused) ? " P" : "");
    } else {
        snprintf(line3, sizeof(line3),
                 "SPD:%.0fX%s  [H]HUD [SPC]PAUSE [1-4]SPD [L]AUTO",
                 opt ? opt->sim_speed : 1.0f,
                 (opt && opt->paused) ? " PAUSED" : "");
    }

    draw_text(fb, 8,  7,  line1, rgb(186, 238, 224));
    draw_text(fb, 8,  15, line2, rgb(224, 236, 176));
    draw_text(fb, 8,  23, line3, rgb(156, 188, 198));
}

void render_tank(uint32_t *fb, const Sim *s, const BrightnessSensor *bs,
                 const LightState *ls, const RenderOptions *opt) {
    render_water_and_air(fb, s, ls);
    render_plants(fb, s);
    render_substrate_and_worms(fb, s);
    render_water_life(fb, s);
    render_surface_and_duckweed(fb, s, ls);
    render_glass_pane(fb, s, opt && opt->boost_biofilm);
    if (opt && opt->show_hud) {
        render_hud(fb, s, bs, ls, opt);
    }
}

bool render_save_ppm(const char *path, const uint32_t *fb, int w, int h, int scale) {
    if (scale < 1) scale = 1;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w * scale, h * scale);
    for (int y = 0; y < h; y++) {
        for (int sy = 0; sy < scale; sy++) {
            for (int x = 0; x < w; x++) {
                uint32_t p = fb[y * w + x];
                unsigned char px[3] = {
                    (unsigned char)((p >> 16) & 0xFF),
                    (unsigned char)((p >> 8)  & 0xFF),
                    (unsigned char)(p & 0xFF)
                };
                for (int sx = 0; sx < scale; sx++) {
                    fwrite(px, 1, 3, f);
                }
            }
        }
    }
    fclose(f);
    return true;
}
