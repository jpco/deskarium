#include "sim_internal.h"

#include <math.h>

/* --- Shared benthic/epiphytic foraging helpers (used by snails & shrimp) --- */

static Rock *find_rock_near(Sim *s, float x, float y, float min_biofilm,
                            float top_pad, float max_below_top) {
    for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
        Rock *rk = &s->rocks[r];
        float rtop;
        if (!rk->active || rk->biofilm <= min_biofilm) continue;
        if (!sim_rock_top_y(rk, x, &rtop)) continue;
        if (max_below_top > 0.0f) {
            if (fabsf(y - rtop) < max_below_top) return rk;
        } else if (y >= rtop - top_pad && y <= rk->base_y + 2.0f) {
            return rk;
        }
    }
    return NULL;
}

static Plant *find_senescing_plant_at(Sim *s, float x, float y, float x_tol, float top_pad) {
    for (int p = 0; p < MAX_PLANTS; p++) {
        Plant *pl = &s->plants[p];
        if (!pl->active || pl->height <= 4.5f || !plant_is_senescing(pl)) continue;
        if (fabsf(pl->x - x) < x_tol) {
            float psy = plant_base_y(s, pl);
            if (y >= psy - pl->height - top_pad && y <= psy) {
                return pl;
            }
        }
    }
    return NULL;
}

static float nibble_senescing_plant(Sim *s, float x, float y, float x_tol,
                                    float top_pad, float rate, float yield, float dt) {
    Plant *pl = find_senescing_plant_at(s, x, y, x_tol, top_pad);
    if (!pl) return 0.0f;
    float nibble_px = fminf(pl->height - 4.0f, rate * dt);
    pl->height -= nibble_px;
    return nibble_px * yield;
}

/* --- Cleanup crew: detritus worms --- */

