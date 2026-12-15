#include "backends.h"

#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#define MAX_OUTPUTS 8

typedef struct {
    struct wl_buffer *buffer;
    uint32_t *data;
    size_t size;
    int width;
    int height;
    bool busy;
} ShmBuf;

typedef struct WlState WlState;

typedef struct {
    WlState *state;
    uint32_t registry_name;
    struct wl_output *wl_output;
    char name[64];
    bool active;

    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_callback *frame_cb;
    uint32_t width;
    uint32_t height;
    bool configured;
    bool closed;
    bool frame_pending;

    ShmBuf bufs[2];

    /* Cached X-lookup map for fast nearest-neighbor upscaling */
    int *xmap;
    int xmap_dw, xmap_dh, xmap_sw, xmap_sh;
} OutputSlot;

struct WlState {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;

    const char *target_output_name;
    OutputSlot outputs[MAX_OUTPUTS];
    int num_outputs;
};

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static double now_monotonic(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* --- wl_shm buffer management --- */
static void buf_release(void *data, struct wl_buffer *wl_buffer) {
    (void)wl_buffer;
    ShmBuf *b = (ShmBuf *)data;
    b->busy = false;
}

static const struct wl_buffer_listener buf_listener = {
    .release = buf_release,
};

static void shmbuf_destroy(ShmBuf *b) {
    if (b->buffer) {
        wl_buffer_destroy(b->buffer);
        b->buffer = NULL;
    }
    if (b->data) {
        munmap(b->data, b->size);
        b->data = NULL;
    }
    b->size = 0;
    b->width = 0;
    b->height = 0;
    b->busy = false;
}

static bool shmbuf_ensure(struct wl_shm *shm, ShmBuf *b, int w, int h) {
    if (b->buffer && b->width == w && b->height == h) {
        return true;
    }
    shmbuf_destroy(b);

    int stride = w * 4;
    size_t size = (size_t)stride * (size_t)h;
    int fd = memfd_create("deskarium-shm", MFD_CLOEXEC);
    if (fd < 0) {
        perror("deskarium: memfd_create");
        return false;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        perror("deskarium: ftruncate");
        close(fd);
        return false;
    }
    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        perror("deskarium: mmap");
        close(fd);
        return false;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    close(fd);
    if (!pool) {
        munmap(mem, size);
        return false;
    }

    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    if (!buf) {
        munmap(mem, size);
        return false;
    }

    wl_buffer_add_listener(buf, &buf_listener, b);
    b->buffer = buf;
    b->data = (uint32_t *)mem;
    b->size = size;
    b->width = w;
    b->height = h;
    b->busy = false;
    return true;
}

/* Crisp nearest-neighbor aspect-preserving cover upscale (cached xmap + row memcpy reuse) */
static void blit_cover_nearest(OutputSlot *slot, uint32_t *dst, int dw, int dh,
                               const uint32_t *src, int sw, int sh) {
    float scale_x = (float)dw / (float)sw;
    float scale_y = (float)dh / (float)sh;
    float scale = (scale_x > scale_y) ? scale_x : scale_y;

    float vis_sw = (float)dw / scale;
    float vis_sh = (float)dh / scale;
    float ox = ((float)sw - vis_sw) * 0.5f;
    float oy = ((float)sh - vis_sh) * 0.5f;
    float inv_scale = 1.0f / scale;

    if (!slot->xmap || slot->xmap_dw != dw || slot->xmap_dh != dh ||
        slot->xmap_sw != sw || slot->xmap_sh != sh) {
        int *new_map = realloc(slot->xmap, (size_t)dw * sizeof(int));
        if (!new_map) return;
        slot->xmap = new_map;
        slot->xmap_dw = dw;
        slot->xmap_dh = dh;
        slot->xmap_sw = sw;
        slot->xmap_sh = sh;
        for (int x = 0; x < dw; x++) {
            int sx = (int)floorf(ox + ((float)x + 0.5f) * inv_scale);
            if (sx < 0) sx = 0;
            if (sx >= sw) sx = sw - 1;
            slot->xmap[x] = sx;
        }
    }

    const int *xmap = slot->xmap;
    size_t row_bytes = (size_t)dw * sizeof(uint32_t);
    int prev_sy = -1;
    const uint32_t *prev_drow = NULL;

    for (int y = 0; y < dh; y++) {
        int sy = (int)floorf(oy + ((float)y + 0.5f) * inv_scale);
        if (sy < 0) sy = 0;
        if (sy >= sh) sy = sh - 1;
        uint32_t *drow = dst + (size_t)y * (size_t)dw;
        if (sy == prev_sy && prev_drow) {
            memcpy(drow, prev_drow, row_bytes);
        } else {
            const uint32_t *srow = src + (size_t)sy * (size_t)sw;
            for (int x = 0; x < dw; x++) {
                drow[x] = srow[xmap[x]];
            }
            prev_sy = sy;
            prev_drow = drow;
        }
    }
}

/* --- Wayland frame callback (gates rendering when compositor occludes wallpaper) --- */
static void frame_done(void *data, struct wl_callback *cb, uint32_t time_ms) {
    (void)time_ms;
    OutputSlot *slot = (OutputSlot *)data;
    if (slot->frame_cb == cb) {
        slot->frame_cb = NULL;
    }
    wl_callback_destroy(cb);
    slot->frame_pending = false;
}

static const struct wl_callback_listener frame_listener = {
    .done = frame_done,
};

/* --- Layer surface lifecycle --- */
static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls,
                            uint32_t serial, uint32_t width, uint32_t height) {
    OutputSlot *slot = (OutputSlot *)data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (width > 0 && height > 0) {
        bool resized = (slot->width != width || slot->height != height);
        slot->width = width;
        slot->height = height;
        slot->configured = true;
        if (resized && slot->frame_cb) {
            wl_callback_destroy(slot->frame_cb);
            slot->frame_cb = NULL;
            slot->frame_pending = false;
        }
    }
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    (void)ls;
    OutputSlot *slot = (OutputSlot *)data;
    slot->closed = true;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

static void destroy_output_surface(OutputSlot *slot) {
    if (slot->frame_cb) {
        wl_callback_destroy(slot->frame_cb);
        slot->frame_cb = NULL;
    }
    slot->frame_pending = false;
    shmbuf_destroy(&slot->bufs[0]);
    shmbuf_destroy(&slot->bufs[1]);
    free(slot->xmap);
    slot->xmap = NULL;
    slot->xmap_dw = slot->xmap_dh = slot->xmap_sw = slot->xmap_sh = 0;
    if (slot->layer_surface) {
        zwlr_layer_surface_v1_destroy(slot->layer_surface);
        slot->layer_surface = NULL;
    }
    if (slot->surface) {
        wl_surface_destroy(slot->surface);
        slot->surface = NULL;
    }
    slot->configured = false;
    slot->closed = false;
}

static void attach_layer_surface(OutputSlot *slot) {
    WlState *st = slot->state;
    if (!st->compositor || !st->layer_shell || slot->surface) return;
    if (st->target_output_name && slot->name[0] != '\0' &&
        strcmp(slot->name, st->target_output_name) != 0) {
        return;
    }

    slot->surface = wl_compositor_create_surface(st->compositor);
    if (!slot->surface) return;

    /* Empty input region so clicks pass straight through on background layer */
    struct wl_region *empty = wl_compositor_create_region(st->compositor);
    if (empty) {
        wl_surface_set_input_region(slot->surface, empty);
        wl_region_destroy(empty);
    }

    slot->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        st->layer_shell,
        slot->surface,
        slot->wl_output,
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
        "deskarium");
    if (!slot->layer_surface) {
        wl_surface_destroy(slot->surface);
        slot->surface = NULL;
        return;
    }

    zwlr_layer_surface_v1_set_anchor(
        slot->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(slot->layer_surface, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(slot->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        slot->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_add_listener(slot->layer_surface, &layer_listener, slot);

    wl_surface_commit(slot->surface);
}

/* --- wl_output listener (captures output name like eDP-1 / DP-1) --- */
static void output_geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
                            int32_t pw, int32_t ph, int32_t sub, const char *make,
                            const char *model, int32_t transform) {
    (void)data; (void)o; (void)x; (void)y; (void)pw; (void)ph;
    (void)sub; (void)make; (void)model; (void)transform;
}
static void output_mode(void *data, struct wl_output *o, uint32_t flags,
                        int32_t w, int32_t h, int32_t refresh) {
    (void)data; (void)o; (void)flags; (void)w; (void)h; (void)refresh;
}
static void output_scale(void *data, struct wl_output *o, int32_t factor) {
    (void)data; (void)o; (void)factor;
}
static void output_name_cb(void *data, struct wl_output *o, const char *name) {
    (void)o;
    OutputSlot *slot = (OutputSlot *)data;
    snprintf(slot->name, sizeof(slot->name), "%s", name ? name : "");
}
static void output_description(void *data, struct wl_output *o, const char *desc) {
    (void)data; (void)o; (void)desc;
}
static void output_done(void *data, struct wl_output *o) {
    (void)o;
    OutputSlot *slot = (OutputSlot *)data;
    attach_layer_surface(slot);
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_name_cb,
    .description = output_description,
};

/* --- wl_registry listener --- */
static void registry_global(void *data, struct wl_registry *reg, uint32_t name,
                            const char *interface, uint32_t version) {
    WlState *st = (WlState *)data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        st->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, v);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        st->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        st->layer_shell = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, v);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        if (st->num_outputs < MAX_OUTPUTS) {
            OutputSlot *slot = &st->outputs[st->num_outputs++];
            memset(slot, 0, sizeof(*slot));
            slot->state = st;
            slot->registry_name = name;
            slot->active = true;
            uint32_t v = version < 4 ? version : 4;
            slot->wl_output = wl_registry_bind(reg, name, &wl_output_interface, v);
            wl_output_add_listener(slot->wl_output, &output_listener, slot);
        }
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    WlState *st = (WlState *)data;
    for (int i = 0; i < st->num_outputs; i++) {
        if (st->outputs[i].active && st->outputs[i].registry_name == name) {
            destroy_output_surface(&st->outputs[i]);
            if (st->outputs[i].wl_output) {
                wl_output_destroy(st->outputs[i].wl_output);
                st->outputs[i].wl_output = NULL;
            }
            st->outputs[i].active = false;
        }
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

int run_wayland_backend(Sim *sim, BrightnessSensor *bs, SysEnv *se, LightController *lc, const AppConfig *cfg) {
    WlState st;
    memset(&st, 0, sizeof(st));
    st.target_output_name = cfg->output_name;

    st.display = wl_display_connect(NULL);
    if (!st.display) {
        fprintf(stderr, "deskarium: failed to connect to Wayland display\n");
        return 1;
    }

    st.registry = wl_display_get_registry(st.display);
    wl_registry_add_listener(st.registry, &registry_listener, &st);
    wl_display_roundtrip(st.display);
    wl_display_roundtrip(st.display);

    if (!st.compositor || !st.shm || !st.layer_shell) {
        fprintf(stderr, "deskarium: compositor is missing required Wayland globals "
                        "(wl_compositor, wl_shm, or zwlr_layer_shell_v1)\n");
        wl_display_disconnect(st.display);
        return 1;
    }

    /* Attach any outputs whose done event fired before layer_shell bound */
    for (int i = 0; i < st.num_outputs; i++) {
        if (st.outputs[i].active && !st.outputs[i].surface) {
            attach_layer_surface(&st.outputs[i]);
        }
    }
    wl_display_roundtrip(st.display);

    int pixel_size = (cfg->pixel_size > 0) ? cfg->pixel_size : 6;
    int fb_w = sim->width;
    int fb_h = sim->height;
    uint32_t *fb = calloc((size_t)(fb_w * fb_h), sizeof(uint32_t));
    if (!fb) {
        fprintf(stderr, "deskarium: out of memory\n");
        wl_display_disconnect(st.display);
        return 1;
    }

    g_stop = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    RenderOptions opt = {
        .show_hud = cfg->show_hud,
        .paused = false,
        .boost_biofilm = false,
        .draw_frame = false,
        .sim_speed = cfg->sim_speed > 0.0f ? cfg->sim_speed : 1.0f,
        .has_bg_color = cfg->has_bg_color,
        .bg_r = cfg->bg_r, .bg_g = cfg->bg_g, .bg_b = cfg->bg_b,
        .has_water_color = cfg->has_water_color,
        .water_r = cfg->water_r, .water_g = cfg->water_g, .water_b = cfg->water_b,
        .sysenv = se
    };

    bool fixed_fps = (cfg->fps > 0);
    int ac_fps = fixed_fps ? cfg->fps : 15;
    int bat_fps = fixed_fps ? cfg->fps : 8;
    const double occluded_sim_period = 0.5; /* 2 Hz sim-only heartbeat while occluded */
    double last_time = now_monotonic();
    double next_frame = last_time;
    double next_sim = last_time;
    int64_t last_wall = (int64_t)time(NULL);
    double autosave_accum = 0.0;

    int wl_fd = wl_display_get_fd(st.display);

    while (!g_stop) {
        /* Drain pending Wayland events */
        while (wl_display_prepare_read(st.display) != 0) {
            if (wl_display_dispatch_pending(st.display) < 0) {
                g_stop = 1;
                break;
            }
        }
        if (g_stop) break;

        if (wl_display_flush(st.display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(st.display);
            break;
        }

        bool any_ready = false;
        for (int i = 0; i < st.num_outputs; i++) {
            OutputSlot *slot = &st.outputs[i];
            if (slot->active && slot->configured && !slot->closed && !slot->frame_pending) {
                any_ready = true;
                break;
            }
        }

        double now = now_monotonic();
        double wake_at = any_ready ? next_frame : next_sim;
        int timeout_ms = (int)ceil((wake_at - now) * 1000.0);
        if (timeout_ms < 0) timeout_ms = 0;
        if (timeout_ms > 500) timeout_ms = 500;

        struct pollfd pfd = { .fd = wl_fd, .events = POLLIN };
        int ret = poll(&pfd, 1, timeout_ms);
        if (ret > 0 && (pfd.revents & POLLIN)) {
            if (wl_display_read_events(st.display) < 0) break;
            if (wl_display_dispatch_pending(st.display) < 0) break;
        } else {
            wl_display_cancel_read(st.display);
        }

        /* Re-check readiness in case frame.done arrived during poll() */
        any_ready = false;
        for (int i = 0; i < st.num_outputs; i++) {
            OutputSlot *slot = &st.outputs[i];
            if (slot->active && slot->configured && !slot->closed && !slot->frame_pending) {
                any_ready = true;
                break;
            }
        }

        now = now_monotonic();
        bool do_render = any_ready && (now >= next_frame);
        bool do_sim = do_render || (now >= next_sim);
        if (!do_sim) {
            continue;
        }

        double dt_real = now - last_time;
        last_time = now;
        if (dt_real > 2.0) dt_real = 2.0;
        if (dt_real < 0.001) dt_real = 0.001;
        next_sim = now + occluded_sim_period;

        brightness_update(bs, dt_real);
        sysenv_update(se, dt_real);
        light_set_ac_power(lc, se->on_ac);
        sim_set_sysenv(sim, se->smoothed_heat, se->smoothed_load, se->on_ac);

        if (do_render) {
            int cur_fps = se->on_ac ? ac_fps : bat_fps;
            next_frame = now + 1.0 / (double)cur_fps;
        }

        /* Detect system suspend/resume while running in background */
        int64_t now_wall = (int64_t)time(NULL);
        if (!cfg->no_catchup && lc->use_wall_clock && (now_wall - last_wall) >= 30) {
            double caught = state_catchup(sim, lc->latitude_deg, lc->solar_blend,
                                          last_wall, now_wall, cfg->max_catchup_hours * 3600.0);
            if (caught > 0.0) {
                fprintf(stderr, "deskarium: caught up %.1f min after suspend\n", caught / 60.0);
            }
        }
        last_wall = now_wall;

        /* Match tank dimensions to primary configured output at fixed pixel_size */
        for (int i = 0; i < st.num_outputs; i++) {
            OutputSlot *slot = &st.outputs[i];
            if (slot->active && slot->configured && !slot->closed && slot->width > 0 && slot->height > 0) {
                int target_w = sim->width, target_h = sim->height;
                sim_compute_dims((int)slot->width, (int)slot->height, pixel_size, &target_w, &target_h);
                if (target_w != sim->width || target_h != sim->height) {
                    if (sim_resize(sim, target_w, target_h)) {
                        uint32_t *new_fb = calloc((size_t)(sim->width * sim->height), sizeof(uint32_t));
                        if (new_fb) {
                            free(fb);
                            fb = new_fb;
                            fb_w = sim->width;
                            fb_h = sim->height;
                        }
                    }
                }
                break;
            }
        }

        double dt_sim = dt_real * (double)opt.sim_speed;
        light_update(lc, bs, dt_sim, opt.sim_speed, sim->weather_cloud);
        sim_step(sim, (float)dt_sim, lc->state.ambient_light, lc->state.season_temp);

        if (cfg->persist && cfg->state_path[0] != '\0') {
            autosave_accum += dt_real;
            if (autosave_accum >= cfg->autosave_seconds) {
                autosave_accum = 0.0;
                state_save(cfg->state_path, sim, now_wall);
            }
        }

        if (!do_render) {
            continue;
        }

        if (fb_w == sim->width && fb_h == sim->height) {
            render_tank(fb, sim, bs, &lc->state, &opt);
        }

        for (int i = 0; i < st.num_outputs; i++) {
            OutputSlot *slot = &st.outputs[i];
            if (!slot->active || !slot->configured || slot->closed || slot->frame_pending) continue;

            ShmBuf *buf = NULL;
            if (!slot->bufs[0].busy) buf = &slot->bufs[0];
            else if (!slot->bufs[1].busy) buf = &slot->bufs[1];
            if (!buf) continue;

            if (!shmbuf_ensure(st.shm, buf, (int)slot->width, (int)slot->height)) {
                continue;
            }

            blit_cover_nearest(slot, buf->data, buf->width, buf->height, fb, fb_w, fb_h);
            buf->busy = true;

            slot->frame_cb = wl_surface_frame(slot->surface);
            if (slot->frame_cb) {
                wl_callback_add_listener(slot->frame_cb, &frame_listener, slot);
                slot->frame_pending = true;
            }

            wl_surface_attach(slot->surface, buf->buffer, 0, 0);
            wl_surface_damage_buffer(slot->surface, 0, 0, buf->width, buf->height);
            wl_surface_commit(slot->surface);
        }

        wl_display_flush(st.display);
    }

    free(fb);
    for (int i = 0; i < st.num_outputs; i++) {
        destroy_output_surface(&st.outputs[i]);
        if (st.outputs[i].wl_output) {
            wl_output_destroy(st.outputs[i].wl_output);
        }
    }
    if (st.layer_shell) zwlr_layer_shell_v1_destroy(st.layer_shell);
    if (st.shm) wl_shm_destroy(st.shm);
    if (st.compositor) wl_compositor_destroy(st.compositor);
    if (st.registry) wl_registry_destroy(st.registry);
    wl_display_disconnect(st.display);
    return 0;
}
