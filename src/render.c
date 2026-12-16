#include "render.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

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

static inline void put_px(uint32_t *fb, int w, int h, int x, int y, uint32_t c) {
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    fb[y * w + x] = c;
}

static inline void blend_px(uint32_t *fb, int w, int h, int x, int y, int r, int g, int b, float a) {
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    fb[y * w + x] = blend_pixel(fb[y * w + x], r, g, b, a);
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

static void draw_line_blend(uint32_t *fb, int w, int h,
                            int x0, int y0, int x1, int y1,
                            int r, int g, int b, float a) {
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int sx = (x0 < x1) ? 1 : -1;
    int dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        blend_px(fb, w, h, x0, y0, r, g, b, a);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static float waterline_at(const Sim *s, int x) {
    float t = (float)s->sim_time;
    float ag = s->env_agitation;
    float amp1 = 0.85f + 0.75f * ag;
    float amp2 = 0.45f + 0.40f * ag;
    float spd  = 1.0f  + 0.55f * ag;
    return (float)s->waterline_y
         + amp1 * sinf((float)x * 0.055f + t * 1.15f * spd)
         + amp2 * sinf((float)x * 0.13f  - t * 0.72f * spd);
}

static float sample_surface_shade(const Sim *s, float x) {
    float fx = x / (float)GRID_CELL - 0.5f;
    int x0 = (int)floorf(fx);
    float tx = fx - (float)x0;
    int x1 = x0 + 1;
    if (x0 < 0) x0 = 0; else if (x0 >= s->grid_w) x0 = s->grid_w - 1;
    if (x1 < 0) x1 = 0; else if (x1 >= s->grid_w) x1 = s->grid_w - 1;
    return s->surface_shade[x0] * (1.0f - tx) + s->surface_shade[x1] * tx;
}

/* Precomputed depth^0.85 lookup table (eliminates per-pixel powf) */
static float g_depth_pow_lut[257];
static bool  g_depth_pow_ready = false;

static void ensure_depth_pow_lut(void) {
    if (g_depth_pow_ready) return;
    for (int i = 0; i <= 256; i++) {
        g_depth_pow_lut[i] = powf((float)i / 256.0f, 0.85f);
    }
    g_depth_pow_ready = true;
}

/* --- 1. Air gap, water column gradient, and diurnal/seasonal light shafts --- */
static void render_water_and_air(uint32_t *fb, const Sim *s, const LightState *ls,
                                 const RenderOptions *opt) {
    ensure_depth_pow_lut();

    int W = s->width, H = s->height;
    float L = clampf(s->ambient_light, 0.08f, 1.0f);
    float slant = ls ? ls->sun_slant : -0.28f;
    float warm  = ls ? ls->twilight_warmth : 0.0f;
    float night = ls ? ls->night_factor : 0.0f;
    float stemp = ls ? ls->season_temp : 0.5f;
    float cloud = ls ? ls->cloud_cover : s->weather_cloud;
    float t = (float)s->sim_time;

    /* Per-column precomputation (waterline, substrate, shade, caustic horizontal wave) */
    int   wl_arr[MAX_TANK_W];
    int   sub_arr[MAX_TANK_W];
    float inv_h_arr[MAX_TANK_W];
    float shade_arr[MAX_TANK_W];
    float caustic_x[MAX_TANK_W];

    float caustic_amp = (0.28f * night + L * (1.0f - 0.6f * night) * (1.0f - 0.5f * cloud));
    int min_wl = H, max_sub = 0;
    for (int x = 0; x < W; x++) {
        int wli = (int)floorf(waterline_at(s, x));
        int subi = (int)floorf(s->substrate_y[x]);
        if (wli < min_wl) min_wl = wli;
        if (subi > max_sub) max_sub = subi;
        wl_arr[x] = wli;
        sub_arr[x] = subi;
        inv_h_arr[x] = 1.0f / fmaxf(1.0f, (float)(subi - wli));
        float sh = sample_surface_shade(s, (float)x);
        shade_arr[x] = sh;
        float cw = 0.5f + 0.5f * sinf((float)x * 0.19f + t * 1.4f);
        caustic_x[x] = (cw * cw * cw) * caustic_amp * (1.0f - sh);
    }
    if (max_sub > H) max_sub = H;

    /* Precompute 1D slanted light-shaft profile (replaces ~46k per-pixel sinf+powf calls) */
    float day_beam = (1.0f - 0.78f * night) * (1.0f - 0.72f * cloud) * L;
    int ray_pad = (int)ceilf(fabsf(slant) * (float)H) + 4;
    int ray_min = -ray_pad;
    int ray_len = W + 2 * ray_pad + 2;
    if (ray_len > 1400) ray_len = 1400;
    float ray_lut[1400];
    for (int idx = 0; idx < ray_len; idx++) {
        float rx = (float)(ray_min + idx);
        float w1 = 0.5f + 0.5f * sinf(rx * 0.075f + t * 0.35f);
        float w2 = 0.5f + 0.5f * sinf(rx * 0.16f - t * 0.22f + 1.4f);
        float w  = w1 * 0.65f + w2 * 0.35f;
        float ray_open = 1.0f - sample_surface_shade(s, rx);
        ray_lut[idx] = powf(w, 2.2f) * ray_open * day_beam;
    }

    /* Frame-constant palette terms */
    float inv_wl_y = 1.0f / fmaxf(1.0f, (float)s->waterline_y);
    float air_r0, air_g0, air_b0;
    float top_r, top_g, top_b;
    float bot_r, bot_g, bot_b;

    if (opt && opt->has_bg_color) {
        float lum_scale = 0.24f + 0.76f * L;
        air_r0 = (float)opt->bg_r * lum_scale - 4.0f * night;
        air_g0 = (float)opt->bg_g * lum_scale - 2.0f * night;
        air_b0 = (float)opt->bg_b * lum_scale + 6.0f * night;
    } else {
        air_r0 = 12.0f + 24.0f * L - 4.0f * night;
        air_g0 = 16.0f + 30.0f * L - 2.0f * night;
        air_b0 = 22.0f + 34.0f * L + 6.0f * night;
    }

    if (opt && opt->has_water_color) {
        float w_scale = 0.24f + 0.76f * L;
        top_r = (float)opt->water_r * w_scale + 26.0f * warm - 4.0f * night;
        top_g = (float)opt->water_g * w_scale + 13.0f * warm - 7.0f * night + 5.0f * (stemp - 0.5f);
        top_b = (float)opt->water_b * w_scale - 9.0f * warm + 11.0f * night - 3.0f * (stemp - 0.5f);

        bot_r = top_r * 0.46f;
        bot_g = top_g * 0.50f;
        bot_b = top_b * 0.54f;
    } else if (opt && opt->has_bg_color) {
        /* Optical Beer-Lambert derivation: backdrop filtered through water + gentle in-scatter */
        float br = (float)opt->bg_r;
        float bg = (float)opt->bg_g;
        float bb = (float)opt->bg_b;
        float luma = (0.299f * br + 0.587f * bg + 0.114f * bb) / 255.0f;
        float lum_scale = 0.26f + 0.74f * L;
        float scatter = (1.0f - 0.50f * luma) * L;

        top_r = br * 0.74f * lum_scale + 4.0f * scatter + 26.0f * warm - 4.0f * night;
        top_g = bg * 0.94f * lum_scale + 16.0f * scatter + 13.0f * warm - 7.0f * night + 5.0f * (stemp - 0.5f);
        top_b = bb * 0.92f * lum_scale + 18.0f * scatter - 9.0f * warm + 11.0f * night - 3.0f * (stemp - 0.5f);

        bot_r = top_r * 0.48f;
        bot_g = top_g * 0.52f;
        bot_b = top_b * 0.56f;
    } else {
        top_r = 12.0f + 38.0f * L + 28.0f * warm - 4.0f * night;
        top_g = 30.0f + 86.0f * L + 14.0f * warm - 8.0f * night + 6.0f * (stemp - 0.5f);
        top_b = 46.0f + 78.0f * L - 10.0f * warm + 12.0f * night - 4.0f * (stemp - 0.5f);

        bot_r = 8.0f  + 14.0f * L + 6.0f * warm - 2.0f * night;
        bot_g = 16.0f + 36.0f * L + 3.0f * warm - 4.0f * night + 3.0f * (stemp - 0.5f);
        bot_b = 26.0f + 38.0f * L - 3.0f * warm + 6.0f * night;
    }

    /* Subtle warm tea/amber blackwater tannin shift leached from submerged driftwood */
    float tan = clampf(s->tannin_level, 0.0f, 0.30f);
    if (tan > 0.005f) {
        float t_day = 0.40f + 0.60f * L;
        top_r += 30.0f * tan * t_day;
        top_g +=  8.0f * tan * t_day;
        top_b -= 24.0f * tan * t_day;
        bot_r += 14.0f * tan * t_day;
        bot_g +=  2.0f * tan * t_day;
        bot_b -= 16.0f * tan * t_day;
    }

    float dr_tb = bot_r - top_r;
    float dg_tb = bot_g - top_g;
    float db_tb = bot_b - top_b;

    float sh_r = 18.0f + 26.0f * warm;
    float sh_g = 32.0f + 10.0f * warm;
    float sh_b = 26.0f - 12.0f * warm + 10.0f * night;

    float ca_r = 22.0f + 24.0f * warm;
    float ca_g = 32.0f + 10.0f * warm;
    float ca_b = 30.0f - 8.0f * warm + 14.0f * night;

    float alg_r_mul = 52.0f * L;
    float alg_g_mul = 92.0f * L;
    float alg_b_mul = 34.0f * L;

    /* Row-major pass for cache-friendly sequential framebuffer writes */
    for (int y = 0; y < max_sub; y++) {
        uint32_t *row_fb = fb + y * W;
        float fy = (float)y * inv_wl_y;
        float air_scale = 0.78f + 0.22f * fy;
        uint32_t air_col = rgb(
            (int)((air_r0 + 34.0f * warm * (0.4f + 0.6f * fy)) * air_scale),
            (int)((air_g0 + 18.0f * warm * (0.4f + 0.6f * fy)) * air_scale),
            (int)(air_b0 * air_scale));

        int gy = y / GRID_CELL;
        if (gy >= s->grid_h) gy = s->grid_h - 1;
        const Cell *grid_row = s->grid + gy * s->grid_w;

        for (int x = 0; x < W; x++) {
            int wli = wl_arr[x];
            if (y < wli) {
                row_fb[x] = air_col;
            } else if (y < sub_arr[x]) {
                float depth = (float)(y - wli) * inv_h_arr[x];
                if (depth > 1.0f) depth = 1.0f;
                float dp = g_depth_pow_lut[(int)(depth * 256.0f)];

                float r = top_r + dr_tb * dp;
                float g = top_g + dg_tb * dp;
                float b = top_b + db_tb * dp;

                int ridx = x + (int)((float)(y - wli) * slant) - ray_min;
                if (ridx < 0) ridx = 0;
                else if (ridx >= ray_len) ridx = ray_len - 1;
                float shaft = ray_lut[ridx] * (1.0f - depth * 0.82f);

                float caustic = (depth < 0.16f)
                    ? (1.0f - depth * 6.25f) * caustic_x[x]
                    : 0.0f;

                r += shaft * sh_r + caustic * ca_r;
                g += shaft * sh_g + caustic * ca_g;
                b += shaft * sh_b + caustic * ca_b;

                int gx = x >> 3;
                if (gx >= s->grid_w) gx = s->grid_w - 1;
                float alg = grid_row[gx].water_algae;
                if (alg > 0.06f) {
                    float alg_vis = (alg - 0.06f) * 1.35f;
                    if (alg_vis > 0.65f) alg_vis = 0.65f;
                    r = r * (1.0f - alg_vis * 0.35f) + alg_r_mul * alg_vis;
                    g = g * (1.0f - alg_vis * 0.15f) + alg_g_mul * alg_vis;
                    b = b * (1.0f - alg_vis * 0.45f) + alg_b_mul * alg_vis;
                }

                float under_shade = 1.0f - shade_arr[x] * 0.20f * (1.0f - depth * 0.6f);
                float dither = (bayer4(x, y) - 0.5f) * 3.0f;
                row_fb[x] = rgb((int)(r * under_shade + dither),
                                (int)(g * under_shade + dither),
                                (int)(b * under_shade + dither));
            }
        }
    }
}

/* --- 2. Rooted aquatic plants & epiphytic moss (split canopy vs foreground understory) --- */
static void render_plants_layer(uint32_t *fb, const Sim *s, bool draw_understory) {
    int W = s->width, H = s->height, wl = s->waterline_y;
    float L = clampf(s->ambient_light, 0.20f, 1.0f);
    float t = (float)s->sim_time;
    float sway_mul = 1.0f + 0.35f * s->env_heat + 0.25f * s->env_agitation;

    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active) continue;
        bool understory = (p->kind == PLANT_CRYPT || p->kind == PLANT_MOSS);
        if (understory != draw_understory) continue;

        float base_y = (p->kind == PLANT_MOSS) ? sim_surface_y_at(s, p->x, NULL)
                                               : sim_substrate_y_at(s, p->x);
        int segs = (int)p->height;
        if (p->kind == PLANT_MOSS) {
            if (p->height < 2.8f) continue;
        } else if (segs < 4) {
            continue;
        }

            /* Vibrant green when healthy -> olive-gold -> warm russet-tan during senescence */
            float h = clampf(p->health, 0.10f, 1.0f);
            float sen = 1.0f - h;
            float l_dark = 0.45f + 0.55f * L;
            float l_mid  = 0.48f + 0.52f * L;
            float l_hi   = 0.50f + 0.50f * L;

            if (p->kind == PLANT_VAL) {
                uint32_t c_dark = rgb((int)((20 + sen * 68) * l_dark),
                                      (int)((64 + p->variant * 6 - sen * 12) * l_dark),
                                      (int)((42 - sen * 16) * l_dark));
                uint32_t c_mid  = rgb((int)((36 + sen * 92) * l_mid),
                                      (int)((108 + p->variant * 8 - sen * 24) * l_mid),
                                      (int)((58 - sen * 24) * l_mid));
                uint32_t c_hi   = rgb((int)((78 + sen * 86) * l_hi),
                                      (int)((162 + p->variant * 8 - sen * 42) * l_hi),
                                      (int)((76 - sen * 30) * l_hi));

                int blades = 2 + (p->variant & 1);
                for (int b = 0; b < blades; b++) {
                    float b_frac = (b == 0) ? 1.0f : ((b == 1) ? 0.78f : 0.62f);
                    int b_segs = (int)(p->height * b_frac);
                    float bx0 = p->x + (float)(b - 1) * 2.0f;
                    float curl = (b == 0 ? 1.0f : (b == 1 ? -1.1f : 0.7f));
                    for (int k = 0; k < b_segs; k++) {
                        float f = (float)k / fmaxf(1.0f, (float)b_segs);
                        float sway = sinf(t * 0.95f + p->phase + f * 2.2f + b * 0.7f) * (3.8f * sway_mul * f * f)
                                   + curl * (3.2f * f * f);
                        int px = (int)roundf(bx0 + sway);
                        int py = (int)roundf(base_y - (float)k);
                        if (py <= wl + 1) break;

                        uint32_t col = (f > 0.72f) ? c_hi : ((f > 0.25f) ? c_mid : c_dark);
                        put_px(fb, W, H, px, py, col);
                        if (f < 0.75f) {
                            put_px(fb, W, H, px + 1, py, (f > 0.45f) ? c_mid : c_dark);
                        }
                    }
                }
            } else if (p->kind == PLANT_STEM) {
                /* Sun-loving Rotala: bright lime-green lower stem, sunlit coral-rose crown blush */
                float dark_r = (24 + sen * 66) * l_dark;
                float dark_g = (66 + p->variant * 6 - sen * 12) * l_dark;
                float dark_b = (32 - sen * 14) * l_dark;

                float mid_r  = (42 + sen * 88) * l_mid;
                float mid_g  = (114 + p->variant * 8 - sen * 24) * l_mid;
                float mid_b  = (44 - sen * 20) * l_mid;

                float hi_r   = (86 + sen * 80) * l_hi;
                float hi_g   = (168 + p->variant * 7 - sen * 42) * l_hi;
                float hi_b   = (62 - sen * 26) * l_hi;

                uint32_t c_dark = rgb((int)dark_r, (int)dark_g, (int)dark_b);
                uint32_t c_mid  = rgb((int)mid_r, (int)mid_g, (int)mid_b);
                uint32_t c_hi   = rgb((int)hi_r, (int)hi_g, (int)hi_b);

                float blush = clampf((s->ambient_light - 0.50f) / 0.40f, 0.0f, 1.0f)
                            * clampf(1.0f - sen / 0.40f, 0.0f, 1.0f);
                float blush_hi_r  = 212.0f * l_hi;
                float blush_hi_g  = 118.0f * l_hi;
                float blush_hi_b  =  96.0f * l_hi;
                float blush_mid_r = 166.0f * l_mid;
                float blush_mid_g =  86.0f * l_mid;
                float blush_mid_b =  74.0f * l_mid;

                for (int k = 0; k < segs; k++) {
                    float f = (float)k / fmaxf(1.0f, (float)segs);
                    float sway = sinf(t * 0.85f + p->phase + f * 1.8f) * (2.6f * sway_mul * f * f);
                    int sx = (int)roundf(p->x + sway);
                    int sy = (int)roundf(base_y - (float)k);
                    if (sy <= wl + 1) break;

                    float tf = clampf((f - 0.60f) / 0.38f, 0.0f, 1.0f) * blush;
                    uint32_t stem_col = (tf > 0.25f)
                        ? rgb((int)(dark_r + (blush_mid_r * 0.70f - dark_r) * tf),
                              (int)(dark_g + (blush_mid_g * 0.70f - dark_g) * tf),
                              (int)(dark_b + (blush_mid_b * 0.70f - dark_b) * tf))
                        : c_dark;
                    put_px(fb, W, H, sx, sy, stem_col);

                    if (k >= 4 && (k % 4 == 0)) {
                        int reach = (f > 0.85f) ? 2 : 4;
                        int droop = (k % 8 == 0) ? 1 : 0;
                        uint32_t lc_top, lc_bot;
                        if (tf > 0.05f) {
                            lc_top = rgb((int)(hi_r  + (blush_hi_r  - hi_r)  * tf),
                                         (int)(hi_g  + (blush_hi_g  - hi_g)  * tf),
                                         (int)(hi_b  + (blush_hi_b  - hi_b)  * tf));
                            lc_bot = rgb((int)(mid_r + (blush_mid_r - mid_r) * tf),
                                         (int)(mid_g + (blush_mid_g - mid_g) * tf),
                                         (int)(mid_b + (blush_mid_b - mid_b) * tf));
                        } else {
                            lc_top = (f > 0.55f) ? c_hi : c_mid;
                            lc_bot = (f > 0.55f) ? c_mid : c_dark;
                        }

                        for (int d = 1; d <= reach; d++) {
                            int ly = sy - 1 + (d >= 3 ? droop : 0);
                            put_px(fb, W, H, sx - d, ly, lc_top);
                            put_px(fb, W, H, sx + d, ly, lc_top);
                            if (d <= reach - 1) {
                                put_px(fb, W, H, sx - d, ly + 1, lc_bot);
                                put_px(fb, W, H, sx + d, ly + 1, lc_bot);
                            }
                        }
                    }
                }
                float top_sway = sinf(t * 0.85f + p->phase + 1.8f) * (2.6f * sway_mul);
                int tx = (int)roundf(p->x + top_sway);
                int ty = (int)roundf(base_y - (float)segs);
                if (ty > wl + 2) {
                    uint32_t crown = (blush > 0.05f)
                        ? rgb((int)(hi_r + (blush_hi_r - hi_r) * blush),
                              (int)(hi_g + (blush_hi_g - hi_g) * blush),
                              (int)(hi_b + (blush_hi_b - hi_b) * blush))
                        : c_hi;
                    put_px(fb, W, H, tx, ty, crown);
                    put_px(fb, W, H, tx - 1, ty, crown);
                    put_px(fb, W, H, tx + 1, ty, crown);
                }
            } else if (p->kind == PLANT_CRYPT) {
                /* Shade-tolerant Cryptocoryne: low broad wavy olive-bronze rosette */
                int bronze = (p->variant == 1) ? 18 : ((p->variant == 2) ? 10 : 0);
                uint32_t c_dark = rgb((int)((30 + bronze + sen * 52) * l_dark),
                                      (int)((54 - bronze / 2 + sen * 4 - sen * 12) * l_dark),
                                      (int)((26 - sen * 10) * l_dark));
                uint32_t c_mid  = rgb((int)((52 + bronze + sen * 68) * l_mid),
                                      (int)((88 - bronze / 2 + (p->variant == 0 ? 8 : 0) - sen * 20) * l_mid),
                                      (int)((36 - sen * 14) * l_mid));
                uint32_t c_vein = rgb((int)((88 + bronze + sen * 58) * l_hi),
                                      (int)((124 - bronze / 3 - sen * 26) * l_hi),
                                      (int)((52 - sen * 16) * l_hi));

                int n_leaves = (p->height > 16.0f) ? 6 : 4;
                for (int l = 0; l < n_leaves; l++) {
                    float spread = ((float)l / fmaxf(1.0f, (float)(n_leaves - 1))) * 2.0f - 1.0f; /* -1..+1 */
                    float arch_len = p->height * (0.76f + 0.24f * (1.0f - fabsf(spread) * 0.55f));
                    int steps = (int)fmaxf(5.0f, arch_len * 1.25f);
                    float max_dx = spread * (p->height * 0.78f + 3.0f);
                    float max_dy = arch_len * (0.95f - 0.28f * fabsf(spread));

                    for (int k = 0; k <= steps; k++) {
                        float f = (float)k / (float)steps;
                        /* Arched parabolic leaf trajectory with gentle Cryptocoryne undulation */
                        float sway = sinf(t * 0.52f + p->phase + (float)l * 0.85f) * (1.1f * sway_mul * f * f);
                        float lx = p->x + max_dx * (0.45f * f + 0.55f * f * f) + sway;
                        float ly = base_y - max_dy * sinf(f * 1.65f);
                        int px = (int)roundf(lx);
                        int py = (int)roundf(ly);
                        if (py <= wl + 2 || py >= H - 1) continue;

                        if (f < 0.22f) {
                            /* Narrow petiole stalk at base */
                            put_px(fb, W, H, px, py, c_dark);
                        } else {
                            /* Broad wavy spade blade: widest near f=0.55, tapering at tip */
                            float width_env = sinf(((f - 0.20f) / 0.80f) * 3.14159f);
                            int half_w = (width_env > 0.62f && p->height > 11.0f) ? 2 :
                                         ((width_env > 0.24f) ? 1 : 0);
                            int ripple = (sinf(f * 11.0f + p->phase + (float)l * 1.7f) > 0.35f) ? 1 : 0;

                            /* Midrib highlight */
                            put_px(fb, W, H, px, py, (f < 0.82f) ? c_vein : c_mid);
                            for (int w = 1; w <= half_w; w++) {
                                uint32_t col = (w == half_w) ? c_dark : c_mid;
                                put_px(fb, W, H, px - w, py + (w == half_w ? ripple : 0), col);
                                put_px(fb, W, H, px + w, py - (w == half_w ? ripple : 0), col);
                                if (w == 1) {
                                    put_px(fb, W, H, px, py + 1, c_mid);
                                }
                            }
                        }
                    }
                }
            } else {
                /* PLANT_MOSS: creeping benthic Java moss cushion hugging the contoured substrate */
                uint32_t c_deep = rgb((int)((16 + sen * 46) * l_dark),
                                      (int)((54 + p->variant * 4 - sen * 10) * l_dark),
                                      (int)((24 - sen * 8) * l_dark));
                uint32_t c_core = rgb((int)((28 + sen * 62) * l_mid),
                                      (int)((88 + p->variant * 6 - sen * 18) * l_mid),
                                      (int)((34 - sen * 12) * l_mid));
                uint32_t c_tip  = rgb((int)((68 + sen * 68) * l_hi),
                                      (int)((146 + p->variant * 7 - sen * 34) * l_hi),
                                      (int)((48 - sen * 18) * l_hi));

                float rx = clampf(p->height * 1.45f, 4.5f, 18.0f);
                float ry = clampf(p->height, 3.0f, 13.0f);
                int ix_rad = (int)ceilf(rx);
                int base_id = i * 31 + p->variant * 7;

                for (int dx = -ix_rad; dx <= ix_rad; dx++) {
                    int px = (int)roundf(p->x) + dx;
                    if (px < 1 || px >= W - 1) continue;
                    float nx = (float)dx / rx;
                    if (nx * nx >= 1.0f) continue;

                    float dome = sqrtf(1.0f - nx * nx);
                    float tuft = 0.78f + 0.22f * sinf((float)dx * 0.72f + p->phase * 1.9f);
                    int ch = (int)roundf(ry * dome * tuft);
                    if (ch < 1) continue;

                    float local_surf = sim_surface_y_at(s, (float)px, NULL);
                    if (fabsf(local_surf - base_y) > 9.0f) continue;
                    int floor_y = (int)floorf(local_surf);
                    float tip_sway = sinf(t * 0.65f + p->phase + (float)dx * 0.25f) * (0.7f * sway_mul);

                    for (int dy = 0; dy <= ch; dy++) {
                        float f = (float)dy / fmaxf(1.0f, (float)ch);
                        int draw_x = px + ((f > 0.65f) ? (int)roundf(tip_sway) : 0);
                        int draw_y = floor_y - dy;
                        if (draw_y <= wl + 2 || draw_y >= H - 1) continue;

                        uint32_t mh = hash2d(px + base_id, dy * 17 + base_id);
                        /* Feathery irregular outer rim */
                        if (dy == ch && (mh & 3U) == 0) continue;

                        uint32_t col;
                        if (dy >= ch - 1 && (mh & 3U) != 3) {
                            col = c_tip;
                        } else if (f < 0.30f || (mh & 7U) == 0) {
                            col = c_deep;
                        } else {
                            col = c_core;
                        }
                        put_px(fb, W, H, draw_x, draw_y, col);
                    }
                }
            }
        }
}

