#include "test_framework.h"

#include "brightness.h"
#include "light.h"
#include "render.h"
#include "sim.h"
#include "state.h"
#include "sysenv.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void make_temp_path(char *buf, size_t len, const char *tag) {
    snprintf(buf, len, "/tmp/deskarium_test_%ld_%s", (long)getpid(), tag);
}

/* --- Shared invariant checker (checks every cell, entity, anchor, and stat) --- */

static void assert_sim_invariants(const Sim *s) {
    TEST_ASSERT(s != NULL);
    TEST_ASSERT(s->width >= MIN_TANK_W && s->width <= MAX_TANK_W);
    TEST_ASSERT(s->height >= MIN_TANK_H && s->height <= MAX_TANK_H);
    TEST_ASSERT(s->waterline_y >= 8 && s->waterline_y <= 24);
    TEST_ASSERT(s->substrate_y != NULL && s->strata_offset != NULL);
    TEST_ASSERT(s->grid != NULL && s->grid_tmp != NULL);
    TEST_ASSERT(s->biofilm != NULL && s->foliage_shade != NULL && s->surface_shade != NULL);
    TEST_ASSERT(isfinite(s->sim_time) && s->sim_time >= 0.0);
    TEST_ASSERT(isfinite(s->weather_cloud) && s->weather_cloud >= 0.0f && s->weather_cloud <= 0.75f);
    TEST_ASSERT(isfinite(s->tannin_level) && s->tannin_level >= 0.0f && s->tannin_level <= 0.35f);

    for (int x = 0; x < s->width; x++) {
        TEST_ASSERT(isfinite(s->substrate_y[x]));
        TEST_ASSERT(s->substrate_y[x] > (float)s->waterline_y + 10.0f);
        TEST_ASSERT(s->substrate_y[x] < (float)s->height);
        TEST_ASSERT(isfinite(s->strata_offset[x]) && s->strata_offset[x] > 0.0f);
    }

    int gn = s->grid_w * s->grid_h;
    for (int i = 0; i < gn; i++) {
        const Cell *c = &s->grid[i];
        TEST_ASSERT(isfinite(c->light)       && c->light >= 0.0f       && c->light <= 1.001f);
        TEST_ASSERT(isfinite(c->o2)          && c->o2 >= 0.049f        && c->o2 <= 1.401f);
        TEST_ASSERT(isfinite(c->ammonia)     && c->ammonia >= 0.0f     && c->ammonia <= 1.501f);
        TEST_ASSERT(isfinite(c->nitrate)     && c->nitrate >= 0.0f     && c->nitrate <= 1.501f);
        TEST_ASSERT(isfinite(c->nitrifiers)  && c->nitrifiers >= 0.0f  && c->nitrifiers <= 1.001f);
        TEST_ASSERT(isfinite(c->detritus)    && c->detritus >= 0.0f    && c->detritus <= 2.001f);
        TEST_ASSERT(isfinite(c->water_algae) && c->water_algae >= 0.0f && c->water_algae <= 1.001f);
    }

    int bn = s->bio_w * s->bio_h;
    for (int i = 0; i < bn; i++) {
        TEST_ASSERT(isfinite(s->biofilm[i]) && s->biofilm[i] >= 0.0f && s->biofilm[i] <= 1.001f);
    }

    int c_plants = 0, c_dw = 0, c_worms = 0, c_snails = 0, c_eggs = 0;
    int c_shrimp = 0, c_clams = 0, c_micro = 0, c_hydra = 0, c_bubbles = 0, c_props = 0;

    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &s->plants[i];
        if (!p->active) continue;
        c_plants++;
        TEST_ASSERT(p->kind >= PLANT_VAL && p->kind < PLANT_KIND_COUNT);
        TEST_ASSERT(isfinite(p->x) && p->x >= 0.0f && p->x <= (float)s->width);
        TEST_ASSERT(isfinite(p->height) && p->height > 0.0f && p->height <= p->max_height + 0.01f);
        TEST_ASSERT(isfinite(p->energy) && p->energy >= 0.0f && p->energy <= 1.001f);
        TEST_ASSERT(isfinite(p->health) && p->health >= 0.0f && p->health <= 1.001f);
    }
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        const Duckweed *d = &s->duckweed[i];
        if (!d->active) continue;
        c_dw++;
        TEST_ASSERT(isfinite(d->x) && d->x >= 0.0f && d->x <= (float)s->width);
        TEST_ASSERT(isfinite(d->energy) && d->energy >= 0.0f && d->energy <= 1.001f);
        TEST_ASSERT(isfinite(d->root_len) && d->root_len > 0.0f);
    }
    for (int i = 0; i < MAX_WORMS; i++) {
        const Worm *w = &s->worms[i];
        if (!w->active) continue;
        c_worms++;
        TEST_ASSERT(isfinite(w->x) && w->x >= 0.0f && w->x <= (float)s->width);
        TEST_ASSERT(isfinite(w->y) && w->y >= 0.0f && w->y <= (float)s->height);
        TEST_ASSERT(isfinite(w->energy) && w->energy >= 0.0f && w->energy <= 1.001f);
    }
    for (int i = 0; i < MAX_SNAILS; i++) {
        const Snail *sn = &s->snails[i];
        if (!sn->active) continue;
        c_snails++;
        TEST_ASSERT(isfinite(sn->x) && sn->x >= 0.0f && sn->x <= (float)s->width);
        TEST_ASSERT(isfinite(sn->y) && sn->y >= 0.0f && sn->y <= (float)s->height);
        TEST_ASSERT(isfinite(sn->energy) && sn->energy >= 0.0f && sn->energy <= 1.001f);
        TEST_ASSERT(sn->size >= 0.49f && sn->size <= 1.36f);
    }
    for (int i = 0; i < MAX_EGGS; i++) {
        const EggClutch *e = &s->eggs[i];
        if (!e->active) continue;
        c_eggs++;
        TEST_ASSERT(isfinite(e->x) && isfinite(e->y) && e->count >= 1 && e->count <= 4);
    }
    for (int i = 0; i < MAX_SHRIMP; i++) {
        const Shrimp *sh = &s->shrimp[i];
        if (!sh->active) continue;
        c_shrimp++;
        TEST_ASSERT(isfinite(sh->x) && sh->x >= 0.0f && sh->x <= (float)s->width);
        TEST_ASSERT(isfinite(sh->y) && sh->y >= 0.0f && sh->y <= (float)s->height);
        TEST_ASSERT(isfinite(sh->energy) && sh->energy >= 0.0f && sh->energy <= 1.001f);
        TEST_ASSERT(sh->facing == -1 || sh->facing == 1);
    }
    for (int i = 0; i < MAX_CLAMS; i++) {
        const Clam *cl = &s->clams[i];
        if (!cl->active) continue;
        c_clams++;
        TEST_ASSERT(isfinite(cl->x) && cl->x >= 0.0f && cl->x <= (float)s->width);
        TEST_ASSERT(isfinite(cl->y) && cl->y >= 0.0f && cl->y <= (float)s->height);
        TEST_ASSERT(isfinite(cl->energy) && cl->energy >= 0.0f && cl->energy <= 1.001f);
        TEST_ASSERT(isfinite(cl->siphon) && cl->siphon >= 0.0f && cl->siphon <= 1.001f);
    }
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        const Microfauna *m = &s->microfauna[i];
        if (!m->active) continue;
        c_micro++;
        TEST_ASSERT(isfinite(m->x) && m->x >= 0.0f && m->x <= (float)s->width);
        TEST_ASSERT(isfinite(m->y) && m->y >= 0.0f && m->y <= (float)s->height);
        TEST_ASSERT(isfinite(m->energy) && m->energy >= 0.0f && m->energy <= 1.001f);
    }
    for (int i = 0; i < MAX_HYDRA; i++) {
        const Hydra *h = &s->hydra[i];
        if (!h->active) continue;
        c_hydra++;
        TEST_ASSERT(isfinite(h->x) && isfinite(h->y) && isfinite(h->energy));
        TEST_ASSERT(h->energy >= 0.0f && h->energy <= 1.001f);
        if (h->anchor_kind == HYDRA_ANCHOR_PLANT) {
            TEST_ASSERT(h->anchor_idx >= 0 && h->anchor_idx < MAX_PLANTS);
            TEST_ASSERT(s->plants[h->anchor_idx].active);
        } else if (h->anchor_kind == HYDRA_ANCHOR_DUCKWEED) {
            TEST_ASSERT(h->anchor_idx >= 0 && h->anchor_idx < MAX_DUCKWEED);
            TEST_ASSERT(s->duckweed[h->anchor_idx].active);
        } else {
            TEST_ASSERT(h->anchor_kind == HYDRA_ANCHOR_GLASS && h->anchor_idx == -1);
        }
    }
    for (int i = 0; i < MAX_BUBBLES; i++)    if (s->bubbles[i].active) c_bubbles++;
    for (int i = 0; i < MAX_PROPAGULES; i++) {
        const Propagule *pr = &s->propagules[i];
        if (!pr->active) continue;
        c_props++;
        TEST_ASSERT(pr->kind >= PROP_RHIZOME_VAL && pr->kind < PROP_KIND_COUNT);
        TEST_ASSERT(isfinite(pr->x) && isfinite(pr->y) && pr->age >= 0.0f);
    }

    TEST_ASSERT(s->stats.plants     == c_plants);
    TEST_ASSERT(s->stats.duckweed   == c_dw);
    TEST_ASSERT(s->stats.worms      == c_worms);
    TEST_ASSERT(s->stats.snails     == c_snails);
    TEST_ASSERT(s->stats.eggs       == c_eggs);
    TEST_ASSERT(s->stats.shrimp     == c_shrimp);
    TEST_ASSERT(s->stats.clams      == c_clams);
    TEST_ASSERT(s->stats.microfauna == c_micro);
    TEST_ASSERT(s->stats.hydra      == c_hydra);
    TEST_ASSERT(s->stats.bubbles    == c_bubbles);
    TEST_ASSERT(s->stats.propagules == c_props);
}

