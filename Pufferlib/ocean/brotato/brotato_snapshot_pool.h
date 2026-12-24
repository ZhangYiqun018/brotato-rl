/* Shared training snapshot-pool primitives for CPU (brotato.h) and CUDA (brotato.cu).
 * Both backends execute the exact same save gating, fixed-seed replacement,
 * character-matched slot selection, RNG reseed derivation, and episode stat reset. */
#pragma once

#include "brotato_state.h"

#define BT_SNAP_POOL_SEED           ((bt_u64)0x534E4150504F4F4Cull)
#define BT_SNAP_ENV_SEED_XOR        ((bt_u64)0x9E3779B97F4A7C15ull)
#define BT_SNAP_DEFAULT_MIN_WAVE    5
#define BT_SNAP_DEFAULT_MAX_WAVE    0
#define BT_SNAP_DEFAULT_START_PROB  0.5f
#define BT_SNAP_DEFAULT_EVERY_WAVES 2

typedef struct BtSnapConfig {
    int pool_size;
    int min_wave;
    int max_wave;
    float start_prob;
    int every_waves;
} BtSnapConfig;

typedef struct BtSnapPreserve {
    struct Log log;
    struct BtReward rew;
    bt_u64 seed;
    unsigned long long capacity_latch;
    float wave_ovr;
    unsigned short start_wave;
    int zone;
    int shop_steps;
    int shop_action_budget;
    unsigned char shop_lock_toggle_cap;
    unsigned char endless;
    unsigned char difficulty;
    unsigned char pending_difficulty;
    unsigned char audio_rng;
    unsigned char particles_rng;
    unsigned char invulnerable;
    unsigned char evo_active;
    unsigned char lock_default_items;
    unsigned char constant_projectile;
    unsigned char ban_mode;
} BtSnapPreserve;

BT_HD static inline void bt_snap_pool_rng_init(BT_DEVICE BtRng* r, bt_u64 base_off) {
    bt_rng_seed(r, BT_SNAP_POOL_SEED ^ base_off);
}

BT_HD static inline void bt_snap_env_rng_init(BT_DEVICE BtRng* r, bt_u64 env_seed) {
    bt_rng_seed(r, env_seed ^ BT_SNAP_ENV_SEED_XOR);
}

/* Pack character and difficulty into one 16-bit slot key so multi-difficulty
 * and curriculum runs never restore a snapshot from another danger level. */
BT_HD static inline unsigned short bt_snap_make_key(unsigned short character,
        unsigned char difficulty) {
    return (unsigned short)((character & 0x0FFFu) | (((unsigned short)difficulty & 0x000Fu) << 12));
}

/* Save only on fresh wave-1 episodes (ep_from_snapshot == 0) on the exact
 * transition into shop phase (phase != 1 -> phase == 1), preventing
 * restored episodes from bootstrapping the pool toward unreachable waves. */
BT_HD static inline int bt_snap_should_save(BT_DEVICE const BtState* s,
        int prev_phase, int min_wave, int max_wave, int every_waves) {
    if (s->done) return 0;
    if (s->ep_from_snapshot != 0) return 0;
    if (prev_phase == 1 || s->phase != 1) return 0;
    if (s->wave < min_wave) return 0;
    if (max_wave > 0 && s->wave > max_wave) return 0;
    if (s->snap_last_wave != 0 && (s->wave - (int)s->snap_last_wave) < every_waves)
        return 0;
    return 1;
}

BT_HD static inline int bt_snap_alloc_slot(int pool_size, BT_DEVICE int* count,
        BT_DEVICE BtRng* pool_rng) {
    if (pool_size <= 0) return -1;
    int cur = *count;
    if (cur < pool_size) {
        *count = cur + 1;
        return cur;
    }
    return (int)bt_rng_bounded(pool_rng, (unsigned int)pool_size);
}

BT_HD static inline int bt_snap_pick_slot(int count,
        BT_DEVICE const unsigned short* slot_char,
        unsigned short want_char, float start_prob,
        BT_DEVICE BtRng* env_snap_rng) {
    if (count <= 0 || start_prob <= 0.0f) return -1;
    float u = bt_rng_randf(env_snap_rng);
    if (!(u < start_prob)) return -1;
    int match_n = 0;
    for (int i = 0; i < count; i++) {
        if (slot_char[i] == want_char) match_n++;
    }
    if (match_n <= 0) return -1;
    int pick = (int)bt_rng_bounded(env_snap_rng, (unsigned int)match_n);
    if (match_n == count) return pick;
    int seen = 0;
    for (int i = 0; i < count; i++) {
        if (slot_char[i] == want_char) {
            if (seen == pick) return i;
            seen++;
        }
    }
    return -1;
}

BT_HD static inline void bt_snap_capture_preserve(BT_DEVICE const BtState* s,
        BtSnapPreserve* p) {
    p->log = s->log;
    p->rew = s->rew;
    p->seed = s->seed;
    p->capacity_latch = s->capacity_latch;
    p->wave_ovr = s->wave_ovr;
    p->start_wave = s->start_wave;
    p->zone = s->zone;
    p->shop_steps = s->shop_steps;
    p->shop_action_budget = s->shop_action_budget;
    p->shop_lock_toggle_cap = s->shop_lock_toggle_cap;
    p->endless = s->endless;
    p->difficulty = s->difficulty;
    p->pending_difficulty = s->pending_difficulty;
    p->audio_rng = s->audio_rng;
    p->particles_rng = s->particles_rng;
    p->invulnerable = s->invulnerable;
    p->evo_active = s->evo_active;
    p->lock_default_items = s->lock_default_items;
    p->constant_projectile = s->constant_projectile;
    p->ban_mode = s->ban_mode;
}

