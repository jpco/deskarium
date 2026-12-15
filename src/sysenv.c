#include "sysenv.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float clampf_se(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static bool read_line_trimmed(const char *path, char *buf, size_t len) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = (fgets(buf, (int)len, f) != NULL);
    fclose(f);
    if (!ok) return false;
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    return true;
}

static bool read_long_file(const char *path, long *out) {
    char buf[64];
    if (!read_line_trimmed(path, buf, sizeof(buf))) return false;
    char *end = NULL;
    long v = strtol(buf, &end, 10);
    if (end == buf) return false;
    *out = v;
    return true;
}

/* Prefer dedicated CPU package thermal sensors before generic board zones */
static int hwmon_priority(const char *name) {
    if (strcmp(name, "k10temp") == 0)     return 100;
    if (strcmp(name, "coretemp") == 0)    return 100;
    if (strcmp(name, "zenpower") == 0)    return 95;
    if (strcmp(name, "cpu_thermal") == 0) return 90;
    if (strcmp(name, "x86_pkg_temp") == 0) return 85;
    if (strcmp(name, "amdgpu") == 0)      return 60;
    if (strcmp(name, "acpitz") == 0)      return 40;
    return 10;
}

static void probe_temp_sensor(SysEnv *se) {
    int best_prio = -1;
    char best_path[320] = {0};
    char best_name[64] = {0};

    DIR *d = opendir("/sys/class/hwmon");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            char name_path[320], temp_path[320], name_val[64];
            snprintf(name_path, sizeof(name_path), "/sys/class/hwmon/%.255s/name", ent->d_name);
            snprintf(temp_path, sizeof(temp_path), "/sys/class/hwmon/%.255s/temp1_input", ent->d_name);
            long millic = 0;
            if (!read_long_file(temp_path, &millic)) continue;
            if (millic < 5000 || millic > 125000) continue;
            if (!read_line_trimmed(name_path, name_val, sizeof(name_val))) {
                snprintf(name_val, sizeof(name_val), "%.63s", ent->d_name);
            }
            int prio = hwmon_priority(name_val);
            if (prio > best_prio) {
                best_prio = prio;
                memcpy(best_path, temp_path, sizeof(best_path));
                memcpy(best_name, name_val, sizeof(best_name));
            }
        }
        closedir(d);
    }

    if (best_prio < 50) {
        DIR *td = opendir("/sys/class/thermal");
        if (td) {
            struct dirent *ent;
            while ((ent = readdir(td)) != NULL) {
                if (strncmp(ent->d_name, "thermal_zone", 12) != 0) continue;
                char type_path[320], temp_path[320], type_val[64];
                snprintf(type_path, sizeof(type_path), "/sys/class/thermal/%.255s/type", ent->d_name);
                snprintf(temp_path, sizeof(temp_path), "/sys/class/thermal/%.255s/temp", ent->d_name);
                long millic = 0;
                if (!read_long_file(temp_path, &millic)) continue;
                if (millic < 5000 || millic > 125000) continue;
                if (!read_line_trimmed(type_path, type_val, sizeof(type_val))) {
                    snprintf(type_val, sizeof(type_val), "%.63s", ent->d_name);
                }
                int prio = hwmon_priority(type_val);
                if (prio > best_prio) {
                    best_prio = prio;
                    memcpy(best_path, temp_path, sizeof(best_path));
                    memcpy(best_name, type_val, sizeof(best_name));
                }
            }
            closedir(td);
        }
    }

    if (best_prio >= 0) {
        se->has_temp_sensor = true;
        memcpy(se->temp_path, best_path, sizeof(se->temp_path));
        memcpy(se->temp_name, best_name, sizeof(se->temp_name));
    }
}

static void probe_power_sensors(SysEnv *se) {
    DIR *d = opendir("/sys/class/power_supply");
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char type_path[320], type_val[64];
        snprintf(type_path, sizeof(type_path), "/sys/class/power_supply/%.255s/type", ent->d_name);
        if (!read_line_trimmed(type_path, type_val, sizeof(type_val))) continue;

        if (strcmp(type_val, "Mains") == 0 && se->ac_path[0] == '\0') {
            snprintf(se->ac_path, sizeof(se->ac_path), "/sys/class/power_supply/%.255s/online", ent->d_name);
            se->has_power_sensor = true;
        } else if (strcmp(type_val, "Battery") == 0 && !se->has_battery) {
            snprintf(se->bat_cap_path, sizeof(se->bat_cap_path), "/sys/class/power_supply/%.255s/capacity", ent->d_name);
            snprintf(se->bat_status_path, sizeof(se->bat_status_path), "/sys/class/power_supply/%.255s/status", ent->d_name);
            se->has_battery = true;
            se->has_power_sensor = true;
        }
    }
    closedir(d);
}

