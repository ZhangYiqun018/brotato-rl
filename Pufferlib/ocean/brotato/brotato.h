/* Brotato: source character profiles (Bull default, plus Knight/Demon) at
 * Danger 5, played for a full clear.
 *
 * Constants come from the game's own exported resources (Godot 3.7 pack,
 * v1.1.14.6):
 *   items/characters/bull/bull_effect_1..5.tres
 *       stat_max_hp +20, stat_hp_regeneration +15, stat_armor +10,
 *       effect_increase_stat_gains +50% on hp_regeneration,
 *       explode_on_hit chance 1.0, weapon_slot 0 (Bull carries no weapons)
 *   items/difficulties/5/difficulty_5_effect_0..5.tres
 *       danger_enemy_health +40%, danger_enemy_damage +40%,
 *       effect_elites, effect_more_elites, EFFECT_NEW_ENEMIES, double_boss
 *   zones/zone_1/001..020/wave_1..20.tres
 *       wave_duration 20,25,30,35,40,45,50,55,60 x11, 90
 *   entities/units/enemies/<kind>_stats.tres
 *       health 8 (+1.0/wave), damage 1 (+0.6/wave), speed 200, attack_cd 30f
 *   entities/units/player/player_stats.tres   speed 450
 *
 * REWARD DESIGN follows the community Bull guide rather than raw kills:
 *   - herding: a single explosion that catches N enemies pays
 *     N * (1 + 0.15*(N-1)), so clustering beats picking enemies off one by one
 *   - target selection: incoming damage is penalised per point taken, so walking
 *     into the heavy enemies is strictly worse than eating weak ones
 *   - regeneration use: a small per-step credit while HP sits below 85% of max,
 *     because the guide is explicit that sitting at full HP wastes regen
 *   - wave survival dominates: clearing a wave pays more than a whole wave of
 *     kills, and finishing wave 20 pays the largest term
 *   - speed matters implicitly: only the agent that can choose its collisions
 *     can farm these rewards without dying
 *
 * LAYOUT / PERFORMANCE
 *   Fixed-capacity state and persistent physics contacts, with no per-step
 *   allocation. CPU, CUDA and Metal step the same numerical implementation.
 *
 * SHARED CORE
 *   All simulation numerics live in brotato_core.h / brotato_state.h /
 *   brotato_rng.h and are stepped on BtState by CPU, CUDA and Metal alike. This
 *   header is only the HOST wrapper: raylib rendering plus the pufferenv
 *   Env/Agent/Client/Dict plumbing.
 *
 * Action space: one discrete head of BT_ACTIONS (0 = hold, 1..8 = 8-way
 * movement, 9..14 = recycle a weapon slot, 15..20 = combine two slots; the shop
 * and level-up phases reuse indices 0..4).
 *
 * Profile selector: puf_init reads `character` (canonical token, Bull by
 * default) and `starting_weapon` (canonical token, "none" by default) from the
 * env kwargs, resolves them on the host and passes both ids into bt_core_init,
 * identically to the CUDA and Metal backends.
 */

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "raylib.h"
typedef float obs_t;
#include "pufferenv.h"
#include "brotato_core.h"
#include "brotato_sprites.h"
#include "brotato_roster_training.h"
#include "brotato_curriculum.h"

#if !defined(__CUDA_ARCH__) && !defined(_WIN32) && !defined(PLATFORM_WEB)
#include <pthread.h>
#define BT_CPU_SNAP_HAS_MUTEX 1
#else
#define BT_CPU_SNAP_HAS_MUTEX 0
#endif

#define PUF_HAS_VEC_LOG_EXTRA 1
#define PUF_HAS_STEP_HOOK 1
#define PUF_HAS_ENV_STATE_HOOK 1

#define BT_WINDOW 960
#define BT_HEIGHT 640

typedef struct { int frame; } Client;
typedef struct BtCpuSnapshotPool BtCpuSnapshotPool;

/* Host wrapper of the portable BtState (brotato_state.h). Host-only members:
 * Agent buffers (pointers), the renderer Client and the harness-visible rng/tag
 * bookkeeping. `log` aliases state.log (both at offset 0) so the generic
 * harness's env.log access keeps working. */
typedef struct Env {
    union {
        BtState state;
        struct { struct Log log; };
    };
    Agent agents[1];
    Client* client;
    unsigned int rng;      /* host seed input; metal_env writes it before puf_init */
    int tag;
    int boundary_reached;
    int num_agents;
    int action_repeat;
    int dp_rank;
    bt_u64 seed_offset;
    BtStepStats steps;
    BtRosterBatch roster;
    BtRosterWindow roster_window;
    BtRosterDraw draw;
    BtZoneRoster zones;
    BtZoneDraw zone_draw;
    BtCharStats report[BT_NCHARACTERS];
    BtRng snap_rng;
    BtCpuSnapshotPool* snap_pool;
    BtCurriculumConfig curr_cfg;
    unsigned long long curr_gen;
    int curr_active;
    float curr_seen_fn;
    float curr_seen_fp;
    double curr_inbox_perf[BT_NDIFFICULTIES];
    double curr_inbox_n[BT_NDIFFICULTIES];
} Env;
typedef Env Brotato;

#define NUM_ATNS 1
#define ACT_SIZES {BT_ACTIONS}

/* Observation width is owned by the core schema (exactly BT_OBS_SIZE floats). */
#define OBS_SIZE BT_OBS_SIZE

void puf_vec_log_extra(Env* envs, int count, Dict* out);
void puf_clear_chars(Env* envs, int count);
void puf_write_chars(Env* envs, const char* path, long epoch, long steps);
void puf_on_step(Env* envs, int count, long global_step);
size_t puf_env_state_save(Env* envs, int count, void** out_buf);
void puf_env_state_load(Env* envs, int count, const void* buf, size_t nbytes);

/* nvcc parses this header in its DEVICE pass as well: build.sh's native/CPU
 * trainer compiles src/pufferl.cu with ENV_HEADER=ocean/brotato/brotato.h, and
 * nvcc parses the whole translation unit for the device too.  Everything below
 * is HOST-ONLY: the raylib renderer, the icon loaders and the Env/Dict
 * plumbing.  Those read generated tables whose `name`/`id`/`icon` fields and
 * name resolvers BT_HOST_ONLY erases in the device pass, so the device pass
 * fails with "no member named 'name'/'icon'/'id'" and undeclared resolvers.
 * The device pass needs only
 * Env/Log/obs_t plus the shared core, all declared above.  Same device-view
 * rule as ocean/brotato/brotato.cu; the host pass is bit-identical. */
#if !defined(__CUDA_ARCH__)

/* Host-only capacity diagnostic (stdio/abort): used by puf_reset/puf_step below,
 * so it must be included before them.  Not in the device pass -- the device
 * wrappers use bt_capacity_mask() from the freestanding brotato_capacity.h that
 * brotato_core.h already pulled in. */
#include "brotato_capacity_host.h"

struct BtCpuSnapshotPool {
    BtSnapConfig cfg;
    BtState* states;
    unsigned short* slot_char;
    int count;
    BtRng pool_rng;
    int ref_count;
#if BT_CPU_SNAP_HAS_MUTEX
    pthread_mutex_t mu;
#endif
};

static BtCpuSnapshotPool g_cpu_snap_pool = {
    {0, BT_SNAP_DEFAULT_MIN_WAVE, BT_SNAP_DEFAULT_MAX_WAVE,
     BT_SNAP_DEFAULT_START_PROB, BT_SNAP_DEFAULT_EVERY_WAVES},
    NULL, NULL, 0, {0, 0}, 0
#if BT_CPU_SNAP_HAS_MUTEX
    , PTHREAD_MUTEX_INITIALIZER
#endif
};

static inline void bt_cpu_snap_lock(BtCpuSnapshotPool* pool) {
#if BT_CPU_SNAP_HAS_MUTEX
    pthread_mutex_lock(&pool->mu);
#else
    (void)pool;
#endif
}

static inline void bt_cpu_snap_unlock(BtCpuSnapshotPool* pool) {
#if BT_CPU_SNAP_HAS_MUTEX
    pthread_mutex_unlock(&pool->mu);
#else
    (void)pool;
#endif
}

static inline BtCpuSnapshotPool* bt_cpu_snap_pool_acquire(const BtSnapConfig* cfg, bt_u64 base_off) {
    if (cfg == NULL || cfg->pool_size <= 0) return NULL;
    BtCpuSnapshotPool* pool = &g_cpu_snap_pool;
    bt_cpu_snap_lock(pool);
    if (pool->ref_count == 0) {
        pool->states = (BtState*)calloc((size_t)cfg->pool_size, sizeof(BtState));
        pool->slot_char = (unsigned short*)calloc((size_t)cfg->pool_size, sizeof(unsigned short));
        if (pool->states == NULL || pool->slot_char == NULL) {
            fprintf(stderr, "brotato: failed to allocate CPU snapshot pool (%d slots)\n", cfg->pool_size);
            exit(1);
        }
        pool->cfg = *cfg;
        pool->count = 0;
        bt_snap_pool_rng_init(&pool->pool_rng, base_off);
    }
    pool->ref_count++;
    bt_cpu_snap_unlock(pool);
    return pool;
}