/* ============================================================================
 * Tier 1: Pure Unit Tests
 * ========================================================================== */

static void test_util_and_sysfs(void) {
    TEST_ASSERT_NEAR(clampf(-5.0f, 0.0f, 10.0f), 0.0f, 1e-6);
    TEST_ASSERT_NEAR(clampf(15.0f, 0.0f, 10.0f), 10.0f, 1e-6);
    TEST_ASSERT_NEAR(clampf(4.2f, 0.0f, 10.0f), 4.2f, 1e-6);
    TEST_ASSERT_NEAR(clamp01(-0.3f), 0.0f, 1e-6);
    TEST_ASSERT_NEAR(clamp01(1.8f), 1.0f, 1e-6);
    TEST_ASSERT(clampi(-2, 0, 5) == 0);
    TEST_ASSERT(clampi(9, 0, 5) == 5);
    TEST_ASSERT_NEAR(smoothstep(0.0f, 1.0f, 0.0f), 0.0f, 1e-6);
    TEST_ASSERT_NEAR(smoothstep(0.0f, 1.0f, 0.5f), 0.5f, 1e-6);
    TEST_ASSERT_NEAR(smoothstep(0.0f, 1.0f, 1.0f), 1.0f, 1e-6);

    int hh = -1, mm = -1;
    hour_to_hhmm(13.75f, &hh, &mm);
    TEST_ASSERT(hh == 13 && mm == 45);
    hour_to_hhmm(-1.0f, &hh, &mm);
    TEST_ASSERT(hh == 0 && mm == 0);

    char path[256];
    make_temp_path(path, sizeof(path), "sysfs.txt");
    FILE *f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fprintf(f, "  42500  \r\n");
    fclose(f);

    char line[64];
    TEST_ASSERT(sysfs_read_line(path, line, sizeof(line)));
    TEST_ASSERT(strcmp(line, "  42500") == 0);

    long val = 0;
    TEST_ASSERT(sysfs_read_long(path, &val));
    TEST_ASSERT(val == 42500L);

    f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fprintf(f, "not_a_number\n");
    fclose(f);
    TEST_ASSERT(!sysfs_read_long(path, &val));

    unlink(path);
    TEST_ASSERT(!sysfs_read_line(path, line, sizeof(line)));
}

