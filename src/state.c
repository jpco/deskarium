#include "state.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool mkdir_p(const char *dir) {
    char tmp[1024];
    size_t len = strlen(dir);
    if (len == 0 || len >= sizeof(tmp)) return false;
    memcpy(tmp, dir, len + 1);

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return false;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return false;
    }
    return true;
}

static bool ensure_parent_dir(const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) return true;
    char dir[1024];
    size_t n = (size_t)(slash - path);
    if (n >= sizeof(dir)) return false;
    memcpy(dir, path, n);
    dir[n] = '\0';
    return mkdir_p(dir);
}

bool state_default_path(char *buf, size_t buf_len) {
    const char *xdg = getenv("XDG_STATE_HOME");
    if (xdg && xdg[0] != '\0') {
        int n = snprintf(buf, buf_len, "%s/deskarium/tank.state", xdg);
        return n > 0 && (size_t)n < buf_len;
    }
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        int n = snprintf(buf, buf_len, "%s/.local/state/deskarium/tank.state", home);
        return n > 0 && (size_t)n < buf_len;
    }
    return false;
}

static void write_grid_field(FILE *f, const Sim *s, const char *section, int field_id) {
    fprintf(f, "\n[%s]\n", section);
    for (int gy = 0; gy < s->grid_h; gy++) {
        fprintf(f, "row %d", gy);
        for (int gx = 0; gx < s->grid_w; gx++) {
            const Cell *c = &s->grid[gy * s->grid_w + gx];
            float v = 0.0f;
            switch (field_id) {
                case 0: v = c->o2; break;
                case 1: v = c->ammonia; break;
                case 2: v = c->nitrate; break;
                case 3: v = c->nitrifiers; break;
                case 4: v = c->detritus; break;
                case 5: v = c->water_algae; break;
                default: break;
            }
            fprintf(f, " %.3f", (double)v);
        }
        fputc('\n', f);
    }
}