static inline void bt_cpu_snap_pool_release(BtCpuSnapshotPool* pool) {
    if (pool == NULL) return;
    bt_cpu_snap_lock(pool);
    if (pool->ref_count > 0) pool->ref_count--;
    if (pool->ref_count == 0) {
        free(pool->states);
        free(pool->slot_char);
        pool->states = NULL;
        pool->slot_char = NULL;
        pool->count = 0;
    }
    bt_cpu_snap_unlock(pool);
}

static inline void bt_cpu_snap_save(BtCpuSnapshotPool* pool, BtState* s) {
    s->snap_last_wave = (unsigned short)(s->wave > 0 ? s->wave : 1);
    bt_cpu_snap_lock(pool);
    int slot = bt_snap_alloc_slot(pool->cfg.pool_size, &pool->count, &pool->pool_rng);
    if (slot >= 0) {
        memcpy(&pool->states[slot], s, sizeof(BtState));
        pool->slot_char[slot] = bt_snap_make_key(s->character, s->difficulty);
    }
    bt_cpu_snap_unlock(pool);
}

static inline int bt_cpu_snap_try_load(BtCpuSnapshotPool* pool, BtState* s, BtRng* env_snap_rng) {
    BtSnapPreserve saved;
    bt_cpu_snap_lock(pool);
    unsigned short want_key = bt_snap_make_key(s->character, s->difficulty);
    int slot = bt_snap_pick_slot(pool->count, pool->slot_char, want_key,
                                 pool->cfg.start_prob, env_snap_rng);
    if (slot < 0) {
        bt_cpu_snap_unlock(pool);
        return 0;
    }
    bt_snap_capture_preserve(s, &saved);
    memcpy(s, &pool->states[slot], sizeof(BtState));
    bt_cpu_snap_unlock(pool);
    bt_snap_post_restore(s, &saved, env_snap_rng);
    return 1;
}

typedef struct BtCpuCurriculum {
    BtCurriculumState state;
    Env* owner_envs;
    unsigned long long owner_gen;
    int initialized;
    int ref_count;
} BtCpuCurriculum;

static BtCpuCurriculum g_cpu_curr = {};
static unsigned long long g_cpu_curr_gen_counter = 0;

static inline void bt_cpu_curr_release_state(void) {
    bt_curriculum_free(&g_cpu_curr.state);
    g_cpu_curr.owner_envs = NULL;
    g_cpu_curr.owner_gen = 0;
    g_cpu_curr.initialized = 0;
}

/* Draw with the game's own art. Textures were extracted from the shipped
 * pack (STEX -> embedded WebP -> PNG) into ~/brotato_textures/png. */
static Texture2D bt_icon_cache[BT_NITEMS];
static signed char bt_icon_state[BT_NITEMS];

static Texture2D* bt_item_icon(unsigned short item) {
    if (item >= BT_NITEMS) return NULL;
    if (bt_icon_state[item] == 0) {
        /* Prefer the staged resource tree (which the browser build preloads),
         * then the historical ~/brotato_textures/png extraction. */
        char path[512];
        snprintf(path, sizeof(path), "resources/brotato/icons/%s_icon.png", BT_ITEMS[item].name);
        if (!FileExists(path)) {
            const char* home = getenv("HOME");
            snprintf(path, sizeof(path), "%s/brotato_textures/png/%s_icon.png",
                     home ? home : ".", BT_ITEMS[item].name);
        }
        Texture2D t = LoadTexture(path);
        bt_icon_state[item] = t.id > 0 ? 1 : -1;
        bt_icon_cache[item] = t;
    }
    return bt_icon_state[item] == 1 ? &bt_icon_cache[item] : NULL;
}

/* Player art: the run's OWN character icon (BT_CHARACTERS[].name is the same
 * token the items/characters art uses), not a fixed bull. `bull` stays the
 * bounds/default fallback. */
static Texture2D bt_char_tex[BT_NCHARACTERS];
static signed char bt_char_state[BT_NCHARACTERS];
static Texture2D* bt_character_icon(unsigned short character) {
    if (character >= (unsigned short)BT_NCHARACTERS)
        character = (unsigned short)BT_CHARACTER_BULL;
    if (bt_char_state[character] == 0) {
        char path[512];
        snprintf(path, sizeof(path), "resources/brotato/icons/%s_icon.png", BT_CHARACTERS[character].name);
        if (!FileExists(path)) {
            const char* home = getenv("HOME");
            snprintf(path, sizeof(path), "%s/brotato_textures/png/%s_icon.png",
                     home ? home : ".", BT_CHARACTERS[character].name);
        }
        bt_char_tex[character] = LoadTexture(path);
        bt_char_state[character] = bt_char_tex[character].id > 0 ? 1 : -1;
    }
    return bt_char_state[character] == 1 ? &bt_char_tex[character] : NULL;
}

/* Equipped-weapon art, same extracted-texture contract as the item icons above.
 * BT_WEAPONS[id].icon is the host-only source res path
 * ("res://weapons/melee/hatchet/hatchet_icon.png"); the extractor writes the
 * basename to ~/brotato_textures/png, so only the last path segment is needed. */
static Texture2D bt_weapon_icon_cache[BT_NWEAPONS];
static signed char bt_weapon_icon_state[BT_NWEAPONS];
static Texture2D* bt_weapon_icon(unsigned short weapon) {
    if (weapon >= BT_NWEAPONS) return NULL;
    if (bt_weapon_icon_state[weapon] == 0) {
        const char* icon = BT_WEAPONS[weapon].icon;
        const char* slash = strrchr(icon, '/');
        const char* base = slash ? slash + 1 : icon;
        char path[512];
        snprintf(path, sizeof(path), "resources/brotato/icons/%s", base);
        if (!FileExists(path)) {
            const char* home = getenv("HOME");
            snprintf(path, sizeof(path), "%s/brotato_textures/png/%s", home ? home : ".", base);
        }
        Texture2D t = LoadTexture(path);
        bt_weapon_icon_state[weapon] = t.id > 0 ? 1 : -1;
        bt_weapon_icon_cache[weapon] = t;
    }
    return bt_weapon_icon_state[weapon] == 1 ? &bt_weapon_icon_cache[weapon] : NULL;
}

/* Core stat id -> display name.  BT_STAT_NAMES is emitted by
 * extract_upgrades.py (index == core stat id, ids 0..BT_NSTATS-1), so the
 * renderer, the upgrade table and the GDScript bridge all read one contract
 * instead of three hand-copied lists.  Ids outside the contract (e.g. an item
 * effect whose key has no core stat) print "?" instead of wrapping into a
 * wrong name. */
#if BT_NUPGRADE_STAT_IDS != BT_NSTATS
#error "stat id contract drift: brotato_upgrades.h BT_NUPGRADE_STAT_IDS != brotato_state.h BT_NSTATS"
#endif

/* The on-screen stat legend, built from the emitted contract in thirds so it
 * always lists every core stat id (previously a hand-copied line that had gone
 * stale). */
#define BT_STAT_LEGEND_LINES 3
static const char* bt_stat_legend_line(int line) {
    static char lines[BT_STAT_LEGEND_LINES][512];
    static int built = 0;
    if (!built) {
        int per = (BT_NUPGRADE_STAT_IDS + BT_STAT_LEGEND_LINES - 1) / BT_STAT_LEGEND_LINES;
        for (int i = 0; i < BT_STAT_LEGEND_LINES; i++) lines[i][0] = '\0';
        for (int sid = 0; sid < BT_NUPGRADE_STAT_IDS; sid++) {
            int bucket = sid / per;
            if (bucket >= BT_STAT_LEGEND_LINES) bucket = BT_STAT_LEGEND_LINES - 1;
            char part[64];
            char* out = lines[bucket];
            snprintf(part, sizeof(part), "%s%d %s", out[0] == '\0' ? "stats: " : "  ",
                     sid, BT_STAT_NAMES[sid]);
            strncat(out, part, sizeof(lines[0]) - strlen(out) - 1);
        }
        built = 1;
    }
    if (line < 0 || line >= BT_STAT_LEGEND_LINES) return "";
    return lines[line];
}

