#include "backends.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int run_sdl_backend(Sim *sim, BrightnessSensor *bs, LightController *lc, const AppConfig *cfg) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "deskarium: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    int scale = (cfg->window_scale > 0) ? cfg->window_scale : 4;
    int win_w = TANK_W * scale;
    int win_h = TANK_H * scale;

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

    SDL_Texture *tex = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, TANK_W, TANK_H);
    if (!tex) {
        fprintf(stderr, "deskarium: SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);

    uint32_t *fb = calloc((size_t)(TANK_W * TANK_H), sizeof(uint32_t));
    if (!fb) {
        fprintf(stderr, "deskarium: out of memory\n");
        SDL_DestroyTexture(tex);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    RenderOptions opt = {
        .show_hud = cfg->show_hud,
        .paused = false,
        .boost_biofilm = false,
        .sim_speed = cfg->sim_speed > 0.0f ? cfg->sim_speed : 1.0f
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
                    case SDLK_B:
                        opt.boost_biofilm = !opt.boost_biofilm;
                        break;
                    case SDLK_R:
                        seed_counter += 1337ULL;
                        sim_init(sim, seed_counter);
                        break;
                    default:
                        break;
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
        double dt_sim = opt.paused ? 0.0 : (dt_real * (double)opt.sim_speed);
        light_update(lc, bs, dt_sim, opt.paused ? 0.0f : opt.sim_speed);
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

        render_tank(fb, sim, bs, &lc->state, &opt);
        SDL_UpdateTexture(tex, NULL, fb, TANK_W * (int)sizeof(uint32_t));

        int out_w = win_w, out_h = win_h;
        SDL_GetRenderOutputSize(ren, &out_w, &out_h);

        /* Aspect-preserving cover or fit: fit inside window cleanly with dark tank bezel */
        float sx = (float)out_w / (float)TANK_W;
        float sy = (float)out_h / (float)TANK_H;
        float sc = (sx < sy) ? sx : sy;
        SDL_FRect dst = {
            .x = floorf(((float)out_w - (float)TANK_W * sc) * 0.5f),
            .y = floorf(((float)out_h - (float)TANK_H * sc) * 0.5f),
            .w = floorf((float)TANK_W * sc),
            .h = floorf((float)TANK_H * sc)
        };

        SDL_SetRenderDrawColor(ren, 8, 12, 16, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, &dst);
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