static void test_sysenv(void) {
    TEST_ASSERT_NEAR(sysenv_temp_to_heat(20.0f), 0.0f, 1e-6);
    TEST_ASSERT_NEAR(sysenv_temp_to_heat(35.0f), 0.0f, 1e-6);
    TEST_ASSERT_NEAR(sysenv_temp_to_heat(60.0f), 0.5f, 1e-6);
    TEST_ASSERT_NEAR(sysenv_temp_to_heat(85.0f), 1.0f, 1e-6);
    TEST_ASSERT_NEAR(sysenv_temp_to_heat(110.0f), 1.0f, 1e-6);

    SysEnv se;
    sysenv_init(&se, false);
    TEST_ASSERT(!sysenv_is_active(&se));
    TEST_ASSERT(se.on_ac);

    sysenv_set_temp_override(&se, 75.0f);
    sysenv_set_load_override(&se, 0.80f);
    sysenv_set_ac_override(&se, false);
    TEST_ASSERT(sysenv_is_active(&se));
    TEST_ASSERT_NEAR(sysenv_display_temp_c(&se), 75.0f, 1e-3);

    /* dt == 0 snaps immediately to override targets */
    sysenv_update(&se, 0.0);
    TEST_ASSERT_NEAR(se.smoothed_heat, 0.80f, 1e-5);
    TEST_ASSERT_NEAR(se.smoothed_load, 0.80f, 1e-5);
    TEST_ASSERT(!se.on_ac);

    /* Positive dt smooths gradually with thermal inertia > load inertia */
    sysenv_set_temp_override(&se, 35.0f);
    sysenv_set_load_override(&se, 0.0f);
    sysenv_update(&se, 5.0);
    TEST_ASSERT(se.smoothed_heat > se.smoothed_load);
    TEST_ASSERT(se.smoothed_heat < 0.80f && se.smoothed_heat > 0.60f);
    TEST_ASSERT(se.smoothed_load < 0.40f && se.smoothed_load > 0.20f);
}