void sim_step_worms(Sim *s, float dt) {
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
        w->emerge += (target_emerge - w->emerge) * clamp01(0.4f * dt);

        /* Niche-partitioned bioturbation: R*_worms = 0.18 (< shrimp 0.22 floor) */
        Cell *c_feed = (c_sub->detritus >= c_top->detritus) ? c_sub : c_top;
        float eat = fminf(c_feed->detritus, (0.020f * (c_feed->detritus / (c_feed->detritus + 0.18f))) * dt);
        c_feed->detritus -= eat;
        c_top->ammonia  = clampf(c_top->ammonia  + eat * 0.55f, 0.0f, 1.5f);
        c_sub->detritus = clampf(c_sub->detritus + eat * 0.30f, 0.0f, 2.0f);
        c_wat->o2       = clampf(c_wat->o2       - eat * 0.045f, 0.05f, 1.4f);

        float met = 0.0038f * dt;
        w->energy = clamp01(w->energy + eat * 0.38f - met);

        if (w->energy > 0.88f && rng_f(s) < 0.0011f * dt) {
            if (spawn_worm(s, w->x + rng_range(s, -14.0f, 14.0f), 0.45f, 0.0f) >= 0) {
                w->energy -= 0.56f;
            }
        } else if (w->energy > 0.65f && w->age > 600.0f && rng_f(s) < 0.0008f * dt) {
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

/* --- Glass-grazing snails & egg clutches --- */

static void step_snail_eggs(Sim *s, float dt) {
    for (int i = 0; i < MAX_EGGS; i++) {
        EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        Cell *ec = &s->grid[grid_idx(s, px_to_gx(s, e->x), px_to_gy(s, e->y))];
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
}

static bool snail_has_alt_food(Sim *s, const Snail *sn, int gx, const Cell *c, bool dw_reachable) {
    if (dw_reachable) return true;

    int wseg = -1;
    if (sim_point_on_wood(s, sn->x, sn->y, &wseg) && wseg >= 0 && s->wood[wseg].biofilm > 0.12f) {
        return true;
    }
    if (find_rock_near(s, sn->x, sn->y, 0.12f, 4.0f, 0.0f) != NULL) {
        return true;
    }
    if (find_senescing_plant_at(s, sn->x, sn->y, 6.5f, 2.0f) != NULL) {
        return true;
    }

    float sub_here = sim_substrate_y_at(s, sn->x);
    if (sn->y >= sub_here - 7.0f) {
        const Cell *cs_here = &s->grid[grid_idx(s, gx, px_to_gy(s, sub_here + 3.0f))];
        if (cs_here->detritus > 0.34f || c->detritus > 0.11f) {
            return true;
        }
    }
    return false;
}

static bool snail_steer_alt_food(const Sim *s, const Snail *sn, int gx,
                                 int near_dw_idx, float *steer_x, float *steer_y) {
    float best_d2 = 28.0f * 28.0f;
    float tx = sn->x, ty = sn->y;
    bool found = false;

    if (near_dw_idx >= 0 && sn->y <= (float)s->waterline_y + 30.0f) {
        const Duckweed *dw = &s->duckweed[near_dw_idx];
        float dx = dw->x - sn->x;
        float dy = ((float)s->waterline_y + fminf(dw->root_len * 0.6f, 6.0f)) - sn->y;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; tx = dw->x; ty = sn->y + dy; found = true; }
    }
    for (int p = 0; p < MAX_PLANTS; p++) {
        const Plant *pl = &s->plants[p];
        if (!pl->active || pl->height <= 5.0f || !plant_is_senescing(pl)) continue;
        float py = plant_base_y(s, pl) - pl->height * 0.5f;
        float dx = pl->x - sn->x, dy = py - sn->y;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; tx = pl->x; ty = py; found = true; }
    }
    for (int w = 0; w < s->num_wood && w < MAX_WOOD_SEGS; w++) {
        const WoodSeg *ws = &s->wood[w];
        if (!ws->active || ws->biofilm <= 0.22f) continue;
        float wx, wy;
        bezier_pt(ws, 0.5f, &wx, &wy);
        float dx = wx - sn->x, dy = wy - sn->y;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; tx = wx; ty = wy; found = true; }
    }
    for (int r = 0; r < s->num_rocks && r < MAX_ROCKS; r++) {
        const Rock *rk = &s->rocks[r];
        if (!rk->active || rk->biofilm <= 0.22f) continue;
        float ry = rk->base_y - rk->ry * 0.65f;
        float dx = rk->x - sn->x, dy = ry - sn->y;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; tx = rk->x; ty = ry; found = true; }
    }

    float sub_loc = sim_substrate_y_at(s, sn->x);
    if (sn->y >= sub_loc - 24.0f) {
        const Cell *cs_loc = &s->grid[grid_idx(s, gx, px_to_gy(s, sub_loc + 3.0f))];
        const Cell *cw_loc = &s->grid[grid_idx(s, gx, px_to_gy(s, sub_loc - 3.0f))];
        if (cs_loc->detritus > 0.38f || cw_loc->detritus > 0.12f) {
            float dy = (sub_loc - 2.5f) - sn->y;
            float d2 = dy * dy;
            if (d2 < best_d2) { best_d2 = d2; tx = sn->x; ty = sub_loc - 2.5f; found = true; }
        }
    }

    if (found) {
        float dx = tx - sn->x, dy = ty - sn->y;
        float dlen = sqrtf(dx * dx + dy * dy);
        if (dlen > 0.5f) {
            *steer_x = dx / dlen;
            *steer_y = dy / dlen;
        }
    }
    return found;
}

