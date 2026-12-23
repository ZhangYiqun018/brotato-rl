/* tests/test_brotato_snapshot_pool.cpp
 *
 * Integration tests for training start-state snapshot pool (F3):
 *   1. INI configuration resolution and boundary clamping (default pool_size=0 off).
 *   2. Disabled mode (snapshot_pool_size=0): bit-exact parity with unconfigured run.
 *   3. Save timing (shop entry only), snapshot_min_wave gate, and snapshot_every_waves throttle.
 *   4. Fixed-seed random replacement when pool is full (deterministic across runs).
 *   5. Restore parity (all non-RNG/non-stat BtState fields bit-exact via BT_FIELDS),
 *      RNG reseed on reuse (same env twice & cross env), episode stat reset,
 *      preserved env log/rew/seed, start_prob=0/1 boundaries, and multi-character matching.
 *   6. Grouped logging: env/start_wave_mean, env/snapshot_starts, perf/perf_wave1 vs
 *      perf_snapshot separation, all-snapshot fallback without polluting perf, and perf_<char>.
 *
 * Build and run:
 *     c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib -o build/test_brotato_snapshot_pool tests/test_brotato_snapshot_pool.cpp -lm
 *     ./build/test_brotato_snapshot_pool
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ini.h"
#include "brotato.h"

typedef struct {
    const char* name;
    size_t off;
    size_t size;
} BtField;

#include "brotato_state_fields.inc"

static int g_checks = 0;
static int g_failures = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) {
        g_failures++;
        std::printf("  FAIL: %s\n", msg);
    }
}

static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(std::fabs(got - want) <= tol)) {
        g_failures++;
        std::printf("  FAIL: %s (got %.6f want %.6f tol %g)\n", msg, got, want, tol);
    }
}

static Env g_envs[8];
static BtState g_snap_copy_a;
static float g_obs[8][OBS_SIZE];
static float g_act[8][NUM_ATNS];
static float g_rew[8][1];
static float g_term[8][1];
static unsigned char g_mask[8][BT_ACTIONS];

static void bind_and_init(int idx, Dict* kwargs, unsigned int seed_idx) {
    std::memset(&g_envs[idx], 0, sizeof(Env));
    g_envs[idx].rng = seed_idx;
    g_envs[idx].agents[0].observations = g_obs[idx];
    g_envs[idx].agents[0].actions = g_act[idx];
    g_envs[idx].agents[0].rewards = g_rew[idx];
    g_envs[idx].agents[0].terminals = g_term[idx];
    g_envs[idx].agents[0].action_mask = g_mask[idx];
    puf_init(&g_envs[idx], kwargs);
    g_envs[idx].agents[0].action_mask = g_mask[idx];
}

static int step_one(int idx, int action) {
    g_act[idx][0] = (float)action;
    g_rew[idx][0] = 0.0f;
    g_term[idx][0] = 0.0f;
    puf_step(&g_envs[idx]);
    return g_term[idx][0] != 0.0f ? 1 : 0;
}

/* Advance an invulnerable short-wave env until it enters the shop of `target_wave`
 * (phase == 1 && wave == target_wave). Handles crates/level-ups and presses GO on earlier shops. */
static int advance_to_shop_wave(int idx, int target_wave, int max_steps) {
    BtState* s = &g_envs[idx].state;
    for (int step = 0; step < max_steps; step++) {
        if (s->phase == 1 && s->wave == target_wave && !s->shop_go_pending) return 1;
        int act = BT_ACT_HOLD;
        if (s->phase == 2) {
            act = (s->crate_kind != BT_SHOP_NONE) ? BT_ACT_CRATE_TAKE : 0;
        } else if (s->phase == 1) {
            act = BT_ACT_SKIP;
        }
        step_one(idx, act);
    }
    return 0;
}

static int is_allowed_restore_diff_field(const char* name) {
    static const char* const ALLOWED[] = {
        "log", "rng", "utils_rng", "seed", "rew",
        "ticks", "kills", "waves_cleared", "done", "won", "cleared_game",
        "episode_return", "dmg_taken", "endless_max_wave", "pr_dropped",
        "entity_truncations", "elite_slot_warnings", "projectile_truncations",
        "enemy_queue_wraps", "summon_queue_wraps",
        "draw_site", "ep_start_wave", "snap_last_wave", "ep_from_snapshot",
        "shop_actions_used", "ep_shop_actions", "ep_shop_visits", "ep_shop_budget_hits",
        "ep_rew_kill", "ep_rew_wave", "ep_rew_death",
        "ep_rew_buy", "ep_rew_upgrade", "ep_rew_shaping",
        "ep_rew_gold", "pending_wave_rew"
    };
    const size_t n = sizeof(ALLOWED) / sizeof(ALLOWED[0]);
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(name, ALLOWED[i]) == 0) return 1;
    }
    return 0;
}

