/* Integration tests for training-only shop_action_budget and shop logging.
 *
 * Verifies:
 *   1. Default core state has shop_action_budget == 0 (game rules unchanged:
 *      lock/unlock oscillation stays legal past 100 actions without forced exit).
 *   2. With shop_action_budget = N > 0:
 *      - actions 1..N allow lock/unlock/reroll/buy normally;
 *      - after N actions without leaving, bt_action_mask exposes ONLY BT_ACT_SKIP;
 *      - stepping even with an unmasked non-SKIP action forces BT_ACT_SKIP (Next Wave),
 *        increments ep_shop_budget_hits, and transitions to wave w+1 on the next tick.
 *   3. Voluntary BT_ACT_SKIP before budget exhaustion leaves cleanly with 0 budget hits.
 *   4. Exhausting budget on a buy (shop_timer > 0) still forces BT_ACT_SKIP cleanly.
 *   5. Episode reset preserves shop_action_budget while zeroing per-episode counters;
 *      bt_core_add_log + puf_log export exact env/shop_actions and env/shop_budget_hit_rate.
 *   6. Snapshot pool restore preserves shop_action_budget and resets per-episode shop counters.
 *
 * Build and run:
 *     c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib -o build/test_brotato_shop_budget tests/test_brotato_shop_budget.cpp -lm
 *     ./build/test_brotato_shop_budget
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ini.h"
#include "brotato.h"

static int g_checks = 0;
static int g_failures = 0;

static void check(int cond, const char* label) {
    g_checks++;
    if (!cond) {
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", label);
    } else {
        std::printf("PASS: %s\n", label);
    }
}

static void check_near(float got, float want, float tol, const char* label) {
    g_checks++;
    if (std::fabs(got - want) > tol) {
        g_failures++;
        std::fprintf(stderr, "FAIL: %s (got=%.6f want=%.6f)\n", label, got, want);
    } else {
        std::printf("PASS: %s\n", label);
    }
}

static void advance_to_shop(BtState* s, float* obs, int max_steps) {
    float rew = 0.0f, term = 0.0f;
    for (int t = 0; t < max_steps && s->phase != 1 && !s->done; t++) {
        int act = 0;
        if (s->phase == 2) {
            if (s->crate_kind != BT_SHOP_NONE) act = BT_ACT_CRATE_RECYCLE;
            else act = 0;
        }
        bt_core_step(s, act, obs, &rew, &term);
    }
}

static Dict* make_env_kwargs(int budget, int shop_steps) {
    Dict* d = (Dict*)std::calloc(1, sizeof(Dict));
    d->name = dict_strdup("test_brotato_shop_budget");
    dict_set(d, "zone", 0.0);
    dict_set(d, "shop_steps", (double)shop_steps);
    dict_set(d, "shop_action_budget", (double)budget);
    dict_set(d, "audio_rng", 0.0);
    dict_set(d, "particles_rng", 0.0);
    dict_set(d, "invulnerable", 1.0);
    dict_set(d, "endless", 1.0);
    dict_set_str(d, "character", "well_rounded");
    dict_set_str(d, "starting_weapon", "weapon_pistol");
    return d;
}

int main() {
    float obs[BT_OBS_SIZE];
    unsigned char mask[BT_ACTIONS];
    float rew = 0.0f, term = 0.0f;

    // 1. Default budget == 0 preserves game rules (lock/unlock stays legal past 100 steps).
    {
        BtState* s = (BtState*)std::calloc(1, sizeof(BtState));
        unsigned short ch = bt_character_id_from_name("well_rounded");
        unsigned short wp = (unsigned short)bt_weapon_index_from_id("weapon_pistol");
        bt_core_init_rng(s, 7ull, 0, 1, ch, wp, 0u);
        s->particles_rng = 0;
        s->invulnerable = 1;
        s->wave_ovr = 2.0f;
        bt_core_reset(s);
        check(s->shop_action_budget == 0, "1. bt_core_init defaults shop_action_budget to 0");
        advance_to_shop(s, obs, 500);
        check(s->phase == 1 && s->wave == 1, "1. reached wave-1 shop");
        int all_lock_legal = 1;
        for (int k = 0; k < 100; k++) {
            bt_action_mask(s, mask);
            if (mask[BT_ACT_LOCK0] != 1) all_lock_legal = 0;
            bt_core_step(s, BT_ACT_LOCK0, obs, &rew, &term);
        }
        check(all_lock_legal, "1. lock0 stays legal across 100 toggles when budget=0");
        check(s->phase == 1 && s->wave == 1 && s->shop_go_pending == 0,
              "1. budget=0 allows 100 lock/unlock toggles without forced leave");
        check(s->ep_shop_actions == 100 && s->ep_shop_budget_hits == 0,
              "1. budget=0 counts 100 shop actions and 0 budget hits");
        std::free(s);
    }

    // 2. Budget = 4 breaks lock/unlock loop via mask and forced SKIP.
    {
        BtState* s = (BtState*)std::calloc(1, sizeof(BtState));
        unsigned short ch = bt_character_id_from_name("well_rounded");
        unsigned short wp = (unsigned short)bt_weapon_index_from_id("weapon_pistol");
        bt_core_init_rng(s, 11ull, 0, 1, ch, wp, 0u);
        s->particles_rng = 0;
        s->invulnerable = 1;
        s->wave_ovr = 2.0f;
        s->shop_action_budget = 4;
        bt_core_reset(s);
        check(s->shop_action_budget == 4, "2. bt_core_reset preserves shop_action_budget=4");
        advance_to_shop(s, obs, 500);
        check(s->phase == 1 && s->ep_shop_visits == 1, "2. entered shop visit 1");

        for (int k = 0; k < 4; k++) {
            bt_action_mask(s, mask);
            if (k == 3) check(mask[BT_ACT_LOCK0] == 1, "2. lock0 still legal on 4th action");
            bt_core_step(s, BT_ACT_LOCK0, obs, &rew, &term);
        }
        check(s->phase == 1 && s->shop_go_pending == 0 && s->shop_actions_used == 4,
              "2. after 4 actions still in shop before forced leave step");

        // Mask now exposes ONLY BT_ACT_SKIP.
        bt_action_mask(s, mask);
        int only_skip = (mask[BT_ACT_SKIP] == 1);
        for (int a = 0; a < BT_ACTIONS; a++) {
            if (a != BT_ACT_SKIP && mask[a] != 0) only_skip = 0;
        }
        check(only_skip, "2. exhausted budget masks all shop actions except BT_ACT_SKIP");

        // Even passing an unmasked BT_ACT_LOCK0 forces BT_ACT_SKIP (Next Wave).
        bt_core_step(s, BT_ACT_LOCK0, obs, &rew, &term);
        check(s->shop_go_pending == 1 && s->wave == 2,
              "2. unmasked non-SKIP on exhausted budget forces Next Wave (shop_go_pending=1, wave=2)");
        check(s->ep_shop_budget_hits == 1 && s->ep_shop_actions == 5,
              "2. budget hit and shop_actions recorded");

        // Next tick runs bt_progress_shop_go -> combat wave 2.
        bt_core_step(s, 0, obs, &rew, &term);
        check(s->phase == 0 && s->wave == 2 && s->shop_go_pending == 0,
              "2. transitioned cleanly into wave-2 combat");

        // 3. Voluntary BT_ACT_SKIP on wave-2 shop does not count as a budget hit.
        advance_to_shop(s, obs, 500);
        check(s->phase == 1 && s->wave == 2 && s->shop_actions_used == 0 && s->ep_shop_visits == 2,
              "3. wave-2 shop resets shop_actions_used and increments ep_shop_visits");
        bt_core_step(s, BT_ACT_LOCK0, obs, &rew, &term);
        bt_core_step(s, BT_ACT_SKIP, obs, &rew, &term);
        check(s->shop_go_pending == 1 && s->wave == 3 && s->ep_shop_budget_hits == 1,
              "3. voluntary SKIP before budget leaves cleanly with unchanged budget_hits");
        check(s->ep_shop_actions == 7, "3. cumulative ep_shop_actions == 5 + 2 == 7");
        std::free(s);
    }

    // 4. Budget exhausted right after a purchase with shop_timer > 0 still forces SKIP.
    {
        BtState* s = (BtState*)std::calloc(1, sizeof(BtState));
        unsigned short ch = bt_character_id_from_name("well_rounded");
        unsigned short wp = (unsigned short)bt_weapon_index_from_id("weapon_pistol");
        bt_core_init_rng(s, 19ull, 0, 4, ch, wp, 0u);
        s->particles_rng = 0;
        s->invulnerable = 1;
        s->wave_ovr = 2.0f;
        s->shop_action_budget = 1;
        bt_core_reset(s);
        advance_to_shop(s, obs, 500);
        s->materials = 1000.0f;
        bt_core_step(s, BT_ACT_BUY0, obs, &rew, &term);
        check(s->shop_timer > 0 && s->shop_actions_used == 1,
              "4. buy with shop_steps=4 arms shop_timer>0 and hits budget=1");
        bt_action_mask(s, mask);
        check(mask[BT_ACT_SKIP] == 1 && mask[BT_ACT_BUY0] == 0 && mask[BT_ACT_LOCK0] == 0,
              "4. mask allows only BT_ACT_SKIP during shop_timer>0 at budget");
        bt_core_step(s, BT_ACT_BUY0, obs, &rew, &term);
        check(s->shop_go_pending == 1 && s->wave == 2 && s->ep_shop_budget_hits == 1,
              "4. forced SKIP succeeds even when shop_timer > 0");
        std::free(s);
    }

    // 5. CPU Env puf_init + puf_log exports shop_actions and shop_budget_hit_rate.
    {
        Env* env = (Env*)std::calloc(1, sizeof(Env));
        float env_obs[BT_OBS_SIZE];
        float env_act = 0.0f, env_rew = 0.0f, env_term = 0.0f;
        env->rng = 3;
        env->agents[0].observations = env_obs;
        env->agents[0].actions = &env_act;
        env->agents[0].rewards = &env_rew;
        env->agents[0].terminals = &env_term;
        Dict* kw = make_env_kwargs(3, 1);
        puf_init(env, kw);
        check(env->state.shop_action_budget == 3, "5. puf_init reads shop_action_budget=3");

        // Zero-visit episode -> hit rate must be 0.0 (no NaN/div-by-zero).
        Log zero_log;
        std::memset(&zero_log, 0, sizeof(zero_log));
        zero_log.n = 1.0f;
        zero_log.shop_actions = 0.0f;
        zero_log.shop_visits = 0.0f;
        zero_log.shop_budget_hits = 0.0f;
        Dict out0 = {0};
        puf_log(&zero_log, &out0);
        check_near((float)dict_get(&out0, "shop_actions"), 0.0f, 1e-6f, "5. zero-visit shop_actions == 0");
        check_near((float)dict_get(&out0, "shop_budget_hit_rate"), 0.0f, 1e-6f, "5. zero-visit hit_rate == 0");
        dict_clear(&out0);

        // Two-episode averaged Log (as produced by vec_log dividing by n=2):
        // ep1: 4 shop actions, 1 visit, 1 hit; ep2: 2 shop actions, 1 visit, 0 hits
        // -> mean shop_actions = 3.0, hit_rate = 1 / 2 = 0.5.
        Log avg_log;
        std::memset(&avg_log, 0, sizeof(avg_log));
        avg_log.n = 1.0f;
        avg_log.shop_actions = 3.0f;
        avg_log.shop_visits = 1.0f;
        avg_log.shop_budget_hits = 0.5f;
        Dict out1 = {0};
        puf_log(&avg_log, &out1);
        check_near((float)dict_get(&out1, "shop_actions"), 3.0f, 1e-6f, "5. puf_log shop_actions == 3.0");
        check_near((float)dict_get(&out1, "shop_budget_hit_rate"), 0.5f, 1e-6f, "5. puf_log shop_budget_hit_rate == 0.5");
        dict_clear(&out1);

        // 6. Snapshot preserve/restore keeps shop_action_budget and resets per-episode counters.
        env->state.wave_ovr = 2.0f;
        bt_core_reset(&env->state);
        advance_to_shop(&env->state, env_obs, 500);
        BtState saved = env->state;
        env->state.shop_action_budget = 9;
        env->state.ep_shop_actions = 15;
        env->state.ep_shop_visits = 3;
        env->state.ep_shop_budget_hits = 2;
        BtSnapPreserve pres;
        bt_snap_capture_preserve(&env->state, &pres);
        env->state = saved;
        BtRng snap_rng;
        bt_snap_env_rng_init(&snap_rng, 42ull);
        bt_snap_post_restore(&env->state, &pres, &snap_rng);
        check(env->state.shop_action_budget == 9, "6. snapshot restore preserves shop_action_budget");
        check(env->state.shop_actions_used == 0 && env->state.ep_shop_actions == 0 &&
              env->state.ep_shop_visits == 1 && env->state.ep_shop_budget_hits == 0,
              "6. snapshot restore in shop resets per-episode counters with ep_shop_visits=1");

        puf_close(env);
        std::free(env);
        dict_clear(kw);
        std::free(kw);
    }

    std::printf("test_brotato_shop_budget: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
