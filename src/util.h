#ifndef DESKARIUM_UTIL_H
#define DESKARIUM_UTIL_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TWO_PI_F ((float)(2.0 * M_PI))

static inline float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline float clamp01(float v) {
    return clampf(v, 0.0f, 1.0f);
}

static inline int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline float smoothstep(float edge0, float edge1, float x) {
    float t = clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

static inline void hour_to_hhmm(float hour_of_day, int *hh_out, int *mm_out) {
    int hh = (int)floorf(hour_of_day);
    int mm = (int)floorf((hour_of_day - (float)hh) * 60.0f);
    if (hh < 0) hh = 0;
    if (hh > 23) hh = 23;
    if (mm < 0) mm = 0;
    if (mm > 59) mm = 59;
    if (hh_out) *hh_out = hh;
    if (mm_out) *mm_out = mm;
}

/* Read first line of a sysfs/proc file, stripping trailing whitespace/newlines. */
bool sysfs_read_line(const char *path, char *buf, size_t len);

/* Read a base-10 integer from a sysfs/proc file. */
bool sysfs_read_long(const char *path, long *out);

#endif /* DESKARIUM_UTIL_H */