/* --- 2b. Hardscape: gnarled sunken driftwood & faceted river boulders --- */
static void render_hardscape(uint32_t *fb, const Sim *s) {
    int W = s->width, H = s->height, wl = s->waterline_y;
    float L = clampf(s->ambient_light, 0.18f, 1.0f);
    float light_mul = 0.44f + 0.56f * L;

    /* 1. Gnarled driftwood branches (drawn before framing stones so boulders anchor the base) */
    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        const WoodSeg *w = &s->wood[i];
        if (!w->active) continue;

        float pad = fmaxf(w->r0, w->r1) + 2.0f;
        int x0 = clampi((int)floorf(fminf(w->x0, fminf(w->cx, w->x1)) - pad), 1, W - 2);
        int x1 = clampi((int)ceilf(fmaxf(w->x0, fmaxf(w->cx, w->x1)) + pad), 1, W - 2);
        int y0 = clampi((int)floorf(fminf(w->y0, fminf(w->cy, w->y1)) - pad), wl + 2, H - 2);
        int y1 = clampi((int)ceilf(fmaxf(w->y0, fmaxf(w->cy, w->y1)) + pad), wl + 2, H - 2);

        /* Wet sunken bogwood palettes (0=espresso-mahogany, 1=aged walnut, 2=deep peat) */
        int br = (w->shade == 0) ? 74 : ((w->shade == 1) ? 84 : 64);
        int bg = (w->shade == 0) ? 50 : ((w->shade == 1) ? 60 : 45);
        int bb = (w->shade == 0) ? 33 : ((w->shade == 1) ? 40 : 31);

        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                float t, rad;
                float d = sim_wood_seg_dist(w, (float)x, (float)y, &t, &rad);
                if (d > rad) continue;

                float omt = 1.0f - t;
                float sy_spine = omt * omt * w->y0 + 2.0f * omt * t * w->cy + t * t * w->y1;
                float ny = clampf(((float)y - sy_spine) / fmaxf(1.0f, rad), -1.0f, 1.0f);

                /* Cylindrical top lighting + directional bark grain furrows */
                float lit = 1.04f - 0.44f * ny;
                float grain = 0.08f * sinf(t * 28.0f + ny * 3.8f + (float)i * 2.1f);
                uint32_t h = hash2d(x * 3 + i * 17, y * 5 + i * 11);
                float speck = ((float)(h & 7U) - 3.5f) * 0.025f;
                float mul = clampf(lit + grain + speck, 0.42f, 1.38f) * light_mul;

                /* Subtle upper bark rim highlight */
                if (ny < -0.55f && d > rad * 0.45f) mul *= 1.12f;

                int r = (int)((float)br * mul);
                int g = (int)((float)bg * mul);
                int b = (int)((float)bb * mul);

                /* Living mossy aufwuchs patina specks on upper sunlit bark */
                if (w->biofilm > 0.14f && ny < 0.08f && ((h >> 4) & 31U) < (uint32_t)(w->biofilm * 16.0f)) {
                    r = (r + (int)(52.0f * light_mul)) / 2;
                    g = (g + (int)(98.0f * light_mul)) / 2;
                    b = (b + (int)(40.0f * light_mul)) / 2;
                }

                put_px(fb, W, H, x, y, rgb(r, g, b));
            }
        }
    }

    /* 2. Faceted river boulders (embedded into substrate with mineral grain & mossy upper patina) */
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        const Rock *rk = &s->rocks[i];
        if (!rk->active) continue;

        int x0 = clampi((int)floorf(rk->x - rk->rx), 1, W - 2);
        int x1 = clampi((int)ceilf(rk->x + rk->rx), 1, W - 2);
        int y_bot = clampi((int)ceilf(rk->base_y + rk->ry * 0.28f), wl + 4, H - 2);

        /* Natural stone palettes (0=cool blue-slate, 1=warm river granite, 2=dark basalt) */
        int sr = (rk->shade == 0) ? 74 : ((rk->shade == 1) ? 94 : 62);
        int sg = (rk->shade == 0) ? 80 : ((rk->shade == 1) ? 90 : 66);
        int sb = (rk->shade == 0) ? 86 : ((rk->shade == 1) ? 82 : 70);

        for (int x = x0; x <= x1; x++) {
            float top_f = sim_rock_top_y(rk, (float)x);
            if (top_f >= 1e5f) continue;
            int y_top = clampi((int)floorf(top_f), wl + 2, H - 2);
            float t_l = sim_rock_top_y(rk, (float)(x - 1));
            float t_r = sim_rock_top_y(rk, (float)(x + 1));
            float slope = (t_l < 1e5f && t_r < 1e5f) ? clampf((t_r - t_l) * 0.5f, -1.5f, 1.5f) : 0.0f;
            float inv_h = 1.0f / fmaxf(2.0f, rk->base_y - top_f);
            float sub_y = sim_substrate_y_at(s, (float)x);

            for (int y = y_top; y <= y_bot; y++) {
                float v = clampf(((float)y - top_f) * inv_h, 0.0f, 1.25f);
                /* Angular mineral facets + subtle diagonal strata (crisp light-vs-shadow planes) */
                float band = 0.09f * sinf((float)x * 0.24f + (float)y * 0.40f + (float)rk->seed * 0.5f);
                float facet_lit = (v < 0.14f) ? 1.34f : (1.14f - 0.42f * v - 0.22f * slope);
                /* Darken subtly right at the sand contact rim (ambient occlusion) */
                if (fabsf((float)y - sub_y) < 2.2f) facet_lit *= 0.76f;

                uint32_t h = hash2d(x * 7 + rk->seed, y * 13 + i * 29);
                float grain = ((float)(h & 15U) - 7.5f) * 0.018f;
                float mul = clampf(facet_lit + band + grain, 0.45f, 1.42f) * light_mul;

                int r = (int)((float)sr * mul);
                int g = (int)((float)sg * mul);
                int b = (int)((float)sb * mul);

                /* Subtle mossy patina specks on sunlit upper stone faces */
                if (rk->biofilm > 0.14f && v < 0.38f && ((h >> 5) & 31U) < (uint32_t)(rk->biofilm * 14.0f)) {
                    r = (r + (int)(46.0f * light_mul)) / 2;
                    g = (g + (int)(92.0f * light_mul)) / 2;
                    b = (b + (int)(42.0f * light_mul)) / 2;
                }

                put_px(fb, W, H, x, y, rgb(r, g, b));
            }
        }
    }
}