static void brotato_human_controls(Brotato* env) {
    if (!IsWindowReady()) return;
    float* a = env->agents[0].actions;
    if (a == NULL) return;
    int dir = 0;
    if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP)) dir |= 1;
    if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN)) dir |= 2;
    if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT)) dir |= 4;
    if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT)) dir |= 8;
    static const signed char map[16] = {0,1,5,0,7,0,0,0,3,0,0,0,0,0,0,0};
    /* diagonal combinations resolved explicitly */
    int act = 0;
    switch (dir) {
    case 1: act = 1; break;  case 2: act = 5; break;
    case 4: act = 7; break;  case 8: act = 3; break;
    case 5: act = 4; break;  case 9: act = 2; break;
    case 6: act = 6; break;  case 10: act = 8; break;
    default: act = 0; break;
    }
    (void)map;
    a[0] = (float)act;
}

/* Host wrapper: all numerics delegate to the shared core. */
void add_log(Brotato* env) {
    bt_core_add_log(&env->state);
}

void puf_reset(Brotato* env) {
    bt_reset_step_episode(&env->steps);
    if (env->zones.dynamic) {
        env->state.zone = bt_zone_pick(&env->zones, &env->zone_draw);
    }
    bt_roster_reset(&env->state, &env->roster.config, &env->draw);
    if (env->snap_pool != NULL) {
        (void)bt_cpu_snap_try_load(env->snap_pool, &env->state, &env->snap_rng);
    }
    bt_core_observe(&env->state, env->agents[0].observations);
    bt_action_mask(&env->state, env->agents[0].action_mask);
    bt_capacity_require_clean(&env->state, "puf_reset");
}

void puf_step(Brotato* env) {
    int prev_phase = env->state.phase;
    float prev_fn = 0.0f, prev_fp = 0.0f;
    unsigned char prev_d = env->state.difficulty;
    unsigned short prev_sw = env->state.ep_start_wave;
    unsigned char prev_snap = env->state.ep_from_snapshot;
    if (env->curr_active) {
        prev_fn = env->state.log.n - env->state.log.snapshot_starts;
        prev_fp = env->state.log.perf - env->state.log.perf_snapshot;
    }
    float* actions = env->agents[0].actions;
    int action = actions ? (int)actions[0] : 0;
    int frames = bt_roster_step_zones(&env->state, action, env->agents[0].observations,
                 env->agents[0].rewards, env->agents[0].terminals, &env->roster, &env->draw,
                 &env->zones, &env->zone_draw, env->action_repeat);
    bt_record_step(&env->steps, frames, *env->agents[0].rewards, *env->agents[0].terminals);
    if (env->curr_active) {
        float cur_fn = env->state.log.n - env->state.log.snapshot_starts;
        float cur_fp = env->state.log.perf - env->state.log.perf_snapshot;
        float dfn = cur_fn - prev_fn;
        float dfp = cur_fp - prev_fp;
        if (dfn > 0.0f && prev_sw == 1 && prev_snap == 0 && prev_d < BT_NDIFFICULTIES) {
            env->curr_inbox_perf[prev_d] += (double)dfp;
            env->curr_inbox_n[prev_d] += (double)dfn;
        }
        env->curr_seen_fn = cur_fn;
        env->curr_seen_fp = cur_fp;
    }
    if (env->snap_pool != NULL) {
        float term = env->agents[0].terminals ? env->agents[0].terminals[0] : 0.0f;
        if (term != 0.0f) {
            if (bt_cpu_snap_try_load(env->snap_pool, &env->state, &env->snap_rng)) {
                bt_core_observe(&env->state, env->agents[0].observations);
            }
        } else if (bt_snap_should_save(&env->state, prev_phase,
                                       env->snap_pool->cfg.min_wave,
                                       env->snap_pool->cfg.max_wave,
                                       env->snap_pool->cfg.every_waves)) {
            bt_cpu_snap_save(env->snap_pool, &env->state);
        }
    }
    /* Publish the phase's legal ids for the next decision (the trainer owns the
     * buffer and assigns agents[0].action_mask after puf_init). */
    bt_action_mask(&env->state, env->agents[0].action_mask);
    /* Fail closed BEFORE the trainer consumes this transition: a state that lost
     * an entity/loot to an implementation bound is not a valid rollout. */
    bt_capacity_require_clean(&env->state, "puf_step");
}