static void test_light_astronomy(void) {
    BrightnessSensor bs;
    memset(&bs, 0, sizeof(bs));
    bs.smoothed_raw = 0.60f;

    /* Northern hemisphere: June 21 > Dec 21 daylight & irradiance */
    LightController north;
    light_init(&north, 45.0f, 0.80f);
    light_set_clock(&north, 172, 12.0f);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    LightState n_summer = north.state;

    light_set_clock(&north, 355, 12.0f);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    LightState n_winter = north.state;

    TEST_ASSERT(n_summer.daylight_hours > 14.5f);
    TEST_ASSERT(n_winter.daylight_hours < 9.5f);
    TEST_ASSERT(n_summer.solar_irradiance > n_winter.solar_irradiance + 0.15f);
    TEST_ASSERT_NEAR(n_summer.night_factor, 0.0f, 1e-4);

    /* Southern hemisphere mirrors northern seasons */
    LightController south;
    light_init(&south, -45.0f, 0.80f);
    light_set_clock(&south, 355, 12.0f);
    light_update(&south, &bs, 0.0, 0.0f, 0.0f);
    TEST_ASSERT_NEAR(south.state.daylight_hours, n_summer.daylight_hours, 0.25f);
    TEST_ASSERT(south.state.season_temp > 0.5f);

    /* Midnight is full night with zero solar irradiance */
    light_set_clock(&north, 172, 0.0f);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    TEST_ASSERT_NEAR(north.state.solar_irradiance, 0.0f, 1e-5);
    TEST_ASSERT_NEAR(north.state.night_factor, 1.0f, 1e-5);

    /* Cloud cover monotonically dims solar irradiance */
    light_set_clock(&north, 172, 12.0f);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    float clear_irr = north.state.solar_irradiance;
    light_update(&north, &bs, 0.0, 0.0f, 0.65f);
    TEST_ASSERT(north.state.solar_irradiance < clear_irr * 0.70f);

    /* Battery dims ambient light vs AC mains */
    light_set_ac_power(&north, true);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    float ac_light = north.state.ambient_light;
    light_set_ac_power(&north, false);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    TEST_ASSERT(north.state.ambient_light < ac_light);

    /* Manual override bypasses night darkness */
    light_set_clock(&north, 355, 0.0f);
    brightness_set_override(&bs, 1.0f);
    brightness_update(&bs, 10.0);
    light_update(&north, &bs, 0.0, 0.0f, 0.70f);
    TEST_ASSERT_NEAR(north.state.ambient_light, 1.0f, 1e-4);

    /* Year-boundary wrap forward and backward */
    light_set_clock(&north, 365, 23.0f);
    light_shift_hours(&north, 3.0f);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    TEST_ASSERT(north.state.month == 1 && north.state.day_of_month == 1);
    TEST_ASSERT_NEAR(north.state.hour_of_day, 2.0f, 1e-3);

    light_shift_days(&north, -2.0f);
    light_update(&north, &bs, 0.0, 0.0f, 0.0f);
    TEST_ASSERT(north.state.month == 12 && north.state.day_of_month == 30);
}

static void test_geometry_and_hardscape(void) {
    int tw = 0, th = 0;
    /* Standard 1920x1080 at pixel_size=6 -> exact 320x180 */
    sim_compute_dims(1920, 1080, 6, &tw, &th);
    TEST_ASSERT(tw == 320 && th == 180);

    /* Huge 4K output clamped cleanly within MAX_TANK_W x MAX_TANK_H */
    sim_compute_dims(3840, 2160, 2, &tw, &th);
    TEST_ASSERT(tw <= MAX_TANK_W && th <= MAX_TANK_H && tw == MAX_TANK_W);

    /* Tiny window clamped up to MIN_TANK_W x MIN_TANK_H */
    sim_compute_dims(100, 80, 6, &tw, &th);
    TEST_ASSERT(tw >= MIN_TANK_W && th >= MIN_TANK_H);

    /* Rock geometry queries */
    Rock r = { .active = true, .x = 100.0f, .base_y = 150.0f, .rx = 20.0f, .ry = 20.0f, .tilt = 0.0f, .seed = 7 };
    float top_y = 0.0f;
    TEST_ASSERT(!sim_rock_top_y(&r, 79.0f, &top_y));
    TEST_ASSERT(!sim_rock_top_y(&r, 121.0f, &top_y));
    TEST_ASSERT(sim_rock_top_y(&r, 100.0f, &top_y));
    TEST_ASSERT(top_y < r.base_y && top_y > r.base_y - r.ry * 1.20f);

    /* Wood Bezier segment distance & AABB rejection */
    WoodSeg w = { .active = true, .x0 = 50.0f, .y0 = 140.0f, .cx = 80.0f, .cy = 100.0f,
                  .x1 = 110.0f, .y1 = 120.0f, .r0 = 4.0f, .r1 = 2.0f };
    float dist = 99.0f, t = -1.0f, rad = 0.0f;
    TEST_ASSERT(!sim_wood_seg_dist(&w, 10.0f, 10.0f, &dist, &t, &rad));
    TEST_ASSERT(sim_wood_seg_dist(&w, 50.0f, 140.0f, &dist, &t, &rad));
    TEST_ASSERT_NEAR(dist, 0.0f, 0.05f);
    TEST_ASSERT_NEAR(t, 0.0f, 0.05f);
    TEST_ASSERT_NEAR(rad, 4.0f, 0.2f);
    /* Midpoint of quadratic Bezier: 0.25*P0 + 0.5*C + 0.25*P1 = (80, 115) */
    TEST_ASSERT(sim_wood_seg_dist(&w, 80.0f, 115.0f, &dist, &t, &rad));
    TEST_ASSERT_NEAR(dist, 0.0f, 0.5f);
    TEST_ASSERT_NEAR(t, 0.5f, 0.05f);
    TEST_ASSERT_NEAR(rad, 3.0f, 0.2f);

    /* Push-out helper clears rock footprint */
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, 320, 180, 42ULL);
    TEST_ASSERT(s->num_rocks > 0);
    float rx = s->rocks[0].x;
    TEST_ASSERT(sim_rock_blocks_root(s, rx));
    TEST_ASSERT(sim_rock_push_out_x(s, &rx, 10.0f, (float)s->width - 10.0f, 4.0f));
    TEST_ASSERT(!sim_rock_blocks_root(s, rx));
    sim_destroy(s);
    free(s);
}