static bool read_proc_stat(uint64_t *total_out, uint64_t *idle_out) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return false;
    char line[256];
    bool ok = (fgets(line, sizeof(line), f) != NULL);
    fclose(f);
    if (!ok || strncmp(line, "cpu ", 4) != 0) return false;

    unsigned long long user = 0, nice = 0, sys = 0, idle = 0;
    unsigned long long iowait = 0, irq = 0, softirq = 0, steal = 0;
    int n = sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                   &user, &nice, &sys, &idle, &iowait, &irq, &softirq, &steal);
    if (n < 4) return false;
    uint64_t idle_all = (uint64_t)(idle + iowait);
    uint64_t total = (uint64_t)(user + nice + sys + idle + iowait + irq + softirq + steal);
    *total_out = total;
    *idle_out = idle_all;
    return true;
}

static void poll_sensors(SysEnv *se) {
    if (se->has_temp_sensor) {
        long millic = 0;
        if (read_long_file(se->temp_path, &millic)) {
            se->raw_temp_c = (float)millic * 0.001f;
        }
    }

    if (se->has_cpu_stat) {
        uint64_t tot = 0, idl = 0;
        if (read_proc_stat(&tot, &idl)) {
            if (tot > se->prev_total) {
                uint64_t dtot = tot - se->prev_total;
                uint64_t didl = (idl >= se->prev_idle) ? (idl - se->prev_idle) : 0;
                float busy = (dtot > didl) ? (float)(dtot - didl) / (float)dtot : 0.0f;
                se->raw_load = clampf_se(busy, 0.0f, 1.0f);
            }
            se->prev_total = tot;
            se->prev_idle = idl;
        }
    }

    if (se->has_power_sensor) {
        bool ac = true;
        long online = 1;
        if (se->ac_path[0] != '\0' && read_long_file(se->ac_path, &online)) {
            ac = (online != 0);
        } else if (se->has_battery) {
            char st[64];
            if (read_line_trimmed(se->bat_status_path, st, sizeof(st))) {
                ac = (strcmp(st, "Discharging") != 0);
            }
        }
        se->on_ac = ac;

        if (se->has_battery) {
            long cap = -1;
            if (read_long_file(se->bat_cap_path, &cap) && cap >= 0 && cap <= 100) {
                se->battery_pct = (int)cap;
            }
        }
    }
}

void sysenv_init(SysEnv *se, bool enabled) {
    memset(se, 0, sizeof(*se));
    se->enabled = enabled;
    se->raw_temp_c = 40.0f;
    se->smoothed_heat = 0.0f;
    se->raw_load = 0.0f;
    se->smoothed_load = 0.0f;
    se->on_ac = true;
    se->battery_pct = -1;

    if (!enabled) return;

    probe_temp_sensor(se);
    probe_power_sensors(se);
    if (read_proc_stat(&se->prev_total, &se->prev_idle)) {
        se->has_cpu_stat = true;
    }

    poll_sensors(se);
    if (se->has_temp_sensor) {
        se->smoothed_heat = clampf_se((se->raw_temp_c - 35.0f) / 50.0f, 0.0f, 1.0f);
    }
}

void sysenv_update(SysEnv *se, double dt_real) {
    if (!se) return;

    if (se->enabled) {
        se->poll_accum += dt_real;
        if (se->poll_accum >= 1.5) {
            se->poll_accum = 0.0;
            poll_sensors(se);
        }
    }

    float target_heat = se->override_heat
        ? clampf_se(se->override_heat_val, 0.0f, 1.0f)
        : (se->enabled && se->has_temp_sensor
            ? clampf_se((se->raw_temp_c - 35.0f) / 50.0f, 0.0f, 1.0f)
            : 0.0f);

    float target_load = se->override_load
        ? clampf_se(se->override_load_val, 0.0f, 1.0f)
        : (se->enabled && se->has_cpu_stat
            ? clampf_se(se->raw_load, 0.0f, 1.0f)
            : 0.0f);

    if (se->override_ac) {
        se->on_ac = se->override_ac_val;
    } else if (!se->enabled) {
        se->on_ac = true;
    }

    /* Water thermal inertia (~45s) vs quicker surface agitation (~5s) */
    if (dt_real > 0.0) {
        float ah = 1.0f - expf(-(float)dt_real / 45.0f);
        float al = 1.0f - expf(-(float)dt_real / 5.0f);
        se->smoothed_heat += (target_heat - se->smoothed_heat) * ah;
        se->smoothed_load += (target_load - se->smoothed_load) * al;
    } else {
        se->smoothed_heat = target_heat;
        se->smoothed_load = target_load;
    }
}