static std::string compare_state_fields(const BtState& a, const BtState& b, int skip_restore_volatile) {
    const unsigned char* pa = (const unsigned char*)&a;
    const unsigned char* pb = (const unsigned char*)&b;
    for (size_t i = 0; i < BT_NFIELDS; i++) {
        const BtField& f = BT_FIELDS[i];
        if (skip_restore_volatile && is_allowed_restore_diff_field(f.name)) continue;
        if (std::memcmp(pa + f.off, pb + f.off, f.size) != 0) {
            return std::string(f.name);
        }
    }
    return std::string();
}

int main(void) {
    std::setbuf(stdout, NULL);

    std::printf("[1] config defaults and boundary clamping\n");
    {
        Ini ini = {0};
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 0, NULL);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        BtSnapConfig cfg;
        bt_snap_cfg_resolve(ek, &cfg);
        check(cfg.pool_size == 0, "default snapshot_pool_size == 0 (off)");
        check(cfg.min_wave == 5, "default snapshot_min_wave == 5");
        check(cfg.max_wave == 0, "default snapshot_max_wave == 0 (unlimited)");
        check_near(cfg.start_prob, 0.5f, 1e-6f, "default snapshot_start_prob == 0.5");
        check(cfg.every_waves == 2, "default snapshot_every_waves == 2");
        puf_ini_free(&ini);

        Dict custom = {0};
        dict_set(&custom, "snapshot_pool_size", -10.0);
        dict_set(&custom, "snapshot_min_wave", 0.0);
        dict_set(&custom, "snapshot_max_wave", -5.0);
        dict_set(&custom, "snapshot_start_prob", 2.5);
        dict_set(&custom, "snapshot_every_waves", -3.0);
        bt_snap_cfg_resolve(&custom, &cfg);
        check(cfg.pool_size == 0, "negative snapshot_pool_size clamps to 0");
        check(cfg.min_wave == 1, "snapshot_min_wave < 1 clamps to 1");
        check(cfg.max_wave == 0, "negative snapshot_max_wave clamps to 0");
        check_near(cfg.start_prob, 1.0f, 1e-6f, "snapshot_start_prob > 1 clamps to 1");
        check(cfg.every_waves == 1, "snapshot_every_waves < 1 clamps to 1");

        dict_set(&custom, "snapshot_pool_size", 32.0);
        dict_set(&custom, "snapshot_min_wave", 7.0);
        dict_set(&custom, "snapshot_max_wave", 15.0);
        dict_set(&custom, "snapshot_start_prob", -0.5);
        dict_set(&custom, "snapshot_every_waves", 4.0);
        bt_snap_cfg_resolve(&custom, &cfg);
        check(cfg.pool_size == 32 && cfg.min_wave == 7 && cfg.max_wave == 15 && cfg.every_waves == 4,
              "explicit positive snapshot parameters resolve accurately");
        check_near(cfg.start_prob, 0.0f, 1e-6f, "negative snapshot_start_prob clamps to 0");
        dict_clear(&custom);
    }

    std::printf("[2] disabled mode (snapshot_pool_size=0) is bit-exact with bare core\n");
    {
        Ini ini = {0};
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 0, NULL);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        bind_and_init(0, ek, 7u);
        bind_and_init(1, ek, 7u);
        check(g_envs[0].snap_pool == NULL && g_envs[1].snap_pool == NULL,
              "pool_size=0 allocates no snapshot pool");
        check(g_cpu_snap_pool.states == NULL && g_cpu_snap_pool.ref_count == 0,
              "global CPU snapshot pool stays unallocated when disabled");

        /* Step env 0 through puf_step and env 1 through direct bt_core_step. */
        int same_obs = 1, same_rew = 1, same_term = 1;
        for (int t = 0; t < 400; t++) {
            int act = t % BT_ACTIONS;
            step_one(0, act);
            bt_core_step(&g_envs[1].state, act, g_obs[1], &g_rew[1][0], &g_term[1][0]);
            if (std::memcmp(g_obs[0], g_obs[1], sizeof(g_obs[0])) != 0) same_obs = 0;
            if (std::memcmp(&g_rew[0][0], &g_rew[1][0], sizeof(float)) != 0) same_rew = 0;
            if (std::memcmp(&g_term[0][0], &g_term[1][0], sizeof(float)) != 0) same_term = 0;
        }
        check(same_obs && same_rew && same_term,
              "pool_size=0 obs/reward/terminal are bit-exact with bt_core_step");
        std::string diff = compare_state_fields(g_envs[0].state, g_envs[1].state, 0);
        check(diff.empty(), "pool_size=0 full BtState is bit-exact with bt_core_step");
        puf_close(&g_envs[0]);
        puf_close(&g_envs[1]);
        puf_ini_free(&ini);
    }

    std::printf("[3] save timing (shop entry), min_wave gate, and every_waves throttle\n");
    {
        Ini ini = {0};
        char a1[] = "--env.snapshot_pool_size=8";
        char a2[] = "--env.snapshot_min_wave=3";
        char a3[] = "--env.snapshot_start_prob=0.0";
        char a4[] = "--env.snapshot_every_waves=2";
        char a5[] = "--env.invulnerable=1";
        char* argv[] = { a1, a2, a3, a4, a5 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 5, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        bind_and_init(0, ek, 11u);
        g_envs[0].state.wave_ovr = 0.2f;
        puf_reset(&g_envs[0]);
        check(g_envs[0].snap_pool != NULL && g_envs[0].snap_pool->count == 0,
              "pool starts empty after init/reset");

        /* Wave 1 and wave 2 shops are below min_wave=3 -> must not save. */
        check(advance_to_shop_wave(0, 1, 500), "reached wave 1 shop");
        check(g_envs[0].snap_pool->count == 0, "wave 1 < min_wave=3 does not save");
        check(advance_to_shop_wave(0, 2, 500), "reached wave 2 shop");
        check(g_envs[0].snap_pool->count == 0, "wave 2 < min_wave=3 does not save");

        /* Wave 3 shop reaches min_wave=3 -> saves once on shop entry. */
        check(advance_to_shop_wave(0, 3, 500), "reached wave 3 shop");
        check(g_envs[0].snap_pool->count == 1, "wave 3 shop entry saves first snapshot");
        check(g_envs[0].snap_pool->states[0].wave == 3 && g_envs[0].snap_pool->states[0].phase == 1,
              "saved snapshot 0 is at wave 3 shop phase");

        /* Staying inside wave 3 shop (reroll/hold) must NOT re-save. */
        step_one(0, BT_ACT_HOLD);
        step_one(0, BT_ACT_REROLL);
        check(g_envs[0].snap_pool->count == 1, "actions inside same shop do not duplicate save");

        /* Wave 4 shop: delta = 4 - 3 = 1 < every_waves=2 -> throttled. */
        check(advance_to_shop_wave(0, 4, 500), "reached wave 4 shop");
        check(g_envs[0].snap_pool->count == 1, "wave 4 throttled by snapshot_every_waves=2");

        /* Wave 5 shop: delta = 5 - 3 = 2 >= every_waves=2 -> saves second snapshot. */
        check(advance_to_shop_wave(0, 5, 500), "reached wave 5 shop");
        check(g_envs[0].snap_pool->count == 2, "wave 5 saves second snapshot (delta == every_waves)");
        check(g_envs[0].snap_pool->states[1].wave == 5 && g_envs[0].snap_pool->states[1].phase == 1,
              "saved snapshot 1 is at wave 5 shop phase");

        puf_close(&g_envs[0]);
        check(g_cpu_snap_pool.states == NULL && g_cpu_snap_pool.ref_count == 0,
              "closing last env releases CPU snapshot pool memory");
        puf_ini_free(&ini);
    }

    std::printf("[4] full-pool fixed-seed deterministic random replacement\n");
    {
        int waves_run_a[3] = {0, 0, 0};
        int waves_run_b[3] = {0, 0, 0};
        for (int run = 0; run < 2; run++) {
            Ini ini = {0};
            char a1[] = "--env.snapshot_pool_size=3";
            char a2[] = "--env.snapshot_min_wave=1";
            char a3[] = "--env.snapshot_start_prob=0.0";
            char a4[] = "--env.snapshot_every_waves=1";
            char a5[] = "--env.invulnerable=1";
            char* argv[] = { a1, a2, a3, a4, a5 };
            puf_ini_load_env_with_config(&ini, "brotato", NULL, 5, argv);
            Dict* ek = puf_ini_section(&ini, "env", 0);
            bind_and_init(0, ek, 19u);
            g_envs[0].state.wave_ovr = 0.2f;
            puf_reset(&g_envs[0]);

            check(advance_to_shop_wave(0, 6, 3000), "advanced through wave 6 shop");
            check(g_envs[0].snap_pool->count == 3, "pool count caps at snapshot_pool_size=3");
            int has_gt3 = 0;
            for (int k = 0; k < 3; k++) {
                int w = g_envs[0].snap_pool->states[k].wave;
                if (w > 3) has_gt3 = 1;
                if (run == 0) waves_run_a[k] = w;
                else waves_run_b[k] = w;
            }
            check(has_gt3, "full pool replaced at least one earlier slot with wave > 3");
            puf_close(&g_envs[0]);
            puf_ini_free(&ini);
        }
        check(waves_run_a[0] == waves_run_b[0] &&
              waves_run_a[1] == waves_run_b[1] &&
              waves_run_a[2] == waves_run_b[2],
              "full-pool replacement slot sequence is deterministic from fixed pool seed");
    }

    std::printf("[5] restore state parity, RNG reseed, stat reset, preserve fields, multi-char\n");
    {
        Ini ini = {0};
        char a1[] = "--env.snapshot_pool_size=4";
        char a2[] = "--env.snapshot_min_wave=3";
        char a3[] = "--env.snapshot_start_prob=1.0";
        char a4[] = "--env.snapshot_every_waves=2";
        char a5[] = "--env.invulnerable=1";
        char* argv[] = { a1, a2, a3, a4, a5 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 5, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        bind_and_init(0, ek, 1u);
        bind_and_init(1, ek, 2u);
        bind_and_init(2, ek, 3u);
        for (int i = 0; i < 3; i++) {
            g_envs[i].state.wave_ovr = 0.2f;
            puf_reset(&g_envs[i]);
        }

        /* Advance env 0 to wave 3 shop so slot 0 holds a real wave-3 Demon shop state. */
        check(advance_to_shop_wave(0, 3, 1500), "env 0 reached wave 3 shop");
        check(g_envs[0].snap_pool->count == 1, "pool holds 1 snapshot from env 0");
        g_snap_copy_a = g_envs[0].snap_pool->states[0];
        /* Give env 1 custom persistent log and decayed reward scale before restoring. */
        g_envs[1].state.log.perf = 42.0f;
        g_envs[1].state.log.n = 7.0f;
        g_envs[1].state.rew.decay_mult = 0.25f;
        bt_u64 env1_seed = g_envs[1].state.seed;

        /* Reset env 1 and env 2 -> both must load slot 0 (start_prob=1.0). */
        puf_reset(&g_envs[1]);
        puf_reset(&g_envs[2]);

        std::string diff1 = compare_state_fields(g_snap_copy_a, g_envs[1].state, 1);
        check(diff1.empty(), "restored env 1 matches saved snapshot bit-for-bit on all game fields");
        if (!diff1.empty()) std::printf("    first diff field: %s\n", diff1.c_str());

        /* Episode stats must be zeroed; persistent env fields must survive. */
        check(g_envs[1].state.episode_return == 0.0f && g_envs[1].state.dmg_taken == 0.0f &&
              g_envs[1].state.ticks == 0 && g_envs[1].state.kills == 0 &&
              g_envs[1].state.waves_cleared == 0 && g_envs[1].state.done == 0,
              "restored env 1 episode stats are zeroed");
        check(g_envs[1].state.ep_from_snapshot == 1 && g_envs[1].state.ep_start_wave == 3 &&
              g_envs[1].state.snap_last_wave == 3,
              "restored env 1 records ep_from_snapshot=1, ep_start_wave=3, snap_last_wave=3");
        check(g_envs[1].state.log.perf == 42.0f && g_envs[1].state.log.n == 7.0f,
              "restore preserves env 1 accumulated Log");
        check_near(g_envs[1].state.rew.decay_mult, 0.25f, 1e-6f,
                   "restore preserves env 1 rew.decay_mult");
        check(g_envs[1].state.seed == env1_seed, "restore preserves env 1 base seed");

        /* RNG must be reseeded: different from snapshot, different across envs, different on re-reuse. */
        check(g_envs[1].state.rng.state != g_snap_copy_a.rng.state &&
              g_envs[1].state.utils_rng.state != g_snap_copy_a.utils_rng.state,
              "restored env 1 RNG streams differ from saved snapshot RNG");
        check(g_envs[1].state.rng.state != g_envs[2].state.rng.state &&
              g_envs[1].state.utils_rng.state != g_envs[2].state.utils_rng.state,
              "env 1 and env 2 loading same snapshot derive distinct RNG streams");

        /* Stepping restored env 1 in its shop must NOT immediately re-save it. */
        step_one(1, BT_ACT_HOLD);
        check(g_envs[1].snap_pool->count == 1, "restored shop state does not immediately re-save");

        /* Re-resetting env 1 loads the same snapshot again with a fresh RNG state. */
        bt_u64 rng_first = g_envs[1].state.rng.state;
        bt_u64 util_first = g_envs[1].state.utils_rng.state;
        puf_reset(&g_envs[1]);
        check(g_envs[1].state.rng.state != rng_first && g_envs[1].state.utils_rng.state != util_first,
              "repeated reuse of same snapshot by same env derives a fresh RNG state");

        /* Continuing from restored snapshot into next wave combat diverges between env 1 and env 2. */
        g_envs[1].state.wave_ovr = 10.0f;
        g_envs[2].state.wave_ovr = 10.0f;
        step_one(1, BT_ACT_SKIP);
        step_one(2, BT_ACT_SKIP);
        for (int t = 0; t < 180; t++) {
            step_one(1, BT_ACT_HOLD);
            step_one(2, BT_ACT_HOLD);
        }
        check(g_envs[1].state.wave == 4 && g_envs[2].state.wave == 4,
              "restored envs advance cleanly from wave 3 shop into wave 4 combat");
        check(std::memcmp(g_obs[1], g_obs[2], sizeof(g_obs[1])) != 0,
              "reseeded envs produce divergent trajectories from identical snapshot");

        /* Episode-end auto-reset inside puf_step must also restore from pool and refresh obs/mask. */
        g_envs[1].state.invulnerable = 0;
        g_envs[1].state.hp = 0.0f;
        g_envs[1].state.done = 0;
        int ended = 0;
        for (int t = 0; t < 200 && !ended; t++) {
            ended = step_one(1, BT_ACT_HOLD);
        }
        check(ended == 1, "vulnerable env reached terminal inside puf_step");
        check(g_envs[1].state.ep_from_snapshot == 1 && g_envs[1].state.wave == 3 &&
              g_envs[1].state.phase == 1,
              "auto-reset inside puf_step restored wave-3 shop snapshot");
        check(g_mask[1][BT_ACT_SKIP] == 1 && g_mask[1][5] == 0 && g_mask[1][6] == 0 && g_mask[1][7] == 0,
              "auto-reset refreshed action_mask for restored shop phase");
        check_near(g_obs[1][7], 1.0f, 1e-6f, "auto-reset refreshed observation phase to shop (1.0)");

        puf_close(&g_envs[0]);
        puf_close(&g_envs[1]);
        puf_close(&g_envs[2]);
        puf_ini_free(&ini);

        /* Multi-character isolation: Bull env must not load a Demon snapshot. */
        Ini ini_mc = {0};
        char m1[] = "--env.characters=demon,bull";
        char m2[] = "--env.snapshot_pool_size=4";
        char m3[] = "--env.snapshot_min_wave=2";
        char m4[] = "--env.snapshot_start_prob=1.0";
        char m5[] = "--env.snapshot_every_waves=1";
        char m6[] = "--env.invulnerable=1";
        char* argv_mc[] = { m1, m2, m3, m4, m5, m6 };
        puf_ini_load_env_with_config(&ini_mc, "brotato", NULL, 6, argv_mc);
        Dict* ek_mc = puf_ini_section(&ini_mc, "env", 0);
        bind_and_init(0, ek_mc, 0u);   /* demon */
        bind_and_init(1, ek_mc, 1u);   /* bull */
        check(g_envs[0].snap_rng.state != g_envs[1].snap_rng.state,
              "environment indices 0 and 1 use independent snapshot streams");
        g_envs[0].state.wave_ovr = 0.2f;
        puf_reset(&g_envs[0]);
        check(advance_to_shop_wave(0, 2, 1000), "demon env 0 reached wave 2 shop");
        check(g_envs[0].snap_pool->count == 1, "pool holds only Demon snapshot");
        puf_reset(&g_envs[1]);
        check(g_envs[1].state.character == BT_CHARACTER_BULL &&
              g_envs[1].state.ep_from_snapshot == 0 &&
              g_envs[1].state.wave == 1,
              "Bull env skips Demon-only snapshot pool and starts fresh at wave 1");
        puf_close(&g_envs[0]);
        puf_close(&g_envs[1]);
        puf_ini_free(&ini_mc);
    }

    std::printf("[6] grouped logging: perf and episode_return separation (fresh vs snapshot)\n");
    {
        Ini ini = {0};
        char c1[] = "--env.characters=demon,bull";
        char* argv[] = { c1 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 1, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        for (int i = 0; i < 4; i++) bind_and_init(i, ek, (unsigned int)i);

        /* Env 0 (demon): one wave-1 run reaching wave 4 (ret=20), plus one wave-8 snapshot run reaching wave 12 (ret=90). */
        g_envs[0].state.ep_start_wave = 1; g_envs[0].state.ep_from_snapshot = 0; g_envs[0].state.wave = 4;
        g_envs[0].state.episode_return = 20.0f;
        bt_core_add_log(&g_envs[0].state);
        g_envs[0].state.ep_start_wave = 8; g_envs[0].state.ep_from_snapshot = 1; g_envs[0].state.wave = 12;
        g_envs[0].state.episode_return = 90.0f;
        bt_core_add_log(&g_envs[0].state);

        /* Env 2 (demon): one wave-1 run reaching wave 6 (ret=35). */
        g_envs[2].state.ep_start_wave = 1; g_envs[2].state.ep_from_snapshot = 0; g_envs[2].state.wave = 6;
        g_envs[2].state.episode_return = 35.0f;
        bt_core_add_log(&g_envs[2].state);

        /* Env 1 (bull): one wave-10 snapshot run reaching wave 14 (ret=110). */
        g_envs[1].state.ep_start_wave = 10; g_envs[1].state.ep_from_snapshot = 1; g_envs[1].state.wave = 14;
        g_envs[1].state.episode_return = 110.0f;
        bt_core_add_log(&g_envs[1].state);

        /* Env 3 (bull): one wave-1 run reaching wave 8 (ret=50). */
        g_envs[3].state.ep_start_wave = 1; g_envs[3].state.ep_from_snapshot = 0; g_envs[3].state.wave = 8;
        g_envs[3].state.episode_return = 50.0f;
        bt_core_add_log(&g_envs[3].state);

        /* Expected across 5 finished episodes:
         *   start_wave_mean = (1 + 8 + 1 + 10 + 1) / 5 = 4.2
         *   snapshot_starts = 2
         *   perf == perf_wave1 = (4 + 6 + 8) / 3 = 6.0 (unpolluted by snapshot starts!)
         *   perf_snapshot = (12 + 14) / 2 = 13.0
         *   episode_return_wave1 = (20 + 35 + 50) / 3 = 35.0
         *   episode_return_snapshot = (90 + 110) / 2 = 100.0
         *   episode_return (overall) = (20 + 90 + 35 + 110 + 50) / 5 = 61.0
         *   perf_demon = (4 + 6) / 2 = 5.0 (only demon wave-1 episodes)
         *   perf_bull = 8 / 1 = 8.0 (only bull wave-1 episode) */
        Dict extra = {0};
        puf_vec_log_extra(g_envs, 4, &extra);
        check_near((float)dict_get(&extra, "start_wave_mean"), 4.2f, 1e-5f, "start_wave_mean == 4.2");
        check_near((float)dict_get(&extra, "snapshot_starts"), 2.0f, 1e-5f, "snapshot_starts == 2");
        check_near((float)dict_get(&extra, "perf"), 6.0f, 1e-5f, "perf == perf_wave1 == 6.0");
        check_near((float)dict_get(&extra, "perf_wave1"), 6.0f, 1e-5f, "perf_wave1 == 6.0");
        check_near((float)dict_get(&extra, "perf_snapshot"), 13.0f, 1e-5f, "perf_snapshot == 13.0");
        check_near((float)dict_get(&extra, "episode_return_wave1"), 35.0f, 1e-5f, "episode_return_wave1 == 35.0");
        check_near((float)dict_get(&extra, "episode_return_snapshot"), 100.0f, 1e-5f, "episode_return_snapshot == 100.0");
        check_near((float)dict_get(&extra, "perf_demon"), 5.0f, 1e-5f, "perf_demon == 5.0 (unpolluted)");
        check_near((float)dict_get(&extra, "perf_bull"), 8.0f, 1e-5f, "perf_bull == 8.0 (unpolluted)");
        dict_clear(&extra);

        /* Also verify single-Log puf_log normalization matches (like vec_log / puffercpu). */
        Log agg = {0};
        float* acc = (float*)&agg;
        const int nf = (int)(sizeof(Log) / sizeof(float));
        for (int i = 0; i < 4; i++) {
            const float* src = (const float*)&g_envs[i].log;
            for (int j = 0; j < nf; j++) acc[j] += src[j];
        }
        float total_n = agg.n;
        for (int j = 0; j < nf; j++) acc[j] /= total_n;
        Dict single = {0};
        puf_log(&agg, &single);
        check_near((float)dict_get(&single, "perf"), 6.0f, 1e-5f, "puf_log normalized perf == 6.0");
        check_near((float)dict_get(&single, "perf_wave1"), 6.0f, 1e-5f, "puf_log perf_wave1 == 6.0");
        check_near((float)dict_get(&single, "perf_snapshot"), 13.0f, 1e-5f, "puf_log perf_snapshot == 13.0");
        check_near((float)dict_get(&single, "episode_return"), 61.0f, 1e-5f, "puf_log overall episode_return == 61.0");
        check_near((float)dict_get(&single, "episode_return_wave1"), 35.0f, 1e-5f, "puf_log episode_return_wave1 == 35.0");
        check_near((float)dict_get(&single, "episode_return_snapshot"), 100.0f, 1e-5f, "puf_log episode_return_snapshot == 100.0");
        check_near((float)dict_get(&single, "start_wave_mean"), 4.2f, 1e-5f, "puf_log start_wave_mean == 4.2");
        dict_clear(&single);

        /* All-snapshot batch must NOT report snapshot wave/return as wave-1 metrics. */
        std::memset(&g_envs[0].log, 0, sizeof(Log));
        g_envs[0].state.ep_start_wave = 9; g_envs[0].state.ep_from_snapshot = 1; g_envs[0].state.wave = 15;
        g_envs[0].state.episode_return = 140.0f;
        bt_core_add_log(&g_envs[0].state);
        Dict snap_only = {0};
        puf_vec_log_extra(&g_envs[0], 1, &snap_only);
        check_near((float)dict_get(&snap_only, "perf"), 0.0f, 1e-6f, "all-snapshot batch keeps perf == 0");
        check(dict_find(&snap_only, "perf_wave1") == NULL, "all-snapshot batch omits perf_wave1");
        check(dict_find(&snap_only, "episode_return_wave1") == NULL, "all-snapshot batch omits episode_return_wave1");
        check_near((float)dict_get(&snap_only, "perf_snapshot"), 15.0f, 1e-5f, "all-snapshot perf_snapshot == 15");
        check_near((float)dict_get(&snap_only, "episode_return_snapshot"), 140.0f, 1e-5f, "all-snapshot episode_return_snapshot == 140");
        check_near((float)dict_get(&snap_only, "snapshot_starts"), 1.0f, 1e-5f, "all-snapshot snapshot_starts == 1");
        check_near((float)dict_get(&snap_only, "start_wave_mean"), 9.0f, 1e-5f, "all-snapshot start_wave_mean == 9");
        dict_clear(&snap_only);

        /* Fresh-only batch omits snapshot metrics and mirrors perf/episode_return into *_wave1. */
        std::memset(&g_envs[0].log, 0, sizeof(Log));
        g_envs[0].state.ep_start_wave = 1; g_envs[0].state.ep_from_snapshot = 0; g_envs[0].state.wave = 5;
        g_envs[0].state.episode_return = 42.5f;
        bt_core_add_log(&g_envs[0].state);
        Dict fresh_only = {0};
        puf_vec_log_extra(&g_envs[0], 1, &fresh_only);
        check_near((float)dict_get(&fresh_only, "perf_wave1"), 5.0f, 1e-5f, "fresh-only perf_wave1 == 5");
        check_near((float)dict_get(&fresh_only, "episode_return_wave1"), 42.5f, 1e-5f, "fresh-only episode_return_wave1 == 42.5");
        check(dict_find(&fresh_only, "perf_snapshot") == NULL, "fresh-only omits perf_snapshot");
        check(dict_find(&fresh_only, "episode_return_snapshot") == NULL, "fresh-only omits episode_return_snapshot");
        dict_clear(&fresh_only);

        for (int i = 0; i < 4; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini);
    }

    std::printf("[7] regression: restored episodes never re-enter pool + snapshot_max_wave gate + post-restore return\n");
    {
        /* 7a. Pool filled only with restored runners: restored episodes advancing waves 2..7 must never save. */
        Ini ini = {0};
        char a1[] = "--env.snapshot_pool_size=4";
        char a2[] = "--env.snapshot_min_wave=2";
        char a3[] = "--env.snapshot_max_wave=0";
        char a4[] = "--env.snapshot_start_prob=1.0";
        char a5[] = "--env.snapshot_every_waves=1";
        char a6[] = "--env.invulnerable=1";
        char* argv[] = { a1, a2, a3, a4, a5, a6 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 6, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        for (int i = 0; i < 4; i++) {
            bind_and_init(i, ek, (unsigned int)(30 + i));
            g_envs[i].state.wave_ovr = 0.2f;
            puf_reset(&g_envs[i]);
        }

        /* Env 0 (fresh wave 1) reaches wave 2 shop and seeds slot 0. */
        check(advance_to_shop_wave(0, 2, 1500), "7a: fresh env 0 reached wave 2 shop");
        check(g_envs[0].snap_pool->count == 1, "7a: pool has exactly 1 seed snapshot");
        check(g_envs[0].snap_pool->states[0].wave == 2, "7a: seed snapshot is at wave 2");
        check(g_envs[0].snap_pool->states[0].episode_return > 0.0f,
              "7a: saved snapshot carried positive pre-restore episode_return");
        g_snap_copy_a = g_envs[0].snap_pool->states[0];

        /* Reset envs 1..3 so every active runner is a restored episode (ep_from_snapshot == 1). */
        for (int i = 1; i < 4; i++) {
            puf_reset(&g_envs[i]);
            check(g_envs[i].state.ep_from_snapshot == 1 && g_envs[i].state.wave == 2,
                  "7a: runner restored from wave-2 snapshot");
            check(g_envs[i].state.episode_return == 0.0f,
                  "7a: restored runner clears pre-restore episode_return to 0");
        }

        /* Advance all three restored runners through waves 3..6 shops; none may write to the pool. */
        for (int i = 1; i < 4; i++) {
            check(advance_to_shop_wave(i, 6, 3000), "7a: restored runner advanced to wave 6 shop");
        }
        check(g_envs[1].snap_pool->count == 1, "7a: restored episodes never added new pool slots");
        std::string slot_diff = compare_state_fields(g_snap_copy_a, g_envs[1].snap_pool->states[0], 0);
        check(slot_diff.empty(), "7a: existing pool slot 0 is byte-identical after restored runners advance");

        /* Verify post-restore-only reward accumulation on a restored episode that dies. */
        std::memset(&g_envs[1].log, 0, sizeof(Log));
        puf_reset(&g_envs[1]);
        check(g_envs[1].state.ep_from_snapshot == 1 && g_envs[1].state.episode_return == 0.0f,
              "7a: fresh restore starts episode_return at 0");
        g_envs[1].state.wave_ovr = 1.0f;
        float post_restore_sum = 0.0f;
        step_one(1, BT_ACT_SKIP);
        post_restore_sum += g_rew[1][0];
        for (int t = 0; t < 20; t++) {
            step_one(1, BT_ACT_HOLD);
            post_restore_sum += g_rew[1][0];
        }
        g_envs[1].state.invulnerable = 0;
        g_envs[1].state.hp = 0.0f;
        int ended = 0;
        for (int t = 0; t < 120 && !ended; t++) {
            ended = step_one(1, BT_ACT_HOLD);
            post_restore_sum += g_rew[1][0];
        }
        check(ended == 1, "7a: restored runner terminated cleanly");
        Dict rlog = {0};
        puf_vec_log_extra(&g_envs[1], 1, &rlog);
        check_near((float)dict_get(&rlog, "episode_return_snapshot"), post_restore_sum, 1e-4f,
                   "7a: episode_return_snapshot counts only post-restore rewards");
        check(dict_find(&rlog, "episode_return_wave1") == NULL,
              "7a: restored-only batch omits episode_return_wave1");
        dict_clear(&rlog);

        for (int i = 0; i < 4; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini);

        /* 7b. snapshot_max_wave upper-bound gate on fresh runs. */
        Ini ini_max = {0};
        char m1[] = "--env.snapshot_pool_size=8";
        char m2[] = "--env.snapshot_min_wave=2";
        char m3[] = "--env.snapshot_max_wave=4";
        char m4[] = "--env.snapshot_start_prob=0.0";
        char m5[] = "--env.snapshot_every_waves=1";
        char m6[] = "--env.invulnerable=1";
        char* argv_max[] = { m1, m2, m3, m4, m5, m6 };
        puf_ini_load_env_with_config(&ini_max, "brotato", NULL, 6, argv_max);
        Dict* ek_max = puf_ini_section(&ini_max, "env", 0);

        bind_and_init(0, ek_max, 51u);
        g_envs[0].state.wave_ovr = 0.2f;
        puf_reset(&g_envs[0]);
        check(advance_to_shop_wave(0, 6, 3500), "7b: fresh env reached wave 6 shop");
        check(g_envs[0].snap_pool->count == 3, "7b: only waves 2, 3, 4 saved under max_wave=4");
        int max_saved = 0;
        for (int k = 0; k < g_envs[0].snap_pool->count; k++) {
            int w = g_envs[0].snap_pool->states[k].wave;
            if (w > max_saved) max_saved = w;
        }
        check(max_saved == 4, "7b: highest saved wave in pool equals snapshot_max_wave=4");
        puf_close(&g_envs[0]);
        puf_ini_free(&ini_max);
    }

    std::printf("[8] regression: long run pool waves stay bounded by fresh max wave (no bootstrap drift)\n");
    {
        /* Simulate a bounded-skill policy over many episodes: every episode survives
         * 2 waves past its start wave (fresh wave-1 runs reach wave 3 shop then die;
         * restored runs starting at wave 2..3 reach wave 4..5 shop then die).
         * Without the ep_from_snapshot==0 guard, restored runs would repeatedly save
         * higher waves and bootstrap the pool well past wave 10. */
        Ini ini = {0};
        char a1[] = "--env.snapshot_pool_size=8";
        char a2[] = "--env.snapshot_min_wave=2";
        char a3[] = "--env.snapshot_max_wave=0";
        char a4[] = "--env.snapshot_start_prob=0.5";
        char a5[] = "--env.snapshot_every_waves=1";
        char a6[] = "--env.endless=1";
        char a7[] = "--env.invulnerable=1";
        char* argv[] = { a1, a2, a3, a4, a5, a6, a7 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 7, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        const int NENV = 4;
        for (int i = 0; i < NENV; i++) {
            bind_and_init(i, ek, (unsigned int)(70 + i));
            g_envs[i].state.wave_ovr = 0.2f;
            puf_reset(&g_envs[i]);
        }

        int fresh_done = 0;
        int snap_done = 0;
        int max_fresh_wave = 0;
        int max_snap_wave = 0;
        const int TARGET_EPISODES = 48;

        for (int tick = 0; tick < 40000 && (fresh_done + snap_done) < TARGET_EPISODES; tick++) {
            for (int i = 0; i < NENV; i++) {
                BtState* s = &g_envs[i].state;
                unsigned char ep_snap = s->ep_from_snapshot;
                int cur_wave = s->wave;
                int start_w = (int)s->ep_start_wave;

                int act = BT_ACT_HOLD;
                if (s->phase == 2) {
                    act = (s->crate_kind != BT_SHOP_NONE) ? BT_ACT_CRATE_TAKE : 0;
                } else if (s->phase == 1) {
                    act = BT_ACT_SKIP;
                } else if (s->phase == 0 && cur_wave >= start_w + 3) {
                    s->invulnerable = 0;
                    s->hp = 0.0f;
                }

                if (step_one(i, act)) {
                    if (ep_snap) {
                        snap_done++;
                        if (cur_wave > max_snap_wave) max_snap_wave = cur_wave;
                    } else {
                        fresh_done++;
                        if (cur_wave > max_fresh_wave) max_fresh_wave = cur_wave;
                    }
                    g_envs[i].state.invulnerable = 1;
                    g_envs[i].state.wave_ovr = 0.2f;
                }
            }
        }

        check(fresh_done >= 10, "8: completed at least 10 fresh wave-1 episodes");
        check(snap_done >= 10, "8: completed at least 10 restored snapshot episodes");
        check(max_snap_wave > max_fresh_wave,
              "8: restored episodes reached higher waves than fresh episodes (drift hazard active)");
        check(g_envs[0].snap_pool->count > 0, "8: snapshot pool populated during long run");

        int pool_max_wave = 0;
        for (int k = 0; k < g_envs[0].snap_pool->count; k++) {
            int w = g_envs[0].snap_pool->states[k].wave;
            if (w > pool_max_wave) pool_max_wave = w;
        }
        check(pool_max_wave <= max_fresh_wave,
              "8: every pool slot wave stays <= fresh max wave (no bootstrap drift)");

        for (int i = 0; i < NENV; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini);
    }

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
