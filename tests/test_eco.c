#include "test_framework.h"

#include "brightness.h"
#include "light.h"
#include "sim.h"

#include <stdlib.h>
#include <string.h>

static int count_propagules_of_kinds(const Sim *s, int k_lo, int k_hi) {
    int n = 0;
    for (int i = 0; i < MAX_PROPAGULES; i++) {
        if (s->propagules[i].active &&
            (int)s->propagules[i].kind >= k_lo && (int)s->propagules[i].kind <= k_hi) {
            n++;
        }
    }
    return n;
}

static void run_diurnal_eco_check(uint64_t seed, int start_day) {
    Sim *s = calloc(1, sizeof(Sim));
    TEST_ASSERT(s != NULL);
    sim_init_sized(s, DEFAULT_TANK_W, DEFAULT_TANK_H, seed);

    BrightnessSensor bs;
    memset(&bs, 0, sizeof(bs));
    bs.smoothed_raw = 0.55f;

    LightController lc;
    light_init(&lc, 45.0f, 0.80f);
    light_set_clock(&lc, start_day, 6.0f);
    light_update(&lc, &bs, 0.0, 0.0f, s->weather_cloud);

    float min_o2 = 9.0f, max_o2 = 0.0f;
    float max_nh3 = 0.0f;
    int cap_hits = 0;

    /* Simulate 24 hours in 60-second chunks with 1.0s substeps (~1s wall time per seed) */
    const int total_minutes = 24 * 60;
    for (int min = 0; min < total_minutes; min++) {
        light_update(&lc, &bs, 60.0, 0.0f, s->weather_cloud);
        sim_step_coarse(s, 60.0f, lc.state.ambient_light, lc.state.season_temp, 1.0f);

        if (min >= 60) {
            if (s->stats.avg_o2 < min_o2) min_o2 = s->stats.avg_o2;
            if (s->stats.avg_o2 > max_o2) max_o2 = s->stats.avg_o2;
            if (s->stats.avg_ammonia > max_nh3) max_nh3 = s->stats.avg_ammonia;
        }
        if (s->stats.plants >= MAX_PLANTS || s->stats.duckweed >= MAX_DUCKWEED ||
            s->stats.snails >= MAX_SNAILS || s->stats.shrimp >= MAX_SHRIMP ||
            s->stats.clams >= MAX_CLAMS) {
            cap_hits++;
        }
    }

    const SimStats *st = &s->stats;

    /* 1. Healthy water chemistry bounds */
    TEST_ASSERT_MSG(min_o2 >= 0.35f && max_o2 <= 1.38f,
                    "seed=%llu day=%d O2 out of bounds [%.2f..%.2f]",
                    (unsigned long long)seed, start_day, min_o2, max_o2);
    TEST_ASSERT_MSG(max_nh3 < 0.45f,
                    "seed=%llu day=%d NH3 runaway %.2f",
                    (unsigned long long)seed, start_day, max_nh3);

    /* 2. Genuine diurnal O2 oscillation */
    TEST_ASSERT_MSG((max_o2 - min_o2) > 0.03f,
                    "seed=%llu day=%d flat O2 curve (%.2f..%.2f)",
                    (unsigned long long)seed, start_day, min_o2, max_o2);

    /* 3. No guild goes totally extinct (active organisms OR viable resting stages/eggs) */
    int plant_props = count_propagules_of_kinds(s, PROP_RHIZOME_VAL, PROP_RHIZOME_STEM)
                    + count_propagules_of_kinds(s, PROP_RHIZOME_CRYPT, PROP_MOSS_SPORE);
    int dw_props    = count_propagules_of_kinds(s, PROP_TURION, PROP_TURION);
    int worm_props  = count_propagules_of_kinds(s, PROP_WORM_COCOON, PROP_WORM_COCOON);
    int micro_props = count_propagules_of_kinds(s, PROP_EPHIPPIUM, PROP_EPHIPPIUM);
    int hydra_props = count_propagules_of_kinds(s, PROP_HYDRA_CYST, PROP_HYDRA_CYST);

    TEST_ASSERT_MSG(st->plants + plant_props > 0, "seed=%llu plants extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->duckweed + dw_props > 0,  "seed=%llu duckweed extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->worms + worm_props > 0,   "seed=%llu worms extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->snails + st->eggs > 0,    "seed=%llu snails extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->shrimp > 0,               "seed=%llu shrimp extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->clams > 0,                "seed=%llu clams extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->microfauna + micro_props > 0, "seed=%llu microfauna extinct", (unsigned long long)seed);
    TEST_ASSERT_MSG(st->hydra + hydra_props > 0,  "seed=%llu hydra extinct", (unsigned long long)seed);

    /* 4. Emergent regulation: guilds shouldn't stay pinned at hard array caps */
    TEST_ASSERT_MSG(cap_hits < 60, "seed=%llu pinned against hard array cap (%d min)",
                    (unsigned long long)seed, cap_hits);

    sim_destroy(s);
    free(s);
}

static void test_eco_summer_seed42(void)  { run_diurnal_eco_check(42ULL,   172); }
static void test_eco_winter_seed108(void) { run_diurnal_eco_check(108ULL,  355); }
static void test_eco_spring_seed999(void) { run_diurnal_eco_check(999ULL,   90); }

int main(void) {
    RUN_TEST(test_eco_summer_seed42);
    RUN_TEST(test_eco_winter_seed108);
    RUN_TEST(test_eco_spring_seed999);
    TEST_SUMMARY();
}
