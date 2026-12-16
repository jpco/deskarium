#include "backends.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool parse_hex_color(const char *str, uint8_t *r, uint8_t *g, uint8_t *b) {
    if (!str) return false;
    if (*str == '#') str++;
    if (strlen(str) != 6) return false;
    for (int i = 0; i < 6; i++) {
        if (!isxdigit((unsigned char)str[i])) return false;
    }
    unsigned int val = (unsigned int)strtoul(str, NULL, 16);
    *r = (uint8_t)((val >> 16) & 0xFFU);
    *g = (uint8_t)((val >> 8)  & 0xFFU);
    *b = (uint8_t)(val & 0xFFU);
    return true;
}

static void print_usage(const char *prog) {
    fprintf(stderr,
        "deskarium - living closed-aquarium desktop background\n"
        "\n"
        "Usage: %s [options]\n"
        "  -w, --wallpaper          Run as a Wayland background wallpaper (wlr-layer-shell / River)\n"
        "  -o, --output NAME        Target specific Wayland output (e.g. eDP-1) in wallpaper mode\n"
        "      --fps N              Render frame rate (default: 30 windowed, 15 wallpaper)\n"
        "      --pixel-size N       Screen pixels per virtual tank pixel (default: 4 windowed, 6 wallpaper)\n"
        "      --scale N            Alias for --pixel-size\n"
        "      --width W            Initial virtual tank width (default: 320; auto-adapts to window/output)\n"
        "      --height H           Initial virtual tank height (default: 180; auto-adapts to window/output)\n"
        "      --speed X            Simulation speed multiplier (default: 1.0)\n"
        "      --light VAL          Manual light override [0.0..1.0] (bypasses backlight + solar)\n"
        "      --lat DEG            Observer latitude in degrees for solar/seasonal arc (default: 45.0)\n"
        "      --solar-blend VAL    Blend weight [0=screen only .. 1=full diurnal+screen] (default: 0.80)\n"
        "      --day DOY            Start virtual clock on day of year [1..365] (e.g. 172=Jun 21, 355=Dec 21)\n"
        "      --hour H             Start virtual clock at hour of day [0..24)\n"
        "      --bg [#]RRGGBB       Backdrop/air hex color (auto-derives water depth unless --water is set)\n"
        "      --water [#]RRGGBB    Override daytime upper-water tint hex color (derives deep water)\n"
        "      --no-sys-sensors     Disable live CPU thermal, CPU load, and AC/battery sensor coupling\n"
        "      --sim-temp C         Simulate host CPU temperature in Celsius (e.g. 35..85)\n"
        "      --sim-load VAL       Simulate host CPU load [0.0..1.0] (drives surface agitation)\n"
        "      --sim-battery        Simulate unplugged battery state (dims desk-lamp glow, 8 FPS wallpaper)\n"
        "      --hud                Show ecology stats overlay\n"
        "      --seed N             RNG seed (default: current time)\n"
        "      --persist            Enable state persistence (default: ON for --wallpaper, OFF windowed)\n"
        "      --no-save            Disable state loading & saving\n"
        "      --state PATH         Use a specific state file (implies --persist)\n"
        "      --reset              Ignore any saved state and start a fresh tank\n"
        "      --restock GUILD      Manually add a small founder cohort (plants|duckweed|worms|snails|shrimp|clams|micro|hydra|all)\n"
        "      --no-catchup         Do not fast-forward offline/suspended elapsed time\n"
        "      --max-catchup HOURS  Cap offline/suspend catch-up duration (default: 24.0)\n"
        "      --autosave SEC       Autosave interval in seconds (default: 300)\n"
        "      --headless-sim SEC   Run simulation headlessly for SEC seconds and print telemetry\n"
        "      --snapshot FILE.ppm  Save a pixel-art PPM snapshot after headless sim (or init)\n"
        "  -h, --help               Show this help\n"
        "\n"
        "Windowed controls (SDL3):\n"
        "  H / Tab   Toggle ecology HUD        Space   Pause / resume\n"
        "  1 2 3 4   Speed 1x/10x/60x/300x     [ / ]   Adjust manual light\n"
        "  L         Auto brightness+solar     , / .   Shift clock -1h / +1h\n"
        "  S         Advance season (+30d)     C       Sync to live system clock\n"
        "  - / =     Zoom pixel size out/in    B       Highlight glass biofilm\n"
        "  R         Re-seed fresh tank        Q / Esc Quit\n",
        prog);
}