/* ============================================================================
 * Tier 2: Simulation Structural & Physical Invariants
 * ========================================================================== */

static void test_sim_determinism(void) {
    Sim *a = calloc(1, sizeof(Sim));
    Sim *b = calloc(1, sizeof(Sim));
    TEST_ASSERT(a && b);

    sim_init_sized(a, 320, 180, 123456ULL);
    sim_init_sized(b, 320, 180, 123456ULL);

    for (int i = 0; i < 30; i++) {
        sim_step(a, 1.0f, 0.70f, 0.65f);
        sim_step(b, 1.0f, 0.70f, 0.65f);
    }

    assert_sim_invariants(a);
    TEST_ASSERT(a->rng_state == b->rng_state);
    TEST_ASSERT(a->sim_time == b->sim_time);
    TEST_ASSERT(memcmp(a->grid, b->grid, (size_t)(a->grid_w * a->grid_h) * sizeof(Cell)) == 0);
    TEST_ASSERT(memcmp(a->biofilm, b->biofilm, (size_t)(a->bio_w * a->bio_h) * sizeof(float)) == 0);
    TEST_ASSERT(memcmp(a->plants, b->plants, sizeof(a->plants)) == 0);
    TEST_ASSERT(memcmp(a->snails, b->snails, sizeof(a->snails)) == 0);
    TEST_ASSERT(memcmp(a->shrimp, b->shrimp, sizeof(a->shrimp)) == 0);
    TEST_ASSERT(memcmp(a->hydra, b->hydra, sizeof(a->hydra)) == 0);

    sim_destroy(a);
    sim_destroy(b);
    free(a);
    free(b);
}

static void test_sim_resize_torture(void) {
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, 320, 180, 99ULL);
    sim_step(s, 2.0f, 0.75f, 0.6f);
    assert_sim_invariants(s);

    const int sizes[][2] = {
        { 640, 90  },
        { 120, 420 },
        { 480, 270 },
        { 120, 90  },
        { 640, 420 },
        { 320, 180 }
    };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        TEST_ASSERT(sim_resize(s, sizes[i][0], sizes[i][1]));
        TEST_ASSERT(s->width == sizes[i][0] && s->height == sizes[i][1]);
        assert_sim_invariants(s);
        sim_step(s, 1.0f, 0.70f, 0.6f);
        assert_sim_invariants(s);
    }

    sim_destroy(s);
    free(s);
}

static void test_sim_physics_direction(void) {
    /* 1. Bright light produces more O2 than darkness */
    Sim *bright = calloc(1, sizeof(Sim));
    Sim *dark   = calloc(1, sizeof(Sim));
    TEST_ASSERT(bright && dark);

    sim_init_sized(bright, 320, 180, 777ULL);
    sim_init_sized(dark,   320, 180, 777ULL);
    for (int i = 0; i < 60; i++) {
        sim_step_coarse(bright, 2.0f, 0.95f, 0.75f, 0.5f);
        sim_step_coarse(dark,   2.0f, 0.06f, 0.75f, 0.5f);
    }
    assert_sim_invariants(bright);
    assert_sim_invariants(dark);
    TEST_ASSERT(bright->stats.avg_o2 > dark->stats.avg_o2 + 0.05f);

    /* 2. Aerobic nitrification converts an ammonia spike into nitrate */
    for (int i = 0; i < bright->grid_w * bright->grid_h; i++) {
        bright->grid[i].ammonia = 0.60f;
        bright->grid[i].nitrate = 0.05f;
        bright->grid[i].o2 = 0.95f;
        bright->grid[i].nitrifiers = 0.80f;
    }
    sim_step_coarse(bright, 20.0f, 0.20f, 0.70f, 0.5f);
    TEST_ASSERT(bright->stats.avg_ammonia < 0.55f);
    TEST_ASSERT(bright->stats.avg_nitrate > 0.08f);

    sim_destroy(bright);
    sim_destroy(dark);
    free(bright);
    free(dark);
}

