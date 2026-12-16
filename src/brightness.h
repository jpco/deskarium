#ifndef DESKARIUM_BRIGHTNESS_H
#define DESKARIUM_BRIGHTNESS_H

#include <stdbool.h>

typedef struct {
    char device_name[256];
    char brightness_path[512];
    char max_brightness_path[512];
    bool has_sensor;

    float raw_brightness;     /* [0.0, 1.0] direct reading from backlight */
    float smoothed_raw;       /* exponentially smoothed raw brightness */

    bool override_enabled;
    float override_value;     /* [0.0, 1.0] */

    double poll_accum;
} BrightnessSensor;

void brightness_init(BrightnessSensor *bs);
void brightness_update(BrightnessSensor *bs, double dt_real);
void brightness_set_override(BrightnessSensor *bs, float value);
void brightness_clear_override(BrightnessSensor *bs);

/* Gamma-lift raw [0, 1] display brightness so typical 25-50% laptop levels read naturally. */
float brightness_lift_raw(float raw);

#endif /* DESKARIUM_BRIGHTNESS_H */