/* --- 3. Stratified substrate cross-section, pebbles, roots, and detritus worms --- */
static void render_substrate_and_worms(uint32_t *fb, const Sim *s) {
    int W = s->width, H = s->height, wl = s->waterline_y;
    float L = clampf(s->ambient_light, 0.18f, 1.0f);
    float light_mul = 0.52f + 0.48f * L;
    float t = (float)s->sim_time;

    for (int x = 0; x < W; x++) {
        int sub_y = (int)floorf(s->substrate_y[x]);
        int strata_y = sub_y + (int)floorf(s->strata_offset[x]);
        int gx = x / GRID_CELL;
        if (gx >= s->grid_w) gx = s->grid_w - 1;
        int gy_top = sub_y / GRID_CELL;
        if (gy_top >= s->grid_h) gy_top = s->grid_h - 1;
        float det = s->grid[gy_top * s->grid_w + gx].detritus;

        int det_thick = (det > 0.35f) ? (det > 0.85f ? 2 : 1) : 0;

        for (int y = sub_y - det_thick; y < H; y++) {
            if (y < wl + 4) continue;
            uint32_t h = hash2d(x, y);
            int grain = (int)(h & 15U) - 7;

            if (y < sub_y) {
                if ((h & 3U) != 0) {
                    put_px(fb, W, H, x, y, rgb((int)((64 + grain) * light_mul),
                                               (int)((52 + grain) * light_mul),
                                               (int)((36 + grain) * light_mul)));
                }
            } else if (y == sub_y) {
                put_px(fb, W, H, x, y, rgb((int)((128 + grain) * light_mul),
                                           (int)((108 + grain) * light_mul),
                                           (int)((78 + grain) * light_mul)));
            } else if (y < strata_y) {
                float f = (float)(y - sub_y) / fmaxf(1.0f, (float)(strata_y - sub_y));
                int speck = ((h & 31U) == 0) ? 18 : (((h & 31U) == 1) ? -18 : 0);
                put_px(fb, W, H, x, y, rgb((int)((110 - 24 * f + grain + speck) * light_mul),
                                           (int)((92 - 22 * f + grain + speck) * light_mul),
                                           (int)((66 - 18 * f + grain + speck) * light_mul)));
            } else {
                float f = clampf((float)(y - strata_y) / fmaxf(1.0f, (float)(H - strata_y)), 0.0f, 1.0f);
                int speck = ((h & 23U) == 0) ? 14 : 0;
                put_px(fb, W, H, x, y, rgb((int)((58 - 18 * f + grain * 0.7f + speck) * light_mul),
                                           (int)((44 - 14 * f + grain * 0.6f + speck) * light_mul),
                                           (int)((32 - 10 * f + grain * 0.5f + speck) * light_mul)));
            }
        }
    }

    for (int i = 0; i < s->num_pebbles && i < MAX_PEBBLES; i++) {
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
                    put_px(fb, W, H, px, py, rgb((int)((base + 6) * shade * light_mul),
                                                 (int)((base + 2) * shade * light_mul),
                                                 (int)((base - 4) * shade * light_mul)));
                }
            }
        }
    }

    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active || p->kind == PLANT_MOSS) continue; /* Moss uses shallow surface rhizoids */
        int sx = (int)roundf(p->x);
        int sy = (int)roundf(sim_substrate_y_at(s, p->x));
        int depth = (int)p->root_depth;
        int branches = (p->kind == PLANT_CRYPT) ? 3 : (2 + (p->variant & 1));
        for (int b = 0; b < branches; b++) {
            int cx = sx + (b - 1);
            int cy = sy + 1;
            int bias = (b == 0) ? -1 : ((b == 1) ? 1 : 0);
            for (int k = 0; k < depth; k++) {
                if (cy >= H - 1) break;
                float fade = 0.52f * (1.0f - 0.45f * ((float)k / fmaxf(1.0f, (float)depth)));
                if (!sim_point_in_rock(s, (float)cx, (float)cy)) {
                    blend_px(fb, W, H, cx, cy,
                             (int)(182 * light_mul),
                             (int)(168 * light_mul),
                             (int)(128 * light_mul), fade);
                }
                uint32_t rh = hash2d(i * 19 + b * 7, k);
                if ((rh & 3U) == 0) {
                    cx += bias;
                } else if ((rh & 7U) == 5) {
                    cx += ((rh & 8U) ? 1 : -1);
                }
                if ((rh & 7U) == 3 && k > 2 && !sim_point_in_rock(s, (float)(cx + (bias ? bias : 1)), (float)cy)) {
                    blend_px(fb, W, H, cx + (bias ? bias : 1), cy,
                             (int)(168 * light_mul), (int)(154 * light_mul), (int)(116 * light_mul),
                             fade * 0.65f);
                }
                cy++;
            }
        }
    }

    for (int i = 0; i < MAX_PROPAGULES; i++) {
        const Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;
        float sub_y = sim_substrate_y_at(s, pr->x);
        if (pr->y < sub_y - 1.5f) continue; /* Water-column propagules drawn in render_water_life */
        int px = (int)roundf(pr->x);
        int py = (int)roundf(pr->y);
        if (py < wl + 2 || py >= H - 1) continue;

        switch (pr->kind) {
            case PROP_RHIZOME_VAL:
            case PROP_RHIZOME_STEM:
                blend_px(fb, W, H, px, py,
                         (int)(152 * light_mul), (int)(164 * light_mul), (int)(102 * light_mul), 0.72f);
                blend_px(fb, W, H, px + 1, py,
                         (int)(116 * light_mul), (int)(130 * light_mul), (int)(78 * light_mul), 0.64f);
                break;
            case PROP_RHIZOME_CRYPT:
                blend_px(fb, W, H, px, py,
                         (int)(134 * light_mul), (int)(122 * light_mul), (int)(76 * light_mul), 0.76f);
                blend_px(fb, W, H, px + 1, py,
                         (int)(104 * light_mul), (int)(92 * light_mul), (int)(56 * light_mul), 0.66f);
                break;
            case PROP_MOSS_SPORE:
                blend_px(fb, W, H, px, py,
                         (int)(54 * light_mul), (int)(112 * light_mul), (int)(46 * light_mul), 0.82f);
                break;
            case PROP_TURION:
                blend_px(fb, W, H, px, py,
                         (int)(52 * light_mul), (int)(122 * light_mul), (int)(54 * light_mul), 0.90f);
                blend_px(fb, W, H, px + 1, py,
                         (int)(86 * light_mul), (int)(156 * light_mul), (int)(68 * light_mul), 0.85f);
                break;
            case PROP_WORM_COCOON:
                blend_px(fb, W, H, px, py,
                         (int)(202 * light_mul), (int)(154 * light_mul), (int)(78 * light_mul), 0.74f);
                blend_px(fb, W, H, px + 1, py,
                         (int)(166 * light_mul), (int)(122 * light_mul), (int)(58 * light_mul), 0.60f);
                break;
            case PROP_EPHIPPIUM:
                blend_px(fb, W, H, px, py,
                         (int)(212 * light_mul), (int)(202 * light_mul), (int)(172 * light_mul), 0.78f);
                break;
            case PROP_HYDRA_CYST:
                blend_px(fb, W, H, px, py,
                         (int)(138 * light_mul), (int)(182 * light_mul), (int)(128 * light_mul), 0.78f);
                break;
            default:
                break;
        }
    }

    for (int i = 0; i < MAX_WORMS; i++) {
        const Worm *w = &s->worms[i];
        if (!w->active) continue;

        float sy = sim_substrate_y_at(s, w->x);
        int segs = (int)w->length;
        int wr = (int)(198 * light_mul);
        int wg = (int)(108 * light_mul);
        int wb = (int)(106 * light_mul);

        float base_y = sy + (1.0f - w->emerge) * (w->length * 0.7f) + 2.0f;
        for (int k = 0; k < segs; k++) {
            float f = (float)k / fmaxf(1.0f, (float)segs);
            float wiggle = sinf(t * (2.5f + w->speed) + w->phase - f * 4.2f) * (1.4f + 1.1f * f);
            int wx = (int)roundf(w->x + wiggle);
            int wy = (int)roundf(base_y - (float)k);
            if (wy < wl + 4 || wy >= H - 1) continue;
            float alpha = (wy > (int)sy) ? 0.72f : 0.92f;
            blend_px(fb, W, H, wx, wy, wr, wg, wb, alpha);
        }
    }

    /* Half-buried fingernail clams (Sphaeriidae) with delicate twin filtering siphons */
    for (int i = 0; i < MAX_CLAMS; i++) {
        const Clam *cl = &s->clams[i];
        if (!cl->active) continue;

        int cx = (int)roundf(cl->x);
        int cy = (int)roundf(cl->y);
        int cr, cg, cb, hr, hg, hb, dr, dg, db;
        if (cl->tint == 0) {
            cr = 182; cg = 152; cb = 108;
            hr = 218; hg = 194; hb = 148;
            dr = 112; dg = 88;  db = 56;
        } else if (cl->tint == 1) {
            cr = 156; cg = 164; cb = 130;
            hr = 198; hg = 206; hb = 174;
            dr = 94;  dg = 102; db = 74;
        } else {
            cr = 148; cg = 150; cb = 142;
            hr = 190; hg = 192; hb = 184;
            dr = 88;  dg = 92;  db = 86;
        }
        cr = (int)(cr * light_mul); cg = (int)(cg * light_mul); cb = (int)(cb * light_mul);
        hr = (int)(hr * light_mul); hg = (int)(hg * light_mul); hb = (int)(hb * light_mul);
        dr = (int)(dr * light_mul); dg = (int)(dg * light_mul); db = (int)(db * light_mul);

        /* Twin translucent pale siphons extending into lower water column when open & filtering */
        if (cl->siphon > 0.25f) {
            float pulse = 0.5f + 0.5f * sinf(t * 1.9f + cl->phase);
            int sh = (cl->siphon > 0.65f && cl->size >= 0.78f) ? 3 : 2;
            int sr = (int)(224 * light_mul);
            int sg = (int)(214 * light_mul);
            int sb = (int)(186 * light_mul);
            int top_y = (cl->size >= 0.78f) ? (cy - 2) : (cy - 1);
            int sx_in  = cx - 1;
            int sx_out = (cl->size >= 0.78f) ? (cx + 1) : cx;
            for (int k = 1; k <= sh; k++) {
                float sa = (0.74f - 0.14f * (float)(k - 1)) * cl->siphon;
                blend_px(fb, W, H, sx_in,  top_y - k, sr, sg, sb, sa);
                if (sx_out != sx_in) {
                    blend_px(fb, W, H, sx_out, top_y - k, sr - 10, sg - 8, sb - 6, sa * 0.90f);
                }
            }
            /* Faint filtration current shimmer right above the exhalant siphon */
            if (pulse > 0.70f && cl->siphon > 0.55f) {
                blend_px(fb, W, H, sx_out, top_y - sh - 1,
                         (int)(190 * light_mul), (int)(224 * light_mul), (int)(212 * light_mul), 0.36f);
            }
        }

        /* Rounded bivalve shell nestled in the sand contour */
        if (cl->size < 0.78f) {
            blend_px(fb, W, H, cx,     cy - 1, hr, hg, hb, 0.94f);
            blend_px(fb, W, H, cx - 1, cy,     cr, cg, cb, 0.94f);
            blend_px(fb, W, H, cx,     cy,     cr, cg, cb, 0.96f);
            blend_px(fb, W, H, cx + 1, cy,     dr, dg, db, 0.92f);
            blend_px(fb, W, H, cx - 1, cy + 1, dr, dg, db, 0.72f);
            blend_px(fb, W, H, cx,     cy + 1, dr, dg, db, 0.78f);
            blend_px(fb, W, H, cx + 1, cy + 1, dr, dg, db, 0.68f);
        } else {
            /* Upper umbo crest + concentric growth-ridge gleam */
            blend_px(fb, W, H, cx - 1, cy - 2, hr, hg, hb, 0.90f);
            blend_px(fb, W, H, cx,     cy - 2, hr, hg, hb, 0.95f);
            blend_px(fb, W, H, cx + 1, cy - 2, cr, cg, cb, 0.88f);
            /* Mid shell body */
            blend_px(fb, W, H, cx - 2, cy - 1, cr, cg, cb, 0.90f);
            blend_px(fb, W, H, cx - 1, cy - 1, hr, hg, hb, 0.95f);
            blend_px(fb, W, H, cx,     cy - 1, cr, cg, cb, 0.96f);
            blend_px(fb, W, H, cx + 1, cy - 1, cr, cg, cb, 0.95f);
            blend_px(fb, W, H, cx + 2, cy - 1, dr, dg, db, 0.90f);
            /* Lower shell nestled into sand */
            blend_px(fb, W, H, cx - 2, cy,     dr, dg, db, 0.85f);
            blend_px(fb, W, H, cx - 1, cy,     cr, cg, cb, 0.92f);
            blend_px(fb, W, H, cx,     cy,     cr, cg, cb, 0.92f);
            blend_px(fb, W, H, cx + 1, cy,     dr, dg, db, 0.90f);
            blend_px(fb, W, H, cx + 2, cy,     dr, dg, db, 0.82f);
            /* Soft buried sand shadow */
            blend_px(fb, W, H, cx - 1, cy + 1, dr, dg, db, 0.62f);
            blend_px(fb, W, H, cx,     cy + 1, dr, dg, db, 0.66f);
            blend_px(fb, W, H, cx + 1, cy + 1, dr, dg, db, 0.60f);
        }
    }
}

