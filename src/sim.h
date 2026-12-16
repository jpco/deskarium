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

/* Hard memory-safety array limits (population regulation is 100% emergent—no soft caps) */
#define MAX_PLANTS     160
#define MAX_DUCKWEED   160
#define MAX_WORMS      160
#define MAX_SNAILS     128
#define MAX_EGGS       64
#define MAX_SHRIMP     96
#define MAX_CLAMS      48
#define MAX_MICROFAUNA 320
#define MAX_HYDRA      64
#define MAX_BUBBLES    160
#define MAX_MOTES      96
#define MAX_PEBBLES    96
#define MAX_PROPAGULES 240
#define MAX_ROCKS      8
#define MAX_WOOD_SEGS  24

typedef enum {
    PLANT_VAL   = 0, /* Mid-light ribbon-like Vallisneria grass (canopy) */
    PLANT_STEM  = 1, /* Sun-loving fast Rotala/Elodea stem plant (canopy) */
    PLANT_CRYPT = 2, /* Shade-tolerant slow Cryptocoryne rosette (understory) */
    PLANT_MOSS  = 3, /* Ultra-low-light creeping Java moss cushion (benthic carpet) */
    PLANT_KIND_COUNT = 4
} PlantKind;

typedef struct {
    bool active;
    PlantKind kind;
    float x;
    float height;      /* Current height above substrate in px */
    float max_height;  /* Species/individual cap */
    float energy;      /* [0, 1] */
    float health;      /* [0, 1] drops during senescence / starvation */
    float age;         /* Simulated seconds lived */
    float max_age;     /* Natural lifespan before senescence collapse */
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
    float age;
    float max_age;
    float root_len;
    float phase;
} Duckweed;

typedef struct {
    bool active;
    float x;
    float y;           /* Anchor inside substrate */
    float emerge;      /* [0, 1] how far tail pokes into water (higher in low O2) */
    float energy;      /* [0, 1] */
    float age;
    float max_age;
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
    float size;        /* [0.50, 1.35] hatches small, grows with age/food */
    float age;
    float max_age;
    float egg_timer;
    bool estivating;   /* Retracted into shell at low metabolism during scarcity/stress */
    uint8_t shell_tint;
} Snail;

typedef struct {
    bool active;
    float x;
    float y;
    float timer;       /* Counts down to hatching */
    uint8_t count;     /* 1..3 tiny eggs in jelly clutch */
} EggClutch;

typedef struct {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float energy;      /* [0, 1] */
    float size;        /* [0.60, 1.05] juvenile -> adult */
    float age;
    float max_age;
    float state_timer;
    float anim_phase;
    float berried_timer; /* >0 while carrying visible eggs under abdomen */
    int8_t facing;     /* -1 left, +1 right */
    bool swimming;
    bool hiding;       /* Low-metabolism refuge tucked near plants during stress */
    uint8_t tint;      /* 0=wild translucent, 1=amber, 2=cherry blush */
} Shrimp;

typedef struct {
    bool active;
    float x;
    float y;           /* Half-buried in sand (~substrate_y + 1..3 px) */
    float energy;      /* [0, 1] */
    float size;        /* [0.55, 1.15] juvenile -> adult fingernail clam */
    float age;
    float max_age;     /* Long-lived K-strategist (16,000-32,000 s) */
    float siphon;      /* [0, 1] smooth siphon extension when filtering */
    float brood_timer; /* >0 while brooding live juvenile inside gills (Sphaeriidae) */
    float move_timer;  /* Occasional slow foot crawl into open sand */
    float phase;
    bool closed;       /* Shell clamped shut (low-metabolism dormancy in clear/toxic water) */
    uint8_t tint;      /* 0=warm ochre-tan, 1=olive-pearl, 2=sandy-slate */
} Clam;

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
    float age;
    float max_age;
    float hop_timer;
} Microfauna;

typedef enum {
    HYDRA_ANCHOR_GLASS    = 0, /* Attached directly to glass or driftwood */
    HYDRA_ANCHOR_PLANT    = 1, /* Attached to plants[anchor_idx] */
    HYDRA_ANCHOR_DUCKWEED = 2  /* Hanging from duckweed[anchor_idx] roots */
} HydraAnchor;