bool state_save(const char *path, const Sim *sim, int64_t saved_unix_time) {
    if (!path || !sim || !sim->grid) return false;
    if (!ensure_parent_dir(path)) {
        fprintf(stderr, "deskarium: failed to create parent directory for %s\n", path);
        return false;
    }

    char tmp_path[1100];
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) return false;

    FILE *f = fopen(tmp_path, "w");
    if (!f) {
        perror("deskarium: state_save fopen");
        return false;
    }

    fprintf(f, "# deskarium closed-aquarium state snapshot (human-readable text)\n");
    fprintf(f, "deskarium_state %d\n", DESKARIUM_STATE_VERSION);
    fprintf(f, "tank_size %d %d %d\n", sim->width, sim->height, sim->waterline_y);
    fprintf(f, "saved_unix %lld\n", (long long)saved_unix_time);
    fprintf(f, "rng_state %llu\n", (unsigned long long)sim->rng_state);
    fprintf(f, "sim_time %.4f\n", sim->sim_time);
    fprintf(f, "ambient_light %.4f\n", (double)sim->ambient_light);
    fprintf(f, "season_temp %.4f\n", (double)sim->season_temp);
    fprintf(f, "weather %.4f %.4f %.2f %.2f\n",
            (double)sim->weather_cloud, (double)sim->weather_target,
            (double)sim->weather_timer, (double)sim->soil_pulse_timer);

    fprintf(f, "\n[substrate]\n");
    fprintf(f, "# col <start_x> followed by up to 8 pairs of (substrate_y, strata_offset)\n");
    for (int x = 0; x < sim->width; x += 8) {
        fprintf(f, "col %d", x);
        for (int k = 0; k < 8 && (x + k) < sim->width; k++) {
            fprintf(f, " %.2f %.2f", (double)sim->substrate_y[x + k], (double)sim->strata_offset[x + k]);
        }
        fputc('\n', f);
    }

    fprintf(f, "\n[pebbles]\n");
    fprintf(f, "# pebble x y rx ry shade\n");
    for (int i = 0; i < sim->num_pebbles && i < MAX_PEBBLES; i++) {
        const Pebble *pb = &sim->pebbles[i];
        fprintf(f, "pebble %.2f %.2f %.2f %.2f %u\n",
                (double)pb->x, (double)pb->y, (double)pb->rx, (double)pb->ry, (unsigned)pb->shade);
    }

    fprintf(f, "\n[hardscape]\n");
    fprintf(f, "tannin %.4f\n", (double)sim->tannin_level);
    fprintf(f, "# rock x base_y rx ry tilt biofilm shade seed\n");
    for (int i = 0; i < sim->num_rocks && i < MAX_ROCKS; i++) {
        const Rock *rk = &sim->rocks[i];
        if (!rk->active) continue;
        fprintf(f, "rock %.2f %.2f %.2f %.2f %.3f %.4f %u %u\n",
                (double)rk->x, (double)rk->base_y, (double)rk->rx, (double)rk->ry,
                (double)rk->tilt, (double)rk->biofilm, (unsigned)rk->shade, (unsigned)rk->seed);
    }
    fprintf(f, "# wood x0 y0 cx cy x1 y1 r0 r1 biofilm shade\n");
    for (int i = 0; i < sim->num_wood && i < MAX_WOOD_SEGS; i++) {
        const WoodSeg *w = &sim->wood[i];
        if (!w->active) continue;
        fprintf(f, "wood %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.4f %u\n",
                (double)w->x0, (double)w->y0, (double)w->cx, (double)w->cy,
                (double)w->x1, (double)w->y1, (double)w->r0, (double)w->r1,
                (double)w->biofilm, (unsigned)w->shade);
    }

    write_grid_field(f, sim, "grid_o2", 0);
    write_grid_field(f, sim, "grid_ammonia", 1);
    write_grid_field(f, sim, "grid_nitrate", 2);
    write_grid_field(f, sim, "grid_nitrifiers", 3);
    write_grid_field(f, sim, "grid_detritus", 4);
    write_grid_field(f, sim, "grid_water_algae", 5);

    fprintf(f, "\n[biofilm]\n");
    fprintf(f, "# %d rows x %d cols of front-glass biofilm density [0.00..1.00]\n", sim->bio_h, sim->bio_w);
    for (int by = 0; by < sim->bio_h; by++) {
        fprintf(f, "row %d", by);
        for (int bx = 0; bx < sim->bio_w; bx++) {
            fprintf(f, " %.2f", (double)sim->biofilm[by * sim->bio_w + bx]);
        }
        fputc('\n', f);
    }

    fprintf(f, "\n[organisms]\n");
    fprintf(f, "# plant idx kind x height max_height energy health root_depth phase pearling variant age max_age\n");
    for (int i = 0; i < MAX_PLANTS; i++) {
        const Plant *p = &sim->plants[i];
        if (!p->active) continue;
        fprintf(f, "plant %d %d %.2f %.2f %.2f %.4f %.4f %.2f %.3f %.3f %u %.1f %.1f\n",
                i, (int)p->kind, (double)p->x, (double)p->height, (double)p->max_height,
                (double)p->energy, (double)p->health, (double)p->root_depth,
                (double)p->phase, (double)p->pearling, (unsigned)p->variant,
                (double)p->age, (double)p->max_age);
    }

    fprintf(f, "# duckweed x vx size energy root_len phase age max_age\n");
    for (int i = 0; i < MAX_DUCKWEED; i++) {
        const Duckweed *d = &sim->duckweed[i];
        if (!d->active) continue;
        fprintf(f, "duckweed %.2f %.3f %.2f %.4f %.2f %.3f %.1f %.1f\n",
                (double)d->x, (double)d->vx, (double)d->size,
                (double)d->energy, (double)d->root_len, (double)d->phase,
                (double)d->age, (double)d->max_age);
    }

    fprintf(f, "# worm x y emerge energy phase speed length age max_age\n");
    for (int i = 0; i < MAX_WORMS; i++) {
        const Worm *w = &sim->worms[i];
        if (!w->active) continue;
        fprintf(f, "worm %.2f %.2f %.3f %.4f %.3f %.2f %.2f %.1f %.1f\n",
                (double)w->x, (double)w->y, (double)w->emerge, (double)w->energy,
                (double)w->phase, (double)w->speed, (double)w->length,
                (double)w->age, (double)w->max_age);
    }

    fprintf(f, "# snail x y vx vy heading energy size egg_timer on_glass shell_tint age max_age estivating\n");
    for (int i = 0; i < MAX_SNAILS; i++) {
        const Snail *sn = &sim->snails[i];
        if (!sn->active) continue;
        fprintf(f, "snail %.2f %.2f %.3f %.3f %.4f %.4f %.3f %.2f %d %u %.1f %.1f %d\n",
                (double)sn->x, (double)sn->y, (double)sn->vx, (double)sn->vy,
                (double)sn->heading, (double)sn->energy, (double)sn->size,
                (double)sn->egg_timer, sn->on_glass ? 1 : 0, (unsigned)sn->shell_tint,
                (double)sn->age, (double)sn->max_age, sn->estivating ? 1 : 0);
    }

    fprintf(f, "# eggs x y timer count\n");
    for (int i = 0; i < MAX_EGGS; i++) {
        const EggClutch *e = &sim->eggs[i];
        if (!e->active) continue;
        fprintf(f, "eggs %.2f %.2f %.2f %u\n",
                (double)e->x, (double)e->y, (double)e->timer, (unsigned)e->count);
    }

    fprintf(f, "# shrimp x y vx vy energy state_timer anim_phase facing swimming tint size age max_age berried_timer hiding\n");
    for (int i = 0; i < MAX_SHRIMP; i++) {
        const Shrimp *sh = &sim->shrimp[i];
        if (!sh->active) continue;
        fprintf(f, "shrimp %.2f %.2f %.3f %.3f %.4f %.2f %.3f %d %d %u %.3f %.1f %.1f %.1f %d\n",
                (double)sh->x, (double)sh->y, (double)sh->vx, (double)sh->vy,
                (double)sh->energy, (double)sh->state_timer, (double)sh->anim_phase,
                (int)sh->facing, sh->swimming ? 1 : 0, (unsigned)sh->tint,
                (double)sh->size, (double)sh->age, (double)sh->max_age,
                (double)sh->berried_timer, sh->hiding ? 1 : 0);
    }

    fprintf(f, "# clam x y energy size age max_age siphon brood_timer move_timer phase closed tint\n");
    for (int i = 0; i < MAX_CLAMS; i++) {
        const Clam *cl = &sim->clams[i];
        if (!cl->active) continue;
        fprintf(f, "clam %.2f %.2f %.4f %.3f %.1f %.1f %.3f %.1f %.1f %.3f %d %u\n",
                (double)cl->x, (double)cl->y, (double)cl->energy, (double)cl->size,
                (double)cl->age, (double)cl->max_age, (double)cl->siphon,
                (double)cl->brood_timer, (double)cl->move_timer, (double)cl->phase,
                cl->closed ? 1 : 0, (unsigned)cl->tint);
    }

    fprintf(f, "# micro kind x y vx vy energy hop_timer age max_age\n");
    for (int i = 0; i < MAX_MICROFAUNA; i++) {
        const Microfauna *m = &sim->microfauna[i];
        if (!m->active) continue;
        fprintf(f, "micro %d %.2f %.2f %.3f %.3f %.4f %.3f %.1f %.1f\n",
                (int)m->kind, (double)m->x, (double)m->y, (double)m->vx, (double)m->vy,
                (double)m->energy, (double)m->hop_timer, (double)m->age, (double)m->max_age);
    }

    fprintf(f, "# hydra x y angle length energy phase digest_flash plant_idx plant_frac age max_age\n");
    for (int i = 0; i < MAX_HYDRA; i++) {
        const Hydra *h = &sim->hydra[i];
        if (!h->active) continue;
        fprintf(f, "hydra %.2f %.2f %.4f %.2f %.4f %.3f %.3f %d %.3f %.1f %.1f\n",
                (double)h->x, (double)h->y, (double)h->angle, (double)h->length,
                (double)h->energy, (double)h->phase, (double)h->digest_flash,
                h->plant_idx, (double)h->plant_frac, (double)h->age, (double)h->max_age);
    }

    fprintf(f, "# bubble x y vy wobble radius from_soil\n");
    for (int i = 0; i < MAX_BUBBLES; i++) {
        const Bubble *b = &sim->bubbles[i];
        if (!b->active) continue;
        fprintf(f, "bubble %.2f %.2f %.2f %.3f %.2f %d\n",
                (double)b->x, (double)b->y, (double)b->vy, (double)b->wobble,
                (double)b->radius, b->from_soil ? 1 : 0);
    }

    fprintf(f, "# mote x y vx vy alpha\n");
    for (int i = 0; i < MAX_MOTES; i++) {
        const Mote *m = &sim->motes[i];
        if (!m->active) continue;
        fprintf(f, "mote %.2f %.2f %.3f %.3f %.3f\n",
                (double)m->x, (double)m->y, (double)m->vx, (double)m->vy, (double)m->alpha);
    }

    fprintf(f, "# propagule kind x y vy age max_age min_dormancy rising\n");
    for (int i = 0; i < MAX_PROPAGULES; i++) {
        const Propagule *pr = &sim->propagules[i];
        if (!pr->active) continue;
        fprintf(f, "propagule %d %.2f %.2f %.3f %.1f %.1f %.1f %d\n",
                (int)pr->kind, (double)pr->x, (double)pr->y, (double)pr->vy,
                (double)pr->age, (double)pr->max_age, (double)pr->min_dormancy,
                pr->rising ? 1 : 0);
    }

    bool ok = (fflush(f) == 0) && (fsync(fileno(f)) == 0);
    if (fclose(f) != 0) ok = false;

    if (!ok) {
        unlink(tmp_path);
        fprintf(stderr, "deskarium: failed flushing state file %s\n", tmp_path);
        return false;
    }

    if (rename(tmp_path, path) != 0) {
        perror("deskarium: state_save rename");
        unlink(tmp_path);
        return false;
    }
    return true;
}

