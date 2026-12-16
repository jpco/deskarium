#include "light.h"

#include <math.h>
#include <string.h>
#include <time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const double SECONDS_PER_DAY  = 86400.0;
static const double SECONDS_PER_YEAR = 365.0 * 86400.0;

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float smoothstep(float edge0, float edge1, float x) {
    float t = clampf((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static double wall_clock_year_seconds(void) {
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int doy = lt.tm_yday; /* 0..365 */
    if (doy >= 365) doy = 364;
    return (double)doy * SECONDS_PER_DAY
         + (double)lt.tm_hour * 3600.0
         + (double)lt.tm_min * 60.0
         + (double)lt.tm_sec;
}

static void doy_to_month_day(int doy_1based, int *month_out, int *dom_out) {
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int d = doy_1based;
    if (d < 1) d = 1;
    if (d > 365) d = 365;
    for (int m = 0; m < 12; m++) {
        if (d <= mdays[m]) {
            *month_out = m + 1;
            *dom_out = d;
            return;
        }
        d -= mdays[m];
    }
    *month_out = 12;
    *dom_out = 31;
}

const char *light_month_abbrev(int month) {
    static const char *names[12] = {
        "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
        "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
    };
    if (month < 1 || month > 12) return "???";
    return names[month - 1];
}

static void recompute_light(LightController *lc, const BrightnessSensor *bs, float cloud_cover) {
    cloud_cover = clampf(cloud_cover, 0.0f, 0.75f);
    /* Wrap virtual_seconds into [0, SECONDS_PER_YEAR) */
    double ysec = fmod(lc->virtual_seconds, SECONDS_PER_YEAR);
    if (ysec < 0.0) ysec += SECONDS_PER_YEAR;
    lc->virtual_seconds = ysec;

    int doy0 = (int)(ysec / SECONDS_PER_DAY);
    if (doy0 < 0) doy0 = 0;
    if (doy0 > 364) doy0 = 364;
    int doy1 = doy0 + 1;
    float hour = (float)((ysec - (double)doy0 * SECONDS_PER_DAY) / 3600.0);

    int month = 1, dom = 1;
    doy_to_month_day(doy1, &month, &dom);

    /* Astronomical solar declination & elevation */
    float lat_rad = lc->latitude_deg * (float)(M_PI / 180.0);
    float day_frac = (float)doy0 + hour / 24.0f;
    /* Spring equinox around day 80 (March 21) */
    float decl_deg = 23.44f * sinf((float)(2.0 * M_PI / 365.0) * (day_frac - 80.0f));
    float decl_rad = decl_deg * (float)(M_PI / 180.0);

    float hour_angle_rad = (hour - 12.0f) * 15.0f * (float)(M_PI / 180.0);
    float sin_alt = sinf(lat_rad) * sinf(decl_rad)
                  + cosf(lat_rad) * cosf(decl_rad) * cosf(hour_angle_rad);
    sin_alt = clampf(sin_alt, -1.0f, 1.0f);
    float alt_deg = asinf(sin_alt) * (float)(180.0 / M_PI);

    /* Approximate photoperiod length (hours of sun above horizon) */
    float cos_h0 = -tanf(lat_rad) * tanf(decl_rad);
    cos_h0 = clampf(cos_h0, -1.0f, 1.0f);
    float daylight_h = (2.0f * acosf(cos_h0) * (float)(180.0 / M_PI)) / 15.0f;

    /* Normalize peak summer zenith at this latitude so summer noon reaches ~1.0
     * while winter noon stays naturally lower (~0.45-0.60 at mid-latitudes). */
    float summer_decl = (lc->latitude_deg >= 0.0f ? 23.44f : -23.44f) * (float)(M_PI / 180.0);
    float max_sin_alt = sinf(lat_rad) * sinf(summer_decl) + cosf(lat_rad) * cosf(summer_decl);
    if (max_sin_alt < 0.35f) max_sin_alt = 0.35f;

    /* Smooth twilight ramp from civil twilight (-7 deg) into full daylight,
     * modulated gently by slow weather cloud cover. */
    float twilight_ramp = smoothstep(-7.0f, 8.0f, alt_deg);
    float direct_sun = clampf(sin_alt / max_sin_alt, 0.0f, 1.0f);
    /* Soft atmospheric scattering lifts low-angle sun slightly */
    float clear_irr = twilight_ramp * (0.14f + 0.86f * powf(direct_sun, 0.78f));
    float solar_irr = clampf(clear_irr * (1.0f - 0.62f * cloud_cover), 0.0f, 1.0f);

    /* Dawn/dusk golden warmth peaks right around horizon (-4..+14 deg), muted on overcast days */
    float warm_up   = smoothstep(-6.0f, 2.0f, alt_deg);
    float warm_down = 1.0f - smoothstep(4.0f, 18.0f, alt_deg);
    float warmth = clampf(warm_up * warm_down * (1.0f - 0.65f * cloud_cover), 0.0f, 1.0f);

    /* Night factor: 1.0 below -6 deg, 0.0 above +6 deg */
    float night = 1.0f - smoothstep(-6.0f, 6.0f, alt_deg);

    /* Horizontal ray slant: morning rays slant right-downward (+), evening left-downward (-) */
    float slant = -0.42f * sinf(hour_angle_rad);

    /* Thermal seasonal lag (~28 days after solstice, accounting for hemisphere) */
    float hemi = (lc->latitude_deg >= 0.0f) ? 1.0f : -1.0f;
    float season_temp = 0.5f + 0.5f * hemi * sinf((float)(2.0 * M_PI / 365.0) * (day_frac - 108.0f));
    season_temp = clampf(season_temp, 0.0f, 1.0f);

    /* Screen brightness reading */
    float raw = bs ? bs->smoothed_raw : 0.65f;
    float screen_lifted = powf(clampf(raw, 0.0f, 1.0f), 0.72f);

    float final_light;
    if (bs && bs->override_enabled) {
        /* Explicit manual --light or [/] override bypasses solar blending */
        final_light = 0.10f + 0.90f * screen_lifted;
    } else {
        /* Pure screen-only reference */
        float l_screen = 0.18f + 0.82f * screen_lifted;
        /* Diurnal/seasonal solar arc modulated by live screen brightness & AC desk-lamp glow:
         * On battery, the indoor desk-lamp/screen-glow floor dims subtly toward natural window light. */
        float lamp_mul = lc->on_ac ? 1.0f : 0.72f;
        float l_solar_screen = 0.06f + 0.16f * screen_lifted * lamp_mul
                             + solar_irr * (0.46f + 0.30f * screen_lifted * (0.85f + 0.15f * lamp_mul));
        float w = clampf(lc->solar_blend, 0.0f, 1.0f);
        final_light = (1.0f - w) * l_screen + w * l_solar_screen;
    }

    LightState *st = &lc->state;
    st->ambient_light = clampf(final_light, 0.06f, 1.0f);
    st->solar_irradiance = solar_irr;
    st->cloud_cover = cloud_cover;
    st->screen_light = screen_lifted;
    st->sun_elevation_deg = alt_deg;
    st->sun_slant = slant;
    st->twilight_warmth = warmth;
    st->night_factor = night;
    st->season_temp = season_temp;
    st->daylight_hours = daylight_h;
    st->day_of_year = doy1;
    st->month = month;
    st->day_of_month = dom;
    st->hour_of_day = hour;
}

void light_init(LightController *lc, float latitude_deg, float solar_blend) {
    memset(lc, 0, sizeof(*lc));
    lc->latitude_deg = clampf(latitude_deg, -66.0f, 66.0f);
    lc->solar_blend = clampf(solar_blend, 0.0f, 1.0f);
    lc->use_wall_clock = true;
    lc->on_ac = true;
    lc->virtual_seconds = wall_clock_year_seconds();
    recompute_light(lc, NULL, 0.0f);
}

void light_set_clock(LightController *lc, int day_of_year, float hour_of_day) {
    int doy0 = day_of_year - 1;
    if (doy0 < 0) doy0 = 0;
    if (doy0 > 364) doy0 = 364;
    lc->use_wall_clock = false;
    lc->virtual_seconds = (double)doy0 * SECONDS_PER_DAY + (double)hour_of_day * 3600.0;
}

void light_use_wall_clock(LightController *lc) {
    lc->use_wall_clock = true;
    lc->virtual_seconds = wall_clock_year_seconds();
}

void light_set_ac_power(LightController *lc, bool on_ac) {
    if (lc) lc->on_ac = on_ac;
}

void light_shift_hours(LightController *lc, float delta_hours) {
    lc->use_wall_clock = false;
    lc->virtual_seconds += (double)delta_hours * 3600.0;
}

void light_shift_days(LightController *lc, float delta_days) {
    lc->use_wall_clock = false;
    lc->virtual_seconds += (double)delta_days * SECONDS_PER_DAY;
}

void light_update(LightController *lc, const BrightnessSensor *bs,
                  double dt_sim, float sim_speed, float cloud_cover) {
    if (lc->use_wall_clock && fabsf(sim_speed - 1.0f) < 0.01f) {
        lc->virtual_seconds = wall_clock_year_seconds();
    } else {
        if (sim_speed > 0.0f && fabsf(sim_speed - 1.0f) >= 0.01f && dt_sim != 0.0) {
            /* Fast-forwarding diverges from wall time; stay at virtual time when returning to 1x (press C to resync) */
            lc->use_wall_clock = false;
        }
        lc->virtual_seconds += dt_sim;
    }
    recompute_light(lc, bs, cloud_cover);
}
