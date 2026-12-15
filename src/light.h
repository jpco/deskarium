#ifndef DESKARIUM_LIGHT_H
#define DESKARIUM_LIGHT_H

#include "brightness.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float ambient_light;    /* Final blended ecological irradiance [0.06, 1.0] */
    float solar_irradiance; /* Astronomical solar factor after cloud attenuation [0.0, 1.0] */
    float cloud_cover;      /* Current overcast weather factor [0.0..0.75] */
    float screen_light;     /* Gamma-lifted display brightness [0.0, 1.0] */
    float sun_elevation_deg;/* Solar altitude angle in degrees [-90, +90] */
    float sun_slant;        /* Horizontal ray slope (-0.45 morning .. +0.45 evening) */
    float twilight_warmth;  /* [0.0, 1.0] warm amber glow near sunrise/sunset */
    float night_factor;     /* [0.0, 1.0] 1.0 at full night, 0.0 in daylight */
    float season_temp;      /* [0.0, 1.0] lagged seasonal water warmth (0=winter, 1=summer) */
    float daylight_hours;   /* Approximate length of current day in hours */

    int day_of_year;        /* 1..365 */
    int month;              /* 1..12 */
    int day_of_month;       /* 1..31 */
    float hour_of_day;      /* [0.0, 24.0) */
} LightState;

typedef struct {
    float latitude_deg;     /* Observer latitude [-66, +66], default 45.0 */
    float solar_blend;      /* [0.0, 1.0] 0=pure screen brightness, 1=full solar+screen coupling */

    bool use_wall_clock;    /* True when tracking real system time at 1x */
    bool on_ac;             /* True on AC mains, false on battery (dims ambient desk-lamp glow) */
    double virtual_seconds; /* Simulated clock in seconds since Jan 1 00:00 (mod 365d) */

    LightState state;
} LightController;

void light_init(LightController *lc, float latitude_deg, float solar_blend);
void light_set_clock(LightController *lc, int day_of_year, float hour_of_day);
void light_use_wall_clock(LightController *lc);
void light_set_ac_power(LightController *lc, bool on_ac);
void light_shift_hours(LightController *lc, float delta_hours);
void light_shift_days(LightController *lc, float delta_days);

/* Advance clock (by dt_sim when virtual or sped up; syncs to wall clock when live at 1x)
 * and recompute blended LightState from BrightnessSensor + solar position + weather cloud cover. */
void light_update(LightController *lc, const BrightnessSensor *bs,
                  double dt_sim, float sim_speed, float cloud_cover);

const char *light_month_abbrev(int month);

#endif /* DESKARIUM_LIGHT_H */
