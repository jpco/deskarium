#ifndef DESKARIUM_BACKENDS_H
#define DESKARIUM_BACKENDS_H

#include "sim.h"
#include "brightness.h"
#include "sysenv.h"
#include "light.h"
#include "state.h"
#include "render.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool wallpaper_mode;
    bool show_hud;
    bool has_light_override;
    float light_override;
    float latitude_deg;
    float solar_blend;
    bool has_start_clock;
    int start_day;
    float start_hour;
    float sim_speed;
    int fps;
    int pixel_size;
    int init_width;
    int init_height;
    uint64_t seed;
    const char *output_name;
    double headless_seconds;
    const char *snapshot_path;

    bool persist;
    bool persist_flag_set;
    bool reset_state;
    bool no_catchup;
    double max_catchup_hours;
    double autosave_seconds;
    char state_path[1024];
    const char *restock_guild;

    bool has_bg_color;
    uint8_t bg_r, bg_g, bg_b;
    bool has_water_color;
    uint8_t water_r, water_g, water_b;

    bool no_sys_sensors;
    bool has_sim_temp;
    float sim_temp_c;
    bool has_sim_load;
    float sim_load;
    bool sim_battery;
} AppConfig;

/* Shared runtime helpers used across SDL, Wayland, and headless loops */
void app_init_render_options(RenderOptions *opt, const AppConfig *cfg,
                             const SysEnv *se, bool draw_frame);
void app_step_sensors_and_sim(Sim *sim, BrightnessSensor *bs, SysEnv *se,
                              LightController *lc, double dt_real,
                              float sim_speed, bool paused);
void app_check_suspend_catchup(Sim *sim, const LightController *lc,
                               const AppConfig *cfg, int64_t *last_wall,
                               bool paused);
void app_check_autosave(const Sim *sim, const AppConfig *cfg, double dt_real,
                        double *autosave_accum, int64_t now_wall);

int run_sdl_backend(Sim *sim, BrightnessSensor *bs, SysEnv *se, LightController *lc, const AppConfig *cfg);
int run_wayland_backend(Sim *sim, BrightnessSensor *bs, SysEnv *se, LightController *lc, const AppConfig *cfg);

#endif /* DESKARIUM_BACKENDS_H */