typedef enum {
    SEC_HEADER = 0,
    SEC_SUBSTRATE,
    SEC_PEBBLES,
    SEC_GRID_O2,
    SEC_GRID_NUTR_V1,
    SEC_GRID_NH3,
    SEC_GRID_NO3,
    SEC_GRID_NITRIF,
    SEC_GRID_DETR,
    SEC_GRID_ALGA,
    SEC_BIOFILM,
    SEC_HARDSCAPE,
    SEC_ORGANISMS
} ParseSection;

static char *trim_lead(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    return s;
}

static void init_empty_sized(Sim *tmp, int w, int h, int wl) {
    sim_init_sized(tmp, w, h, 1ULL);
    if (wl >= 8 && wl <= 24) {
        tmp->waterline_y = wl;
    }
    tmp->num_pebbles = 0;
    tmp->num_rocks = 0;
    tmp->num_wood = 0;
    tmp->tannin_level = 0.0f;
    memset(tmp->rocks, 0, sizeof(tmp->rocks));
    memset(tmp->wood, 0, sizeof(tmp->wood));
    memset(tmp->plants, 0, sizeof(tmp->plants));
    memset(tmp->duckweed, 0, sizeof(tmp->duckweed));
    memset(tmp->worms, 0, sizeof(tmp->worms));
    memset(tmp->snails, 0, sizeof(tmp->snails));
    memset(tmp->eggs, 0, sizeof(tmp->eggs));
    memset(tmp->shrimp, 0, sizeof(tmp->shrimp));
    memset(tmp->clams, 0, sizeof(tmp->clams));
    memset(tmp->microfauna, 0, sizeof(tmp->microfauna));
    memset(tmp->hydra, 0, sizeof(tmp->hydra));
    memset(tmp->bubbles, 0, sizeof(tmp->bubbles));
    memset(tmp->motes, 0, sizeof(tmp->motes));
    memset(tmp->propagules, 0, sizeof(tmp->propagules));
}

