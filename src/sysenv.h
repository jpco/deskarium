#ifndef DESKARIUM_SYSENV_H
#define DESKARIUM_SYSENV_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool enabled;

    /* CPU thermal state (auto-discovered from hwmon / thermal_zone) */
    bool has_temp_sensor;
    char temp_path[320];
    char temp_name[64];
    float raw_temp_c;        /* Instantaneous sensor reading in Celsius */
    float smoothed_heat;     /* [0.0 = cool (~35C) .. 1.0 = hot (~85C)], ~45s water inertia */

    /* Aggregate CPU load from /proc/stat */
    bool has_cpu_stat;
    uint64_t prev_total;
    uint64_t prev_idle;
    float raw_load;          /* [0.0 .. 1.0] instantaneous load over poll interval */
    float smoothed_load;     /* [0.0 .. 1.0], ~5s smoothing */

    /* AC / battery state from /sys/class/power_supply */
    bool has_power_sensor;
    bool has_battery;
    char ac_path[320];
    char bat_cap_path[320];
    char bat_status_path[320];
    bool on_ac;
    int battery_pct;         /* 0..100, or -1 if unknown */

    /* Optional manual overrides for testing/demo */
    bool override_heat;
    float override_heat_val;
    bool override_load;
    float override_load_val;
    bool override_ac;
    bool override_ac_val;

    double poll_accum;
} SysEnv;

void sysenv_init(SysEnv *se, bool enabled);
void sysenv_update(SysEnv *se, double dt_real);

void sysenv_set_temp_override(SysEnv *se, float temp_c);
void sysenv_set_load_override(SysEnv *se, float load);
void sysenv_set_ac_override(SysEnv *se, bool on_ac);

/* Convert Celsius temperature to normalized [0, 1] heat and read display temperature for HUD. */
float sysenv_temp_to_heat(float temp_c);
float sysenv_display_temp_c(const SysEnv *se);
bool  sysenv_is_active(const SysEnv *se);

#endif /* DESKARIUM_SYSENV_H */