static void test_sim_restock(void) {
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, 320, 180, 55ULL);
    sim_step(s, 0.1f, 0.7f, 0.5f);

    TEST_ASSERT(sim_restock(s, "bogus") == -1);
    int before_clams = s->stats.clams;
    int added = sim_restock(s, "clams");
    TEST_ASSERT(added > 0 && s->stats.clams == before_clams + added);

    int all_added = sim_restock(s, "all");
    TEST_ASSERT(all_added > 20);
    assert_sim_invariants(s);

    sim_destroy(s);
    free(s);
}

/* ============================================================================
 * Tier 3: Persistence Round-Trip, Legacy Migration & Catch-Up
 * ========================================================================== */

static void test_state_roundtrip_with_gaps(void) {
    Sim *orig = calloc(1, sizeof(Sim));
    Sim *reloaded = calloc(1, sizeof(Sim));
    TEST_ASSERT(orig && reloaded);

    sim_init_sized(orig, 320, 180, 4242ULL);
    sim_step_coarse(orig, 30.0f, 0.75f, 0.65f, 0.5f);

    /* Deliberately punch a gap in duckweed[0..2] and bind a Hydra to duckweed[5]
     * and another to plants[6] so slot-index preservation is directly tested! */
    orig->duckweed[0].active = false;
    orig->duckweed[1].active = false;
    orig->duckweed[2].active = false;
    TEST_ASSERT(orig->duckweed[5].active);
    orig->plants[0].active = false;
    TEST_ASSERT(orig->plants[6].active);

    memset(orig->hydra, 0, sizeof(orig->hydra));
    orig->hydra[0] = (Hydra){
        .active = true, .x = orig->duckweed[5].x, .y = 20.0f,
        .angle = 1.57f, .length = 6.0f, .energy = 0.75f,
        .age = 100.0f, .max_age = 3000.0f, .phase = 1.0f,
        .anchor_kind = HYDRA_ANCHOR_DUCKWEED, .anchor_idx = 5, .anchor_frac = 0.6f
    };
    orig->hydra[1] = (Hydra){
        .active = true, .x = orig->plants[6].x, .y = 90.0f,
        .angle = -1.57f, .length = 6.5f, .energy = 0.80f,
        .age = 200.0f, .max_age = 3000.0f, .phase = 2.0f,
        .anchor_kind = HYDRA_ANCHOR_PLANT, .anchor_idx = 6, .anchor_frac = 0.5f
    };
    orig->hydra[2] = (Hydra){
        .active = true, .x = 160.0f, .y = 70.0f,
        .angle = -1.2f, .length = 5.5f, .energy = 0.70f,
        .age = 50.0f, .max_age = 3000.0f, .phase = 0.5f,
        .anchor_kind = HYDRA_ANCHOR_GLASS, .anchor_idx = -1, .anchor_frac = 0.5f
    };
    sim_step(orig, 0.05f, 0.75f, 0.65f);

    char path[256];
    make_temp_path(path, sizeof(path), "roundtrip.state");
    TEST_ASSERT(state_save(path, orig, 1700000123LL));

    int64_t saved_ts = 0;
    TEST_ASSERT(state_load(path, reloaded, &saved_ts));
    unlink(path);

    sim_step(reloaded, 0.0f, 0.75f, 0.65f); /* refresh stats without advancing time */
    assert_sim_invariants(reloaded);

    TEST_ASSERT(saved_ts == 1700000123LL);
    TEST_ASSERT(reloaded->rng_state == orig->rng_state);
    TEST_ASSERT_NEAR(reloaded->sim_time, orig->sim_time, 1e-3);
    TEST_ASSERT(reloaded->width == orig->width && reloaded->height == orig->height);
    TEST_ASSERT(reloaded->num_rocks == orig->num_rocks && reloaded->num_wood == orig->num_wood);
    TEST_ASSERT(reloaded->stats.plants == orig->stats.plants);
    TEST_ASSERT(reloaded->stats.duckweed == orig->stats.duckweed);
    TEST_ASSERT(reloaded->stats.hydra == 3);

    /* Exact duckweed/plant slot index preservation */
    TEST_ASSERT(!reloaded->duckweed[0].active && reloaded->duckweed[5].active);
    TEST_ASSERT(reloaded->hydra[0].anchor_kind == HYDRA_ANCHOR_DUCKWEED && reloaded->hydra[0].anchor_idx == 5);
    TEST_ASSERT(reloaded->hydra[1].anchor_kind == HYDRA_ANCHOR_PLANT    && reloaded->hydra[1].anchor_idx == 6);
    TEST_ASSERT(reloaded->hydra[2].anchor_kind == HYDRA_ANCHOR_GLASS    && reloaded->hydra[2].anchor_idx == -1);

    sim_destroy(orig);
    sim_destroy(reloaded);
    free(orig);
    free(reloaded);
}