bool state_load(const char *path, Sim *sim, int64_t *saved_unix_time_out) {
    if (!path || !sim) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;

    Sim *tmp = calloc(1, sizeof(Sim));
    if (!tmp) {
        fclose(f);
        return false;
    }

    int version = 0;
    int tank_w = DEFAULT_TANK_W;
    int tank_h = DEFAULT_TANK_H;
    int tank_wl = 14;
    bool fields_ready = false;

    int64_t saved_unix = 0;
    uint64_t rng_state = 1ULL;
    double sim_time = 0.0;
    float ambient_light = 0.65f;
    float season_temp = 0.5f;
    float w_cloud = 0.15f, w_target = 0.15f, w_timer = 1200.0f, s_timer = 180.0f;

    ParseSection sec = SEC_HEADER;
    int n_pebble = 0, n_rock = 0, n_wood = 0, n_dw = 0, n_worm = 0, n_snail = 0, n_egg = 0;
    int n_shrimp = 0, n_clam = 0, n_micro = 0, n_hydra = 0, n_bubble = 0, n_mote = 0, n_prop = 0;
    int sub_cols_loaded = 0;
    bool hardscape_seen = false;

    char line[8192];
    while (fgets(line, sizeof(line), f)) {
        char *p = trim_lead(line);
        if (*p == '\0' || *p == '#') continue;

        if (*p == '[') {
            if (!fields_ready) {
                init_empty_sized(tmp, tank_w, tank_h, tank_wl);
                tmp->rng_state = rng_state;
                tmp->sim_time = sim_time;
                tmp->ambient_light = ambient_light;
                tmp->season_temp = season_temp;
                tmp->weather_cloud = w_cloud;
                tmp->weather_target = w_target;
                tmp->weather_timer = w_timer;
                tmp->soil_pulse_timer = s_timer;
                fields_ready = true;
            }
            if (strncmp(p, "[substrate]", 11) == 0) sec = SEC_SUBSTRATE;
            else if (strncmp(p, "[pebbles]", 9) == 0) sec = SEC_PEBBLES;
            else if (strncmp(p, "[hardscape]", 11) == 0) { sec = SEC_HARDSCAPE; hardscape_seen = true; }
            else if (strncmp(p, "[grid_o2]", 9) == 0) sec = SEC_GRID_O2;
            else if (strncmp(p, "[grid_nutrients]", 16) == 0) sec = SEC_GRID_NUTR_V1;
            else if (strncmp(p, "[grid_ammonia]", 14) == 0) sec = SEC_GRID_NH3;
            else if (strncmp(p, "[grid_nitrate]", 14) == 0) sec = SEC_GRID_NO3;
            else if (strncmp(p, "[grid_nitrifiers]", 17) == 0) sec = SEC_GRID_NITRIF;
            else if (strncmp(p, "[grid_detritus]", 15) == 0) sec = SEC_GRID_DETR;
            else if (strncmp(p, "[grid_water_algae]", 18) == 0) sec = SEC_GRID_ALGA;
            else if (strncmp(p, "[biofilm]", 9) == 0) sec = SEC_BIOFILM;
            else if (strncmp(p, "[organisms]", 11) == 0) sec = SEC_ORGANISMS;
            continue;
        }

        if (sec == SEC_HEADER) {
            long long llv = 0;
            unsigned long long ullv = 0;
            int w_in = 0, h_in = 0, wl_in = 0;
            if (sscanf(p, "deskarium_state %d", &version) == 1) {
                if (version < 1 || version > DESKARIUM_STATE_VERSION) {
                    fprintf(stderr, "deskarium: unsupported state version %d in %s\n", version, path);
                    sim_destroy(tmp);
                    free(tmp);
                    fclose(f);
                    return false;
                }
            } else if (sscanf(p, "tank_size %d %d %d", &w_in, &h_in, &wl_in) >= 2) {
                tank_w = w_in;
                tank_h = h_in;
                if (wl_in > 0) tank_wl = wl_in;
            } else if (sscanf(p, "saved_unix %lld", &llv) == 1) {
                saved_unix = (int64_t)llv;
            } else if (sscanf(p, "rng_state %llu", &ullv) == 1) {
                rng_state = (uint64_t)ullv;
            } else if (sscanf(p, "sim_time %lf", &sim_time) == 1) {
                /* parsed */
            } else if (sscanf(p, "ambient_light %f", &ambient_light) == 1) {
                /* parsed */
            } else if (sscanf(p, "season_temp %f", &season_temp) == 1) {
                /* parsed */
            } else if (sscanf(p, "weather %f %f %f %f", &w_cloud, &w_target, &w_timer, &s_timer) == 4) {
                /* parsed */
            } else if (strncmp(p, "dormant ", 8) == 0) {
                /* Legacy v1/v2 dormant timers ignored in v3 */
            }
        } else if (!fields_ready) {
            continue;
        } else if (sec == SEC_SUBSTRATE && strncmp(p, "col ", 4) == 0) {
            char *cur = p + 4;
            char *end = NULL;
            long sx = strtol(cur, &end, 10);
            if (end == cur || sx < 0 || sx >= tmp->width) continue;
            cur = end;
            for (int k = 0; k < 8 && (sx + k) < tmp->width; k++) {
                float sy = strtof(cur, &end);
                if (end == cur) break;
                cur = end;
                float so = strtof(cur, &end);
                if (end == cur) break;
                cur = end;
                tmp->substrate_y[sx + k] = sy;
                tmp->strata_offset[sx + k] = so;
                sub_cols_loaded++;
            }
        } else if (sec == SEC_PEBBLES && strncmp(p, "pebble ", 7) == 0) {
            if (n_pebble < MAX_PEBBLES) {
                Pebble *pb = &tmp->pebbles[n_pebble];
                unsigned sh = 0;
                if (sscanf(p + 7, "%f %f %f %f %u", &pb->x, &pb->y, &pb->rx, &pb->ry, &sh) == 5) {
                    pb->shade = (uint8_t)sh;
                    n_pebble++;
                }
            }
        } else if (sec == SEC_HARDSCAPE) {
            float tv = 0.0f;
            if (sscanf(p, "tannin %f", &tv) == 1) {
                tmp->tannin_level = (tv < 0.0f) ? 0.0f : (tv > 0.35f ? 0.35f : tv);
            } else if (strncmp(p, "rock ", 5) == 0 && n_rock < MAX_ROCKS) {
                Rock *rk = &tmp->rocks[n_rock];
                unsigned sh = 0, sd = 0;
                if (sscanf(p + 5, "%f %f %f %f %f %f %u %u",
                           &rk->x, &rk->base_y, &rk->rx, &rk->ry,
                           &rk->tilt, &rk->biofilm, &sh, &sd) == 8) {
                    rk->active = true;
                    rk->shade = (uint8_t)sh;
                    rk->seed = (uint8_t)sd;
                    n_rock++;
                }
            } else if (strncmp(p, "wood ", 5) == 0 && n_wood < MAX_WOOD_SEGS) {
                WoodSeg *w = &tmp->wood[n_wood];
                unsigned sh = 0;
                if (sscanf(p + 5, "%f %f %f %f %f %f %f %f %f %u",
                           &w->x0, &w->y0, &w->cx, &w->cy,
                           &w->x1, &w->y1, &w->r0, &w->r1,
                           &w->biofilm, &sh) == 10) {
                    w->active = true;
                    w->shade = (uint8_t)sh;
                    n_wood++;
                }
            }
        } else if ((sec == SEC_GRID_O2 || sec == SEC_GRID_NUTR_V1 ||
                    sec == SEC_GRID_NH3 || sec == SEC_GRID_NO3 || sec == SEC_GRID_NITRIF ||
                    sec == SEC_GRID_DETR || sec == SEC_GRID_ALGA) &&
                   strncmp(p, "row ", 4) == 0) {
            char *cur = p + 4;
            char *end = NULL;
            long gy = strtol(cur, &end, 10);
            if (end == cur || gy < 0 || gy >= tmp->grid_h) continue;
            cur = end;
            for (int gx = 0; gx < tmp->grid_w; gx++) {
                float v = strtof(cur, &end);
                if (end == cur) break;
                cur = end;
                Cell *c = &tmp->grid[gy * tmp->grid_w + gx];
                if (sec == SEC_GRID_O2) c->o2 = v;
                else if (sec == SEC_GRID_NUTR_V1) {
                    c->nitrate = v * 0.80f;
                    c->ammonia = v * 0.20f;
                    c->nitrifiers = 0.45f;
                }
                else if (sec == SEC_GRID_NH3) c->ammonia = v;
                else if (sec == SEC_GRID_NO3) c->nitrate = v;
                else if (sec == SEC_GRID_NITRIF) c->nitrifiers = v;
                else if (sec == SEC_GRID_DETR) c->detritus = v;
                else if (sec == SEC_GRID_ALGA) c->water_algae = v;
            }
        } else if (sec == SEC_BIOFILM && strncmp(p, "row ", 4) == 0) {
            char *cur = p + 4;
            char *end = NULL;
            long by = strtol(cur, &end, 10);
            if (end == cur || by < 0 || by >= tmp->bio_h) continue;
            cur = end;
            for (int bx = 0; bx < tmp->bio_w; bx++) {
                float v = strtof(cur, &end);
                if (end == cur) break;
                cur = end;
                tmp->biofilm[by * tmp->bio_w + bx] = v;
            }
        } else if (sec == SEC_ORGANISMS) {
            if (strncmp(p, "plant ", 6) == 0) {
                int idx = -1, kind = 0;
                unsigned var = 0;
                Plant pl;
                memset(&pl, 0, sizeof(pl));
                pl.age = 500.0f;
                pl.max_age = 5000.0f;
                int n = sscanf(p + 6, "%d %d %f %f %f %f %f %f %f %f %u %f %f",
                               &idx, &kind, &pl.x, &pl.height, &pl.max_height,
                               &pl.energy, &pl.health, &pl.root_depth,
                               &pl.phase, &pl.pearling, &var, &pl.age, &pl.max_age);
                if (n >= 11 && idx >= 0 && idx < MAX_PLANTS) {
                    pl.active = true;
                    pl.kind = (kind >= PLANT_VAL && kind <= PLANT_MOSS)
                              ? (PlantKind)kind : PLANT_VAL;
                    pl.variant = (uint8_t)var;
                    tmp->plants[idx] = pl;
                }
            } else if (strncmp(p, "duckweed ", 9) == 0 && n_dw < MAX_DUCKWEED) {
                Duckweed *d = &tmp->duckweed[n_dw];
                d->age = 200.0f;
                d->max_age = 1800.0f;
                if (sscanf(p + 9, "%f %f %f %f %f %f %f %f",
                           &d->x, &d->vx, &d->size, &d->energy, &d->root_len, &d->phase,
                           &d->age, &d->max_age) >= 6) {
                    d->active = true;
                    n_dw++;
                }
            } else if (strncmp(p, "worm ", 5) == 0 && n_worm < MAX_WORMS) {
                Worm *w = &tmp->worms[n_worm];
                w->age = 400.0f;
                w->max_age = 3600.0f;
                if (sscanf(p + 5, "%f %f %f %f %f %f %f %f %f",
                           &w->x, &w->y, &w->emerge, &w->energy, &w->phase, &w->speed, &w->length,
                           &w->age, &w->max_age) >= 7) {
                    w->active = true;
                    n_worm++;
                }
            } else if (strncmp(p, "snail ", 6) == 0 && n_snail < MAX_SNAILS) {
                Snail *sn = &tmp->snails[n_snail];
                int og = 1, est = 0;
                unsigned tint = 0;
                sn->age = 500.0f;
                sn->max_age = 4200.0f;
                if (sscanf(p + 6, "%f %f %f %f %f %f %f %f %d %u %f %f %d",
                           &sn->x, &sn->y, &sn->vx, &sn->vy, &sn->heading,
                           &sn->energy, &sn->size, &sn->egg_timer, &og, &tint,
                           &sn->age, &sn->max_age, &est) >= 10) {
                    sn->active = true;
                    sn->on_glass = (og != 0);
                    sn->estivating = (est != 0);
                    sn->shell_tint = (uint8_t)tint;
                    n_snail++;
                }
            } else if (strncmp(p, "eggs ", 5) == 0 && n_egg < MAX_EGGS) {
                EggClutch *e = &tmp->eggs[n_egg];
                unsigned cnt = 2;
                if (sscanf(p + 5, "%f %f %f %u", &e->x, &e->y, &e->timer, &cnt) == 4) {
                    e->active = true;
                    e->count = (uint8_t)cnt;
                    n_egg++;
                }
            } else if (strncmp(p, "shrimp ", 7) == 0 && n_shrimp < MAX_SHRIMP) {
                Shrimp *sh = &tmp->shrimp[n_shrimp];
                int fac = 1, swm = 0, hid = 0;
                unsigned tint = 0;
                sh->size = 0.95f;
                sh->age = 600.0f;
                sh->max_age = 5000.0f;
                sh->berried_timer = 0.0f;
                if (sscanf(p + 7, "%f %f %f %f %f %f %f %d %d %u %f %f %f %f %d",
                           &sh->x, &sh->y, &sh->vx, &sh->vy, &sh->energy,
                           &sh->state_timer, &sh->anim_phase, &fac, &swm, &tint,
                           &sh->size, &sh->age, &sh->max_age, &sh->berried_timer, &hid) >= 10) {
                    sh->active = true;
                    sh->facing = (fac < 0) ? -1 : 1;
                    sh->swimming = (swm != 0);
                    sh->hiding = (hid != 0);
                    sh->tint = (uint8_t)tint;
                    n_shrimp++;
                }
            } else if (strncmp(p, "clam ", 5) == 0 && n_clam < MAX_CLAMS) {
                Clam *cl = &tmp->clams[n_clam];
                int cls = 0;
                unsigned tint = 0;
                cl->siphon = 0.7f;
                cl->brood_timer = 0.0f;
                cl->move_timer = 60.0f;
                cl->phase = 0.0f;
                if (sscanf(p + 5, "%f %f %f %f %f %f %f %f %f %f %d %u",
                           &cl->x, &cl->y, &cl->energy, &cl->size,
                           &cl->age, &cl->max_age, &cl->siphon,
                           &cl->brood_timer, &cl->move_timer, &cl->phase,
                           &cls, &tint) >= 6) {
                    cl->active = true;
                    cl->closed = (cls != 0);
                    cl->tint = (uint8_t)tint;
                    n_clam++;
                }
            } else if (strncmp(p, "micro ", 6) == 0 && n_micro < MAX_MICROFAUNA) {
                Microfauna *m = &tmp->microfauna[n_micro];
                int k = 0;
                m->age = 150.0f;
                m->max_age = 1200.0f;
                if (sscanf(p + 6, "%d %f %f %f %f %f %f %f %f",
                           &k, &m->x, &m->y, &m->vx, &m->vy, &m->energy, &m->hop_timer,
                           &m->age, &m->max_age) >= 7) {
                    m->active = true;
                    m->kind = (k == MICRO_COPEPOD) ? MICRO_COPEPOD : MICRO_OSTRACOD;
                    n_micro++;
                }
            } else if (strncmp(p, "hydra ", 6) == 0 && n_hydra < MAX_HYDRA) {
                Hydra *h = &tmp->hydra[n_hydra];
                h->age = 350.0f;
                h->max_age = 3000.0f;
                if (sscanf(p + 6, "%f %f %f %f %f %f %f %d %f %f %f",
                           &h->x, &h->y, &h->angle, &h->length, &h->energy,
                           &h->phase, &h->digest_flash, &h->plant_idx, &h->plant_frac,
                           &h->age, &h->max_age) >= 9) {
                    h->active = true;
                    n_hydra++;
                }
            } else if (strncmp(p, "bubble ", 7) == 0 && n_bubble < MAX_BUBBLES) {
                Bubble *b = &tmp->bubbles[n_bubble];
                int fs = 0;
                if (sscanf(p + 7, "%f %f %f %f %f %d",
                           &b->x, &b->y, &b->vy, &b->wobble, &b->radius, &fs) >= 5) {
                    b->active = true;
                    b->from_soil = (fs != 0);
                    n_bubble++;
                }
            } else if (strncmp(p, "mote ", 5) == 0 && n_mote < MAX_MOTES) {
                Mote *m = &tmp->motes[n_mote];
                if (sscanf(p + 5, "%f %f %f %f %f",
                           &m->x, &m->y, &m->vx, &m->vy, &m->alpha) == 5) {
                    m->active = true;
                    n_mote++;
                }
            } else if (strncmp(p, "propagule ", 10) == 0 && n_prop < MAX_PROPAGULES) {
                Propagule *pr = &tmp->propagules[n_prop];
                int kind = 0, ris = 0;
                if (sscanf(p + 10, "%d %f %f %f %f %f %f %d",
                           &kind, &pr->x, &pr->y, &pr->vy,
                           &pr->age, &pr->max_age, &pr->min_dormancy, &ris) >= 7) {
                    if (kind >= PROP_RHIZOME_VAL && kind <= PROP_MOSS_SPORE) {
                        pr->active = true;
                        pr->kind = (PropaguleKind)kind;
                        pr->rising = (ris != 0);
                        n_prop++;
                    }
                }
            }
        }
    }

    fclose(f);

    if (version < 1 || version > DESKARIUM_STATE_VERSION || !fields_ready || sub_cols_loaded < tmp->width) {
        fprintf(stderr, "deskarium: invalid or truncated state file %s\n", path);
        sim_destroy(tmp);
        free(tmp);
        return false;
    }

    tmp->num_pebbles = n_pebble;
    tmp->num_rocks = n_rock;
    tmp->num_wood = n_wood;

    /* Upgrade legacy v1..v3 saves seamlessly with procedural hardscape (shifting overlapped rooted plants aside) */
    if (!hardscape_seen && version < 4) {
        sim_generate_hardscape(tmp);
        for (int i = 0; i < MAX_PLANTS; i++) {
            Plant *pl = &tmp->plants[i];
            if (!pl->active || pl->kind == PLANT_MOSS) continue;
            if (sim_rock_blocks_root(tmp, pl->x)) {
                for (int r = 0; r < tmp->num_rocks && r < MAX_ROCKS; r++) {
                    const Rock *rk = &tmp->rocks[r];
                    if (rk->active && fabsf(pl->x - rk->x) < rk->rx * 0.86f) {
                        float dir = (pl->x >= rk->x) ? 1.0f : -1.0f;
                        pl->x = rk->x + dir * (rk->rx + 3.0f);
                        if (pl->x < 10.0f) pl->x = 10.0f;
                        if (pl->x > (float)tmp->width - 10.0f) pl->x = (float)tmp->width - 10.0f;
                        break;
                    }
                }
            }
        }
    }

    /* Upgrade legacy v1/v2 saves with a modest natural pond-mud seed bank */
    if (version < 3 && n_prop == 0) {
        const PropaguleKind kinds[8] = {
            PROP_RHIZOME_VAL, PROP_RHIZOME_STEM, PROP_TURION,
            PROP_WORM_COCOON, PROP_EPHIPPIUM, PROP_HYDRA_CYST,
            PROP_RHIZOME_CRYPT, PROP_MOSS_SPORE
        };
        const float max_ages[8] = {
            180000.0f, 180000.0f, 150000.0f, 120000.0f,
            160000.0f, 110000.0f, 220000.0f, 240000.0f
        };
        for (int k = 0; k < 8; k++) {
            for (int c = 0; c < 3 && n_prop < MAX_PROPAGULES; c++) {
                Propagule *pr = &tmp->propagules[n_prop++];
                float px = 14.0f + (float)((k * 43 + c * 79) % (tmp->width - 28));
                float sy = sim_substrate_y_at(tmp, px);
                pr->active = true;
                pr->kind = kinds[k];
                pr->x = px;
                pr->y = (kinds[k] <= PROP_RHIZOME_STEM || kinds[k] == PROP_WORM_COCOON || kinds[k] == PROP_RHIZOME_CRYPT)
                        ? sy + 3.0f + (float)(c * 2) : sy + 0.3f;
                pr->vy = 0.0f;
                pr->age = 0.0f;
                pr->max_age = max_ages[k];
                pr->min_dormancy = 90.0f;
                pr->rising = false;
            }
        }
    }

    /* Upgrade legacy v1..v4 saves seamlessly with a founder cohort of fingernail clams */
    if (version < 5 && n_clam == 0) {
        sim_restock(tmp, "clams");
    }

    if (n_mote == 0) {
        for (int i = 0; i < 48 && i < MAX_MOTES; i++) {
            tmp->motes[i].active = true;
            tmp->motes[i].x = (float)((i * 37) % (tmp->width - 8) + 4);
            tmp->motes[i].y = (float)(tmp->waterline_y + 6 + (i * 23) % (tmp->height / 2));
            tmp->motes[i].vx = 0.2f;
            tmp->motes[i].vy = 0.2f;
            tmp->motes[i].alpha = 0.35f;
        }
    }

    sim_destroy(sim);
    *sim = *tmp;
    free(tmp);
    if (saved_unix_time_out) {
        *saved_unix_time_out = saved_unix;
    }
    return true;
}

