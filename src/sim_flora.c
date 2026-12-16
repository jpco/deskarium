#include "sim_internal.h"

#include <math.h>

static bool plant_stratum_crowded(const Sim *s, float x, bool is_understory, float min_sep) {
    for (int j = 0; j < MAX_PLANTS; j++) {
        if (s->plants[j].active &&
            plant_is_understory(s->plants[j].kind) == is_understory &&
            fabsf(s->plants[j].x - x) < min_sep) {
            return true;
        }
    }
    return false;
}

static bool duckweed_spot_blocked(const Sim *s, float x, float min_sep) {
    for (int j = 0; j < MAX_DUCKWEED; j++) {
        if (s->duckweed[j].active && fabsf(s->duckweed[j].x - x) < min_sep) {
            return true;
        }
    }
    return false;
}

void sim_step_plants(Sim *s, float dt) {
    /* Nocturnal dark-phase quiescence: aquatic plants conserve starch overnight
     * while multi-day winter/shade starvation still thins them. */
    float diurnal_pace = 0.22f + 0.78f * clamp01((s->ambient_light - 0.22f) / 0.14f);

    for (int i = 0; i < MAX_PLANTS; i++) {
        Plant *p = &s->plants[i];
        if (!p->active) continue;

        const PlantSpec *sp = &PLANT_SPECS[p->kind];
        p->age += dt * diurnal_pace;
        float age_frac = p->age / fmaxf(600.0f, p->max_age);
        float sen_factor = (age_frac > 0.72f)
            ? clampf(1.0f - (age_frac - 0.72f) / 0.30f, 0.10f, 1.0f)
            : 1.0f;

        /* Canopy competition: taller nearby plants cast shade on shorter neighbors */
        float canopy_shade = 0.0f;
        for (int j = 0; j < MAX_PLANTS; j++) {
            if (j == i || !s->plants[j].active) continue;
            float dx = fabsf(s->plants[j].x - p->x);
            if (dx < 15.0f && s->plants[j].height > p->height + 8.0f) {
                float shade_w = (s->plants[j].kind == PLANT_STEM) ? 0.28f : 0.20f;
                canopy_shade += shade_w * (1.0f - dx / 15.0f);
            }
        }
        canopy_shade = clampf(canopy_shade, 0.0f, 0.62f) * sp->canopy_shade_mul;

        float sy = plant_base_y(s, p);
        int gx = px_to_gx(s, p->x);
        int gy_root = px_to_gy(s, sim_substrate_y_at(s, p->x) + 4.0f);
        Cell *c_root = &s->grid[grid_idx(s, gx, gy_root)];
        Cell *c_mid  = water_cell_at(s, p->x, sy - p->height * 0.55f, NULL, NULL);
        Cell *c_top  = water_cell_at(s, p->x, sy - p->height * 0.90f, NULL, NULL);

        float light = (0.45f * c_mid->light + 0.55f * c_top->light) * (1.0f - canopy_shade);
        float l_curve;
        if (sp->use_hill_light) {
            /* Sun-plant Hill curve (n=1.75, K=0.40): Val wins winter/shade, Rotala shines in summer */
            float lp = powf(fmaxf(0.0f, light), 1.75f);
            l_curve = lp / (lp + 0.201f);
        } else {
            l_curve = light / (light + sp->k_light);
        }

        float root_n = sp->no3_aff * c_root->nitrate + sp->nh3_aff * c_root->ammonia;
        float mid_n  = sp->no3_aff * c_mid->nitrate  + sp->nh3_aff * c_mid->ammonia;
        float avail_n = sp->root_w * root_n + (1.0f - sp->root_w) * mid_n;
        float n_factor = avail_n / (avail_n + sp->k_n);

        float rel_h = p->height / fmaxf(8.0f, p->max_height);
        float photo = sp->photo_max * l_curve * n_factor * sen_factor * dt;
        float resp_raw = (sp->resp_base + sp->resp_h * rel_h) * dt;
        float resp = resp_raw * (0.28f + 0.72f * p->energy) * (0.35f + 0.65f * diurnal_pace);

        /* Pull nitrate & ammonia scaled by physical plant mass, with exudate recycling */
        float n_take = photo * 0.24f * sp->size_wt;
        float root_share = n_take * sp->root_w;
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
        float flux_photo = actual_photo * sp->size_wt;
        float flux_resp  = resp * sp->size_wt;
        c_mid->o2 = clampf(c_mid->o2 + flux_photo * 0.55f - flux_resp * 0.62f, 0.05f, 1.4f);
        c_top->o2 = clampf(c_top->o2 + flux_photo * 0.38f - flux_resp * 0.22f, 0.05f, 1.4f);
        if (sp->root_w > 0.30f) {
            c_root->o2 = clampf(c_root->o2 + flux_photo * 0.22f, 0.05f, 1.4f);
        }

        float turnover = sp->size_wt * (0.0015f + 0.0017f * rel_h + (1.0f - sen_factor) * 0.0050f) * dt;
        float recycle  = (p->height >= p->max_height * 0.92f) ? 0.80f : 0.45f;
        c_root->detritus = clampf(c_root->detritus + turnover * 0.85f + taken * recycle * 0.70f, 0.0f, 2.0f);
        c_mid->detritus  = clampf(c_mid->detritus  + taken * recycle * 0.30f, 0.0f, 2.0f);

        p->energy = clamp01(p->energy + (actual_photo - resp) * 1.4f);

        if (age_frac > 0.72f) {
            p->health = clampf(p->health - 0.004f * (1.2f - sen_factor) * diurnal_pace * dt, 0.12f, 1.0f);
            float dieback = (sp->is_understory ? 0.018f : 0.040f) * (1.0f - sen_factor) * diurnal_pace * dt;
            p->height -= dieback;
            c_mid->detritus = clampf(c_mid->detritus + dieback * 0.05f * sp->size_wt, 0.0f, 2.0f);
        } else if (p->energy > 0.50f) {
            float grow_px = (p->energy - 0.46f) * sp->grow_rate * dt;
            if (p->height < p->max_height) {
                p->height = fminf(p->max_height, p->height + grow_px);
                p->energy -= grow_px * 0.006f;
            }
            p->health = clamp01(p->health + 0.015f * dt);
        } else if (p->energy < 0.28f) {
            float shed = (0.30f - p->energy) * (sp->is_understory ? 0.014f : 0.024f) * diurnal_pace * dt;
            p->height -= shed;
            p->health = clampf(p->health - 0.005f * diurnal_pace * dt, 0.10f, 1.0f);
            c_mid->detritus = clampf(c_mid->detritus + shed * 0.04f * sp->size_wt, 0.0f, 2.0f);
        }

        if (actual_photo > resp * 1.25f &&
            light > (sp->is_understory ? 0.26f : 0.40f) &&
            p->height > (sp->is_understory ? 7.0f : 18.0f)) {
            p->pearling += (actual_photo - resp) * (sp->is_understory ? 12.0f : 18.0f);
            if (p->pearling >= 1.0f) {
                p->pearling = 0.0f;
                float by = sy - p->height * rng_range(s, 0.45f, 0.92f);
                spawn_bubble(s, p->x + rng_range(s, -4.0f, 4.0f), by, rng_range(s, 0.7f, 1.3f), false);
            }
        }

        /* Vegetative runner / stolon propagation within each plant's vertical stratum */
        if (age_frac < 0.75f && p->energy > 0.80f && p->height > sp->min_repro_h &&
            rng_f(s) < sp->repro_rate * dt) {
            float nx = p->x + rng_range(s, -sp->repro_spread, sp->repro_spread);
            if (nx > 12.0f && nx < (float)s->width - 12.0f &&
                !plant_stratum_crowded(s, nx, sp->is_understory, sp->min_sep)) {
                float child_h = rng_range(s, sp->child_h_min, sp->child_h_max);
                if (spawn_plant(s, p->kind, nx, child_h, 0.55f, 0.0f) >= 0) {
                    p->energy -= 0.30f;
                }
            }
        }

        /* Senescence collapse or starvation returns detritus + deposits resting propagule */
        if (p->height < sp->min_h || p->age >= p->max_age) {
            float biomass_ret = sp->size_wt * (0.28f + 0.38f * (p->height / fmaxf(12.0f, p->max_height)));
            c_root->detritus = clampf(c_root->detritus + biomass_ret, 0.0f, 2.0f);
            c_mid->detritus  = clampf(c_mid->detritus  + biomass_ret * 0.25f, 0.0f, 2.0f);
            if (p->age > 650.0f && rng_f(s) < 0.78f) {
                PropaguleKind rk = sp->propagule;
                float py = (rk == PROP_MOSS_SPORE) ? sy + rng_range(s, 0.0f, 2.0f) : sy + rng_range(s, 2.0f, 6.0f);
                spawn_propagule(s, rk, p->x + rng_range(s, -6.0f, 6.0f), py,
                                rng_range(s, 180.0f, 480.0f), rng_range(s, 95000.0f, 190000.0f));
            }
            p->active = false;
        }
    }
}

