#ifndef DESKARIUM_SIM_H
#define DESKARIUM_SIM_H

#include <stdbool.h>
#include <stdint.h>

/* Default and clamped virtual pixel dimensions */
#define DEFAULT_TANK_W 320
#define DEFAULT_TANK_H 180
#define MIN_TANK_W     120
#define MAX_TANK_W     640
#define MIN_TANK_H     90
#define MAX_TANK_H     420

/* Coarse chemistry/light cell size and fine glass biofilm cell size (in virtual px) */
#define GRID_CELL 8
#define BIO_CELL  4

/* Hard upper bounds on organisms (dynamic carrying capacities scale with tank size) */
#define MAX_PLANTS     96
#define MAX_DUCKWEED   128
#define MAX_WORMS      72
#define MAX_SNAILS     48
#define MAX_EGGS       32
#define MAX_SHRIMP     36
#define MAX_MICROFAUNA 180
#define MAX_HYDRA      28
#define MAX_BUBBLES    144
#define MAX_MOTES      96
#define MAX_PEBBLES    96

typedef enum {
    PLANT_VAL = 0,   /* Ribbon-like Vallisneria grass */
    PLANT_STEM = 1   /* Leafy stem plant (Rotala / Elodea style) */
} PlantKind;

typedef struct {
    bool active;
    PlantKind kind;
    float x;
    float height;      /* Current height above substrate in px */
    float max_height;  /* Species/individual cap */
    float energy;      /* [0, 1] */
    float health;      /* [0, 1] */
    float root_depth;  /* Visible root extent into substrate */
    float phase;       /* Sway offset */
    float pearling;    /* Accumulator for O2 bubble release */
    uint8_t variant;
} Plant;

typedef struct {
    bool active;
    float x;
    float vx;
    float size;        /* [1.0, 3.0] frond cluster radius */
    float energy;      /* [0, 1] */
    float root_len;
    float phase;
} Duckweed;

typedef struct {
    bool active;
    float x;
    float y;           /* Anchor inside substrate */
    float emerge;      /* [0, 1] how far tail pokes into water (higher in low O2) */
    float energy;      /* [0, 1] */
    float phase;
    float speed;
    float length;
} Worm;

typedef struct {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float heading;
    float energy;      /* [0, 1] */
    float size;        /* [0.6, 1.35] grows with age/food */
    float egg_timer;
    bool on_glass;     /* True = visibly crawling on front glass pane */
    uint8_t shell_tint;
} Snail;

typedef struct {
    bool active;
    float x;
    float y;
    float timer;       /* Counts down to hatching */
    uint8_t count;     /* 2..4 tiny eggs in jelly clutch */
} EggClutch;

typedef struct {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float energy;      /* [0, 1] */
    float state_timer;
    float anim_phase;
    int8_t facing;     /* -1 left, +1 right */
    bool swimming;
    uint8_t tint;      /* 0=wild translucent, 1=amber, 2=cherry blush */
} Shrimp;

typedef enum {
    MICRO_OSTRACOD = 0, /* Round little seed shrimp */
    MICRO_COPEPOD  = 1  /* Darting cyclops/copepod */
} MicroKind;

typedef struct {
    bool active;
    MicroKind kind;
    float x;
    float y;
    float vx;
    float vy;
    float energy;      /* [0, 1] */
    float hop_timer;
} Microfauna;

typedef struct {
    bool active;
    float x;
    float y;
    float angle;       /* Orientation from anchor point */
    float length;      /* Polyp body length [4, 9] */
    float energy;      /* [0, 1] */
    float phase;
    float digest_flash;/* Visual pulse after catching prey */
    int plant_idx;     /* >=0 if anchored on a plant stem, -1 if on glass */
    float plant_frac;  /* Height fraction along host plant */
} Hydra;

typedef struct {
    bool active;
    float x;
    float y;
    float vy;
    float wobble;
    float radius;
} Bubble;

typedef struct {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float alpha;
} Mote;

typedef struct {
    float x;
    float y;
    float rx;
    float ry;
    uint8_t shade;
} Pebble;

typedef struct {
    float light;       /* Local light reaching cell [0, 1] */
    float o2;          /* Dissolved oxygen [0, 1.4], ~0.8 healthy */
    float nutrients;   /* Mineralized dissolved N/P [0, 1.5] */
    float detritus;    /* Unmineralized organic matter [0, 2.0] */
    float water_algae; /* Suspended microalgae density [0, 1.0] */
} Cell;

typedef struct {
    float avg_o2;
    float avg_nutrients;
    float avg_detritus;
    float avg_water_algae;
    float avg_biofilm;
    float total_plant_biomass;
    int plants;
    int duckweed;
    int worms;
    int snails;
    int eggs;
    int shrimp;
    int microfauna;
    int hydra;
    int bubbles;
} SimStats;

typedef struct {
    uint64_t rng_state;
    double sim_time;       /* Total simulated seconds */
    float ambient_light;   /* Current surface light [0, 1] */
    float season_temp;     /* Lagged seasonal warmth [0=winter, 1=summer] */

    /* Dynamic tank geometry */
    int width;
    int height;
    int waterline_y;
    int grid_w;
    int grid_h;
    int bio_w;
    int bio_h;
    int num_pebbles;

    /* Dynamically allocated spatial fields */
    float *substrate_y;    /* [width] */
    float *strata_offset;  /* [width] */
    Cell  *grid;           /* [grid_w * grid_h] */
    Cell  *grid_tmp;       /* [grid_w * grid_h] */
    float *biofilm;        /* [bio_w * bio_h] */
    float *surface_shade;  /* [grid_w] */

    Plant plants[MAX_PLANTS];
    Duckweed duckweed[MAX_DUCKWEED];
    Worm worms[MAX_WORMS];
    Snail snails[MAX_SNAILS];
    EggClutch eggs[MAX_EGGS];
    Shrimp shrimp[MAX_SHRIMP];
    Microfauna microfauna[MAX_MICROFAUNA];
    Hydra hydra[MAX_HYDRA];
    Bubble bubbles[MAX_BUBBLES];
    Mote motes[MAX_MOTES];
    Pebble pebbles[MAX_PEBBLES];

    /* Dormant resting-stage recovery timers (seconds) */
    float dormant_plant;
    float dormant_duckweed;
    float dormant_worm;
    float dormant_snail;
    float dormant_shrimp;
    float dormant_micro;
    float dormant_hydra;

    SimStats stats;
} Sim;

/* Compute clamped virtual tank dimensions preserving exact output aspect ratio
 * at the requested physical pixel_size. */
void sim_compute_dims(int out_w, int out_h, int pixel_size, int *tw_out, int *th_out);

void sim_init(Sim *s, uint64_t seed);
void sim_init_sized(Sim *s, int width, int height, uint64_t seed);
bool sim_resize(Sim *s, int new_w, int new_h);
void sim_destroy(Sim *s);

void sim_step(Sim *s, float dt, float ambient_light, float season_temp);
void sim_step_coarse(Sim *s, float dt, float ambient_light, float season_temp, float max_substep);
float sim_substrate_y_at(const Sim *s, float x);

#endif /* DESKARIUM_SIM_H */