static int run_headless(Sim *sim, BrightnessSensor *bs, SysEnv *se, LightController *lc, const AppConfig *cfg) {
    double total = cfg->headless_seconds;
    double elapsed = 0.0;
    double report_interval = (total >= 3600.0) ? (total / 12.0) : (total / 6.0);
    if (report_interval < 1.0) report_interval = 1.0;
    double next_report = 0.0;

    printf("deskarium headless sim: duration=%.0fs seed=%llu lat=%.1f blend=%.2f (%s)\n",
           total, (unsigned long long)cfg->seed, lc->latitude_deg, lc->solar_blend,
           bs->override_enabled ? "manual" : (bs->has_sensor ? bs->device_name : "default"));
    printf("   time(s) |    date    | cld |  sun | light |   O2 |  NH3 |  NO3 | detr | alga | biof | plt  dw wrm snl egg shr clm mic hyd prp\n");

    while (elapsed <= total + 1e-6) {
        if (elapsed >= next_report - 1e-6) {
            const SimStats *st = &sim->stats;
            const LightState *ls = &lc->state;
            int hh = (int)floorf(ls->hour_of_day);
            int mm = (int)floorf((ls->hour_of_day - (float)hh) * 60.0f);
            printf("%10.0f | %s %02d %02d:%02d | %3.0f%%| %4.2f | %5.2f | %4.2f | %4.2f | %4.2f | %4.2f | %4.2f | %4.2f | %3d %3d %3d %3d %3d %3d %3d %3d %3d %3d\n",
                   elapsed, light_month_abbrev(ls->month), ls->day_of_month, hh, mm,
                   sim->weather_cloud * 100.0f, ls->solar_irradiance, sim->ambient_light,
                   st->avg_o2, st->avg_ammonia, st->avg_nitrate, st->avg_detritus,
                   st->avg_water_algae, st->avg_biofilm,
                   st->plants, st->duckweed, st->worms, st->snails,
                   st->eggs, st->shrimp, st->clams, st->microfauna, st->hydra, st->propagules);
            next_report += report_interval;
        }
        if (elapsed >= total) break;
        float dt = (float)fmin(1.0, total - elapsed);
        sysenv_update(se, (double)dt);
        light_set_ac_power(lc, se->on_ac);
        sim_set_sysenv(sim, se->smoothed_heat, se->smoothed_load, se->on_ac);
        light_update(lc, bs, (double)dt, 0.0f, sim->weather_cloud);
        sim_step(sim, dt, lc->state.ambient_light, lc->state.season_temp);
        elapsed += dt;
    }

    if (cfg->snapshot_path) {
        uint32_t *fb = calloc((size_t)(sim->width * sim->height), sizeof(uint32_t));
        if (fb) {
            RenderOptions opt = {
                .show_hud = cfg->show_hud,
                .paused = false,
                .boost_biofilm = false,
                .draw_frame = !cfg->wallpaper_mode,
                .sim_speed = 1.0f,
                .has_bg_color = cfg->has_bg_color,
                .bg_r = cfg->bg_r, .bg_g = cfg->bg_g, .bg_b = cfg->bg_b,
                .has_water_color = cfg->has_water_color,
                .water_r = cfg->water_r, .water_g = cfg->water_g, .water_b = cfg->water_b,
                .sysenv = se
            };
            render_tank(fb, sim, bs, &lc->state, &opt);
            if (render_save_ppm(cfg->snapshot_path, fb, sim->width, sim->height, 3)) {
                printf("Saved snapshot to %s (%dx%d)\n", cfg->snapshot_path, sim->width, sim->height);
            } else {
                fprintf(stderr, "Failed to save snapshot to %s\n", cfg->snapshot_path);
            }
            free(fb);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    AppConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.sim_speed = 1.0f;
    cfg.pixel_size = 0; /* Defaults to 4 windowed, 6 wallpaper */
    cfg.init_width = DEFAULT_TANK_W;
    cfg.init_height = DEFAULT_TANK_H;
    cfg.latitude_deg = 45.0f;
    cfg.solar_blend = 0.80f;
    cfg.start_day = -1;
    cfg.start_hour = -1.0f;
    cfg.max_catchup_hours = 24.0;
    cfg.autosave_seconds = 300.0;
    cfg.seed = (uint64_t)time(NULL);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--wallpaper") == 0) {
            cfg.wallpaper_mode = true;
        } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) && i + 1 < argc) {
            cfg.output_name = argv[++i];
        } else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            cfg.fps = atoi(argv[++i]);
        } else if ((strcmp(argv[i], "--pixel-size") == 0 || strcmp(argv[i], "--scale") == 0) && i + 1 < argc) {
            cfg.pixel_size = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            cfg.init_width = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            cfg.init_height = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--speed") == 0 && i + 1 < argc) {
            cfg.sim_speed = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--light") == 0 && i + 1 < argc) {
            cfg.has_light_override = true;
            cfg.light_override = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--lat") == 0 && i + 1 < argc) {
            cfg.latitude_deg = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--solar-blend") == 0 && i + 1 < argc) {
            cfg.solar_blend = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--day") == 0 && i + 1 < argc) {
            cfg.has_start_clock = true;
            cfg.start_day = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--hour") == 0 && i + 1 < argc) {
            cfg.has_start_clock = true;
            cfg.start_hour = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--bg") == 0 && i + 1 < argc) {
            const char *hex = argv[++i];
            if (!parse_hex_color(hex, &cfg.bg_r, &cfg.bg_g, &cfg.bg_b)) {
                fprintf(stderr, "deskarium: invalid --bg color '%s' (expected [#]RRGGBB)\n", hex);
                return 1;
            }
            cfg.has_bg_color = true;
        } else if (strcmp(argv[i], "--water") == 0 && i + 1 < argc) {
            const char *hex = argv[++i];
            if (!parse_hex_color(hex, &cfg.water_r, &cfg.water_g, &cfg.water_b)) {
                fprintf(stderr, "deskarium: invalid --water color '%s' (expected [#]RRGGBB)\n", hex);
                return 1;
            }
            cfg.has_water_color = true;
        } else if (strcmp(argv[i], "--no-sys-sensors") == 0) {
            cfg.no_sys_sensors = true;
        } else if (strcmp(argv[i], "--sim-temp") == 0 && i + 1 < argc) {
            cfg.has_sim_temp = true;
            cfg.sim_temp_c = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--sim-load") == 0 && i + 1 < argc) {
            cfg.has_sim_load = true;
            cfg.sim_load = (float)atof(argv[++i]);
        } else if (strcmp(argv[i], "--sim-battery") == 0) {
            cfg.sim_battery = true;
        } else if (strcmp(argv[i], "--hud") == 0) {
            cfg.show_hud = true;
        } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            cfg.seed = strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--persist") == 0) {
            cfg.persist = true;
            cfg.persist_flag_set = true;
        } else if (strcmp(argv[i], "--no-save") == 0) {
            cfg.persist = false;
            cfg.persist_flag_set = true;
        } else if (strcmp(argv[i], "--state") == 0 && i + 1 < argc) {
            snprintf(cfg.state_path, sizeof(cfg.state_path), "%s", argv[++i]);
            cfg.persist = true;
            cfg.persist_flag_set = true;
        } else if (strcmp(argv[i], "--reset") == 0) {
            cfg.reset_state = true;
        } else if (strcmp(argv[i], "--restock") == 0 && i + 1 < argc) {
            cfg.restock_guild = argv[++i];
        } else if (strcmp(argv[i], "--no-catchup") == 0) {
            cfg.no_catchup = true;
        } else if (strcmp(argv[i], "--max-catchup") == 0 && i + 1 < argc) {
            cfg.max_catchup_hours = atof(argv[++i]);
        } else if (strcmp(argv[i], "--autosave") == 0 && i + 1 < argc) {
            cfg.autosave_seconds = atof(argv[++i]);
            if (cfg.autosave_seconds < 10.0) cfg.autosave_seconds = 10.0;
        } else if (strcmp(argv[i], "--headless-sim") == 0 && i + 1 < argc) {
            cfg.headless_seconds = atof(argv[++i]);
        } else if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
            cfg.snapshot_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    /* Default persistence policy: ON for --wallpaper, OFF for windowed/headless */
    if (!cfg.persist_flag_set) {
        cfg.persist = cfg.wallpaper_mode;
    }
    if (cfg.persist && cfg.state_path[0] == '\0') {
        if (!state_default_path(cfg.state_path, sizeof(cfg.state_path))) {
            fprintf(stderr, "deskarium: could not determine default state path (HOME unset)\n");
            cfg.persist = false;
        }
    }

    BrightnessSensor bs;
    brightness_init(&bs);
    if (cfg.has_light_override) {
        brightness_set_override(&bs, cfg.light_override);
        brightness_update(&bs, 10.0);
    }

    bool headless_mode = (cfg.headless_seconds > 0.0 || cfg.snapshot_path != NULL);
    SysEnv se;
    sysenv_init(&se, !cfg.no_sys_sensors && !headless_mode);
    if (cfg.has_sim_temp) {
        se.override_heat = true;
        se.override_heat_val = (cfg.sim_temp_c - 35.0f) / 50.0f;
    }
    if (cfg.has_sim_load) {
        se.override_load = true;
        se.override_load_val = cfg.sim_load;
    }
    if (cfg.sim_battery) {
        se.override_ac = true;
        se.override_ac_val = false;
    }
    sysenv_update(&se, 0.0);

    LightController lc;
    light_init(&lc, cfg.latitude_deg, cfg.solar_blend);
    light_set_ac_power(&lc, se.on_ac);
    if (cfg.has_start_clock) {
        int day = (cfg.start_day > 0) ? cfg.start_day : lc.state.day_of_year;
        float hr = (cfg.start_hour >= 0.0f) ? cfg.start_hour : lc.state.hour_of_day;
        light_set_clock(&lc, day, hr);
    }
    light_update(&lc, &bs, 0.0, 0.0f, 0.0f);

    Sim *sim = calloc(1, sizeof(Sim));
    if (!sim) {
        fprintf(stderr, "deskarium: out of memory\n");
        return 1;
    }

    bool loaded = false;
    int64_t saved_unix = 0;
    if (cfg.persist && !cfg.reset_state && cfg.state_path[0] != '\0') {
        if (state_load(cfg.state_path, sim, &saved_unix)) {
            loaded = true;
            fprintf(stderr, "deskarium: loaded state from %s (sim_time=%.0fs)\n",
                    cfg.state_path, sim->sim_time);
            int64_t now_unix = (int64_t)time(NULL);
            if (!cfg.no_catchup && saved_unix > 0 && (now_unix - saved_unix) >= 15) {
                double caught = state_catchup(sim, lc.latitude_deg, lc.solar_blend,
                                              saved_unix, now_unix, cfg.max_catchup_hours * 3600.0);
                if (caught > 0.0) {
                    fprintf(stderr, "deskarium: caught up %.1f min offline (screen off + solar arc)\n",
                            caught / 60.0);
                }
            }
        }
    }

    if (!loaded) {
        sim_init_sized(sim, cfg.init_width, cfg.init_height, cfg.seed);
    } else if (cfg.init_width != DEFAULT_TANK_W || cfg.init_height != DEFAULT_TANK_H) {
        sim_resize(sim, cfg.init_width, cfg.init_height);
    }
    if (cfg.restock_guild) {
        int added = sim_restock(sim, cfg.restock_guild);
        if (added < 0) {
            fprintf(stderr, "deskarium: unknown --restock guild '%s' "
                    "(use plants|duckweed|worms|snails|shrimp|clams|micro|hydra|all)\n",
                    cfg.restock_guild);
            sim_destroy(sim);
            free(sim);
            return 1;
        }
        fprintf(stderr, "deskarium: restocked %d organism(s) for guild '%s'\n",
                added, cfg.restock_guild);
    }
    sim_set_sysenv(sim, se.smoothed_heat, se.smoothed_load, se.on_ac);
    light_update(&lc, &bs, 0.0, 0.0f, sim->weather_cloud);
    /* Warm up 1 tick so stats & local light grid are populated */
    sim_step(sim, 0.05f, lc.state.ambient_light, lc.state.season_temp);

    int rc = 0;
    if (headless_mode) {
        rc = run_headless(sim, &bs, &se, &lc, &cfg);
    } else if (cfg.wallpaper_mode) {
        rc = run_wayland_backend(sim, &bs, &se, &lc, &cfg);
    } else {
        rc = run_sdl_backend(sim, &bs, &se, &lc, &cfg);
    }

    if (cfg.persist && cfg.state_path[0] != '\0') {
        if (state_save(cfg.state_path, sim, (int64_t)time(NULL))) {
            fprintf(stderr, "deskarium: saved state to %s\n", cfg.state_path);
        }
    }

    sim_destroy(sim);
    free(sim);
    return rc;
}
