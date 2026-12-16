#include "backends.h"

#include <stdio.h>
#include <time.h>

void app_init_render_options(RenderOptions *opt, const AppConfig *cfg,
                             const SysEnv *se, bool draw_frame) {
    if (!opt || !cfg) return;
    *opt = (RenderOptions){
        .show_hud        = cfg->show_hud,
        .paused          = false,
        .boost_biofilm   = false,
        .draw_frame      = draw_frame,
        .sim_speed       = (cfg->sim_speed > 0.0f) ? cfg->sim_speed : 1.0f,
        .has_bg_color    = cfg->has_bg_color,
        .bg_r            = cfg->bg_r,
        .bg_g            = cfg->bg_g,
        .bg_b            = cfg->bg_b,
        .has_water_color = cfg->has_water_color,
        .water_r         = cfg->water_r,
        .water_g         = cfg->water_g,
        .water_b         = cfg->water_b,
        .sysenv          = se
    };
}

void app_step_sensors_and_sim(Sim *sim, BrightnessSensor *bs, SysEnv *se,
                              LightController *lc, double dt_real,
                              float sim_speed, bool paused) {
    brightness_update(bs, dt_real);
    sysenv_update(se, dt_real);
    light_set_ac_power(lc, se->on_ac);
    sim_set_sysenv(sim, se->smoothed_heat, se->smoothed_load, se->on_ac);

    double dt_sim = paused ? 0.0 : (dt_real * (double)sim_speed);
    light_update(lc, bs, dt_sim, paused ? 0.0f : sim_speed, sim->weather_cloud);
    if (!paused) {
        sim_step(sim, (float)dt_sim, lc->state.ambient_light, lc->state.season_temp);
    }
}

void app_check_suspend_catchup(Sim *sim, const LightController *lc,
                               const AppConfig *cfg, int64_t *last_wall,
                               bool paused) {
    int64_t now_wall = (int64_t)time(NULL);
    if (!paused && !cfg->no_catchup && lc->use_wall_clock && (now_wall - *last_wall) >= 30) {
        double caught = state_catchup(sim, lc->latitude_deg, lc->solar_blend,
                                      *last_wall, now_wall, cfg->max_catchup_hours * 3600.0);
        if (caught > 0.0) {
            fprintf(stderr, "deskarium: caught up %.1f min after suspend\n", caught / 60.0);
        }
    }
    *last_wall = now_wall;
}

void app_check_autosave(const Sim *sim, const AppConfig *cfg, double dt_real,
                        double *autosave_accum, int64_t now_wall) {
    if (!cfg->persist || cfg->state_path[0] == '\0') return;
    *autosave_accum += dt_real;
    if (*autosave_accum >= cfg->autosave_seconds) {
        *autosave_accum = 0.0;
        state_save(cfg->state_path, sim, now_wall);
    }
}
