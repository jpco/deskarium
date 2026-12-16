#include "sim_internal.h"

#include <math.h>
#include <string.h>

static void step_weather_and_soil_pulse(Sim *s, float dt) {
    /* Slow stochastic overcast / sunny weather regimes (hours-scale drift) */
    s->weather_timer -= dt;
    if (s->weather_timer <= 0.0f) {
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
        Cell *c_sub = &s->grid[grid_idx(s, gx, px_to_gy(s, sy + 4.0f))];
        Cell *c_wat = &s->grid[grid_idx(s, gx, px_to_gy(s, sy - 4.0f))];
        c_sub->detritus = clampf(c_sub->detritus + rng_range(s, 0.16f, 0.32f), 0.0f, 2.0f);
        c_sub->ammonia  = clampf(c_sub->ammonia  + rng_range(s, 0.05f, 0.12f), 0.0f, 1.5f);
        c_wat->ammonia  = clampf(c_wat->ammonia  + rng_range(s, 0.02f, 0.05f), 0.0f, 1.5f);
        spawn_bubble(s, px, sy - 1.0f, rng_range(s, 1.1f, 1.6f), true);
    }
}

static void step_light_field(Sim *s) {
    /* Surface shading from floating duckweed rafts */
    memset(s->surface_shade, 0, (size_t)s->grid_w * sizeof(float));
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        if (!s->duckweed[i].active) continue;
        int gx = px_to_gx(s, s->duckweed[i].x);
        s->surface_shade[gx] = clampf(s->surface_shade[gx] + 0.18f * s->duckweed[i].size, 0.0f, 0.78f);
    }

    /* Downward light attenuation through water column (hardscape shade + algae turbidity + tannins) */
    float hard_min_y = (float)s->height;
    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        if (s->rocks[i].active) {
            hard_min_y = fminf(hard_min_y, s->rocks[i].base_y - s->rocks[i].ry * 1.15f);
        }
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
                        light *= 0.55f;
                    }
                }
                c->light = light;
                float atten = 0.030f + 0.22f * c->water_algae + tannin_atten;
                light *= (1.0f - atten);
                if (light < 0.01f) light = 0.01f;
            }
        }
    }
}

static void step_hardscape_biofilm(Sim *s, float dt) {
    float wood_len = 0.0f;
    for (int i = 0; i < s->num_wood && i < MAX_WOOD_SEGS; i++) {
        WoodSeg *w = &s->wood[i];
        if (!w->active) continue;
        float dx = w->x1 - w->x0, dy = w->y1 - w->y0;
        wood_len += sqrtf(dx * dx + dy * dy);
        float mx, my;
        bezier_pt(w, 0.5f, &mx, &my);
        Cell *c = water_cell_at(s, mx, my, NULL, NULL);
        float eff_n = 1.4f * c->ammonia + 0.8f * c->nitrate;
        float w_grow = (0.0011f + 0.0045f * (c->light / (c->light + 0.25f)) * (eff_n / (eff_n + 0.16f)))
                     * (1.0f - w->biofilm) * dt;
        float w_slough = w->biofilm * w->biofilm * 0.0006f * dt;
        w->biofilm = clamp01(w->biofilm + w_grow - w_slough);

        /* Trace organic shedding at wood base feeds local detritus gently */
        int bgx = px_to_gx(s, w->x0);
        int bgy = px_to_gy(s, sim_substrate_y_at(s, w->x0) + 3.0f);
        Cell *cb = &s->grid[grid_idx(s, bgx, bgy)];
        cb->detritus = clampf(cb->detritus + (0.00006f + w_slough * 0.08f) * dt, 0.0f, 2.0f);
    }

    for (int i = 0; i < s->num_rocks && i < MAX_ROCKS; i++) {
        Rock *r = &s->rocks[i];
        float rtop;
        if (!sim_rock_top_y(r, r->x, &rtop)) continue;
        Cell *c = water_cell_at(s, r->x, rtop - 2.0f, NULL, NULL);
        float eff_n = 1.4f * c->ammonia + 0.8f * c->nitrate;
        float r_grow = 0.0040f * (c->light / (c->light + 0.25f)) * (eff_n / (eff_n + 0.16f))
                     * (1.0f - r->biofilm) * dt;
        float r_slough = r->biofilm * r->biofilm * 0.0007f * dt;
        r->biofilm = clamp01(r->biofilm + r_grow - r_slough);
    }

    float target_tannin = clampf(wood_len * 0.0012f, 0.0f, 0.22f);
    s->tannin_level += (target_tannin - s->tannin_level) * clampf(0.0008f * dt, 0.0f, 0.05f);
}