/* --- 4. Water-column organisms --- */
static void render_water_life(uint32_t *fb, const Sim *s) {
    int W = s->width, H = s->height;
    float L = clampf(s->ambient_light, 0.20f, 1.0f);
    float light_mul = 0.50f + 0.50f * L;
    float t = (float)s->sim_time;

    for (int i = 0; i < MAX_MOTES; i++) {
        const Mote *m = &s->motes[i];
        if (!m->active) continue;
        blend_px(fb, W, H, (int)m->x, (int)m->y,
                 (int)(160 * light_mul), (int)(178 * light_mul), (int)(152 * light_mul),
                 m->alpha * 0.45f);
    }

    /* Sinking propagules and buoyant ascending duckweed turions */
    for (int i = 0; i < MAX_PROPAGULES; i++) {
        const Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;
        float sub_y = sim_substrate_y_at(s, pr->x);
        if (pr->y >= sub_y - 1.5f) continue; /* Substrate resting stages drawn in render_substrate_and_worms */
        int px = (int)roundf(pr->x);
        int py = (int)roundf(pr->y);

        if (pr->kind == PROP_TURION) {
            if (pr->rising) {
                blend_px(fb, W, H, px, py,
                         (int)(64 * light_mul), (int)(158 * light_mul), (int)(60 * light_mul), 0.94f);
                blend_px(fb, W, H, px + 1, py,
                         (int)(108 * light_mul), (int)(192 * light_mul), (int)(84 * light_mul), 0.90f);
                blend_px(fb, W, H, px, py - 1,
                         (int)(184 * light_mul), (int)(234 * light_mul), (int)(206 * light_mul), 0.55f);
            } else {
                blend_px(fb, W, H, px, py,
                         (int)(54 * light_mul), (int)(116 * light_mul), (int)(50 * light_mul), 0.88f);
                blend_px(fb, W, H, px + 1, py,
                         (int)(76 * light_mul), (int)(138 * light_mul), (int)(62 * light_mul), 0.78f);
            }
        } else if (pr->kind == PROP_EPHIPPIUM) {
            blend_px(fb, W, H, px, py,
                     (int)(214 * light_mul), (int)(204 * light_mul), (int)(174 * light_mul), 0.78f);
        } else if (pr->kind == PROP_HYDRA_CYST) {
            blend_px(fb, W, H, px, py,
                     (int)(142 * light_mul), (int)(188 * light_mul), (int)(132 * light_mul), 0.78f);
        } else {
            blend_px(fb, W, H, px, py,
                     (int)(162 * light_mul), (int)(154 * light_mul), (int)(108 * light_mul), 0.75f);
        }
    }

    for (int i = 0; i < MAX_HYDRA; i++) {
        const Hydra *h = &s->hydra[i];
        if (!h->active) continue;

        float ang = h->angle + 0.25f * sinf(t * 1.1f + h->phase);
        float tip_x = h->x + cosf(ang) * h->length;
        float tip_y = h->y + sinf(ang) * h->length;

        int hr = (int)((132 + 55 * h->digest_flash) * light_mul);
        int hg = (int)((204 + 35 * h->digest_flash) * light_mul);
        int hb = (int)((140 + 20 * h->digest_flash) * light_mul);

        draw_line_blend(fb, W, H, (int)roundf(h->x), (int)roundf(h->y),
                        (int)roundf(tip_x), (int)roundf(tip_y), hr, hg, hb, 0.85f);

        for (int k = -2; k <= 2; k++) {
            float tang = ang + (float)k * 0.42f + 0.22f * sinf(t * 2.1f + h->phase + (float)k);
            float tlen = 3.2f + (k == 0 ? 1.2f : 0.4f);
            int tx = (int)roundf(tip_x + cosf(tang) * tlen);
            int ty = (int)roundf(tip_y + sinf(tang) * tlen);
            draw_line_blend(fb, W, H, (int)roundf(tip_x), (int)roundf(tip_y),
                            tx, ty, hr + 20, hg + 20, hb + 20, 0.65f);
        }
    }

    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        const Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;
        int mx = (int)roundf(m->x);
        int my = (int)roundf(m->y);
        if (m->kind == MICRO_OSTRACOD) {
            blend_px(fb, W, H, mx, my, (int)(228 * light_mul), (int)(214 * light_mul), (int)(168 * light_mul), 0.90f);
            blend_px(fb, W, H, mx + 1, my, (int)(192 * light_mul), (int)(178 * light_mul), (int)(136 * light_mul), 0.65f);
        } else {
            int dir = (m->vx >= 0.0f) ? 1 : -1;
            blend_px(fb, W, H, mx, my, (int)(212 * light_mul), (int)(242 * light_mul), (int)(236 * light_mul), 0.92f);
            blend_px(fb, W, H, mx - dir, my, (int)(168 * light_mul), (int)(212 * light_mul), (int)(206 * light_mul), 0.55f);
        }
    }

    for (int i = 0; i < MAX_SHRIMP; i++) {
        const Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;
        int x = (int)roundf(sh->x);
        int y = (int)roundf(sh->y);
        int f = sh->facing;

        int br, bg, bb;
        if (sh->tint == 0) { br = 186; bg = 192; bb = 166; }
        else if (sh->tint == 1) { br = 224; bg = 152; bb = 88; }
        else { br = 220; bg = 88; bb = 84; }
        br = (int)(br * light_mul);
        bg = (int)(bg * light_mul);
        bb = (int)(bb * light_mul);

        int kick = sh->hiding ? 0 : (((int)sh->anim_phase) & 1);
        float am = sh->hiding ? 0.74f : 1.0f;
        /* Flip vertically when clinging upside-down beneath hanging duckweed roots */
        int inv = (!sh->swimming && !sh->hiding && sh->y < (float)s->waterline_y + 15.0f) ? -1 : 1;
        if (sh->size < 0.78f) {
            /* Compact juvenile dwarf shrimp */
            blend_px(fb, W, H, x + f * 1, y - inv * 1, br + 12, bg + 10, bb + 8, 0.90f * am);
            blend_px(fb, W, H, x,         y - inv * 1, br, bg, bb, 0.88f * am);
            blend_px(fb, W, H, x - f * 1, y,           br - 12, bg - 12, bb - 12, 0.82f * am);
            blend_px(fb, W, H, x - f * 2, y,           br - 18, bg - 18, bb - 18, 0.62f * am);
            blend_px(fb, W, H, x + f * 1, y - inv * 2, 18, 22, 24, 0.95f * am);
            if (!sh->hiding) {
                blend_px(fb, W, H, x,         y + inv * kick, br, bg, bb, 0.55f);
                blend_px(fb, W, H, x + f * 2, y - inv * 2, 220, 224, 212, 0.42f);
                blend_px(fb, W, H, x + f * 3, y - inv * (2 + kick), 220, 224, 212, 0.28f);
            }
        } else {
            /* Full adult dwarf shrimp */
            blend_px(fb, W, H, x + f * 2, y - inv * 1, br, bg, bb, 0.92f * am);
            blend_px(fb, W, H, x + f * 1, y - inv * 1, br + 15, bg + 12, bb + 10, 0.95f * am);
            blend_px(fb, W, H, x,         y - inv * 1, br, bg, bb, 0.92f * am);
            blend_px(fb, W, H, x - f * 1, y - inv * 1, br - 10, bg - 10, bb - 10, 0.88f * am);
            blend_px(fb, W, H, x - f * 2, y,           br - 15, bg - 15, bb - 15, 0.85f * am);
            blend_px(fb, W, H, x - f * 3, y + inv * 1, br - 20, bg - 20, bb - 20, 0.72f * am);
            blend_px(fb, W, H, x - f * 3, y,           br - 20, bg - 20, bb - 20, 0.55f * am);

            blend_px(fb, W, H, x + f * 2, y - inv * 2, 18, 22, 24, 0.95f * am);

            if (sh->berried_timer > 0.0f) {
                /* Visible clutch of golden-amber eggs tucked under abdomen */
                int er = (int)(238 * light_mul);
                int eg = (int)(188 * light_mul);
                int eb = (int)(66 * light_mul);
                blend_px(fb, W, H, x,         y,           er, eg, eb, 0.92f * am);
                blend_px(fb, W, H, x - f * 1, y,           er - 14, eg - 18, eb - 8, 0.90f * am);
                blend_px(fb, W, H, x - f * 1, y + inv * 1, er - 22, eg - 24, eb - 10, 0.72f * am);
            }

            if (!sh->hiding) {
                blend_px(fb, W, H, x + f * 1, y + inv * kick, br, bg, bb, 0.65f);
                blend_px(fb, W, H, x,         y + inv * (1 - kick), br, bg, bb, 0.65f);
                blend_px(fb, W, H, x - f * 1, y + inv * kick, br, bg, bb, 0.55f);

                int ant_y = y - inv * (2 + (kick ? 0 : 1));
                blend_px(fb, W, H, x + f * 3, y - inv * 2, 220, 224, 212, 0.50f);
                blend_px(fb, W, H, x + f * 4, ant_y, 220, 224, 212, 0.35f);
                blend_px(fb, W, H, x + f * 5, ant_y, 220, 224, 212, 0.22f);
            } else {
                blend_px(fb, W, H, x + f * 3, y - inv * 2, 210, 214, 202, 0.25f);
            }
        }
    }

    for (int i = 0; i < MAX_BUBBLES; i++) {
        const Bubble *b = &s->bubbles[i];
        if (!b->active) continue;
        int bx = (int)roundf(b->x);
        int by = (int)roundf(b->y);
        if (b->from_soil) {
            blend_px(fb, W, H, bx, by, 228, 246, 232, 0.82f);
            blend_px(fb, W, H, bx + 1, by, 165, 218, 212, 0.50f);
            blend_px(fb, W, H, bx, by + 1, 145, 200, 196, 0.45f);
            blend_px(fb, W, H, bx + 1, by + 1, 190, 232, 224, 0.52f);
        } else {
            blend_px(fb, W, H, bx, by, 210, 248, 255, 0.78f);
            if (b->radius > 1.0f) {
                blend_px(fb, W, H, bx + 1, by, 140, 215, 232, 0.42f);
                blend_px(fb, W, H, bx, by + 1, 120, 196, 214, 0.38f);
                blend_px(fb, W, H, bx + 1, by + 1, 170, 230, 242, 0.45f);
            }
        }
    }
}