void puf_render(Brotato* env) {
    BtState* s = &env->state;
    if (!IsWindowReady()) {
        /* Name the character this env actually runs (bt_core_init already
         * resolved it from the [env] `character` key), never a fixed profile. */
        unsigned short cid = s->character < (unsigned short)BT_NCHARACTERS
                                 ? s->character : (unsigned short)BT_CHARACTER_BULL;
        char title[96];
        snprintf(title, sizeof(title), "Brotato - %s (PufferLib)",
                 BT_CHARACTERS[cid].name);
        InitWindow(BT_WINDOW, BT_HEIGHT, title);
        SetTargetFPS(60);
        env->client = (Client*)calloc(1, sizeof(Client));
        bt_spr_init();
    }
    if (IsKeyDown(KEY_ESCAPE)) exit(0);
    brotato_human_controls(env);

    const float sc = fminf((float)BT_WINDOW / BT_ARENA_W, (float)BT_HEIGHT / BT_ARENA_H);
    BeginDrawing();
    ClearBackground((Color){26, 30, 24, 255});
    for (int gx = 0; gx < (int)BT_ARENA_W; gx += 80)
        DrawLine((int)(gx * sc), 0, (int)(gx * sc), BT_HEIGHT, (Color){34, 40, 32, 255});
    for (int gy = 0; gy < (int)BT_ARENA_H; gy += 80)
        DrawLine(0, (int)(gy * sc), BT_WINDOW, (int)(gy * sc), (Color){34, 40, 32, 255});
    /* Real-game art when it is present (BROTATO_ASSETS / resources/brotato),
     * primitive fallbacks otherwise -- the same branch structure the CUDA
     * desktop viewer uses, so both renderers show the same picture. */
    if (g_spr.on) {
        for (int i = 0; i < BT_MAX_MAT; i++) {
            if (!s->matalive[i]) continue;
            bt_spr_draw(g_spr.material, s->matx[i] * sc, s->maty[i] * sc, sc, 0.0f, 0, WHITE);
        }
    }

    for (int i = 0; i < BT_MAX; i++) {
        int alive = s->ealive[i] ? 1 : 0;
        int dying = s->edying[i] ? 1 : 0;
        if (!alive && !dying) continue;
        int k = (int)s->ekind[i];
        int cls = s->eneutral[i] ? 0 : bt_kind_class(k);
        float exs = s->ex[i] * sc, eys = s->ey[i] * sc;
        int alpha = 255;
        if (dying && !alive) {
            float f = (float)s->edying[i] / (float)BT_POOL_DEATH_FRAMES;
            f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
            alpha = 60 + (int)(195.0f * f);
        }
        Texture2D sprite = {0};
        if (s->eneutral[i]) {
            if (k >= 0 && k < BT_NNEUTRALS) sprite = g_spr.neutral[k];
        } else if (k >= 0 && k < BT_NKINDS) {
            sprite = g_spr.kind[k];
        }
        if (g_spr.on && sprite.id != 0) {
            bt_spr_draw(sprite, exs, eys, sc, 0.0f, s->px < s->ex[i],
                        (Color){255, 255, 255, (unsigned char)alpha});
        } else if (alive) {
            Color c = cls == 2 ? (Color){200, 70, 90, (unsigned char)alpha}
                    : cls == 1 ? (Color){240, 120, 60, (unsigned char)alpha}
                               : (Color){140, 110, 120, (unsigned char)alpha};
            const BtBodyPhysics* geometry = bt_kgeom(s, i);
            DrawCircle((int)((s->ex[i] + geometry->body_x) * sc),
                       (int)((s->ey[i] + geometry->body_y) * sc),
                       geometry->body_radius * sc, c);
        } else {
            continue;
        }
        if (!alive) continue;
        if (cls != 0) {
            int boss = (cls == 2);
            DrawCircleLines((int)exs, (int)eys, (int)(sc * (boss ? 58.0f : 44.0f)),
                            boss ? (Color){225, 70, 85, 170} : (Color){240, 145, 70, 170});
            if (s->emax[i] > 0.0f) {
                float frac = s->ehp[i] / s->emax[i];
                frac = frac < 0.0f ? 0.0f : (frac > 1.0f ? 1.0f : frac);
                float bw = boss ? 58.0f : 40.0f;
                int by = (int)eys - (boss ? 38 : 30);
                DrawRectangle((int)(exs - bw * 0.5f), by, (int)bw, 4, (Color){28, 28, 32, 210});
                DrawRectangle((int)(exs - bw * 0.5f), by, (int)(bw * frac), 4,
                              boss ? (Color){228, 72, 82, 240} : (Color){242, 155, 72, 240});
            }
        }
        if (s->ebeh[i] == BT_BEH_CHARGE) {
            if (s->ewind[i] == 1) {
                DrawCircleLines((int)exs, (int)eys, (int)(sc * 42.0f), (Color){255, 214, 96, 220});
                float tx = s->echarge_dx[i], ty = s->echarge_dy[i];
                if (tx == 0.0f && ty == 0.0f) { tx = s->px - s->ex[i]; ty = s->py - s->ey[i]; }
                float len = sqrtf(tx * tx + ty * ty);
                if (len > 1.0f)
                    DrawLine((int)exs, (int)eys, (int)(exs + tx / len * 48.0f * sc),
                             (int)(eys + ty / len * 48.0f * sc), (Color){255, 214, 96, 190});
            } else if (s->echarge[i] > 0.0f) {
                DrawCircleLines((int)exs, (int)eys, (int)(sc * 30.0f), (Color){255, 120, 60, 210});
            }
        }
    }
    /* Projectile surfaces. Friendly shots (player/pet/turret) gold, enemy shots
     * red; geometry mirrors bt_projectile_hits (oriented rect for SLASH/PILLAR,
     * circle otherwise) so the drawn footprint is the collision footprint. */
    for (int i = 0; i < BT_MAX_PROJ; i++) {
        if (!s->pralive[i]) continue;
        int cx = (int)(s->prx[i] * sc), cy = (int)(s->pry[i] * sc);
        Color c = s->prfriendly[i] ? (Color){250, 220, 120, 255}
                                   : (Color){230, 110, 130, 255};
        float prot = s->prrot[i];
        float deg = prot * 57.2957795f;
        if (s->prshape[i] == BT_SHAPE_SLASH) {
            float ox = cosf(prot) * BT_SLASH_OFF_X - sinf(prot) * BT_SLASH_OFF_Y;
            float oy = sinf(prot) * BT_SLASH_OFF_X + cosf(prot) * BT_SLASH_OFF_Y;
            float hx = s->prhx[i], hy = s->prhy[i];
            DrawRectanglePro((Rectangle){(float)cx + ox, (float)cy + oy, 2.0f * hx, 2.0f * hy},
                             (Vector2){hx, hy}, deg, c);
        } else if (s->prshape[i] == BT_SHAPE_PILLAR) {
            float ox = cosf(prot) * BT_PILLAR_OFF_X - sinf(prot) * BT_PILLAR_OFF_Y;
            float oy = sinf(prot) * BT_PILLAR_OFF_X + cosf(prot) * BT_PILLAR_OFF_Y;
            float r = s->prrad[i];
            DrawRectanglePro((Rectangle){(float)cx + ox, (float)cy + oy, 2.0f * r, 2.0f * s->prhy[i]},
                             (Vector2){r, s->prhy[i]}, deg, c);
        } else if (g_spr.on && (s->prfriendly[i] ? g_spr.bullet.id : g_spr.bullet_enemy.id) != 0) {
            bt_spr_draw(s->prfriendly[i] ? g_spr.bullet : g_spr.bullet_enemy,
                        (float)cx, (float)cy, sc, deg, 0, WHITE);
        } else {
            DrawCircle(cx, cy, s->prrad[i] > 0.0f ? s->prrad[i] * sc : 4.0f, c);
        }
    }
    /* Consumables (fruit/box) as their own art, matching the CUDA viewer. */
    for (int i = 0; i < BT_MAX_CONS; i++) {
        if (!s->conalive[i]) continue;
        if (g_spr.on) {
            bt_spr_draw(s->conkind[i] == 0 ? g_spr.fruit : g_spr.box,
                        s->conx[i] * sc, s->cony[i] * sc, sc, 0.0f, 0, WHITE);
            continue;
        }
        DrawRectangle((int)(s->conx[i] * sc) - 5, (int)(s->cony[i] * sc) - 5, 10, 10,
                      (Color){120, 230, 150, 255});
    }
    {
        /* The game's own player picture: shared potato body/legs plus THIS run's
         * character appearance layers, stacked in player.gd apply_items_effects'
         * depth order (tail/back behind, mouth/eyes/front in front), mirrored on
         * the movement direction. The character icon is the fallback. */
        float px = s->px * sc, py = s->py * sc;
        int pflip = s->player_facing < 0 ? 1 : 0;
        unsigned short pcid = bt_render_char(s);
        if (g_spr.on && g_spr.potato.id != 0) {
            bt_spr_draw(g_spr.chr_tail[pcid], px, py, sc, 0.0f, pflip, WHITE);
            bt_spr_draw(g_spr.chr_back[pcid], px, py, sc, 0.0f, pflip, WHITE);
            bt_spr_draw(g_spr.legs, px, py + 18.0f * sc, sc, 0.0f, pflip, WHITE);
            bt_spr_draw(g_spr.potato, px, py, sc, 0.0f, pflip, WHITE);
            bt_spr_draw(g_spr.chr_mouth[pcid], px, py, sc, 0.0f, pflip, WHITE);
            bt_spr_draw(g_spr.chr_eyes[pcid], px, py, sc, 0.0f, pflip, WHITE);
            bt_spr_draw(g_spr.chr_front[pcid], px, py, sc, 0.0f, pflip, WHITE);
        } else {
        Texture2D* bt = bt_character_icon(s->character);
        int cx = (int)(s->px * sc), cy = (int)(s->py * sc);
        if (bt) {
            float sz = 44.0f;
            Rectangle src = {0, 0, (float)bt->width, (float)bt->height};
            Rectangle dst = {cx - sz * 0.5f, cy - sz * 0.5f, sz, sz};
            DrawTexturePro(*bt, src, dst, (Vector2){0, 0}, 0.0f, WHITE);
        } else {
            DrawCircle(cx, cy, 14, (Color){235, 210, 120, 255});
        }
        }
    }
    DrawCircleLines((int)(s->px * sc), (int)((s->py + BT_EXPLODE_OFF_Y) * sc), (int)(BT_EXPLODE_R * sc),
                    (Color){235, 210, 120, 40});

    /* Equipped weapons: real extracted art along a bottom slot strip, a cooldown
     * bar per slot, and the melee swing surface (exact source tween geometry via
     * bt_melee_visual) highlighted while the hit window is open. */
    for (int i = 0; i < (int)s->wpn_count && i < BT_WEAPON_CAPACITY; i++) {
        unsigned short wid = s->wpn_id[i];
        if (s->wpn_melee_shooting[i]) {
            float ox = 0.0f, oy = 0.0f, rot = 0.0f, rx, ry;
            bt_melee_visual(s, i, &ox, &oy, &rot);
            /* bt_melee_visual's offset is measured from the weapon ROOT
             * (bt_melee_origin), not from the player centre. */
            bt_melee_origin(s, (int)s->wpn_count, i, &BT_WEAPON_GEOM[BT_WEAPONS[wid].geom],
                            &rx, &ry);
            float sx = (float)(rx + ox) * sc, sy = (float)(ry + oy) * sc;
            Color wc = s->wpn_melee_hit_on[i] ? (Color){255, 240, 160, 220}
                                              : (Color){200, 200, 210, 120};
            DrawRectanglePro((Rectangle){sx - 17.0f, sy - 3.0f, 34.0f, 6.0f},
                             (Vector2){17, 3}, rot * 57.2957795f, wc);
        }
        int bx = BT_WINDOW - 44 - i * 40, by = BT_HEIGHT - 40;
        Texture2D* ic = bt_weapon_icon(wid);
        if (ic) {
            Rectangle src = {0, 0, (float)ic->width, (float)ic->height};
            Rectangle dst = {(float)(bx - 15), (float)(by - 15), 30.0f, 30.0f};
            DrawTexturePro(*ic, src, dst, (Vector2){0, 0}, 0.0f, WHITE);
        }
        DrawRectangleLines(bx - 16, by - 16, 32, 32,
                           s->wpn_melee_hit_on[i] ? (Color){255, 240, 160, 255}
                                                  : (Color){140, 150, 170, 255});
        /* Cooldown bar (wpn_cd is in TICKS; the source cooldown is <= 60*seconds,
         * so clamp the fill to the slot box). */
        float fill = s->wpn_cd[i] / 60.0f;
        if (fill < 0.0f) fill = 0.0f;
        if (fill > 1.0f) fill = 1.0f;
        DrawRectangle(bx - 16, by + 17, (int)(32.0f * fill), 3, (Color){240, 200, 120, 255});
    }

    DrawText(TextFormat("wave %d/%d", s->wave, BT_WAVES), 12, 10, 24, RAYWHITE);
    const char* char_name = (s->character < (unsigned short)BT_NCHARACTERS)
                                ? BT_CHARACTERS[s->character].name : "?";
    DrawText(TextFormat("%.0fs  %s", s->time_left, char_name), 12, 38, 20, GRAY);
    DrawText(TextFormat("kills %d", s->kills), 200, 10, 24, (Color){240, 200, 120, 255});
    DrawText(TextFormat("hp %.0f/%.0f", s->hp, s->max_hp), 200, 38, 20,
             s->hp < s->max_hp * 0.35f ? (Color){240, 90, 90, 255} : RAYWHITE);
    DrawText(TextFormat("regen %.0f  armor %.0f", s->regen, s->armor), 420, 10, 20,
             (Color){150, 200, 160, 255});
    DrawText(TextFormat("enemies %d", s->ecount), 420, 34, 20, (Color){180, 150, 150, 255});

    /* materials + progression HUD */
    DrawText(TextFormat("materials %.0f", s->materials), 640, 10, 20, (Color){120, 220, 160, 255});
    DrawText(TextFormat("level %d   dmg%% %.0f   armor %.0f", s->level, s->dmg_pct, s->armor),
             640, 34, 18, (Color){160, 200, 220, 255});
    DrawText(TextFormat("dodge %.0f%%  crit %.0f%%  speed%% %.0f", s->dodge * 100.0f,
                        s->crit * 100.0f, s->speed_pct),
             640, 56, 16, (Color){150, 170, 200, 255});

    /* SHOP / LEVEL-UP overlay: without this the phases were invisible in eval */
    if (s->phase == 1 || s->phase == 2) {
        int px0 = 120, py0 = 150, pw = BT_WINDOW - 240, ph = 380;
        DrawRectangle(px0, py0, pw, ph, (Color){18, 20, 26, 240});
        DrawRectangleLines(px0, py0, pw, ph, (Color){120, 160, 200, 255});
        const char* title = s->phase == 1 ? "SHOP  -  choose 0..3, 4 reroll, 8 skip"
                                          : "LEVEL UP  -  choose 0..3";
        DrawText(title, px0 + 20, py0 + 14, 22, (Color){235, 220, 140, 255});
        DrawText(TextFormat("wave %d   materials %.0f   level %d", s->wave, s->materials, s->level),
                 px0 + 20, py0 + 44, 18, RAYWHITE);
        for (int i = 0; i < 4; i++) {
            int y = py0 + 84 + i * 64;
            if (s->phase == 1) {
                /* Canonical offer identity is shop_kind[i] + shop_id[i]: an ITEM
                 * is a BT_ITEMS row, a WEAPON a BT_WEAPONS row, and a NONE slot
                 * (empty or already bought) carries no offer, so it is left
                 * blank instead of rendering the old item[0] placeholder. Price
                 * and affordability come from the shop's own helpers, which fold
                 * in the run's currency (Demon pays max HP) and profile gates. */
                unsigned char kind = s->shop_kind[i];
                unsigned short id = s->shop_id[i];
                const char* unit = bt_wshop_hp_shop(s) ? "hp" : "mat";
                Texture2D* ic = NULL;
                float price = 0.0f;
                int afford = 0;
                char label[128];
                if (kind == BT_SHOP_ITEM) {
                    const BtItem* it = &BT_ITEMS[id];
                    price = bt_shop_slot_price(s, i);
                    afford = bt_wshop_currency(s) >= price;
                    ic = bt_item_icon(id);
                    snprintf(label, sizeof(label), "[%d] %-18s T%d  %.0f %s%s", i, it->name,
                             it->tier, price, unit, s->shop_cursed[i] ? "  cursed" : "");
                } else if (kind == BT_SHOP_WEAPON) {
                    const BtWeaponDef* wp = &BT_WEAPONS[id];
                    price = bt_shop_slot_price(s, i);
                    afford = bt_wshop_can_buy(s, id) && bt_wshop_currency(s) >= price;
                    ic = bt_weapon_icon(id);
                    snprintf(label, sizeof(label), "[%d] %-18s T%d %s  %.0f %s%s", i, wp->id,
                             wp->tier, wp->kind == BT_WEAPON_KIND_MELEE ? "melee" : "ranged",
                             price, unit, s->shop_cursed[i] ? "  cursed" : "");
                } else {
                    snprintf(label, sizeof(label), "[%d] --", i);
                }
                if (ic) {
                    Rectangle src = {0, 0, (float)ic->width, (float)ic->height};
                    Rectangle dst = {(float)(px0 + 26), (float)(y - 6), 40, 40};
                    DrawTexturePro(*ic, src, dst, (Vector2){0, 0}, 0.0f,
                                   afford ? WHITE : (Color){110, 110, 110, 255});
                }
                DrawText(label, px0 + 76, y, 20,
                         afford ? RAYWHITE : (Color){110, 110, 120, 255});
                if (kind == BT_SHOP_ITEM) {
                    const BtItem* it = &BT_ITEMS[id];
                    for (int e = 0; e < it->count; e++) {
                        const BtItemEffect* ef = &BT_ITEM_EFFECTS[it->first + e];
                        DrawText(TextFormat("%s %+.0f", bt_stat_display_name(ef->stat), ef->value),
                                 px0 + 430 + e * 110, y, 18, (Color){150, 210, 170, 255});
                    }
                } else if (kind == BT_SHOP_WEAPON) {
                    const BtWeaponDef* wp = &BT_WEAPONS[id];
                    DrawText(TextFormat("dmg %d  cd %d", wp->damage, wp->cooldown),
                             px0 + 76, y + 22, 16, (Color){150, 210, 170, 255});
                }
            } else {
                /* The weapon-slot sentinel offer is drawn as its implemented
                 * value; a genuine BT_UPGRADES row decodes to row+1. */
                int row = bt_lvl_offer_row(s->lvl_offers[i]);
                const BtUpgrade* up = row < 0 ? &BT_UPGRADES[0] : &BT_UPGRADES[row];
                DrawText(TextFormat("[%d] %s  +%.0f  (tier %d)", i, bt_stat_display_name(up->stat),
                                    up->value, up->tier), px0 + 30, y, 20, RAYWHITE);
            }
        }
        for (int line = 0; line < BT_STAT_LEGEND_LINES; line++)
            DrawText(bt_stat_legend_line(line), px0 + 20, py0 + ph - 60 + line * 18, 13,
                     (Color){140, 150, 165, 255});
    }
    EndDrawing();
    puf_web_vsync();
}