static void step_cell_chemistry(Sim *s, float dt) {
    for (int gy = 0; gy < s->grid_h; gy++) {
        for (int gx = 0; gx < s->grid_w; gx++) {
            Cell *c = &s->grid[grid_idx(s, gx, gy)];
            if (cell_is_air(s, gy)) {
                c->o2 = 0.90f;
                continue;
            }

            bool is_sub = cell_is_substrate(s, gx, gy);
            float o2_factor = 0.30f + 0.70f * clamp01(c->o2 / 0.6f);

            /* Stage 1: Heterotrophic mineralization (detritus -> ammonia, uses O2) */
            float min_rate = (is_sub ? 0.0014f : 0.0009f) * o2_factor * dt;
            float mineralized = c->detritus * min_rate;
            c->detritus = clampf(c->detritus - mineralized, 0.0f, 2.0f);
            c->ammonia  = clampf(c->ammonia  + mineralized * 0.98f, 0.0f, 1.5f);
            c->o2       = clampf(c->o2       - mineralized * 0.28f, 0.05f, 1.4f);

            /* Stage 2: Aerobic nitrification (ammonia -> nitrate, lagged via nitrifiers pool) */
            float nit_o2 = clamp01((c->o2 - 0.08f) / 0.35f);
            float nit_base = is_sub ? 0.032f : 0.016f;
            float nitrified = fminf(c->ammonia, c->ammonia * nit_base * c->nitrifiers * nit_o2 * dt);
            c->ammonia -= nitrified;
            c->nitrate = clampf(c->nitrate + nitrified * 0.99f, 0.0f, 1.5f);
            c->o2      = clampf(c->o2      - nitrified * 0.16f, 0.05f, 1.4f);

            float n_grow  = 0.0095f * c->ammonia * nit_o2 * (1.0f - c->nitrifiers) * dt;
            float n_decay = 0.00028f * (c->nitrifiers - 0.18f) * dt;
            c->nitrifiers = clampf(c->nitrifiers + n_grow - n_decay, 0.18f, 1.0f);

            if (is_sub) {
                /* Buried Walstad organic soil humic replenishment & deep sediment O2 demand */
                if (gy > 0 && cell_is_substrate(s, gx, gy - 1)) {
                    if (c->detritus < 0.30f) {
                        c->detritus = clampf(c->detritus + 0.00005f * (0.30f - c->detritus) * dt, 0.0f, 2.0f);
                    }
                    if (gy > 1 && cell_is_substrate(s, gx, gy - 2)) {
                        float sod = (0.0009f + 0.0022f * c->detritus) * (c->o2 / (c->o2 + 0.08f)) * dt;
                        c->o2 = clampf(c->o2 - sod, 0.05f, 1.4f);
                    }
                }

                /* Stage 3: Deep-soil anaerobic denitrification (excess NO3- + organic C -> N2 gas) */
                float anoxic = clamp01((0.30f - c->o2) / 0.22f);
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
                /* Surface gas exchange near waterline (boosted by agitation, damped by duckweed) */
                if ((gy * GRID_CELL) <= s->waterline_y + GRID_CELL) {
                    float mat_open = 1.0f - 0.72f * s->surface_shade[gx];
                    float exch = (0.055f + 0.045f * s->env_agitation) * mat_open;
                    c->o2 += (0.88f - c->o2) * (exch * dt);
                }

                /* Suspended microalgae */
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

                float decay = c->water_algae * (0.0038f + 0.0050f * c->water_algae) * dt;
                c->water_algae = clampf(c->water_algae - decay, 0.002f, 1.0f);
                c->detritus = clampf(c->detritus + decay * 0.82f, 0.0f, 2.0f);
                c->o2 = clampf(c->o2 - c->water_algae * 0.0014f * dt, 0.05f, 1.4f);
            }
        }
    }
}

