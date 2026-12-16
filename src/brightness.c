#include "brightness.h"
#include "util.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

float brightness_lift_raw(float raw) {
    return powf(clamp01(raw), 0.72f);
}

static bool poll_sysfs(BrightnessSensor *bs) {
    if (!bs || !bs->has_sensor) return false;
    long cur = 0, max_v = 0;
    if (!sysfs_read_long(bs->brightness_path, &cur) ||
        !sysfs_read_long(bs->max_brightness_path, &max_v) ||
        max_v <= 0) {
        return false;
    }
    bs->raw_brightness = clamp01((float)cur / (float)max_v);
    return true;
}

void brightness_init(BrightnessSensor *bs) {
    if (!bs) return;
    memset(bs, 0, sizeof(*bs));
    bs->raw_brightness = 0.65f;
    bs->smoothed_raw = 0.65f;

    DIR *dir = opendir("/sys/class/backlight");
    if (!dir) return;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char bpath[512];
        char mpath[512];
        snprintf(bpath, sizeof(bpath), "/sys/class/backlight/%s/brightness", ent->d_name);
        snprintf(mpath, sizeof(mpath), "/sys/class/backlight/%s/max_brightness", ent->d_name);

        long cur = 0, max_v = 0;
        if (sysfs_read_long(bpath, &cur) && sysfs_read_long(mpath, &max_v) && max_v > 0) {
            snprintf(bs->device_name, sizeof(bs->device_name), "%s", ent->d_name);
            snprintf(bs->brightness_path, sizeof(bs->brightness_path), "%s", bpath);
            snprintf(bs->max_brightness_path, sizeof(bs->max_brightness_path), "%s", mpath);
            bs->has_sensor = true;
            bs->raw_brightness = clamp01((float)cur / (float)max_v);
            bs->smoothed_raw = bs->raw_brightness;
            break;
        }
    }
    closedir(dir);
}

void brightness_update(BrightnessSensor *bs, double dt_real) {
    if (!bs) return;
    if (bs->override_enabled) {
        float alpha = 1.0f - expf((float)(-dt_real * 3.0));
        bs->smoothed_raw += (bs->override_value - bs->smoothed_raw) * alpha;
        return;
    }

    bs->poll_accum += dt_real;
    if (bs->poll_accum >= 0.75) {
        bs->poll_accum = 0.0;
        poll_sysfs(bs);
    }

    /* Smooth transitions (~2s time constant) so brightness keys shift light gently */
    float alpha = 1.0f - expf((float)(-dt_real * 0.5));
    bs->smoothed_raw += (bs->raw_brightness - bs->smoothed_raw) * alpha;
}

void brightness_set_override(BrightnessSensor *bs, float value) {
    if (!bs) return;
    bs->override_enabled = true;
    bs->override_value = clamp01(value);
}

void brightness_clear_override(BrightnessSensor *bs) {
    if (!bs) return;
    bs->override_enabled = false;
    poll_sysfs(bs);
}