void puf_close(Brotato* env) {
    free(env->roster_window.history);
    env->roster_window.history = NULL;
    if (env->curr_active) {
        env->curr_active = 0;
        if (g_cpu_curr.ref_count > 0) g_cpu_curr.ref_count--;
        if (g_cpu_curr.ref_count == 0) bt_cpu_curr_release_state();
    }
    if (env->snap_pool != NULL) {
        bt_cpu_snap_pool_release(env->snap_pool);
        env->snap_pool = NULL;
    }
    if (env->client != NULL) { free(env->client); env->client = NULL; }
    if (IsWindowReady()) CloseWindow();
}

void puf_log(Log* log, Dict* out) {
    if (log->snapshot_starts > 0.0f) {
        float fresh_n = log->n - log->snapshot_starts;
        if (fresh_n > 1e-6f) {
            float perf_w1 = (log->perf - log->perf_snapshot) / fresh_n;
            float ret_w1 = (log->episode_return - log->episode_return_snapshot) / fresh_n;
            dict_set(out, "perf", perf_w1);
            dict_set(out, "perf_wave1", perf_w1);
            dict_set(out, "episode_return_wave1", ret_w1);
        } else {
            dict_set(out, "perf", 0.0f);
        }
        dict_set(out, "perf_snapshot", log->perf_snapshot / log->snapshot_starts);
        dict_set(out, "episode_return_snapshot",
                 log->episode_return_snapshot / log->snapshot_starts);
    } else {
        dict_set(out, "perf", log->perf);
        if (log->n > 0.0f) {
            dict_set(out, "perf_wave1", log->perf);
            dict_set(out, "episode_return_wave1", log->episode_return);
        }
    }
    dict_set(out, "score", log->score);
    dict_set(out, "episode_return", log->episode_return);
    dict_set(out, "episode_length", log->episode_length);
    dict_set(out, "episode_length_frames", log->episode_length);
    dict_set(out, "n", log->n);
    dict_set(out, "endless_wave", log->endless_wave);
    dict_set(out, "start_wave_mean", log->start_wave);
    dict_set(out, "snapshot_starts", log->snapshot_starts);
    dict_set(out, "entity_truncations", log->entity_truncations);
    dict_set(out, "elite_slot_warnings", log->elite_slot_warnings);
    dict_set(out, "projectile_truncations", log->projectile_truncations);
    dict_set(out, "enemy_queue_wraps", log->enemy_queue_wraps);
    dict_set(out, "summon_queue_wraps", log->summon_queue_wraps);
    dict_set(out, "shop_actions", log->shop_actions);
    dict_set(out, "shop_budget_hit_rate",
             log->shop_visits > 0.0f ? (log->shop_budget_hits / log->shop_visits) : 0.0f);
    dict_set(out, "rew_kill", log->rew_kill);
    dict_set(out, "rew_wave", log->rew_wave);
    dict_set(out, "rew_death", log->rew_death);
    dict_set(out, "rew_buy", log->rew_buy);
    dict_set(out, "rew_upgrade", log->rew_upgrade);
    dict_set(out, "rew_shaping", log->rew_shaping);
    dict_set(out, "rew_gold", log->rew_gold);
    dict_set(out, "rw_total", log->rw_total);
    for (int i = 0; i < BT_RW_NTERMS; i++) dict_set(out, BT_RW_TERM_NAME[i], log->rw[i]);
}