static void step_diffusion_and_convection(Sim *s, float dt) {
    /* Symmetric pairwise diffusion & gravity settling of detritus */
    memcpy(s->grid_tmp, s->grid, (size_t)(s->grid_w * s->grid_h) * sizeof(Cell));
    float diff_water  = clampf((0.24f + 0.06f * s->env_heat + 0.03f * s->env_agitation) * dt, 0.0f, 0.28f);
    float diff_iface  = clampf(0.14f * dt, 0.0f, 0.22f);
    float diff_sub    = clampf(0.055f * dt, 0.0f, 0.11f);
    float diff_sub_o2 = clampf(0.012f * dt, 0.0f, 0.035f);
    float settle      = clampf(0.12f * dt, 0.0f, 0.22f);

    static const int dirs[4][2] = {{-1,0}, {1,0}, {0,-1}, {0,1}};
    for (int gy = 0; gy < s->grid_h; gy++) {
        if (cell_is_air(s, gy)) continue;
        for (int gx = 0; gx < s->grid_w; gx++) {
            int idx = grid_idx(s, gx, gy);
            bool is_sub = cell_is_substrate(s, gx, gy);
            Cell *dst = &s->grid[idx];
            const Cell *src = &s->grid_tmp[idx];

            float do2 = 0.0f, dnh3 = 0.0f, dno3 = 0.0f, dalg = 0.0f;
            for (int k = 0; k < 4; k++) {
                int nx = gx + dirs[k][0];
                int ny = gy + dirs[k][1];
                if (nx < 0 || nx >= s->grid_w || ny < 0 || ny >= s->grid_h) continue;
                if (cell_is_air(s, ny)) continue;
                bool nb_sub = cell_is_substrate(s, nx, ny);
                const Cell *nc = &s->grid_tmp[grid_idx(s, nx, ny)];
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
                Cell *below = &s->grid[grid_idx(s, gx, gy + 1)];
                below->detritus = clampf(below->detritus + fallen, 0.0f, 2.0f);
            } else if (is_sub && gy + 1 < s->grid_h) {
                const Cell *below_src = &s->grid_tmp[grid_idx(s, gx, gy + 1)];
                if (src->detritus > below_src->detritus) {
                    float perc = (src->detritus - below_src->detritus) * clampf(0.006f * dt, 0.0f, 0.02f);
                    dst->detritus = clampf(dst->detritus - perc, 0.0f, 2.0f);
                    Cell *below = &s->grid[grid_idx(s, gx, gy + 1)];
                    below->detritus = clampf(below->detritus + perc, 0.0f, 2.0f);
                }
            }
        }
    }

    /* Mass-conserving horizontal dispersion of suspended floc & benthic surface detritus */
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

    /* Mass-conserving vertical convective overturn in open water */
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
}

static void step_glass_biofilm(Sim *s, float dt) {
    /* Local foliage shading onto front glass */
    int bio_n = s->bio_w * s->bio_h;
    memset(s->foliage_shade, 0, (size_t)bio_n);
    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active || p->height < 3.0f) continue;
        float sy = sim_substrate_y_at(s, p->x);
        float rx;
        if (p->kind == PLANT_CRYPT)      rx = p->height * 0.80f + 3.0f;
        else if (p->kind == PLANT_MOSS)  rx = p->height * 1.45f + 2.0f;
        else if (p->kind == PLANT_STEM)  rx = 5.5f;
        else                             rx = 4.5f;

        float peak = PLANT_SPECS[p->kind].glass_shade_peak;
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
                int v = (int)s->foliage_shade[row_off + bx] + (int)(peak * w);
                s->foliage_shade[row_off + bx] = (uint8_t)(v > 192 ? 192 : v);
            }
        }
    }

    /* Front-glass biofilm growth (thrives on ammonia + nitrate + light, shaded by nearby foliage) */
    for (int by = 0; by < s->bio_h; by++) {
        float y = (by + 0.5f) * BIO_CELL;
        if (y < s->waterline_y + 2) continue;
        int bio_row = by * s->bio_w;
        for (int bx = 0; bx < s->bio_w; bx++) {
            float x = (bx + 0.5f) * BIO_CELL;
            int bidx = bio_row + bx;
            if (y > sim_substrate_y_at(s, x) - 0.5f) {
                s->biofilm[bidx] = 0.0f;
                continue;
            }
            Cell *c = water_cell_at(s, x, y, NULL, NULL);
            float *bf = &s->biofilm[bidx];

            float fshade = (float)s->foliage_shade[bidx] * (1.0f / 255.0f);
            float bf_light = c->light * (1.0f - fshade);
            float eff_n = 1.55f * c->ammonia + 0.85f * c->nitrate;
            float n_lim = eff_n / (eff_n + 0.16f);
            float l_lim = bf_light / (bf_light + 0.24f);
            float grow = 0.0110f * l_lim * n_lim * (*bf + 0.045f) * (1.0f - *bf) * dt;
            float slough = (*bf) * (*bf) * (0.0012f + 0.0022f * fshade) * dt;
            *bf = clamp01(*bf + grow - slough);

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

void sim_step_environment(Sim *s, float dt) {
    step_weather_and_soil_pulse(s, dt);
    step_light_field(s);
    step_hardscape_biofilm(s, dt);
    step_cell_chemistry(s, dt);
    step_diffusion_and_convection(s, dt);
    step_glass_biofilm(s, dt);
}