void sim_step_duckweed(Sim *s, float dt) {
    int gy_surf = px_to_gy(s, (float)s->waterline_y + 3.0f);
    int gy_surf2 = clampi(gy_surf + 1, 0, s->grid_h - 1);
    float eddy_mul = 1.0f + 0.75f * s->env_heat + 0.45f * s->env_agitation;

    for (int i = 0; i < MAX_DUCKWEED; i++) {
        Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;

        d->age += dt;

        /* Gentle spatially varying convection eddies */
        float eddy = eddy_mul * (0.28f * sinf(d->x * 0.032f + (float)s->sim_time * 0.0045f)
                               + 0.16f * cosf(d->x * 0.015f - (float)s->sim_time * 0.0022f));

        float wall_push = 0.0f;
        if (d->x < 18.0f) {
            wall_push = (18.0f - d->x) * 0.12f;
        } else if (d->x > (float)s->width - 18.0f) {
            wall_push = -((d->x - ((float)s->width - 18.0f)) * 0.12f);
        }

        /* Side-by-side monolayer packing repulsion + mild capillary attraction */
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
        Cell *c  = &s->grid[grid_idx(s, gx, gy_surf)];
        Cell *c2 = &s->grid[grid_idx(s, gx, gy_surf2)];
        float nh3_avail = 0.55f * c->ammonia + 0.45f * c2->ammonia;
        float no3_avail = 0.55f * c->nitrate + 0.45f * c2->nitrate;
        float eff_n = 1.75f * nh3_avail + 0.95f * no3_avail;
        float n_fac = eff_n / (eff_n + 0.065f);
        float l_fac = s->ambient_light / (s->ambient_light + 0.26f);
        float crowd = 1.0f - clampf(s->surface_shade[gx] * 0.92f, 0.0f, 0.86f);
        float photo = 0.022f * l_fac * n_fac * crowd * dt;
        float resp  = 0.0025f * dt;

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
        d->energy = clamp01(d->energy + (actual_p - resp) * 1.25f);
        float target_root = 4.2f + 6.5f * d->energy;
        d->root_len = clampf(d->root_len + (target_root - d->root_len) * clampf(0.012f * dt, 0.0f, 0.2f), 3.0f, 11.5f);

        if (d->energy > 0.78f && rng_f(s) < 0.0095f * dt) {
            float side = (rng_f(s) < 0.5f) ? -1.0f : 1.0f;
            float nx = d->x + side * (d->size + rng_range(s, 2.8f, 6.2f));
            if (nx > 8.0f && nx < (float)s->width - 8.0f && !duckweed_spot_blocked(s, nx, 5.8f)) {
                if (spawn_duckweed(s, nx, rng_range(s, 1.3f, 2.2f), 0.50f, 0.0f) >= 0) {
                    d->energy -= 0.38f;
                }
            }
        } else if (d->energy <= 0.03f || d->age >= d->max_age) {
            c->detritus = clampf(c->detritus + 0.14f, 0.0f, 2.0f);
            if (d->age > 240.0f && rng_f(s) < 0.65f) {
                spawn_propagule(s, PROP_TURION, d->x, (float)s->waterline_y + 3.0f,
                                rng_range(s, 180.0f, 520.0f), rng_range(s, 85000.0f, 170000.0f));
            }
            d->active = false;
        }
    }
}