BT_HD static inline void bt_restore_run_config(BT_DEVICE BtState* s, const BtSnapPreserve* p) {
    s->log = p->log;
    s->rew = p->rew;
    s->seed = p->seed;
    s->capacity_latch |= p->capacity_latch;
    s->wave_ovr = p->wave_ovr;
    s->start_wave = p->start_wave;
    s->zone = p->zone;
    s->shop_steps = p->shop_steps;
    s->shop_action_budget = p->shop_action_budget;
    s->shop_lock_toggle_cap = p->shop_lock_toggle_cap;
    s->endless = p->endless;
    s->difficulty = p->difficulty;
    s->pending_difficulty = p->pending_difficulty;
    s->audio_rng = p->audio_rng;
    s->particles_rng = p->particles_rng;
    s->invulnerable = p->invulnerable;
    s->evo_active = p->evo_active;
    s->lock_default_items = p->lock_default_items;
    s->constant_projectile = p->constant_projectile;
    s->ban_mode = p->ban_mode;
}

BT_HD static inline void bt_snap_post_restore(BT_DEVICE BtState* s,
        const BtSnapPreserve* p, BT_DEVICE BtRng* env_snap_rng) {
    /* Multi-zone training preserves the snapshot's own zone (map/elites/bosses). */
    int snap_zone = s->zone;
    bt_restore_run_config(s, p);
    s->zone = snap_zone;
    /* Derive independent seeds for both streams from this env's own RNG so
     * repeated reuse of the same snapshot produces distinct trajectories. */
    bt_u64 rng_lo = (bt_u64)bt_rng_next(env_snap_rng);
    bt_u64 rng_hi = (bt_u64)bt_rng_next(env_snap_rng);
    bt_u64 util_lo = (bt_u64)bt_rng_next(env_snap_rng);
    bt_u64 util_hi = (bt_u64)bt_rng_next(env_snap_rng);
    bt_rng_seed(&s->rng, (rng_hi << 32) | rng_lo);
    bt_rng_seed(&s->utils_rng, (util_hi << 32) | util_lo);
    s->rng_ready = 1;

    s->episode_return = 0.0f;
    s->dmg_taken = 0.0f;
    s->ticks = 0;
    s->kills = 0;
    s->waves_cleared = 0;
    s->done = 0;
    s->won = 0;
    s->cleared_game = 0;
    s->pr_dropped = 0;
    s->entity_truncations = s->elite_slot_warnings = 0;
    s->projectile_truncations = s->enemy_queue_wraps = s->summon_queue_wraps = 0;
    s->endless_max_wave = s->endless ? s->wave : 0;
    for (int d = 0; d < 4; d++) s->draw_site[d] = 0u;

    unsigned short w = (unsigned short)(s->wave > 0 ? s->wave : 1);
    s->ep_start_wave = w;
    s->snap_last_wave = w;
    s->ep_from_snapshot = 1;
    s->shop_actions_used = 0;
    s->ep_shop_actions = 0;
    s->ep_shop_visits = (s->phase == 1) ? 1 : 0;
    s->ep_shop_budget_hits = 0;
    s->ep_rew_kill = 0.0f;
    s->ep_rew_wave = 0.0f;
    s->ep_rew_death = 0.0f;
    s->ep_rew_buy = 0.0f;
    s->ep_rew_upgrade = 0.0f;
    s->ep_rew_shaping = 0.0f;
    s->ep_rew_gold = 0.0f;
    s->pending_wave_rew = 0.0f;
    bt_reward_anchor_reset(s);
}

#if !defined(__CUDA_ARCH__)

static inline void bt_snap_cfg_resolve(Dict* kwargs, BtSnapConfig* out) {
    out->pool_size = 0;
    out->min_wave = BT_SNAP_DEFAULT_MIN_WAVE;
    out->max_wave = BT_SNAP_DEFAULT_MAX_WAVE;
    out->start_prob = BT_SNAP_DEFAULT_START_PROB;
    out->every_waves = BT_SNAP_DEFAULT_EVERY_WAVES;
    if (kwargs == NULL) return;

    DictItem* it = dict_find(kwargs, "snapshot_pool_size");
    if (it != NULL) out->pool_size = (int)it->value;
    if (out->pool_size < 0) out->pool_size = 0;

    it = dict_find(kwargs, "snapshot_min_wave");
    if (it != NULL) out->min_wave = (int)it->value;
    if (out->min_wave < 1) out->min_wave = 1;

    it = dict_find(kwargs, "snapshot_max_wave");
    if (it != NULL) out->max_wave = (int)it->value;
    if (out->max_wave < 0) out->max_wave = 0;

    it = dict_find(kwargs, "snapshot_start_prob");
    if (it != NULL) out->start_prob = (float)it->value;
    if (out->start_prob < 0.0f) out->start_prob = 0.0f;
    if (out->start_prob > 1.0f) out->start_prob = 1.0f;

    it = dict_find(kwargs, "snapshot_every_waves");
    if (it != NULL) out->every_waves = (int)it->value;
    if (out->every_waves < 1) out->every_waves = 1;
}

#endif /* !defined(__CUDA_ARCH__) */