static void test_state_legacy_migrations(void) {
    char path[256];
    make_temp_path(path, sizeof(path), "legacy_v5.state");

    /* Build a minimal valid v5 state with legacy snail on_glass & hydra plant_idx <= -2 */
    FILE *f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fprintf(f, "deskarium_state 5\n");
    fprintf(f, "tank_size 160 120 12\n");
    fprintf(f, "saved_unix 1700000000\n");
    fprintf(f, "rng_state 99999\n");
    fprintf(f, "sim_time 420.0\n");
    fprintf(f, "ambient_light 0.65\n");
    fprintf(f, "season_temp 0.50\n");
    fprintf(f, "weather 0.15 0.15 1000.0 150.0\n");
    fprintf(f, "\n[substrate]\n");
    for (int x = 0; x < 160; x += 8) {
        fprintf(f, "col %d", x);
        for (int k = 0; k < 8; k++) fprintf(f, " 98.00 8.00");
        fputc('\n', f);
    }
    fprintf(f, "\n[hardscape]\ntannin 0.12\n");
    fprintf(f, "\n[organisms]\n");
    fprintf(f, "plant 3 0 60.0 30.0 50.0 0.70 0.90 10.0 1.0 0.0 0 200.0 15000.0\n");
    fprintf(f, "duckweed 80.0 0.1 2.0 0.75 7.0 0.5 100.0 2000.0\n");
    fprintf(f, "snail 70.0 50.0 0.5 0.1 0.2 0.70 0.90 60.0 1 0 300.0 4000.0 0\n");
    fprintf(f, "hydra 80.0 16.0 1.57 6.0 0.75 0.5 0.0 -2 0.60 100.0 2500.0\n");
    fprintf(f, "hydra 60.0 75.0 -1.57 6.0 0.75 0.5 0.0 3 0.50 100.0 2500.0\n");
    fprintf(f, "hydra 100.0 60.0 -1.57 6.0 0.75 0.5 0.0 -1 0.50 100.0 2500.0\n");
    fclose(f);

    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    TEST_ASSERT(state_load(path, s, NULL));
    unlink(path);

    sim_step(s, 0.0f, 0.65f, 0.50f);
    assert_sim_invariants(s);
    TEST_ASSERT(s->stats.plants == 1 && s->plants[3].active);
    TEST_ASSERT(s->stats.duckweed == 1 && s->duckweed[0].active);
    TEST_ASSERT(s->stats.snails == 1);
    TEST_ASSERT(s->stats.hydra == 3);
    TEST_ASSERT(s->hydra[0].anchor_kind == HYDRA_ANCHOR_DUCKWEED && s->hydra[0].anchor_idx == 0);
    TEST_ASSERT(s->hydra[1].anchor_kind == HYDRA_ANCHOR_PLANT    && s->hydra[1].anchor_idx == 3);
    TEST_ASSERT(s->hydra[2].anchor_kind == HYDRA_ANCHOR_GLASS    && s->hydra[2].anchor_idx == -1);

    /* Also test v1 migration: generates hardscape, seeds propagules, restocks clams */
    make_temp_path(path, sizeof(path), "legacy_v1.state");
    f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fprintf(f, "deskarium_state 1\ntank_size 160 120 12\nrng_state 12345\n[substrate]\n");
    for (int x = 0; x < 160; x += 8) {
        fprintf(f, "col %d", x);
        for (int k = 0; k < 8; k++) fprintf(f, " 98.00 8.00");
        fputc('\n', f);
    }
    fprintf(f, "[grid_nutrients]\nrow 5 0.5 0.5 0.5 0.5\n[organisms]\n");
    fclose(f);

    TEST_ASSERT(state_load(path, s, NULL));
    unlink(path);
    sim_step(s, 0.0f, 0.65f, 0.50f);
    assert_sim_invariants(s);
    TEST_ASSERT(s->num_rocks > 0 && s->num_wood > 0);
    TEST_ASSERT(s->stats.propagules > 0);
    TEST_ASSERT(s->stats.clams > 0);

    sim_destroy(s);
    free(s);
}

static void test_state_rejects_malformed(void) {
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, 320, 180, 11ULL);
    double orig_time = s->sim_time = 123.0;

    char path[256];
    make_temp_path(path, sizeof(path), "bad.state");

    /* 1. Unsupported version */
    FILE *f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fprintf(f, "deskarium_state 999\n[substrate]\n");
    fclose(f);
    TEST_ASSERT(!state_load(path, s, NULL));
    TEST_ASSERT(s->sim_time == orig_time && s->width == 320);

    /* 2. Truncated substrate */
    f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fprintf(f, "deskarium_state 6\ntank_size 320 180 14\n[substrate]\ncol 0 140.0 8.0\n");
    fclose(f);
    TEST_ASSERT(!state_load(path, s, NULL));
    TEST_ASSERT(s->sim_time == orig_time && s->width == 320);

    /* 3. Empty file */
    f = fopen(path, "w");
    TEST_ASSERT(f != NULL);
    fclose(f);
    TEST_ASSERT(!state_load(path, s, NULL));

    unlink(path);
    sim_destroy(s);
    free(s);
}