void puf_vec_log_extra(Env* envs, int count, Dict* out) {
    if (!envs || count <= 0) return;
    BtCharStats* stats = envs->report;
    memset(stats, 0, sizeof(envs->report));
    double diff_perf_sum[BT_NDIFFICULTIES];
    double diff_n_sum[BT_NDIFFICULTIES];
    for (int d = 0; d < BT_NDIFFICULTIES; d++) {
        diff_perf_sum[d] = 0.0;
        diff_n_sum[d] = 0.0;
    }
    double total_n = 0.0;
    double snap_n = 0.0;
    double fresh_perf = 0.0;
    double snap_perf = 0.0;
    double fresh_ret = 0.0;
    double snap_ret = 0.0;
    double start_wave_sum = 0.0;
    double diff_level_sum = 0.0;
    double frames = 0, decisions = 0, completed = 0;
    double clamp_loss = 0.0, clamp_frac = 0.0;
    for (int i = 0; i < count; i++) {
        frames += envs[i].steps.frames;
        decisions += envs[i].steps.decisions;
        completed += envs[i].steps.completed_decisions;
        clamp_loss += (double)envs[i].steps.completed_clamp_loss;
        clamp_frac += (double)envs[i].steps.completed_clamp_frac;
        diff_level_sum += (double)envs[i].state.difficulty;
        float n = envs[i].log.n;
        if (n <= 0.0f) continue;
        float sn = envs[i].log.snapshot_starts;
        float fn = n - sn;
        float fp = envs[i].log.perf - envs[i].log.perf_snapshot;
        float fr = envs[i].log.episode_return - envs[i].log.episode_return_snapshot;
        total_n += (double)n;
        snap_n += (double)sn;
        fresh_perf += (double)fp;
        snap_perf += (double)envs[i].log.perf_snapshot;
        fresh_ret += (double)fr;
        snap_ret += (double)envs[i].log.episode_return_snapshot;
        start_wave_sum += (double)envs[i].log.start_wave;
        if (envs[i].roster.config.adaptive) {
            for (int c = 0; c < BT_NCHARACTERS; c++) {
                const BtCharStats* a = &envs[i].roster.stats[c];
                stats[c].episodes += a->episodes;
                stats[c].returns += a->returns;
                stats[c].wave1_n += a->wave1_n;
                stats[c].waves += a->waves;
            }
        } else {
            bt_roster_reduce_static(&envs[i].state, stats);
        }
        if (fn > 0.0f) {
            unsigned char d = envs[i].state.difficulty;
            if (d < BT_NDIFFICULTIES) {
                diff_perf_sum[d] += (double)fp;
                diff_n_sum[d] += (double)fn;
            }
        }
    }
    if (decisions > 0) dict_set(out, "frames_per_decision", frames / decisions);
    if (total_n > 0.0) {
        dict_set(out, "episode_length_decisions", completed / total_n);
        dict_set(out, "rw_clamp_loss", (float)(clamp_loss / total_n));
        dict_set(out, "rw_clamp_frac", (float)(clamp_frac / total_n));
        double fresh_n = total_n - snap_n;
        dict_set(out, "start_wave_mean", (float)(start_wave_sum / total_n));
        dict_set(out, "snapshot_starts", (float)snap_n);
        if (fresh_n > 0.0) {
            float pw1 = (float)(fresh_perf / fresh_n);
            dict_set(out, "perf", pw1);
            dict_set(out, "perf_wave1", pw1);
            dict_set(out, "episode_return_wave1", (float)(fresh_ret / fresh_n));
        } else {
            dict_set(out, "perf", 0.0f);
        }
        if (snap_n > 0.0) {
            dict_set(out, "perf_snapshot", (float)(snap_perf / snap_n));
            dict_set(out, "episode_return_snapshot", (float)(snap_ret / snap_n));
        }
    }
    bt_char_perf(out, stats);
    for (int d = 0; d < BT_NDIFFICULTIES; d++) {
        if (diff_n_sum[d] <= 0.0) continue;
        char key[32];
        snprintf(key, sizeof(key), "perf_d%d", d);
        dict_set(out, key, (float)(diff_perf_sum[d] / diff_n_sum[d]));
    }
    if (count > 0 && envs[0].curr_active) {
        dict_set(out, "curriculum_difficulty", (float)(diff_level_sum / (double)count));
    }
}

void puf_clear_chars(Env* envs, int count) {
    if (!envs || count <= 0) return;
    for (int i = 0; i < count; i++) {
        BtStepStats* stats = &envs[i].steps;
        stats->frames = stats->decisions = stats->completed_decisions = 0;
        stats->completed_clamp_loss = stats->completed_clamp_frac = 0.0f;
        if (envs->roster.config.adaptive)
            memset(envs[i].roster.stats, 0, sizeof(envs[i].roster.stats));
    }
}

void puf_write_chars(Env* envs, const char* path, long epoch, long steps) {
    bt_append_chars_csv(path, &envs->roster.config, envs->report, epoch, steps);
}

static inline void bt_cpu_curr_apply_targets(Env* envs, int count, int immediate_if_fresh) {
    for (int i = 0; i < count; i++) {
        unsigned char want = g_cpu_curr.state.env_diff[i];
        if (envs[i].state.difficulty == want) {
            envs[i].state.pending_difficulty = 0;
            continue;
        }
        unsigned short sw = envs[i].state.start_wave > 0 ? envs[i].state.start_wave : 1;
        int fresh = (envs[i].state.ticks == 0 && envs[i].state.log.n == 0.0f &&
                     envs[i].state.wave == sw);
        if (immediate_if_fresh && fresh) {
            envs[i].state.difficulty = want;
            envs[i].state.pending_difficulty = 0;
            if (envs[i].agents[0].observations != NULL) {
                puf_reset(&envs[i]);
            } else {
                bt_core_reset(&envs[i].state);
            }
        } else {
            envs[i].state.pending_difficulty = (unsigned char)(want + 1);
        }
    }
}

static inline int bt_cpu_curr_ensure_init(Env* envs, int count, int apply_initial) {
    if (envs == NULL || count <= 0 || !envs[0].curr_active) return 0;
    if (!g_cpu_curr.initialized || g_cpu_curr.owner_envs != envs ||
        g_cpu_curr.owner_gen != envs[0].curr_gen || g_cpu_curr.state.num_envs != count) {
        bt_cpu_curr_release_state();
        bt_curriculum_init(&g_cpu_curr.state, count, &envs[0].curr_cfg);
        g_cpu_curr.owner_envs = envs;
        g_cpu_curr.owner_gen = envs[0].curr_gen;
        g_cpu_curr.initialized = 1;
        if (apply_initial) {
            bt_cpu_curr_apply_targets(envs, count, 1);
        }
    }
    return 1;
}

void puf_on_step(Env* envs, int count, long global_step) {
    if (count <= 0 || envs == NULL) return;
    BtEnvRoster* cfg = &envs->roster.config;
    if (bt_roster_due(cfg, &envs->roster_window, global_step)) {
        BtCharStats inbox[BT_NCHARACTERS] = {0};
        for (int i = 0; i < count; i++) {
            for (int c = 0; c < BT_NCHARACTERS; c++) {
                inbox[c].waves += envs[i].roster.inbox[c].waves;
                inbox[c].wave1_n += envs[i].roster.inbox[c].wave1_n;
            }
            memset(envs[i].roster.inbox, 0, sizeof(inbox));
        }
        bt_roster_update(cfg, &envs->roster_window, inbox);
        for (int i = 1; i < count; i++) envs[i].roster.config = *cfg;
    }
    if (envs[0].state.rew.decay_steps != (bt_u64)0) {
        bt_u64 step = global_step > 0 ? (bt_u64)global_step : (bt_u64)0;
        for (int i = 0; i < count; i++) {
            bt_reward_set_train_step(&envs[i].state, step);
        }
    }
    if (!bt_cpu_curr_ensure_init(envs, count, 1)) return;

    double batch_perf[BT_NDIFFICULTIES] = {0.0};
    double batch_n[BT_NDIFFICULTIES] = {0.0};
    for (int i = 0; i < count; i++) {
        for (int d = 0; d < BT_NDIFFICULTIES; d++) {
            batch_perf[d] += envs[i].curr_inbox_perf[d];
            batch_n[d] += envs[i].curr_inbox_n[d];
            envs[i].curr_inbox_perf[d] = 0.0;
            envs[i].curr_inbox_n[d] = 0.0;
        }
        float cur_fn = envs[i].state.log.n - envs[i].state.log.snapshot_starts;
        float cur_fp = envs[i].state.log.perf - envs[i].state.log.perf_snapshot;
        if (cur_fn > envs[i].curr_seen_fn) {
            float dfn = cur_fn - envs[i].curr_seen_fn;
            float dfp = cur_fp - envs[i].curr_seen_fp;
            unsigned char d = envs[i].state.difficulty;
            if (envs[i].state.ep_start_wave <= 1 && d < BT_NDIFFICULTIES) {
                batch_perf[d] += (double)dfp;
                batch_n[d] += (double)dfn;
            }
        }
        envs[i].curr_seen_fn = cur_fn;
        envs[i].curr_seen_fp = cur_fp;
    }
    if (bt_curriculum_update(&g_cpu_curr.state, batch_perf, batch_n) > 0) {
        bt_cpu_curr_apply_targets(envs, count, 0);
    }
}

