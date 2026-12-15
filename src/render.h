#ifndef DESKARIUM_RENDER_H
#define DESKARIUM_RENDER_H

#include "sim.h"
#include "brightness.h"
#include "light.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool show_hud;
    bool paused;
    bool boost_biofilm;
    bool draw_frame;
    float sim_speed;
} RenderOptions;

/* Renders the tank into an XRGB8888 (0xFFRRGGBB) pixel buffer of size s->width * s->height. */
void render_tank(uint32_t *fb, const Sim *s, const BrightnessSensor *bs,
                 const LightState *ls, const RenderOptions *opt);

/* Utility: write a PPM image snapshot (useful for headless visual verification). */
bool render_save_ppm(const char *path, const uint32_t *fb, int w, int h, int scale);

#endif /* DESKARIUM_RENDER_H */