/* --- 5. Waterline meniscus & floating duckweed --- */
static void render_surface_and_duckweed(uint32_t *fb, const Sim *s, const LightState *ls) {
    int W = s->width, H = s->height;
    float L = clampf(s->ambient_light, 0.14f, 1.0f);
    float warm = ls ? ls->twilight_warmth : 0.0f;
    float night = ls ? ls->night_factor : 0.0f;
    float light_mul = 0.48f + 0.52f * L;
    float t = (float)s->sim_time;

    for (int x = 0; x < W; x++) {
        int wl = (int)floorf(waterline_at(s, x));
        float glint = 0.5f + 0.5f * sinf((float)x * 0.08f + t * 1.1f);
        blend_px(fb, W, H, x, wl,
                 (int)(135 + 75 * L * glint + 65 * warm + 28 * night * glint),
                 (int)(185 + 55 * L * glint + 25 * warm + 34 * night * glint),
                 (int)(205 + 42 * L * glint - 35 * warm + 42 * night * glint),
                 0.62f);
        blend_px(fb, W, H, x, wl + 1,
                 (int)(64 + 55 * L + 35 * warm),
                 (int)(122 + 68 * L + 16 * warm),
                 (int)(142 + 56 * L - 18 * warm + 18 * night),
                 0.40f);
    }

    for (int i = 0; i < MAX_DUCKWEED; i++) {
        const Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;
        int x = (int)roundf(d->x);
        int wl = (int)floorf(waterline_at(s, x));

        int rlen = (int)d->root_len;
        for (int k = 1; k <= rlen; k++) {
            float sway = sinf(t * 1.1f + d->phase + (float)k * 0.35f) * 0.7f;
            blend_px(fb, W, H, (int)roundf((float)x + sway), wl + k,
                     (int)(120 * light_mul), (int)(155 * light_mul), (int)(92 * light_mul),
                     0.42f * (1.0f - (float)k / (float)(rlen + 2)));
        }

        int rad = (int)roundf(d->size);
        for (int dx = -rad; dx <= rad; dx++) {
            int fx = x + dx;
            int fy = (int)floorf(waterline_at(s, fx));
            int hi = (dx == 0) ? 26 : 0;
            put_px(fb, W, H, fx, fy, rgb((int)((72 + hi) * light_mul),
                                         (int)((156 + hi) * light_mul),
                                         (int)((54 + hi / 2) * light_mul)));
            if (dx > -rad && dx < rad) {
                put_px(fb, W, H, fx, fy - 1, rgb((int)((96 + hi) * light_mul),
                                                 (int)((182 + hi) * light_mul),
                                                 (int)((66 + hi / 2) * light_mul)));
            }
        }
    }
}