typedef struct {
    bool active;
    float x;
    float y;
    float angle;       /* Orientation from anchor point */
    float length;      /* Polyp body length [4, 9] */
    float energy;      /* [0, 1] */
    float age;
    float max_age;
    float phase;
    float digest_flash;/* Visual pulse after catching prey */
    HydraAnchor anchor_kind;
    int anchor_idx;    /* Host slot index into plants[] or duckweed[], or -1 */
    float anchor_frac; /* Height/root fraction along host */
} Hydra;

typedef struct {
    bool active;
    float x;
    float y;
    float vy;
    float wobble;
    float radius;
    bool from_soil;    /* True for deep-substrate gas bubble vs plant O2 pearling */
} Bubble;

typedef struct {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float alpha;
} Mote;

typedef enum {
    PROP_RHIZOME_VAL   = 0, /* Buried Vallisneria rhizome/seed */
    PROP_RHIZOME_STEM  = 1, /* Buried sun-loving stem-plant seed/nodule */
    PROP_TURION        = 2, /* Sinking duckweed turion (floats back up to sprout) */
    PROP_WORM_COCOON   = 3, /* Soil-buried detritus worm egg cocoon */
    PROP_EPHIPPIUM     = 4, /* Microfauna resting egg / ephippium */
    PROP_HYDRA_CYST    = 5, /* Hardened thecate Hydra resting cyst */
    PROP_RHIZOME_CRYPT = 6, /* Shade-tolerant Cryptocoryne corm */
    PROP_MOSS_SPORE    = 7, /* Creeping Java moss fragment/spore */
    PROP_KIND_COUNT    = 8
} PropaguleKind;

typedef struct {
    bool active;
    PropaguleKind kind;
    float x;
    float y;
    float vy;
    float age;
    float max_age;      /* Finite viability before decaying back to detritus */
    float min_dormancy; /* Obligate resting duration before germination cues apply */
    bool rising;        /* True when a buoyant duckweed turion is ascending */
} Propagule;

typedef struct {
    float x;
    float y;
    float rx;
    float ry;
    uint8_t shade;
} Pebble;

typedef struct {
    bool active;
    float x;       /* Horizontal center */
    float base_y;  /* Embedded base y (slightly below substrate_y) */
    float rx;      /* Half-width [10..28] */
    float ry;      /* Height above base_y [10..28] */
    float tilt;    /* Ridge asymmetry [-0.35..0.35] */
    float biofilm; /* Surface aufwuchs patina [0..1] */
    uint8_t shade; /* Stone mineral palette variant (0..2) */
    uint8_t seed;  /* Deterministic facet shape seed */
} Rock;

typedef struct {
    bool active;
    float x0, y0;  /* Limb start point */
    float cx, cy;  /* Quadratic Bezier control point */
    float x1, y1;  /* Limb tip point */
    float r0, r1;  /* Half-thickness at start and tip */
    float biofilm; /* Driftwood surface aufwuchs/biofilm [0..1] */
    uint8_t shade; /* Bark tone variant (0..2) */
} WoodSeg;

typedef struct {
    float light;       /* Local light reaching cell [0, 1] */
    float o2;          /* Dissolved oxygen [0, 1.4], ~0.8 healthy */
    float ammonia;     /* NH3/NH4+ from mineralization & waste [0, 1.5] */
    float nitrate;     /* NO3- from aerobic nitrification [0, 1.5] */
    float nitrifiers;  /* Slow-adapting nitrifying bacteria pool [0.18, 1.0] */
    float detritus;    /* Unmineralized organic matter [0, 2.0] */
    float water_algae; /* Suspended microalgae density [0, 1.0] */
} Cell;

typedef struct {
    float avg_o2;
    float avg_ammonia;
    float avg_nitrate;
    float avg_detritus;
    float avg_water_algae;
    float avg_biofilm;
    int plants;
    int duckweed;
    int worms;
    int snails;
    int eggs;
    int shrimp;
    int clams;
    int microfauna;
    int hydra;
    int bubbles;
    int propagules;
} SimStats;

