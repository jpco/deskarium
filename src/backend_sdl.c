#include "backends.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static bool recreate_buffers(SDL_Renderer *ren, int w, int h,
                             SDL_Texture **tex_io, uint32_t **fb_io) {
    uint32_t *new_fb = calloc((size_t)(w * h), sizeof(uint32_t));
    if (!new_fb) return false;
    SDL_Texture *new_tex = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!new_tex) {
        free(new_fb);
        return false;
    }
    SDL_SetTextureScaleMode(new_tex, SDL_SCALEMODE_NEAREST);
    if (*tex_io) SDL_DestroyTexture(*tex_io);
    free(*fb_io);
    *tex_io = new_tex;
    *fb_io = new_fb;
    return true;
}

int run_sdl_backend(Sim *sim, BrightnessSensor *bs, SysEnv *se, LightController *lc, const AppConfig *cfg) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "deskarium: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    int pixel_size = (cfg->pixel_size > 0) ? cfg->pixel_size : 4;
    int win_w = sim->width * pixel_size;
    int win_h = sim->height * pixel_size;

    SDL_Window *win = SDL_CreateWindow("deskarium", win_w, win_h, SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "deskarium: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "deskarium: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    SDL_Texture *tex = NULL;
    uint32_t *fb = NULL;
    int fb_w = sim->width, fb_h = sim->height;
    if (!recreate_buffers(ren, fb_w, fb_h, &tex, &fb)) {
        fprintf(stderr, "deskarium: failed creating SDL texture/framebuffer: %s\n", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    RenderOptions opt = {
        .show_hud = cfg->show_hud,
        .paused = false,
        .boost_biofilm = false,
        .draw_frame = true,
        .sim_speed = cfg->sim_speed > 0.0f ? cfg->sim_speed : 1.0f,
        .has_bg_color = cfg->has_bg_color,
        .bg_r = cfg->bg_r, .bg_g = cfg->bg_g, .bg_b = cfg->bg_b,
        .has_water_color = cfg->has_water_color,
        .water_r = cfg->water_r, .water_g = cfg->water_g, .water_b = cfg->water_b,
        .sysenv = se
    };

    int target_fps = (cfg->fps > 0) ? cfg->fps : 30;
    uint64_t frame_ns = (uint64_t)(1000000000ULL / (uint64_t)target_fps);
    uint64_t last_ns = SDL_GetTicksNS();
    int64_t last_wall = (int64_t)time(NULL);
    double autosave_accum = 0.0;
    uint64_t seed_counter = cfg->seed ? cfg->seed : 42ULL;

    bool running = true;
    while (running) {
        uint64_t frame_start = SDL_GetTicksNS();

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                switch (ev.key.key) {
                    case SDLK_ESCAPE:
                    case SDLK_Q:
                        running = false;
                        break;
                    case SDLK_H:
                    case SDLK_TAB:
                        opt.show_hud = !opt.show_hud;
                        break;
                    case SDLK_SPACE:
                        opt.paused = !opt.paused;
                        break;
                    case SDLK_1:
                        opt.sim_speed = 1.0f;
                        break;
                    case SDLK_2:
                        opt.sim_speed = 10.0f;
                        break;
                    case SDLK_3:
                        opt.sim_speed = 60.0f;
                        break;
                    case SDLK_4:
                        opt.sim_speed = 300.0f;
                        break;
                    case SDLK_LEFTBRACKET: {
                        float cur = bs->override_enabled ? bs->override_value : bs->smoothed_raw;
                        brightness_set_override(bs, cur - 0.10f);
                        break;
                    }
                    case SDLK_RIGHTBRACKET: {
                        float cur = bs->override_enabled ? bs->override_value : bs->smoothed_raw;
                        brightness_set_override(bs, cur + 0.10f);
                        break;
                    }
                    case SDLK_L:
                        brightness_clear_override(bs);
                        break;
                    case SDLK_COMMA:
                        light_shift_hours(lc, -1.0f);
                        break;
                    case SDLK_PERIOD:
                        light_shift_hours(lc, 1.0f);
                        break;
                    case SDLK_S:
                        light_shift_days(lc, 30.0f);
                        break;
                    case SDLK_C:
                        light_use_wall_clock(lc);
                        break;
                    case SDLK_MINUS:
                        if (pixel_size > 2) pixel_size--;
                        break;
                    case SDLK_EQUALS:
                        if (pixel_size < 10) pixel_size++;
                        break;
                    case SDLK_B:
                        opt.boost_biofilm = !opt.boost_biofilm;
                        break;
                    case SDLK_R:
                        seed_counter += 1337ULL;
                        sim_init_sized(sim, sim->width, sim->height, seed_counter);
                        break;
                    default:
                        break;
                }
            }
        }

        /* Dynamically adapt tank dimensions to live window size at fixed pixel_size */
        int out_w = win_w, out_h = win_h;
        SDL_GetRenderOutputSize(ren, &out_w, &out_h);
        int target_w = sim->width, target_h = sim->height;
        sim_compute_dims(out_w, out_h, pixel_size, &target_w, &target_h);
        if (target_w != sim->width || target_h != sim->height) {
            if (sim_resize(sim, target_w, target_h)) {
                if (recreate_buffers(ren, sim->width, sim->height, &tex, &fb)) {
                    fb_w = sim->width;
                    fb_h = sim->height;
                }
            }
        }

        double dt_real = (double)(frame_start - last_ns) / 1e9;
        last_ns = frame_start;
        if (dt_real > 0.25) dt_real = 0.25;
        if (dt_real < 0.001) dt_real = 0.001;

        /* Detect system suspend/resume while running live */
        int64_t now_wall = (int64_t)time(NULL);
        if (!opt.paused && !cfg->no_catchup && lc->use_wall_clock && (now_wall - last_wall) >= 30) {
            double caught = state_catchup(sim, lc->latitude_deg, lc->solar_blend,
                                          last_wall, now_wall, cfg->max_catchup_hours * 3600.0);
            if (caught > 0.0) {
                fprintf(stderr, "deskarium: caught up %.1f min after suspend\n", caught / 60.0);
            }
        }
        last_wall = now_wall;

        brightness_update(bs, dt_real);
        sysenv_update(se, dt_real);
        light_set_ac_power(lc, se->on_ac);
        sim_set_sysenv(sim, se->smoothed_heat, se->smoothed_load, se->on_ac);
        double dt_sim = opt.paused ? 0.0 : (dt_real * (double)opt.sim_speed);
        light_update(lc, bs, dt_sim, opt.paused ? 0.0f : opt.sim_speed, sim->weather_cloud);
        if (!opt.paused) {
            sim_step(sim, (float)dt_sim, lc->state.ambient_light, lc->state.season_temp);
        }

        if (cfg->persist && cfg->state_path[0] != '\0') {
            autosave_accum += dt_real;
            if (autosave_accum >= cfg->autosave_seconds) {
                autosave_accum = 0.0;
                state_save(cfg->state_path, sim, now_wall);
            }
        }

        if (fb_w == sim->width && fb_h == sim->height) {
            render_tank(fb, sim, bs, &lc->state, &opt);
            SDL_UpdateTexture(tex, NULL, fb, fb_w * (int)sizeof(uint32_t));
        }

        SDL_SetRenderDrawColor(ren, 8, 12, 16, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);

        uint64_t elapsed = SDL_GetTicksNS() - frame_start;
        if (elapsed < frame_ns) {
            uint32_t delay_ms = (uint32_t)((frame_ns - elapsed) / 1000000ULL);
            if (delay_ms > 0) {
                SDL_Delay(delay_ms);
            }
        }
    }

    free(fb);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