static void snail_graze(Sim *s, const Snail *sn, Cell *c, float sub_y, float dt,
                        float *grazed_out, float *scav_out) {
    /* Front-glass biofilm right under foot */
    float *center_bf = &s->biofilm[bio_idx(s, px_to_bx(s, sn->x), px_to_by(s, sn->y))];
    float grazed = fminf(*center_bf, 0.18f * dt);
    *center_bf -= grazed;

    /* Duckweed root periphyton & senescing frond cleanup at waterline */
    if (sn->y <= (float)s->waterline_y + 13.0f) {
        for (int j = 0; j < MAX_DUCKWEED; j++) {
            Duckweed *dw = &s->duckweed[j];
            if (!dw->active) continue;
            if (fabsf(dw->x - sn->x) < 6.0f && sn->y <= (float)s->waterline_y + dw->root_len + 3.5f) {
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

    /* Driftwood & river-boulder aufwuchs biofilm */
    int wseg = -1;
    if (sim_point_on_wood(s, sn->x, sn->y, &wseg) && wseg >= 0) {
        float avail_hb = fmaxf(0.0f, s->wood[wseg].biofilm - 0.04f);
        float htake = fminf(avail_hb, 0.065f * dt);
        s->wood[wseg].biofilm -= htake;
        grazed += htake * 1.4f;
    } else {
        Rock *rk = find_rock_near(s, sn->x, sn->y, 0.04f, 4.0f, 0.0f);
        if (rk) {
            float avail_hb = fmaxf(0.0f, rk->biofilm - 0.04f);
            float htake = fminf(avail_hb, 0.065f * dt);
            rk->biofilm -= htake;
            grazed += htake * 1.4f;
        }
    }

    /* Senescing submerged plant foliage */
    grazed += nibble_senescing_plant(s, sn->x, sn->y, 6.5f, 2.0f, 0.18f, 0.40f, dt);

    /* Rich bottom detritus / carrion hotspots strictly above worm/shrimp refuges */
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

    *grazed_out = grazed;
    *scav_out = scav;
}

void sim_step_snails(Sim *s, float dt) {
    step_snail_eggs(s, dt);

    for (int i = 0; i < MAX_SNAILS; i++) {
        Snail *sn = &s->snails[i];
        if (!sn->active) continue;

        int bx = px_to_bx(s, sn->x);
        int by = px_to_by(s, sn->y);
        int gx = 0;
        Cell *c = water_cell_at(s, sn->x, sn->y, &gx, NULL);
        float local_bf = s->biofilm[bio_idx(s, bx, by)];

        /* 3x3 neighborhood biofilm scan so snails don't seal up on freshly grazed spots */
        float near_bf = local_bf;
        for (int dy = -1; dy <= 1; dy++) {
            int nby = clampi(by + dy, 0, s->bio_h - 1);
            for (int dx = -1; dx <= 1; dx++) {
                int nbx = clampi(bx + dx, 0, s->bio_w - 1);
                float v = s->biofilm[bio_idx(s, nbx, nby)];
                if (v > near_bf) near_bf = v;
            }
        }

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
        bool alt_food_here = snail_has_alt_food(s, sn, gx, c, dw_reachable);

        /* Estivation (sealed shell) on genuine famine or toxic upper water */
        bool bad_water = (c->ammonia > 0.42f || c->o2 < 0.22f);
        if (!sn->estivating) {
            if ((bad_water && near_surface) || (sn->energy < 0.16f && near_bf < 0.035f && !alt_food_here)) {
                sn->estivating = true;
                sn->vx = 0.0f;
                sn->vy = 0.0f;
            }
        } else if (c->o2 > 0.30f && c->ammonia < 0.34f &&
                   (near_bf > 0.095f || alt_food_here || sn->energy > 0.28f)) {
            sn->estivating = false;
        }

        if (sn->estivating) {
            sn->age += dt * 0.14f;
            float met = 0.00018f * dt;
            sn->energy = clamp01(sn->energy - met);
            c->o2 = clampf(c->o2 - met * 0.20f, 0.05f, 1.4f);
            if (sn->energy <= 0.01f || sn->age >= sn->max_age) {
                c->detritus = clampf(c->detritus + 0.18f, 0.0f, 2.0f);
                sn->active = false;
            }
            continue;
        }

        sn->age += dt;
        float steer_x = cosf(sn->heading);
        float steer_y = sinf(sn->heading);

        if (c->ammonia > 0.24f || c->o2 < 0.32f) {
            steer_x *= 0.25f;
            steer_y = -2.2f;
        } else {
            bool steered_alt = (sn->energy < 0.45f && near_bf < 0.045f) &&
                               snail_steer_alt_food(s, sn, gx, near_dw_idx, &steer_x, &steer_y);
            if (!steered_alt) {
                float best_val = local_bf;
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

        /* Short-range spacing repulsion keeps snails spread across the pane */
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
        while (dh > (float)M_PI)  dh -= TWO_PI_F;
        while (dh < -(float)M_PI) dh += TWO_PI_F;
        sn->heading += dh * clamp01(1.4f * dt);
        while (sn->heading > (float)M_PI)  sn->heading -= TWO_PI_F;
        while (sn->heading < -(float)M_PI) sn->heading += TWO_PI_F;

        float dim_bold_sn = clamp01((0.45f - s->ambient_light) / 0.25f);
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

        float grazed = 0.0f, scav = 0.0f;
        snail_graze(s, sn, c, sub_y, dt, &grazed, &scav);

        sn->size = clampf(sn->size + (0.00045f + 0.00065f * sn->energy) * dt, 0.50f, 1.32f);
        float nh3_stress = (c->ammonia > 0.35f) ? (c->ammonia - 0.35f) * 0.012f : 0.0f;
        float met = (0.0052f + (c->o2 < 0.22f ? 0.003f : 0.0f) + nh3_stress) * dt;
        sn->energy = clamp01(sn->energy + grazed * 0.135f + scav * 0.42f - met);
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

/* --- Dwarf shrimp --- */

static void shrimp_step_hiding(Sim *s, Shrimp *sh, Cell *c, Cell *c_sub,
                               float sy, bool toxic_bottom, float dt) {
    sh->age += dt * 0.18f;
    sh->anim_phase += dt * 1.2f;
    if (!toxic_bottom && s->num_wood > 0) {
        float shelter_x = 0.5f * (s->wood[0].x0 + s->wood[0].x1);
        if (fabsf(shelter_x - sh->x) < 42.0f) {
            sh->x += clampf((shelter_x - sh->x) * 0.25f, -1.6f, 1.6f) * dt;
        }
    }
    float target_y = toxic_bottom ? fmaxf((float)s->waterline_y + 16.0f, sy - 38.0f) : (sy - 3.0f);
    sh->y += (target_y - sh->y) * clamp01(1.8f * dt);

    float nh3_stress = (c->ammonia > 0.32f) ? (c->ammonia - 0.32f) * 0.006f : 0.0f;
    float met = (0.000045f + (c->o2 < 0.24f ? 0.002f : 0.0f) + nh3_stress) * dt;
    if (!toxic_bottom) {
        float avail_hide = fmaxf(0.0f, c_sub->detritus - 0.20f);
        float nibble = fminf(avail_hide, 0.0025f * dt);
        c_sub->detritus -= nibble;
        float w_nib = fminf(c->detritus, 0.0035f * dt);
        c->detritus -= w_nib;
        float *hbf = &s->biofilm[bio_idx(s, px_to_bx(s, sh->x), px_to_by(s, sh->y))];
        float b_nib = fminf(*hbf, 0.0014f * dt);
        *hbf -= b_nib;
        sh->energy = clamp01(sh->energy + (nibble + w_nib + b_nib * 0.55f) * 0.52f - met);

        if (sh->berried_timer > 0.0f) {
            sh->berried_timer -= dt * 0.5f;
            if (sh->berried_timer <= 0.0f) {
                sh->berried_timer = 0.0f;
                spawn_shrimp(s, sh->x + rng_range(s, -6.0f, 6.0f), sh->y - 2.0f, 0.60f, 0.60f, 0.0f);
            }
        }
    } else {
        sh->energy = clamp01(sh->energy - met);
    }
    c->o2 = clampf(c->o2 - met * 0.25f, 0.05f, 1.4f);

    if (sh->energy <= 0.01f || sh->age >= sh->max_age) {
        c->detritus = clampf(c->detritus + 0.16f, 0.0f, 2.0f);
        sh->active = false;
    }
}

static void shrimp_move(Sim *s, Shrimp *sh, float sy, bool toxic_bottom, float dt) {
    if (toxic_bottom && sh->y > sy - 12.0f) {
        sh->swimming = true;
        sh->state_timer = fmaxf(sh->state_timer, 1.0f);
        sh->vy = -5.5f;
    }

    if (sh->state_timer <= 0.0f) {
        float dim_bold = clamp01((0.45f - s->ambient_light) / 0.25f);
        sh->swimming = !sh->swimming;
        if (sh->swimming) {
            sh->state_timer = rng_range(s, 1.8f, 5.0f) * (1.06f - 0.14f * dim_bold);
            sh->vx = rng_range(s, -15.0f, 15.0f);
            if (fabsf(sh->vx) < 5.0f) sh->vx = (sh->facing >= 0) ? 9.0f : -9.0f;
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
                    sh->y += (root_y - sh->y) * clamp01(3.0f * dt);
                    break;
                }
            }
        }
        if (!on_duckweed) {
            sh->x += sh->vx * dt;
            bool on_hard = false;
            float surf_y = sim_surface_y_at(s, sh->x, &on_hard);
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
            sh->y += (target_y - sh->y) * clamp01(2.2f * dt);
        }
    }
}

static float shrimp_forage(Sim *s, int idx, Shrimp *sh, Cell *c, Cell *c_sub, float sy, float dt) {
    /* Beddington-DeAngelis local foraging interference */
    int near_sh = 0;
    for (int j = 0; j < MAX_SHRIMP; j++) {
        if (j == idx || !s->shrimp[j].active || s->shrimp[j].hiding) continue;
        float dx = sh->x - s->shrimp[j].x;
        float dy = sh->y - s->shrimp[j].y;
        float d2 = dx * dx + dy * dy;
        if (d2 < 676.0f) {
            near_sh++;
            if (d2 > 0.04f && d2 < 100.0f) {
                sh->x += (dx / sqrtf(d2)) * 0.8f * dt;
            }
        }
    }
    float crowd_eff = 1.0f / (1.0f + 0.28f * (float)near_sh);

    /* Epibenthic / water-column floc grazing */
    float d1 = fminf(c->detritus, (0.014f * crowd_eff * (c->detritus / (c->detritus + 0.10f))) * dt);
    c->detritus -= d1;
    float food = d1;

    if (sh->y > sy - 10.0f) {
        /* Surface sand skim strictly above 0.22 (> R*_worms = 0.18) */
        float avail_sub = fmaxf(0.0f, c_sub->detritus - 0.22f);
        float d2 = fminf(avail_sub, (0.011f * crowd_eff * (avail_sub / (avail_sub + 0.12f))) * dt);
        c_sub->detritus -= d2;
        food += d2;
    } else {
        bool grazed_dw = false;
        if (sh->y < (float)s->waterline_y + 16.0f) {
            for (int j = 0; j < MAX_DUCKWEED; j++) {
                Duckweed *dw = &s->duckweed[j];
                if (dw->active && fabsf(dw->x - sh->x) < 7.5f) {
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
                if (s->plants[p].active && fabsf(s->plants[p].x - sh->x) < 7.0f) {
                    float avail_a = fmaxf(0.0f, c->water_algae - 0.012f);
                    float atake = fminf(avail_a, 0.0065f * crowd_eff * dt);
                    c->water_algae -= atake;
                    food += atake * 0.75f;
                    break;
                }
            }
        }
    }

    food += nibble_senescing_plant(s, sh->x, sh->y, 7.5f, 3.0f, 0.12f * crowd_eff, 0.036f, dt);

    float *bf = &s->biofilm[bio_idx(s, px_to_bx(s, sh->x), px_to_by(s, sh->y))];
    float btake = fminf(*bf, 0.0095f * crowd_eff * dt);
    *bf -= btake;
    food += btake * 0.55f;

    int wseg = -1;
    if (sim_point_on_wood(s, sh->x, sh->y + 3.5f, &wseg) && wseg >= 0) {
        float wtake = fminf(s->wood[wseg].biofilm, 0.0055f * crowd_eff * dt);
        s->wood[wseg].biofilm = clamp01(s->wood[wseg].biofilm - wtake * 0.35f);
        food += wtake * 0.50f;
    } else {
        Rock *rk = find_rock_near(s, sh->x, sh->y, 0.0f, 0.0f, 6.5f);
        if (rk) {
            float rtake = fminf(rk->biofilm, 0.0045f * crowd_eff * dt);
            rk->biofilm = clamp01(rk->biofilm - rtake * 0.35f);
            food += rtake * 0.45f;
        }
    }

    return food;
}

void sim_step_shrimp(Sim *s, float dt) {
    for (int i = 0; i < MAX_SHRIMP; i++) {
        Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;

        float sy = sim_substrate_y_at(s, sh->x);
        int gx = 0;
        Cell *c = water_cell_at(s, sh->x, sh->y, &gx, NULL);
        Cell *c_sub = &s->grid[grid_idx(s, gx, px_to_gy(s, sy + 4.0f))];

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
        } else if (!toxic_bottom &&
                   (c_sub->detritus > 0.29f || c->detritus > 0.085f || sh->energy > 0.36f)) {
            sh->hiding = false;
        }

        if (sh->hiding) {
            shrimp_step_hiding(s, sh, c, c_sub, sy, toxic_bottom, dt);
            continue;
        }

        sh->age += dt;
        sh->size = clampf(sh->size + 0.00024f * dt, 0.58f, 1.05f);
        sh->anim_phase += dt * (sh->swimming ? 12.0f : 4.5f);
        sh->state_timer -= dt;

        shrimp_move(s, sh, sy, toxic_bottom, dt);

        sy = sim_substrate_y_at(s, sh->x);
        if (sh->x < 8.0f) { sh->x = 8.0f; sh->vx = fabsf(sh->vx); sh->facing = 1; }
        if (sh->x > (float)s->width - 8.0f) { sh->x = (float)s->width - 8.0f; sh->vx = -fabsf(sh->vx); sh->facing = -1; }
        if (sh->y < (float)s->waterline_y + 4.5f) { sh->y = (float)s->waterline_y + 4.5f; sh->vy = fabsf(sh->vy); }
        if (sh->y > sy - 2.0f) { sh->y = sy - 2.0f; sh->vy = -fabsf(sh->vy) * 0.5f; }

        c = water_cell_at(s, sh->x, sh->y, &gx, NULL);
        c_sub = &s->grid[grid_idx(s, gx, px_to_gy(s, sy + 4.0f))];

        float food = sh->swimming ? 0.0f : shrimp_forage(s, i, sh, c, c_sub, sy, dt);

        float nh3_stress = (c->ammonia > 0.36f) ? (c->ammonia - 0.36f) * 0.008f : 0.0f;
        float met = (0.0023f + (sh->swimming ? 0.0007f : 0.0f)
                   + (c->o2 < 0.20f ? 0.005f : 0.0f) + nh3_stress) * dt;
        sh->energy = clamp01(sh->energy + food * 0.54f - met);
        c->o2       = clampf(c->o2       - met * 0.35f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + food * 0.42f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.42f, 0.0f, 2.0f);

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
            if (sh->age >= sh->max_age && sh->berried_timer > 0.0f && sh->berried_timer < 180.0f &&
                c->ammonia < 0.32f && c->o2 > 0.26f) {
                spawn_shrimp(s, sh->x + rng_range(s, -4.0f, 4.0f), sh->y - 2.0f, 0.60f, 0.58f, 0.0f);
            }
            c->detritus = clampf(c->detritus + 0.18f, 0.0f, 2.0f);
            sh->active = false;
        }
    }
}

/* --- Fingernail clams (Sphaeriidae) --- */

void sim_step_clams(Sim *s, float dt) {
    for (int i = 0; i < MAX_CLAMS; i++) {
        Clam *cl = &s->clams[i];
        if (!cl->active) continue;

        float sy = sim_substrate_y_at(s, cl->x);
        int gx = 0, gy_w1 = 0;
        Cell *c_w1 = water_cell_at(s, cl->x, sy - 4.0f, &gx, &gy_w1);
        int gy_w2 = (gy_w1 > 0 && !cell_is_air(s, gy_w1 - 1)) ? (gy_w1 - 1) : gy_w1;
        Cell *c_w2  = &s->grid[grid_idx(s, gx, gy_w2)];
        Cell *c_sub = &s->grid[grid_idx(s, gx, px_to_gy(s, sy + 3.0f))];

        float avail_a1 = fmaxf(0.0f, c_w1->water_algae - 0.006f);
        float avail_a2 = fmaxf(0.0f, c_w2->water_algae - 0.006f);
        float avail_a  = 0.55f * avail_a1 + 0.45f * avail_a2;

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

        float target_siphon = cl->closed ? 0.0f : clampf(0.45f + 0.55f * cl->energy, 0.35f, 1.0f);
        cl->siphon += (target_siphon - cl->siphon) * clamp01(0.9f * dt);
        float target_y = sy + (cl->closed ? 2.2f : 1.5f);
        cl->y += (target_y - cl->y) * clamp01(1.2f * dt);

        if (cl->closed) {
            cl->age += dt * 0.05f;
            float met = 0.000004f * dt;
            cl->energy = clamp01(cl->energy - met);
            c_w1->o2 = clampf(c_w1->o2 - met * 0.20f, 0.05f, 1.4f);
            if (cl->energy <= 0.01f || cl->age >= cl->max_age) {
                c_sub->detritus = clampf(c_sub->detritus + 0.14f, 0.0f, 2.0f);
                cl->active = false;
            }
            continue;
        }

        cl->age += dt;
        cl->size = clampf(cl->size + (0.00008f + 0.00014f * cl->energy) * dt, 0.55f, 1.15f);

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

        int near_clams = 0;
        for (int j = 0; j < MAX_CLAMS; j++) {
            if (j == i || !s->clams[j].active || s->clams[j].closed) continue;
            if (fabsf(cl->x - s->clams[j].x) < 28.0f) near_clams++;
        }
        float crowd_eff = 1.0f / (1.0f + 0.35f * (float)near_clams);

        /* Filter suspended phytoplankton & excess water floc strictly above 0.022 */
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
        c_sub->detritus = clampf(c_sub->detritus + take_a * 0.55f + take_d * 0.45f, 0.0f, 2.0f);

        float nh3_stress = (c_w1->ammonia > 0.32f) ? (c_w1->ammonia - 0.32f) * 0.008f : 0.0f;
        float met = (0.00080f + (c_w1->o2 < 0.22f ? 0.003f : 0.0f) + nh3_stress) * dt;
        cl->energy = clamp01(cl->energy + take_a * 0.72f + take_d * 0.42f - met);
        c_w1->o2      = clampf(c_w1->o2      - met * 0.25f, 0.05f, 1.4f);
        c_w1->ammonia = clampf(c_w1->ammonia + food * 0.35f, 0.0f, 1.5f);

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

/* --- Microfauna (ostracods & copepods) --- */

void sim_step_microfauna(Sim *s, float dt) {
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;

        m->age += dt;
        m->hop_timer -= dt;
        if (m->hop_timer <= 0.0f) {
            float day_photo = clamp01((s->ambient_light - 0.30f) / 0.35f);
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

        Cell *c = water_cell_at(s, m->x, m->y, NULL, NULL);

        float avail_a = fmaxf(0.0f, c->water_algae - 0.005f);
        float eat_a = fminf(avail_a, (0.135f * avail_a) * dt);
        c->water_algae -= eat_a;
        float eat_d = fminf(c->detritus, (0.025f * c->detritus) * dt);
        c->detritus -= eat_d;
        float food = eat_a + eat_d * 0.55f;

        float met = (0.0024f + (c->o2 < 0.22f ? 0.005f : 0.0f)) * dt;
        m->energy = clamp01(m->energy + food * 1.65f - met);
        c->o2       = clampf(c->o2       - met * 0.12f, 0.05f, 1.4f);
        c->ammonia  = clampf(c->ammonia  + food * 0.40f, 0.0f, 1.5f);
        c->detritus = clampf(c->detritus + food * 0.45f, 0.0f, 2.0f);

        if (m->energy > 0.80f && rng_f(s) < 0.014f * dt) {
            if (spawn_micro(s, m->x + rng_range(s, -4.0f, 4.0f), m->y + rng_range(s, -4.0f, 4.0f), 0.46f, 0.0f) >= 0) {
                m->energy -= 0.42f;
            }
        } else if (m->energy > 0.68f && m->age > 260.0f && rng_f(s) < 0.0007f * dt) {
            if (spawn_propagule(s, PROP_EPHIPPIUM, m->x, m->y,
                                rng_range(s, 400.0f, 3600.0f), rng_range(s, 85000.0f, 170000.0f)) >= 0) {
                m->energy -= 0.14f;
            }
        } else if (m->energy <= 0.02f || m->age >= m->max_age) {
            c->detritus = clampf(c->detritus + 0.04f, 0.0f, 2.0f);
            if (m->age > 220.0f && rng_f(s) < 0.28f) {
                spawn_propagule(s, PROP_EPHIPPIUM, m->x, m->y,
                                rng_range(s, 400.0f, 3600.0f), rng_range(s, 85000.0f, 170000.0f));
            }
            m->active = false;
        }
    }
}

/* --- Top trophic layer: Hydra micro-predators --- */

void sim_step_hydra(Sim *s, float dt) {
    for (int i = 0; i < MAX_HYDRA; i++) {
        Hydra *h = &s->hydra[i];
        if (!h->active) continue;

        h->age += dt;
        if (h->anchor_kind == HYDRA_ANCHOR_PLANT &&
            h->anchor_idx >= 0 && h->anchor_idx < MAX_PLANTS && s->plants[h->anchor_idx].active) {
            const Plant *p = &s->plants[h->anchor_idx];
            float sy = sim_substrate_y_at(s, p->x);
            float sway = sinf((float)s->sim_time * 0.9f + p->phase) * (2.5f * h->anchor_frac);
            h->x = p->x + sway;
            h->y = sy - p->height * h->anchor_frac;
        } else if (h->anchor_kind == HYDRA_ANCHOR_DUCKWEED &&
                   h->anchor_idx >= 0 && h->anchor_idx < MAX_DUCKWEED && s->duckweed[h->anchor_idx].active) {
            const Duckweed *dw = &s->duckweed[h->anchor_idx];
            float sway = sinf((float)s->sim_time * 1.1f + dw->phase) * 1.2f;
            h->x = dw->x + sway;
            h->y = (float)s->waterline_y + dw->root_len * clampf(h->anchor_frac, 0.35f, 0.90f);
            h->angle = (float)(M_PI * 0.5) + 0.25f * sinf(h->phase);
        } else {
            h->anchor_kind = HYDRA_ANCHOR_GLASS;
            h->anchor_idx = -1;
        }

        if (h->digest_flash > 0.0f) {
            h->digest_flash = fmaxf(0.0f, h->digest_flash - dt * 0.8f);
        }

        float sway_ang = h->angle + 0.25f * sinf((float)s->sim_time * 1.1f + h->phase);
        float tip_x = h->x + cosf(sway_ang) * (h->length + 3.0f);
        float tip_y = h->y + sinf(sway_ang) * (h->length + 3.0f);

        if (h->energy < 0.94f) {
            const float reach2 = 13.0f * 13.0f;
            for (int m = 0; m < MAX_MICROFAUNA; m++) {
                Microfauna *prey = &s->microfauna[m];
                if (!prey->active) continue;
                float dx = prey->x - tip_x;
                float dy = prey->y - tip_y;
                if (dx * dx + dy * dy <= reach2) {
                    prey->active = false;
                    h->energy = clamp01(h->energy + 0.38f);
                    h->digest_flash = 1.0f;
                    break;
                }
            }
        }

        Cell *c = water_cell_at(s, h->x, h->y, NULL, NULL);

        float nh3_stress = (c->ammonia > 0.35f) ? (c->ammonia - 0.35f) * 0.010f : 0.0f;
        float met = (0.00120f + (c->o2 < 0.25f ? 0.003f : 0.0f) + nh3_stress) * dt;
        h->energy = clamp01(h->energy - met);
        h->length = 4.2f + 4.0f * h->energy;
        c->ammonia = clampf(c->ammonia + met * 0.18f, 0.0f, 1.5f);

        if (h->energy > 0.86f && rng_f(s) < 0.0038f * dt) {
            HydraAnchor child_ak = h->anchor_kind;
            int child_idx = h->anchor_idx;
            float child_frac = clampf(h->anchor_frac + (rng_f(s) < 0.5f ? -1.0f : 1.0f) * rng_range(s, 0.16f, 0.28f),
                                      0.35f, 0.85f);
            if ((child_ak == HYDRA_ANCHOR_DUCKWEED || h->y < (float)s->waterline_y + 36.0f) &&
                rng_f(s) < 0.45f) {
                for (int j = 0; j < MAX_DUCKWEED; j++) {
                    const Duckweed *dw = &s->duckweed[j];
                    if (dw->active && dw->root_len >= 5.0f && fabsf(dw->x - h->x) < 28.0f &&
                        !(h->anchor_kind == HYDRA_ANCHOR_DUCKWEED && j == h->anchor_idx)) {
                        child_ak = HYDRA_ANCHOR_DUCKWEED;
                        child_idx = j;
                        break;
                    }
                }
            } else if (child_ak == HYDRA_ANCHOR_PLANT && rng_f(s) < 0.35f) {
                for (int p = 0; p < MAX_PLANTS; p++) {
                    if (p != child_idx && s->plants[p].active && s->plants[p].height > 20.0f &&
                        fabsf(s->plants[p].x - h->x) < 28.0f) {
                        child_idx = p;
                        child_frac = rng_range(s, 0.38f, 0.82f);
                        break;
                    }
                }
            }
            if (spawn_hydra(s, h->x + rng_range(s, -16.0f, 16.0f),
                            h->y + rng_range(s, -14.0f, 14.0f),
                            child_ak, child_idx, child_frac, 0.52f, 0.0f) >= 0) {
                h->energy -= 0.40f;
            }
        } else if (h->energy > 0.65f && h->age > 500.0f && rng_f(s) < 0.0007f * dt) {
            if (spawn_propagule(s, PROP_HYDRA_CYST, h->x, h->y,
                                rng_range(s, 500.0f, 3800.0f), rng_range(s, 85000.0f, 170000.0f)) >= 0) {
                h->energy -= 0.14f;
            }
        } else if (h->energy <= 0.02f || h->age >= h->max_age) {
            c->detritus = clampf(c->detritus + 0.07f, 0.0f, 2.0f);
            if (h->age > 350.0f && rng_f(s) < 0.55f) {
                spawn_propagule(s, PROP_HYDRA_CYST, h->x, h->y,
                                rng_range(s, 500.0f, 3800.0f), rng_range(s, 85000.0f, 170000.0f));
            }
            h->active = false;
        }
    }
}