double state_catchup(Sim *sim, float latitude_deg, float solar_blend,
                     int64_t from_unix, int64_t to_unix,
                     double max_catchup_seconds) {
    if (!sim || !sim->grid || to_unix <= from_unix) return 0.0;
    double elapsed = (double)(to_unix - from_unix);
    if (elapsed < 10.0) return 0.0;

    if (max_catchup_seconds > 0.0 && elapsed > max_catchup_seconds) {
        elapsed = max_catchup_seconds;
        from_unix = to_unix - (int64_t)elapsed;
    }

    time_t start_t = (time_t)from_unix;
    struct tm lt;
    localtime_r(&start_t, &lt);
    int doy = lt.tm_yday + 1;
    if (doy > 365) doy = 365;
    float hour = (float)lt.tm_hour + (float)lt.tm_min / 60.0f + (float)lt.tm_sec / 3600.0f;

    BrightnessSensor off_bs;
    memset(&off_bs, 0, sizeof(off_bs));
    off_bs.raw_brightness = 0.0f;
    off_bs.smoothed_raw = 0.0f;
    off_bs.override_enabled = false;

    LightController lc;
    light_init(&lc, latitude_deg, solar_blend);
    light_set_clock(&lc, doy, hour);
    light_update(&lc, &off_bs, 0.0, 0.0f, sim->weather_cloud);

    double rem = elapsed;
    while (rem > 0.0) {
        double chunk = (rem > 60.0) ? 60.0 : rem;
        rem -= chunk;
        light_update(&lc, &off_bs, chunk, 0.0f, sim->weather_cloud);
        sim_step_coarse(sim, (float)chunk, lc.state.ambient_light, lc.state.season_temp, 2.0f);
    }

    return elapsed;
}
