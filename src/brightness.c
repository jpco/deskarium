#include "brightness.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static bool read_long_file(const char *path, long *out) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    long val = 0;
    bool ok = (fscanf(f, "%ld", &val) == 1);
    fclose(f);
    if (ok) {
        *out = val;
    }
    return ok;
}

static float clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

/*
 * Map raw display brightness [0, 1] into a biologically viable light band:
 * - A dim screen (0..15%) behaves like overcast dusk/shade (~0.18..0.32),
 *   slowing photosynthesis without instantaneously starving plants.
 * - Mid brightness (~40-60%) gives steady, balanced aquarium lighting.
 * - Full brightness (100%) drives strong photosynthesis & pearling bubbles
 *   (and encourages algae if nutrients are abundant).
 */
static float map_to_bio_light(float raw) {
    float x = clamp01(raw);
    /* Mild gamma lift so typical 25-50% laptop brightness still feels nicely lit */
    float lifted = powf(x, 0.72f);
    return 0.18f + 0.82f * lifted;
}

static bool poll_sysfs(BrightnessSensor *bs) {
    if (!bs->has_sensor) {
        return false;
    }
    long cur = 0, max_v = 0;
    if (!read_long_file(bs->brightness_path, &cur) ||
        !read_long_file(bs->max_brightness_path, &max_v) ||
        max_v <= 0) {
        return false;
    }
    bs->raw_brightness = clamp01((float)cur / (float)max_v);
    return true;
}

void brightness_init(BrightnessSensor *bs) {
    memset(bs, 0, sizeof(*bs));
    bs->raw_brightness = 0.65f;
    bs->smoothed_raw = 0.65f;
    bs->bio_light = map_to_bio_light(0.65f);

    DIR *dir = opendir("/sys/class/backlight");
    if (!dir) {
        return;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char bpath[512];
        char mpath[512];
        snprintf(bpath, sizeof(bpath), "/sys/class/backlight/%s/brightness", ent->d_name);
        snprintf(mpath, sizeof(mpath), "/sys/class/backlight/%s/max_brightness", ent->d_name);

        long cur = 0, max_v = 0;
        if (read_long_file(bpath, &cur) && read_long_file(mpath, &max_v) && max_v > 0) {
            snprintf(bs->device_name, sizeof(bs->device_name), "%s", ent->d_name);
            snprintf(bs->brightness_path, sizeof(bs->brightness_path), "%s", bpath);
            snprintf(bs->max_brightness_path, sizeof(bs->max_brightness_path), "%s", mpath);
            bs->has_sensor = true;
            bs->raw_brightness = clamp01((float)cur / (float)max_v);
            bs->smoothed_raw = bs->raw_brightness;
            bs->bio_light = map_to_bio_light(bs->smoothed_raw);
            break;
        }
    }
    closedir(dir);
}

void brightness_update(BrightnessSensor *bs, double dt_real) {
    if (bs->override_enabled) {
        float alpha = 1.0f - expf((float)(-dt_real * 3.0));
        bs->smoothed_raw += (bs->override_value - bs->smoothed_raw) * alpha;
        bs->bio_light = map_to_bio_light(bs->smoothed_raw);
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
    bs->bio_light = map_to_bio_light(bs->smoothed_raw);
}

void brightness_set_override(BrightnessSensor *bs, float value) {
    bs->override_enabled = true;
    bs->override_value = clamp01(value);
}

void brightness_clear_override(BrightnessSensor *bs) {
    bs->override_enabled = false;
    poll_sysfs(bs);
}

float brightness_get_light(const BrightnessSensor *bs) {
    return bs->bio_light;
}