static bool propagule_to_plant_kind(PropaguleKind pk, PlantKind *out) {
    switch (pk) {
        case PROP_RHIZOME_VAL:   *out = PLANT_VAL;   return true;
        case PROP_RHIZOME_STEM:  *out = PLANT_STEM;  return true;
        case PROP_RHIZOME_CRYPT: *out = PLANT_CRYPT; return true;
        case PROP_MOSS_SPORE:    *out = PLANT_MOSS;  return true;
        default:                 return false;
    }
}

static bool propagule_buried(PropaguleKind pk) {
    return pk == PROP_RHIZOME_VAL || pk == PROP_RHIZOME_STEM ||
           pk == PROP_RHIZOME_CRYPT || pk == PROP_WORM_COCOON;
}

static void germinate_hydra_cyst(Sim *s, Propagule *pr, float sy) {
    bool prey_near = false;
    for (int m = 0; m < MAX_MICROFAUNA; m++) {
        if (s->microfauna[m].active && fabsf(s->microfauna[m].x - pr->x) < 55.0f) {
            prey_near = true;
            break;
        }
    }
    if (!prey_near) return;

    HydraAnchor ak = HYDRA_ANCHOR_GLASS;
    int aidx = -1;
    float best_dx = 28.0f;
    for (int p = 0; p < MAX_PLANTS; p++) {
        if (s->plants[p].active && s->plants[p].height > 20.0f) {
            float dx = fabsf(s->plants[p].x - pr->x);
            if (dx < best_dx) {
                best_dx = dx;
                ak = HYDRA_ANCHOR_PLANT;
                aidx = p;
            }
        }
    }
    float hx = (ak == HYDRA_ANCHOR_PLANT) ? s->plants[aidx].x : pr->x;
    float hy = (ak == HYDRA_ANCHOR_PLANT)
        ? (sim_substrate_y_at(s, hx) - s->plants[aidx].height * 0.55f)
        : (sy - rng_range(s, 14.0f, 36.0f));

    if (ak == HYDRA_ANCHOR_GLASS || rng_f(s) < 0.26f) {
        for (int j = 0; j < MAX_DUCKWEED; j++) {
            const Duckweed *dw = &s->duckweed[j];
            if (dw->active && dw->root_len >= 5.5f && fabsf(dw->x - pr->x) < 34.0f) {
                ak = HYDRA_ANCHOR_DUCKWEED;
                aidx = j;
                hx = dw->x;
                hy = (float)s->waterline_y + dw->root_len * 0.65f;
                break;
            }
        }
    }
    if (ak == HYDRA_ANCHOR_GLASS && s->num_wood > 0) {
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
    if (spawn_hydra(s, hx, hy, ak, aidx, rng_range(s, 0.38f, 0.82f), 0.60f, 0.0f) >= 0) {
        pr->active = false;
    }
}

void sim_step_propagules(Sim *s, float dt) {
    int gy_surf = px_to_gy(s, (float)s->waterline_y + 3.0f);
    int gy_surf2 = clampi(gy_surf + 1, 0, s->grid_h - 1);

    for (int i = 0; i < MAX_PROPAGULES; i++) {
        Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;

        pr->age += dt;
        float sy = sim_substrate_y_at(s, pr->x);

        if (pr->age >= pr->max_age) {
            Cell *cd = &s->grid[grid_idx(s, px_to_gx(s, pr->x), px_to_gy(s, sy + 2.0f))];
            cd->detritus = clampf(cd->detritus + 0.03f, 0.0f, 2.0f);
            pr->active = false;
            continue;
        }

        if (pr->kind == PROP_TURION && pr->rising) {
            pr->y += pr->vy * dt;
            if (pr->y <= (float)s->waterline_y + 2.0f) {
                spawn_duckweed(s, pr->x, rng_range(s, 1.3f, 2.0f), 0.56f, 0.0f);
                pr->active = false;
            }
            continue;
        }

        float rest_y = sy + (propagule_buried(pr->kind) ? 4.0f : 1.0f);
        if (pr->y < rest_y) {
            pr->y += fmaxf(4.0f, pr->vy) * dt;
            if (pr->y >= rest_y) {
                pr->y = rest_y;
                pr->vy = 0.0f;
            }
            continue;
        }

        if (pr->age < pr->min_dormancy) continue;

        int gx = px_to_gx(s, pr->x);
        int gy_mid = px_to_gy(s, 0.5f * ((float)s->waterline_y + sy));
        Cell *c_sub = &s->grid[grid_idx(s, gx, px_to_gy(s, sy + 3.0f))];
        Cell *c_wat = &s->grid[grid_idx(s, gx, px_to_gy(s, sy - 4.0f))];
        Cell *c_mid = &s->grid[grid_idx(s, gx, gy_mid)];

        PlantKind pk;
        if (propagule_to_plant_kind(pr->kind, &pk)) {
            const PlantSpec *sp = &PLANT_SPECS[pk];
            bool has_n = (pk == PLANT_MOSS)
                ? ((c_wat->nitrate + c_wat->ammonia) > 0.05f)
                : (c_sub->nitrate > 0.12f);
            if (c_wat->light > sp->germ_min_light && has_n && rng_f(s) < sp->germ_rate * dt &&
                !plant_stratum_crowded(s, pr->x, sp->is_understory, sp->min_sep)) {
                float init_h = rng_range(s, sp->germ_h_min, sp->germ_h_max);
                if (spawn_plant(s, pk, pr->x, init_h, 0.58f, 0.0f) >= 0) {
                    pr->active = false;
                }
            }
        } else if (pr->kind == PROP_TURION) {
            Cell *c_s1 = &s->grid[grid_idx(s, gx, gy_surf)];
            Cell *c_s2 = &s->grid[grid_idx(s, gx, gy_surf2)];
            float eff_n = 1.75f * (0.5f * (c_s1->ammonia + c_s2->ammonia))
                        + 0.95f * (0.5f * (c_s1->nitrate + c_s2->nitrate));
            if (s->ambient_light > 0.34f && eff_n > 0.10f && rng_f(s) < 0.0055f * dt &&
                !duckweed_spot_blocked(s, pr->x, 6.0f)) {
                pr->rising = true;
                pr->vy = -rng_range(s, 7.5f, 11.5f);
            }
        } else if (pr->kind == PROP_WORM_COCOON) {
            Cell *c_coc = &s->grid[grid_idx(s, gx, px_to_gy(s, pr->y))];
            if ((c_coc->detritus > 0.22f || c_sub->detritus > 0.22f) && c_wat->o2 > 0.22f &&
                rng_f(s) < 0.0009f * dt) {
                if (spawn_worm(s, pr->x, 0.52f, 0.0f) >= 0) {
                    pr->active = false;
                }
            }
        } else if (pr->kind == PROP_EPHIPPIUM) {
            bool bloom = (c_mid->water_algae > 0.068f) ||
                         (c_mid->light > 0.30f && c_mid->water_algae > 0.045f);
            if (c_mid->o2 > 0.34f && bloom && rng_f(s) < 0.0009f * dt) {
                if (spawn_micro(s, pr->x, sy - rng_range(s, 6.0f, 18.0f), 0.60f, 0.0f) >= 0) {
                    pr->active = false;
                }
            }
        } else if (pr->kind == PROP_HYDRA_CYST) {
            if (c_mid->o2 > 0.38f && c_mid->ammonia < 0.28f && rng_f(s) < 0.0009f * dt) {
                germinate_hydra_cyst(s, pr, sy);
            }
        }
    }
}

void sim_step_particles(Sim *s, float dt) {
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

    float drift_mul = 1.0f + 0.85f * s->env_heat + 0.65f * s->env_agitation;
    for (int i = 0; i < MAX_MOTES; i++) {
        Mote *m = &s->motes[i];
        if (!m->active) continue;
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