size_t puf_env_state_save(Env* envs, int count, void** out_buf) {
    *out_buf = NULL;
    if (envs == NULL || count <= 0) return 0;
    int has_curr = bt_cpu_curr_ensure_init(envs, count, 1);
    int has_roster = (envs[0].roster.config.dynamic != 0);
    int has_zones = (envs[0].zones.dynamic != 0);
    if (!has_curr && !has_roster && !has_zones) return 0;

    void* curr_buf = NULL;
    size_t curr_bytes = 0;
    if (has_curr) {
        curr_bytes = bt_curriculum_serialize(&g_cpu_curr.state, &curr_buf);
    }

    void* roster_buf = NULL;
    size_t roster_bytes = 0;
    if (has_roster) {
        BtCharStats inbox[BT_NCHARACTERS];
        memset(inbox, 0, sizeof(inbox));
        BtRosterDraw* draws = (BtRosterDraw*)malloc((size_t)count * sizeof(BtRosterDraw));
        if (draws == NULL) {
            fprintf(stderr, "brotato: failed to allocate CPU roster save buffer (%d envs)\n", count);
            exit(1);
        }
        for (int i = 0; i < count; i++) {
            draws[i] = envs[i].draw;
            for (int c = 0; c < BT_NCHARACTERS; c++) {
                inbox[c].episodes += envs[i].roster.inbox[c].episodes;
                inbox[c].returns += envs[i].roster.inbox[c].returns;
                inbox[c].wave1_n += envs[i].roster.inbox[c].wave1_n;
                inbox[c].waves += envs[i].roster.inbox[c].waves;
            }
        }
        roster_bytes = bt_roster_serialize(&envs[0].roster.config, &envs[0].roster_window,
                                           inbox, draws, count, &roster_buf);
        free(draws);
    }

    void* zones_buf = NULL;
    size_t zones_bytes = 0;
    if (has_zones) {
        BtZoneDraw* zdraws = (BtZoneDraw*)malloc((size_t)count * sizeof(BtZoneDraw));
        if (zdraws == NULL) {
            fprintf(stderr, "brotato: failed to allocate CPU zones save buffer (%d envs)\n", count);
            exit(1);
        }
        for (int i = 0; i < count; i++) {
            zdraws[i] = envs[i].zone_draw;
        }
        zones_bytes = bt_zones_serialize(&envs[0].zones, zdraws, count, &zones_buf);
        free(zdraws);
    }

    size_t total = bt_env_state_pack_ex(curr_buf, curr_bytes, roster_buf, roster_bytes,
                                        zones_buf, zones_bytes, out_buf);
    free(curr_buf);
    free(roster_buf);
    free(zones_buf);
    return total;
}

void puf_env_state_load(Env* envs, int count, const void* buf, size_t nbytes) {
    if (envs == NULL || count <= 0 || buf == NULL || nbytes == 0) return;
    int has_curr = bt_cpu_curr_ensure_init(envs, count, 0);
    int has_roster = (envs[0].roster.config.dynamic != 0);
    int has_zones = (envs[0].zones.dynamic != 0);
    if (!has_curr && !has_roster && !has_zones) return;

    BtEnvStateView view;
    if (!bt_env_state_unpack(buf, nbytes, &view)) {
        fprintf(stderr, "brotato: failed to unpack CPU env state (%zu bytes)\n", nbytes);
        exit(1);
    }

    int restored = 0;
    int dp_rank = envs[0].dp_rank;
    bt_u64 base_off = envs[0].seed_offset + (bt_u64)dp_rank * (bt_u64)count;
    if (has_curr && view.has_curriculum) {
        if (!bt_curriculum_deserialize(&g_cpu_curr.state, view.curr_buf, view.curr_bytes)) {
            fprintf(stderr, "brotato: failed to restore CPU curriculum state (%zu bytes)\n", view.curr_bytes);
            exit(1);
        }
        for (int i = 0; i < count; i++) {
            envs[i].state.difficulty = g_cpu_curr.state.env_diff[i];
            envs[i].state.pending_difficulty = 0;
            envs[i].curr_seen_fn = 0.0f;
            envs[i].curr_seen_fp = 0.0f;
            memset(envs[i].curr_inbox_perf, 0, sizeof(envs[i].curr_inbox_perf));
            memset(envs[i].curr_inbox_n, 0, sizeof(envs[i].curr_inbox_n));
        }
        restored = 1;
    }

    if (has_roster && view.has_roster) {
        BtRosterDraw* draws = (BtRosterDraw*)malloc((size_t)count * sizeof(BtRosterDraw));
        if (draws == NULL) {
            fprintf(stderr, "brotato: failed to allocate CPU roster restore buffer (%d envs)\n", count);
            exit(1);
        }
        if (!bt_roster_deserialize_ex(&envs[0].roster.config, &envs[0].roster_window,
                                      envs[0].roster.inbox, draws, count,
                                      view.roster_buf, view.roster_bytes, base_off)) {
            free(draws);
            fprintf(stderr, "brotato: failed to restore CPU roster state (%zu bytes)\n", view.roster_bytes);
            exit(1);
        }
        if (dp_rank > 0) {
            bt_roster_perturb_draws_for_dp_rank(draws, count, dp_rank, base_off);
        }
        for (int i = 0; i < count; i++) {
            if (i > 0) {
                envs[i].roster.config = envs[0].roster.config;
                memset(envs[i].roster.inbox, 0, sizeof(envs[i].roster.inbox));
            }
            envs[i].draw = draws[i];
        }
        free(draws);
        restored = 1;
    }

    if (has_zones) {
        if (view.has_zones) {
            BtZoneDraw* zdraws = (BtZoneDraw*)malloc((size_t)count * sizeof(BtZoneDraw));
            if (zdraws == NULL) {
                fprintf(stderr, "brotato: failed to allocate CPU zones restore buffer (%d envs)\n", count);
                exit(1);
            }
            if (!bt_zones_deserialize_ex(&envs[0].zones, zdraws, count,
                                         view.zones_buf, view.zones_bytes, base_off)) {
                free(zdraws);
                fprintf(stderr, "brotato: failed to restore CPU zones state (%zu bytes)\n", view.zones_bytes);
                exit(1);
            }
            if (dp_rank > 0) {
                bt_zones_perturb_draws_for_dp_rank(zdraws, count, dp_rank, base_off);
            }
            for (int i = 0; i < count; i++) {
                envs[i].zone_draw = zdraws[i];
            }
            free(zdraws);
            restored = 1;
        } else {
            /* Legacy single-zone .state without SEC_ZONES: seed fresh multi-zone draws gracefully. */
            for (int i = 0; i < count; i++) {
                bt_zone_seed_ex(&envs[i].zone_draw, (unsigned int)i, base_off);
            }
        }
    }

    if (restored) {
        for (int i = 0; i < count; i++) {
            if (envs[i].agents[0].observations != NULL) {
                puf_reset(&envs[i]);
            } else {
                if (envs[i].zones.dynamic) {
                    envs[i].state.zone = bt_zone_pick(&envs[i].zones, &envs[i].zone_draw);
                }
                bt_roster_reset(&envs[i].state, &envs[i].roster.config, &envs[i].draw);
            }
        }
    }
}