typedef struct {
    uint64_t rng_state;
    double sim_time;       /* Total simulated seconds */
    float ambient_light;   /* Current surface light [0, 1] */
    float season_temp;     /* Lagged seasonal warmth [0=winter, 1=summer] */

    /* Slow stochastic weather (cloudiness) & deep soil turnover */
    float weather_cloud;   /* Current cloud cover [0.0 = clear, 0.75 = heavy overcast] */
    float weather_target;  /* Target cloudiness for slow drift */
    float weather_timer;   /* Seconds until picking a new weather regime */
    float soil_pulse_timer;/* Countdown to next localized substrate nutrient/gas release */

    /* Host computing-environment couplings (from SysEnv) */
    float env_heat;        /* [0, 1] smoothed CPU thermal warmth (drives Q10 & convection) */
    float env_agitation;   /* [0, 1] smoothed CPU load (drives surface ripples & O2 exchange) */
    bool  env_on_ac;       /* True on AC mains, false on battery */

    /* Hardscape water chemistry: subtle amber tannins leached from submerged driftwood */
    float tannin_level;    /* [0, 0.35] warm blackwater hue & slight light softening */

    /* Dynamic tank geometry */
    int width;
    int height;
    int waterline_y;
    int grid_w;
    int grid_h;
    int bio_w;
    int bio_h;
    int num_pebbles;
    int num_rocks;
    int num_wood;

    /* Dynamically allocated spatial fields */
    float   *substrate_y;   /* [width] */
    float   *strata_offset; /* [width] */
    Cell    *grid;          /* [grid_w * grid_h] */
    Cell    *grid_tmp;      /* [grid_w * grid_h] */
    float   *biofilm;       /* [bio_w * bio_h] */
    uint8_t *foliage_shade; /* [bio_w * bio_h] scratch buffer for front-glass foliage shade */
    float   *surface_shade; /* [grid_w] */

    Plant plants[MAX_PLANTS];
    Duckweed duckweed[MAX_DUCKWEED];
    Worm worms[MAX_WORMS];
    Snail snails[MAX_SNAILS];
    EggClutch eggs[MAX_EGGS];
    Shrimp shrimp[MAX_SHRIMP];
    Clam clams[MAX_CLAMS];
    Microfauna microfauna[MAX_MICROFAUNA];
    Hydra hydra[MAX_HYDRA];
    Bubble bubbles[MAX_BUBBLES];
    Mote motes[MAX_MOTES];
    Pebble pebbles[MAX_PEBBLES];
    Rock rocks[MAX_ROCKS];
    WoodSeg wood[MAX_WOOD_SEGS];
    Propagule propagules[MAX_PROPAGULES];

    SimStats stats;
} Sim;

/* Compute clamped virtual tank dimensions preserving exact output aspect ratio
 * at the requested physical pixel_size. */
void sim_compute_dims(int out_w, int out_h, int pixel_size, int *tw_out, int *th_out);

void sim_init_sized(Sim *s, int width, int height, uint64_t seed);
bool sim_resize(Sim *s, int new_w, int new_h);
void sim_destroy(Sim *s);

/* Optional manual aquarist restock of a founder cohort ("plants", "duckweed",
 * "worms", "snails", "shrimp", "clams", "micro", "hydra", or "all"). Returns count added. */
int sim_restock(Sim *s, const char *guild);

void sim_set_sysenv(Sim *s, float heat, float agitation, bool on_ac);
void sim_step(Sim *s, float dt, float ambient_light, float season_temp);
void sim_step_coarse(Sim *s, float dt, float ambient_light, float season_temp, float max_substep);
float sim_substrate_y_at(const Sim *s, float x);

/* Hardscape geometry queries (shared between simulation physics, state migration, and renderer) */
bool  sim_rock_top_y(const Rock *r, float x, float *y_out);
bool  sim_point_in_rock(const Sim *s, float x, float y);
bool  sim_rock_blocks_root(const Sim *s, float x);
bool  sim_rock_push_out_x(const Sim *s, float *x_io, float min_x, float max_x, float pad);
bool  sim_wood_seg_dist(const WoodSeg *w, float x, float y,
                        float *dist_out, float *t_out, float *r_out);
bool  sim_point_on_wood(const Sim *s, float x, float y, int *seg_idx);
float sim_surface_y_at(const Sim *s, float x, bool *on_hardscape);
void  sim_generate_hardscape(Sim *s);

#endif /* DESKARIUM_SIM_H */