/* --- 6. Front glass pane: biofilm patina, eggs, snails, glass reflections --- */
static void render_glass_pane(uint32_t *fb, const Sim *s, bool boost_biofilm, bool draw_frame) {
    int W = s->width, H = s->height, wl = s->waterline_y;
    float L = clampf(s->ambient_light, 0.18f, 1.0f);
    float light_mul = 0.50f + 0.50f * L;

    int bf_r1 = (int)(96.0f * light_mul), bf_g1 = (int)(134.0f * light_mul), bf_b1 = (int)(64.0f * light_mul);
    int bf_r0 = (int)(84.0f * light_mul), bf_g0 = (int)(120.0f * light_mul), bf_b0 = (int)(58.0f * light_mul);

    /* Precompute horizontal bilinear biofilm coordinates once per frame */
    int   bx0_arr[MAX_TANK_W];
    int   bx1_arr[MAX_TANK_W];
    float btx_arr[MAX_TANK_W];
    int   sub_lim[MAX_TANK_W];
    int   max_sub = 0;
    for (int x = 0; x < W; x++) {
        float fx = (float)x * (1.0f / (float)BIO_CELL) - 0.5f;
        int x0 = (int)floorf(fx);
        float tx = fx - (float)x0;
        int x1 = x0 + 1;
        if (x0 < 0) x0 = 0; else if (x0 >= s->bio_w) x0 = s->bio_w - 1;
        if (x1 < 0) x1 = 0; else if (x1 >= s->bio_w) x1 = s->bio_w - 1;
        bx0_arr[x] = x0;
        bx1_arr[x] = x1;
        btx_arr[x] = tx;
        int sl = (int)(s->substrate_y[x] + 1.0f);
        sub_lim[x] = sl;
        if (sl > max_sub) max_sub = sl;
    }
    if (max_sub >= H) max_sub = H - 1;

    for (int y = wl + 1; y <= max_sub; y++) {
        float fy = (float)y * (1.0f / (float)BIO_CELL) - 0.5f;
        int y0 = (int)floorf(fy);
        float ty = fy - (float)y0;
        int y1 = y0 + 1;
        if (y0 < 0) y0 = 0; else if (y0 >= s->bio_h) y0 = s->bio_h - 1;
        if (y1 < 0) y1 = 0; else if (y1 >= s->bio_h) y1 = s->bio_h - 1;
        const float *brow0 = s->biofilm + y0 * s->bio_w;
        const float *brow1 = s->biofilm + y1 * s->bio_w;
        uint32_t *row_fb = fb + y * W;

        for (int x = 0; x < W; x++) {
            if (y > sub_lim[x]) continue;
            int x0 = bx0_arr[x];
            int x1 = bx1_arr[x];
            float tx = btx_arr[x];
            float v0 = brow0[x0] + (brow0[x1] - brow0[x0]) * tx;
            float v1 = brow1[x0] + (brow1[x1] - brow1[x0]) * tx;
            float bf = v0 + (v1 - v0) * ty;
            if (bf < 0.04f) continue;

            float strength = boost_biofilm ? clampf(bf * 1.45f, 0.0f, 0.85f)
                                           : clampf((bf - 0.03f) * 0.56f, 0.0f, 0.48f);

            if (bf > 0.12f && bayer4(x, y) < strength * 1.35f) {
                row_fb[x] = blend_pixel(row_fb[x], bf_r1, bf_g1, bf_b1, strength * 0.88f);
            } else {
                row_fb[x] = blend_pixel(row_fb[x], bf_r0, bf_g0, bf_b0, strength * 0.40f);
            }
        }
    }

    for (int i = 0; i < MAX_EGGS; i++) {
        const EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        int ex = (int)roundf(e->x);
        int ey = (int)roundf(e->y);
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                blend_px(fb, W, H, ex + dx, ey + dy, 210, 232, 224, 0.28f);
            }
        }
        const int off[4][2] = {{0,0}, {1,0}, {0,1}, {-1,1}};
        for (uint8_t k = 0; k < e->count && k < 4; k++) {
            blend_px(fb, W, H, ex + off[k][0], ey + off[k][1], 240, 244, 216, 0.82f);
        }
    }

    for (int i = 0; i < MAX_SNAILS; i++) {
        const Snail *sn = &s->snails[i];
        if (!sn->active) continue;

        int sx = (int)roundf(sn->x);
        int sy = (int)roundf(sn->y);
        float hx = cosf(sn->heading);
        float hy = sinf(sn->heading);

        int sh_r, sh_g, sh_b;
        if (sn->shell_tint == 0) { sh_r = 152; sh_g = 104; sh_b = 58; }
        else if (sn->shell_tint == 1) { sh_r = 166; sh_g = 86; sh_b = 54; }
        else { sh_r = 148; sh_g = 122; sh_b = 68; }
        sh_r = (int)(sh_r * light_mul);
        sh_g = (int)(sh_g * light_mul);
        sh_b = (int)(sh_b * light_mul);

        int ft_r = (int)(206 * light_mul);
        int ft_g = (int)(190 * light_mul);
        int ft_b = (int)(152 * light_mul);

        int cx, cy;
        if (sn->estivating) {
            /* Retracted into closed shell (no extended foot or antennae) */
            sh_r = (int)(sh_r * 0.86f);
            sh_g = (int)(sh_g * 0.86f);
            sh_b = (int)(sh_b * 0.86f);
            cx = sx;
            cy = sy;
        } else {
            int fx = (int)roundf(sn->x + hx * 1.2f);
            int fy = (int)roundf(sn->y + hy * 1.2f);
            blend_px(fb, W, H, fx, fy, ft_r, ft_g, ft_b, 0.88f);
            blend_px(fb, W, H, sx, sy, ft_r, ft_g, ft_b, 0.85f);

            float px_perp = -hy;
            float py_perp = hx;
            blend_px(fb, W, H, (int)roundf(sn->x + hx * 2.6f + px_perp * 1.1f),
                               (int)roundf(sn->y + hy * 2.6f + py_perp * 1.1f),
                               ft_r, ft_g, ft_b, 0.70f);
            blend_px(fb, W, H, (int)roundf(sn->x + hx * 2.6f - px_perp * 1.1f),
                               (int)roundf(sn->y + hy * 2.6f - py_perp * 1.1f),
                               ft_r, ft_g, ft_b, 0.70f);

            cx = (int)roundf(sn->x - hx * 1.0f);
            cy = (int)roundf(sn->y - hy * 1.0f);
        }
        if (sn->size < 0.72f) {
            /* Tiny baby snail */
            put_px(fb, W, H, cx, cy, rgb(sh_r + 22, sh_g + 22, sh_b + 16));
            blend_px(fb, W, H, cx + 1, cy, sh_r, sh_g, sh_b, 0.80f);
            blend_px(fb, W, H, cx, cy + 1, sh_r - 12, sh_g - 12, sh_b - 10, 0.75f);
        } else {
            int rad = (sn->size > 1.04f) ? 2 : 1;
            for (int dy = -rad; dy <= rad; dy++) {
                for (int dx = -rad; dx <= rad; dx++) {
                    int d2 = dx * dx + dy * dy;
                    if (d2 <= rad * rad + 1) {
                        int mod = (dx == -rad || dy == -rad) ? 26 : ((dx == rad || dy == rad) ? -28 : 0);
                        put_px(fb, W, H, cx + dx, cy + dy, rgb(sh_r + mod, sh_g + mod, sh_b + mod));
                    }
                }
            }
            put_px(fb, W, H, cx, cy, rgb(sh_r + 36, sh_g + 28, sh_b + 16));
        }
    }

    /* Diagonal glass glare stripes (tight bounding box only) */
    float glare_a = 0.045f * (0.4f + 0.6f * L);
    int gy_max = (78 < H) ? 78 : H;
    for (int y = 0; y < gy_max; y++) {
        int x0 = 44 - y; if (x0 < 0) x0 = 0;
        int x1 = 52 - y; if (x1 >= W) x1 = W - 1;
        for (int x = x0; x <= x1; x++) {
            blend_px(fb, W, H, x, y, 225, 245, 252, glare_a);
        }
        if (y < 58) {
            int x2 = 60 - y; if (x2 < 0) x2 = 0;
            int x3 = 63 - y; if (x3 >= W) x3 = W - 1;
            for (int x = x2; x <= x3; x++) {
                blend_px(fb, W, H, x, y, 225, 245, 252, glare_a);
            }
        }
    }

    /* Optional 2-px windowed tank rim (edges only) */
    if (draw_frame && W >= 4 && H >= 4) {
        for (int x = 0; x < W; x++) {
            blend_px(fb, W, H, x, 0,     8, 14, 18, 0.55f);
            blend_px(fb, W, H, x, H - 1, 8, 14, 18, 0.55f);
        }
        for (int y = 1; y < H - 1; y++) {
            blend_px(fb, W, H, 0,     y, 8, 14, 18, 0.55f);
            blend_px(fb, W, H, W - 1, y, 8, 14, 18, 0.55f);
        }
        for (int x = 1; x < W - 1; x++) {
            blend_px(fb, W, H, x, 1,     170, 210, 220, 0.09f);
            blend_px(fb, W, H, x, H - 2, 170, 210, 220, 0.09f);
        }
        for (int y = 2; y < H - 2; y++) {
            blend_px(fb, W, H, 1,     y, 170, 210, 220, 0.09f);
            blend_px(fb, W, H, W - 2, y, 170, 210, 220, 0.09f);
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

static void draw_text_clipped(uint32_t *fb, int w, int h, int x, int y,
                              int max_x, const char *str, uint32_t col) {
    int cx = x;
    for (const char *p = str; *p; p++) {
        if (cx + 3 >= max_x) break;
        uint16_t bits = glyph_3x5(*p);
        for (int row = 0; row < 5; row++) {
            for (int col_i = 0; col_i < 3; col_i++) {
                int bit = 14 - (row * 3 + col_i);
                if (bits & (1U << bit)) {
                    put_px(fb, w, h, cx + col_i, y + row, col);
                }
            }
        }
        cx += 4;
    }
}

static void render_hud(uint32_t *fb, const Sim *s, const BrightnessSensor *bs,
                       const LightState *ls, const RenderOptions *opt) {
    int W = s->width, H = s->height;
    int box_r = W - 4;
    if (box_r > 356) box_r = 356;
    if (box_r < 20) return;

    for (int y = 4; y < 32 && y < H - 4; y++) {
        for (int x = 4; x < box_r; x++) {
            blend_px(fb, W, H, x, y, 8, 16, 20, 0.68f);
        }
    }

    char line1[144];
    char line2[144];
    char line3[144];

    const char *src_tag = (bs && bs->override_enabled) ? "MAN"
                        : ((bs && bs->has_sensor) ? "BL+S" : "SUN");

    snprintf(line1, sizeof(line1),
             "LGT:%2d%%[%s] O2:%3d NH3:%2d NO3:%2d DET:%2d BIO:%2d ALG:%2d",
             (int)roundf(s->ambient_light * 100.0f), src_tag,
             (int)roundf(s->stats.avg_o2 * 100.0f),
             (int)roundf(s->stats.avg_ammonia * 100.0f),
             (int)roundf(s->stats.avg_nitrate * 100.0f),
             (int)roundf(s->stats.avg_detritus * 100.0f),
             (int)roundf(s->stats.avg_biofilm * 100.0f),
             (int)roundf(s->stats.avg_water_algae * 100.0f));

    snprintf(line2, sizeof(line2),
             "PLT:%2d DW:%2d WRM:%2d SNL:%2d EGG:%2d SHR:%2d CLM:%2d MIC:%3d HYD:%2d PRP:%3d",
             s->stats.plants, s->stats.duckweed, s->stats.worms,
             s->stats.snails, s->stats.eggs, s->stats.shrimp, s->stats.clams,
             s->stats.microfauna, s->stats.hydra, s->stats.propagules);

    char sys_tag[40] = "";
    if (opt && opt->sysenv && (opt->sysenv->enabled || opt->sysenv->override_heat ||
                               opt->sysenv->override_load || opt->sysenv->override_ac)) {
        const SysEnv *se = opt->sysenv;
        int temp_c = se->override_heat
            ? (int)roundf(35.0f + se->override_heat_val * 50.0f)
            : (int)roundf(se->raw_temp_c);
        int load_pct = (int)roundf(se->smoothed_load * 100.0f);
        if (!se->on_ac && se->battery_pct >= 0) {
            snprintf(sys_tag, sizeof(sys_tag), " %dC %d%% BAT:%d%%", temp_c, load_pct, se->battery_pct);
        } else {
            snprintf(sys_tag, sizeof(sys_tag), " %dC %d%% %s", temp_c, load_pct, se->on_ac ? "AC" : "BAT");
        }
    }

    if (ls) {
        int hh = (int)floorf(ls->hour_of_day);
        int mm = (int)floorf((ls->hour_of_day - (float)hh) * 60.0f);
        snprintf(line3, sizeof(line3),
                 "%s %02d %02d:%02d SUN:%2d%% CLD:%2d%%%s %dX%d %.0fX%s",
                 light_month_abbrev(ls->month), ls->day_of_month, hh, mm,
                 (int)roundf(ls->solar_irradiance * 100.0f),
                 (int)roundf(s->weather_cloud * 100.0f),
                 sys_tag,
                 W, H,
                 opt ? opt->sim_speed : 1.0f,
                 (opt && opt->paused) ? " P" : "");
    } else {
        snprintf(line3, sizeof(line3),
                 "CLD:%2d%%%s %dX%d SPD:%.0fX%s [H]HUD",
                 (int)roundf(s->weather_cloud * 100.0f),
                 sys_tag,
                 W, H,
                 opt ? opt->sim_speed : 1.0f,
                 (opt && opt->paused) ? " PAUSED" : "");
    }

    draw_text_clipped(fb, W, H, 8,  7,  box_r - 2, line1, rgb(186, 238, 224));
    draw_text_clipped(fb, W, H, 8,  15, box_r - 2, line2, rgb(224, 236, 176));
    draw_text_clipped(fb, W, H, 8,  23, box_r - 2, line3, rgb(156, 188, 198));
}

void render_tank(uint32_t *fb, const Sim *s, const BrightnessSensor *bs,
                 const LightState *ls, const RenderOptions *opt) {
    if (!fb || !s || !s->grid) return;
    render_water_and_air(fb, s, ls, opt);
    render_plants_layer(fb, s, false); /* Background canopy (Val/Rotala) behind hardscape */
    render_hardscape(fb, s);           /* Gnarled driftwood & river boulders */
    render_substrate_and_worms(fb, s); /* Sand overlaps embedded stone/root bases */
    render_plants_layer(fb, s, true);  /* Foreground Crypts & epiphytic Java moss on rocks/wood */
    render_water_life(fb, s);
    render_surface_and_duckweed(fb, s, ls);
    render_glass_pane(fb, s, opt && opt->boost_biofilm, !opt || opt->draw_frame);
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