void puf_init(Env* env, Dict* kwargs) {
    env->num_agents = 1;
    env->client = NULL;
    env->agents[0].action_mask = NULL;
    env->agents[0].policy = 0;
    env->action_repeat = bt_action_repeat(kwargs);
    memset(&env->steps, 0, sizeof(env->steps));
    int shop_steps = (int)dict_get(kwargs, "shop_steps");
    int shop_action_budget = 0;
    {
        DictItem* it_budget = dict_find(kwargs, "shop_action_budget");
        if (it_budget != NULL && it_budget->value > 0.0)
            shop_action_budget = (int)it_budget->value;
    }
    int zone = (int)dict_get(kwargs, "zone");
    int dp_rank = bt_env_dp_rank(kwargs);
    bt_u64 seed_offset = bt_env_seed_offset(kwargs);
    env->dp_rank = dp_rank;
    env->seed_offset = seed_offset;
    /* Capture the env index before applying the rng==0 seed fallback so env i
     * deterministically maps to roster entry (i + base_off) % K (matching bt_gpu_init_kernel). */
    unsigned int env_idx = env->rng;
    bt_u64 eff_idx = (bt_u64)env_idx + seed_offset;
    memset(&env->roster, 0, sizeof(env->roster));
    memset(&env->roster_window, 0, sizeof(env->roster_window));
    memset(&env->zones, 0, sizeof(env->zones));
    memset(&env->zone_draw, 0, sizeof(env->zone_draw));
    bt_env_roster_resolve(kwargs, &env->roster.config);
    bt_zone_roster_resolve(kwargs, &env->zones);
    bt_roster_seed_ex(&env->draw, env_idx, seed_offset);
    int env_zone = zone;
    if (env->zones.dynamic) {
        bt_zone_seed_ex(&env->zone_draw, env_idx, seed_offset);
        env_zone = bt_zone_pick(&env->zones, &env->zone_draw);
    } else if (env->zones.count > 0) {
        env_zone = (int)env->zones.zones[0];
    }
    DictItem* it_unlock = dict_find(kwargs, "unlock_all");
    env->state.lock_default_items = it_unlock && it_unlock->value == 0;
    bt_roster_select(&env->state, &env->roster.config, &env->draw);
    /* Audio-RNG model, an OPTIONAL [env] key (dict_find, like `endless`):
     * default 1 keeps the legacy behaviour (the sim consumes the source's sound
     * draws); 0 selects the bridge's audiovisual neutralization, where the sound
     * queues/arrays are cleared and exactly those draws do not happen. */
    int audio_rng = 1;
    {
        DictItem* it_audio = dict_find(kwargs, "audio_rng");
        if (it_audio) audio_rng = (it_audio->value != 0.0) ? 1 : 0;
    }
    /* Particle-RNG model, same OPTIONAL [env] form: 1 (default) keeps the
     * source's CPUParticles2D draws, 0 selects the bridge's suppression. */
    int particles_rng = 1;
    {
        DictItem* it_part = dict_find(kwargs, "particles_rng");
        if (it_part) particles_rng = (it_part->value != 0.0) ? 1 : 0;
    }
    /* DebugService.invulnerable (run_data.gd:556), an OPTIONAL [env] key
     * (dict_find, like `endless`): default 0 keeps the normal player hurtbox; 1
     * disables it exactly as player.gd:114-115 does, so no contact/projectile
     * hit on the player is registered (see BtState.invulnerable). */
    int invulnerable = 0;
    {
        DictItem* it_inv = dict_find(kwargs, "invulnerable");
        if (it_inv) invulnerable = (it_inv->value != 0.0) ? 1 : 0;
    }
    /* Seed input: the harness (metal_env) writes env->rng before puf_init. Keep
     * the historical fallback exactly so env i matches the CPU trainer. */
    /* The game seed keeps the fallback below, which gives env 0 and env 1 the
     * same seed when eff_idx == 0; the snapshot-restore stream uses eff_idx so
     * every env derives its own RNG after a restore. */
    bt_u64 env_seed = (eff_idx == (bt_u64)0) ? (bt_u64)(1u + (unsigned int)env->tag) : eff_idx;
    env->rng = (unsigned int)env_seed;
    {
        BtSnapConfig snap_cfg;
        bt_snap_cfg_resolve(kwargs, &snap_cfg);
        bt_snap_env_rng_init(&env->snap_rng, eff_idx);
        env->snap_pool = bt_cpu_snap_pool_acquire(&snap_cfg, eff_idx);
    }
    bt_core_init_rng(&env->state, env_seed, env_zone, shop_steps, env->state.character, env->state.starting_weapon,
                 (unsigned char)audio_rng);
    env->state.shop_action_budget = shop_action_budget;
    env->state.shop_lock_toggle_cap = bt_shop_lock_toggle_cap(kwargs);
    /* Set after bt_core_init (whose arity stays unchanged); bt_core_reset
     * preserves it, and the prologue draws no particle randomness. */
    env->state.particles_rng = (unsigned char)(particles_rng ? 1 : 0);
    /* Same "after bt_core_init" placement and same reset-preserved contract as
     * particles_rng (bt_core_init defaults it to 0; bt_core_reset leaves it). */
    env->state.invulnerable = (unsigned char)(invulnerable ? 1 : 0);
    DictItem* order_hurts = dict_find(kwargs, "order_hurts");
    if (order_hurts) env->state.order_hurts = (unsigned char)(order_hurts->value != 0.0);
    /* ProgressData.is_evolution_active, an OPTIONAL [env] key: default 1 (both
     * DLCs active); 0 runs without the DLC 2 rules and draws. */
    {
        DictItem* it_evo = dict_find(kwargs, "evolution");
        env->state.evo_active = (unsigned char)((it_evo && it_evo->value == 0.0) ? 0 : 1);
    }
    /* Endless-mode run option (RunData.is_endless_run), an OPTIONAL [env] key
     * (dict_find, like unlock_all below): a config without `endless` stays
     * campaign. Set AFTER bt_core_init (which defaults it to 0); bt_core_reset
     * never clears it, so it persists across episodes. */
    {
        DictItem* it_endless = dict_find(kwargs, "endless");
        env->state.endless = (unsigned char)((it_endless && it_endless->value != 0.0) ? 1 : 0);
    }
    /* Starting wave (RunData.reset() `current_wave = DebugService.starting_wave`,
     * run_data.gd:549), an OPTIONAL [env] key like `endless`: a config without
     * `start_wave` keeps the bt_core_init default of 1 (the campaign boot), so an
     * ini that sets nothing is byte-identical.  Set AFTER bt_core_init;
     * bt_core_reset never clears it, so it persists across episodes. */
    {
        DictItem* it_start_wave = dict_find(kwargs, "start_wave");
        if (it_start_wave != NULL && it_start_wave->value >= 1.0) {
            env->state.start_wave = (unsigned short)it_start_wave->value;
        }
    }
    /* RunData.current_difficulty: resolved from [env] curriculum (auto),
     * [env] difficulties (env i -> i % K), or single [env] difficulty. */
    {
        BtDiffRoster diff_roster;
        BtCurriculumConfig curr_cfg;
        bt_diff_roster_resolve(kwargs, &diff_roster);
        bt_curriculum_cfg_resolve(kwargs, &curr_cfg);
        env->curr_cfg = curr_cfg;
        env->curr_gen = ++g_cpu_curr_gen_counter;
        env->curr_active = (curr_cfg.mode == BT_CURRICULUM_AUTO) ? 1 : 0;
        env->curr_seen_fn = 0.0f;
        env->curr_seen_fp = 0.0f;
        memset(env->curr_inbox_perf, 0, sizeof(env->curr_inbox_perf));
        memset(env->curr_inbox_n, 0, sizeof(env->curr_inbox_n));
        if (env->curr_active) {
            g_cpu_curr.ref_count++;
            env->state.difficulty = (unsigned char)curr_cfg.start_difficulty;
        } else {
            env->state.difficulty = diff_roster.diffs[(unsigned int)(eff_idx % (bt_u64)diff_roster.count)];
        }
        env->state.pending_difficulty = 0;
    }
    /* Loot pool unlock profile (progress_data.gd:884-895): the ini's
     * `unlock_all` defaults to 1 = fully unlocked (the guide's setup); a missing
     * key keeps the bt_core_init default, so an ini that sets nothing is
     * unchanged.  unlock_all = 0 models a fresh save. */
    if (it_unlock != NULL)
        env->state.lock_default_items = (unsigned char)((int)it_unlock->value ? 0 : 1);
    /* Optional potential-based shaping weights from the [env] ini section
     * (brotato_reward.h). Read AFTER bt_core_init: init must not clobber the
     * configured weights, and reset never touches them. */
    bt_reward_cfg_init(&env->state, kwargs);
    bt_reward_anchor_reset(&env->state);
    bt_core_observe(&env->state, env->agents[0].observations);
    /* Fail closed: a configuration whose very first state already lost work to an
     * implementation bound must not be trained on. */
    bt_capacity_require_clean(&env->state, "puf_init");
}

#endif /* !defined(__CUDA_ARCH__): CPU host wrapper (raylib renderer + Env plumbing) */
