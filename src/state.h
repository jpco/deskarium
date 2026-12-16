#ifndef DESKARIUM_STATE_H
#define DESKARIUM_STATE_H

#include "sim.h"
#include "light.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DESKARIUM_STATE_VERSION 6

/* Resolve default XDG state path (~/.local/state/deskarium/tank.state).
 * Returns true on success. */
bool state_default_path(char *buf, size_t buf_len);

/* Atomically save full tank simulation state in human-readable text format. */
bool state_save(const char *path, const Sim *sim, int64_t saved_unix_time);

/* Load tank simulation state from path (supports v1..v6).
 * On success, populates *sim and *saved_unix_time_out and returns true. */
bool state_load(const char *path, Sim *sim, int64_t *saved_unix_time_out);

/* Fast-forward simulation over an offline/suspended interval [from_unix, to_unix]
 * using the real astronomical solar arc with screen brightness treated as 0 (off).
 * Capped to max_catchup_seconds. Returns actual simulated seconds caught up. */
double state_catchup(Sim *sim, float latitude_deg, float solar_blend,
                     int64_t from_unix, int64_t to_unix,
                     double max_catchup_seconds);

#endif /* DESKARIUM_STATE_H */