static void test_state_catchup(void) {
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, 320, 180, 314ULL);
    sim_set_sysenv(s, 0.9f, 0.8f, true);

    /* Short interval (< 10s) is skipped */
    TEST_ASSERT_NEAR(state_catchup(s, 45.0f, 0.8f, 1700000000LL, 1700000005LL, 3600.0), 0.0, 1e-6);

    /* Longer interval is capped by max_catchup_seconds and clears host CPU heat/load */
    double caught = state_catchup(s, 45.0f, 0.8f, 1700000000LL, 1700010000LL, 300.0);
    TEST_ASSERT_NEAR(caught, 300.0, 1e-6);
    TEST_ASSERT_NEAR(s->sim_time, 300.0, 1e-3);
    TEST_ASSERT_NEAR(s->env_heat, 0.0f, 1e-6);
    TEST_ASSERT_NEAR(s->env_agitation, 0.0f, 1e-6);
    TEST_ASSERT(!s->env_on_ac);
    assert_sim_invariants(s);

    sim_destroy(s);
    free(s);
}

/* ============================================================================
 * Tier 4: Renderer & PPM Smoke Tests
 * ========================================================================== */

static void test_render_variants_and_ppm(void) {
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, 320, 180, 88ULL);
    sim_step(s, 2.0f, 0.72f, 0.60f);

    BrightnessSensor bs;
    memset(&bs, 0, sizeof(bs));
    bs.smoothed_raw = 0.65f;

    SysEnv se;
    sysenv_init(&se, false);
    sysenv_set_temp_override(&se, 62.0f);
    sysenv_set_load_override(&se, 0.45f);
    sysenv_update(&se, 0.0);

    LightController lc;
    light_init(&lc, 45.0f, 0.8f);
    light_set_clock(&lc, 172, 19.5f); /* Golden-hour twilight */
    light_update(&lc, &bs, 0.0, 0.0f, s->weather_cloud);

    const int sizes[][2] = { {120, 90}, {320, 180}, {640, 420} };
    for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
        TEST_ASSERT(sim_resize(s, sizes[k][0], sizes[k][1]));
        size_t npx = (size_t)(s->width * s->height);
        uint32_t *fb1 = calloc(npx, sizeof(uint32_t));
        uint32_t *fb2 = calloc(npx, sizeof(uint32_t));
        TEST_ASSERT(fb1 && fb2);

        RenderOptions opt = {
            .show_hud = true,
            .boost_biofilm = (k == 1),
            .draw_frame = true,
            .sim_speed = 1.0f,
            .has_bg_color = (k == 2),
            .bg_r = 24, .bg_g = 32, .bg_b = 44,
            .has_water_color = (k == 0),
            .water_r = 40, .water_g = 96, .water_b = 112,
            .sysenv = &se
        };

        render_tank(fb1, s, &bs, &lc.state, &opt);
        render_tank(fb2, s, &bs, &lc.state, &opt);

        /* Deterministic output */
        TEST_ASSERT(memcmp(fb1, fb2, npx * sizeof(uint32_t)) == 0);

        /* Every pixel has opaque 0xFF top byte and framebuffer is non-uniform */
        uint32_t first = fb1[0];
        bool varied = false;
        for (size_t i = 0; i < npx; i++) {
            TEST_ASSERT((fb1[i] & 0xFF000000U) == 0xFF000000U);
            if (fb1[i] != first) varied = true;
        }
        TEST_ASSERT(varied);

        if (k == 0) {
            char path[256];
            make_temp_path(path, sizeof(path), "snap.ppm");
            TEST_ASSERT(render_save_ppm(path, fb1, s->width, s->height, 2));

            FILE *f = fopen(path, "rb");
            TEST_ASSERT(f != NULL);
            char hdr[64] = {0};
            TEST_ASSERT(fgets(hdr, sizeof(hdr), f) && strcmp(hdr, "P6\n") == 0);
            TEST_ASSERT(fgets(hdr, sizeof(hdr), f) && strcmp(hdr, "240 180\n") == 0);
            TEST_ASSERT(fgets(hdr, sizeof(hdr), f) && strcmp(hdr, "255\n") == 0);
            long hdr_len = ftell(f);
            fseek(f, 0, SEEK_END);
            long total_len = ftell(f);
            fclose(f);
            unlink(path);
            TEST_ASSERT(total_len - hdr_len == (long)(240 * 180 * 3));
        }

        free(fb1);
        free(fb2);
    }

    sim_destroy(s);
    free(s);
}

int main(void) {
    RUN_TEST(test_util_and_sysfs);
    RUN_TEST(test_sysenv);
    RUN_TEST(test_light_astronomy);
    RUN_TEST(test_geometry_and_hardscape);
    RUN_TEST(test_sim_determinism);
    RUN_TEST(test_sim_resize_torture);
    RUN_TEST(test_sim_physics_direction);
    RUN_TEST(test_sim_restock);
    RUN_TEST(test_state_roundtrip_with_gaps);
    RUN_TEST(test_state_legacy_migrations);
    RUN_TEST(test_state_rejects_malformed);
    RUN_TEST(test_state_catchup);
    RUN_TEST(test_render_variants_and_ppm);
    TEST_SUMMARY();
}
