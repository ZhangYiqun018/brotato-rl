/* tests/test_brotato_d6_config.cpp
 *
 * Integration test verifying config/brotato_d6_endless.ini through the exact
 * ini + brotato.h puf_init / puf_reset path used by ./puffer_brotato train.
 *
 * Expected Danger 6 values come directly from the recovered .tres literals
 * (never read from generated tables):
 *   items/difficulties/6-Nightmare/difficulty_6.tres:24           value = 6
 *   items/difficulties/6-Nightmare/difficulty_6_effect_1.tres:16  key = "effect_elites"
 *   items/difficulties/6-Nightmare/difficulty_6_effect_2.tres:7,9 key = "danger_enemy_health", value = 60  -> factor 1.6f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_3.tres:16  key = "effect_more_elites" (3 elite/horde events)
 *   items/difficulties/6-Nightmare/difficulty_6_effect_4.tres:7,9 key = "double_boss", value = 1
 *   items/difficulties/6-Nightmare/difficulty_6_effect_5.tres:7,9 key = "danger_enemy_damage", value = 60  -> factor 1.6f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_6.tres:7,9 key = "danger_enemy_speed", value = 10   -> factor 1.1f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_7.tres:7,9 key = "bullet_hell_event", value = 1
 *   items/difficulties/6-Nightmare/difficulty_6_effect_8.tres:7,9 key = "fog_of_war_event", value = 1
 *   items/difficulties/6-Nightmare/difficulty_6_effect_9.tres:7,9 key = "inflation_modifier", value = 10   -> base_inflation 0.11f
 *
 * Build and run:
 *     c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib -o build/test_brotato_d6_config tests/test_brotato_d6_config.cpp -lm
 *     ./build/test_brotato_d6_config
 */

#include <cmath>
#include <cstdio>
#include <cstring>

#include "ini.h"
#include "brotato.h"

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

static Env g_env;
static float g_obs[OBS_SIZE];
static float g_act[NUM_ATNS];
static float g_rew[1];
static float g_term[1];
static unsigned char g_mask[BT_ACTIONS];

static void init_and_reset_from_ini(const char* overlay_path, int argc, char** argv) {
    std::memset(&g_env, 0, sizeof(g_env));
    g_env.rng = 17u;
    g_env.agents[0].observations = g_obs;
    g_env.agents[0].actions = g_act;
    g_env.agents[0].rewards = g_rew;
    g_env.agents[0].terminals = g_term;
    g_env.agents[0].action_mask = g_mask;

    Ini ini = {0};
    puf_ini_load_env_with_config(&ini, "brotato", overlay_path, argc, argv);
    puf_init(&g_env, puf_ini_section(&ini, "env", 0));
    g_env.agents[0].action_mask = g_mask;
    puf_reset(&g_env);
    puf_ini_free(&ini);
}

static int count_scheduled_elites(const BtState* s) {
    int n = 0;
    for (int i = 0; i < 3; i++) {
        if (s->elite_wave[i] > 0) {
            n++;
        }
    }
    return n;
}

int main(void) {
    std::setbuf(stdout, NULL);

    init_and_reset_from_ini("config/brotato_d6_endless.ini", 0, NULL);
    const BtState* d6 = &g_env.state;
    check(d6->difficulty == 6, "d6 overlay sets state.difficulty == 6 (difficulty_6.tres:24)");
    check(d6->endless == 1, "d6 overlay sets state.endless == 1");
    check(d6->zone == 0, "d6 overlay defaults to zone 0");
    check_near(d6->danger_hp, 1.6f, 1e-6f, "d6 danger_enemy_health +60% -> danger_hp 1.6 (difficulty_6_effect_2.tres:9)");
    check_near(d6->danger_dmg, 1.6f, 1e-6f, "d6 danger_enemy_damage +60% -> danger_dmg 1.6 (difficulty_6_effect_5.tres:9)");
    check_near(d6->danger_speed, 1.1f, 1e-6f, "d6 danger_enemy_speed +10% -> danger_speed 1.1 (difficulty_6_effect_6.tres:9)");
    check_near(d6->base_inflation, 0.11f, 1e-6f, "d6 inflation_modifier +10% -> base_inflation 0.11 (difficulty_6_effect_9.tres:9)");
    check(count_scheduled_elites(d6) == 3, "d6 schedules 3 elite/horde events (difficulty_6_effect_1.tres:16 + effect_3.tres:16)");
    check(d6->boss_kind[0] != d6->boss_kind[1], "d6 double_boss schedules two distinct bosses (difficulty_6_effect_4.tres:9)");
    check(d6->nm_bh_mask != 0u, "d6 bullet_hell_event schedules bullet-hell waves (difficulty_6_effect_7.tres:9)");
    check(d6->nm_fog_mask != 0u, "d6 fog_of_war_event schedules fog-of-war waves (difficulty_6_effect_8.tres:9)");

    // Contrast against Danger 5 default config/brotato.ini.
    init_and_reset_from_ini(NULL, 0, NULL);
    const BtState* d5 = &g_env.state;
    check(d5->difficulty == 5, "default config/brotato.ini sets state.difficulty == 5");
    check_near(d5->danger_hp, 1.4f, 1e-6f, "d5 danger_hp == 1.4");
    check_near(d5->danger_dmg, 1.4f, 1e-6f, "d5 danger_dmg == 1.4");
    check_near(d5->danger_speed, 1.0f, 1e-6f, "d5 danger_speed == 1.0");
    check_near(d5->base_inflation, 0.1f, 1e-6f, "d5 base_inflation == 0.1");
    check(d5->nm_bh_mask == 0u, "d5 does not schedule bullet_hell_event");
    check(d5->nm_fog_mask == 0u, "d5 does not schedule fog_of_war_event");

    // Verify Danger 6 + Jungle (--env.zone=2) via CLI override path.
    char arg_zone[] = "--env.zone=2";
    char* argv_zone[] = { arg_zone };
    init_and_reset_from_ini("config/brotato_d6_endless.ini", 1, argv_zone);
    check(g_env.state.difficulty == 6 && g_env.state.zone == 2,
          "d6 overlay + --env.zone=2 initializes Danger 6 Jungle");
    check_near(g_env.state.danger_hp, 1.6f, 1e-6f, "d6 jungle keeps danger_hp 1.6");

    // Verify config/brotato_d6_endless_v2.ini: inherits D6 Endless + F17 reward/entropy knobs.
    {
        Ini v2 = {0};
        puf_ini_load_env_with_config(&v2, "brotato", "config/brotato_d6_endless_v2.ini", 0, NULL);
        check_near((float)puf_ini_get(&v2, "train", "ent_coef"), 0.005f, 1e-6f,
                   "v2 train.ent_coef == 0.005");
        check((int)puf_ini_get(&v2, "train", "anneal_ent_coef") == 1,
              "v2 train.anneal_ent_coef == 1");
        check_near((float)puf_ini_get(&v2, "train", "min_ent_coef_ratio"), 0.1f, 1e-6f,
                   "v2 train.min_ent_coef_ratio == 0.1");
        puf_ini_free(&v2);

        init_and_reset_from_ini("config/brotato_d6_endless_v2.ini", 0, NULL);
        BtState* s = &g_env.state;
        check(s->difficulty == 6 && s->endless == 1 && s->shop_action_budget == 64,
              "v2 preserves D6 endless and shop_action_budget=64");
        check_near(s->rew.buy, 0.0f, 1e-6f, "v2 rw_buy == 0.0");
        check_near(s->rew.upgrade, 0.0f, 1e-6f, "v2 rw_upgrade == 0.0");
        check_near(s->rew.wave, 8.0f, 1e-6f, "v2 rw_wave == 8.0");
        check_near(s->rew.wave_scale, 1.0f, 1e-6f, "v2 rw_wave_scale == 1.0");
        check_near(s->rew.kill, 0.2f, 1e-6f, "v2 rw_kill == 0.2");
        check_near(s->rew.death, -15.0f, 1e-6f, "v2 rw_death == -15.0");
        check_near(s->rew.herd, R_HERD, 1e-6f, "v2 inherits rw_herd == 0.15");
        check_near(s->rew.dmg, R_DMG, 1e-6f, "v2 inherits rw_dmg == -0.08");
        check_near(s->rew.regen, R_REGEN, 1e-6f, "v2 inherits rw_regen == 0.002");
        check_near(s->rew.win, R_WIN, 1e-6f, "v2 inherits rw_win == 50.0");
        check_near(s->rew.dodge, R_DODGE, 1e-6f, "v2 inherits rw_dodge == 0.05");

        // Runtime verification under v2 config: upgrade/buy pay 0, wave pays 8, death pays -15,
        // and puf_log exports all 6 reward breakdown keys.
        s->rew.on = 0; // isolate base rewards for exact step checks
        s->phase = 2;
        s->pending_upgrades = 1;
        bt_progress_roll_upgrade(s);
        g_act[0] = 0.0f;
        puf_step(&g_env);
        check_near(g_rew[0], 0.0f, 1e-6f, "v2 runtime upgrade pays 0.0");
        check(s->phase == 1, "v2 runtime entered shop after upgrade");
        s->materials = 1000.0f;
        g_act[0] = (float)BT_ACT_BUY0;
        puf_step(&g_env);
        check_near(g_rew[0], 0.0f, 1e-6f, "v2 runtime shop buy pays 0.0");
        check_near(s->ep_rew_buy, 0.0f, 1e-6f, "v2 ep_rew_buy == 0.0");
        check_near(s->ep_rew_upgrade, 0.0f, 1e-6f, "v2 ep_rew_upgrade == 0.0");

        // Force wave 1 clear then death on wave 2 -> flush Log -> verify puf_log export.
        puf_reset(&g_env);
        s->rew.on = 0;
        s->time_left = 0.0f;
        s->hp = s->p_max_hp;
        g_act[0] = 0.0f;
        puf_step(&g_env);
        check_near(s->ep_rew_wave, 8.0f, 1e-5f, "v2 runtime wave 1 clear records ep_rew_wave == 8.0");
        s->hp = 0.0f;
        puf_step(&g_env);
        check(g_term[0] == 1.0f, "v2 runtime death terminates episode");
        Dict log_out = {0};
        Log avg = g_env.log;
        float* acc = (float*)&avg;
        for (size_t i = 0; i < sizeof(Log) / sizeof(float); i++) acc[i] /= g_env.log.n;
        puf_log(&avg, &log_out);
        check_near((float)dict_get(&log_out, "rew_wave"), 8.0f, 1e-5f, "v2 puf_log rew_wave == 8.0");
        check_near((float)dict_get(&log_out, "rew_death"), -15.0f, 1e-5f, "v2 puf_log rew_death == -15.0");
        check_near((float)dict_get(&log_out, "rew_buy"), 0.0f, 1e-6f, "v2 puf_log rew_buy == 0.0");
        check_near((float)dict_get(&log_out, "rew_upgrade"), 0.0f, 1e-6f, "v2 puf_log rew_upgrade == 0.0");
        check_near((float)dict_get(&log_out, "rew_shaping"), 0.0f, 1e-6f, "v2 puf_log rew_shaping == 0.0");
        dict_clear(&log_out);

        // CLI override of new reward keys works cleanly on top of v2.
        char arg_rk[] = "--env.rw_kill=0.1";
        char arg_rd[] = "--env.rw_death=-25";
        char* argv_rw[] = { arg_rk, arg_rd };
        init_and_reset_from_ini("config/brotato_d6_endless_v2.ini", 2, argv_rw);
        check_near(g_env.state.rew.kill, 0.1f, 1e-6f, "CLI --env.rw_kill=0.1 overrides v2");
        check_near(g_env.state.rew.death, -25.0f, 1e-6f, "CLI --env.rw_death=-25 overrides v2");
    }

    // Verify config/brotato_d6_endless_v3.ini: BF16-safe 10x normalized rewards, A6 hypers,
    // all 16 guide item weights, and live v2 vs v3 clamp-loss comparison.
    {
        Ini v3 = {0};
        puf_ini_load_env_with_config(&v3, "brotato", "config/brotato_d6_endless_v3.ini", 0, NULL);
        check((int)puf_ini_get(&v3, "vec", "total_agents") == 8192, "v3 vec.total_agents == 8192");
        check((int)puf_ini_get(&v3, "train", "horizon") == 128, "v3 train.horizon == 128");
        check((int)puf_ini_get(&v3, "train", "minibatch_size") == 65536, "v3 train.minibatch_size == 65536");
        check_near((float)puf_ini_get(&v3, "train", "gamma"), 0.9995f, 1e-6f, "v3 train.gamma == 0.9995");
        check_near((float)puf_ini_get(&v3, "train", "gae_lambda"), 0.92f, 1e-6f, "v3 train.gae_lambda == 0.92");
        check((int)puf_ini_get(&v3, "train", "vtrace") == 1, "v3 train.vtrace == 1");
        check_near((float)puf_ini_get(&v3, "train", "learning_rate"), 0.0025f, 1e-6f, "v3 train.learning_rate == 0.0025");
        check((int)puf_ini_get(&v3, "train", "anneal_lr") == 1, "v3 train.anneal_lr == 1");
        check_near((float)puf_ini_get(&v3, "train", "min_lr_ratio"), 0.10f, 1e-6f, "v3 train.min_lr_ratio == 0.10");
        check_near((float)puf_ini_get(&v3, "train", "ent_coef"), 0.0008f, 1e-6f, "v3 train.ent_coef == 0.0008");
        check((int)puf_ini_get(&v3, "train", "anneal_ent_coef") == 1, "v3 train.anneal_ent_coef == 1");
        check_near((float)puf_ini_get(&v3, "train", "min_ent_coef_ratio"), 0.20f, 1e-6f, "v3 train.min_ent_coef_ratio == 0.20");
        check_near((float)puf_ini_get(&v3, "train", "clip_coef"), 0.20f, 1e-6f, "v3 train.clip_coef == 0.20");
        check_near((float)puf_ini_get(&v3, "train", "vf_coef"), 1.0f, 1e-6f, "v3 train.vf_coef == 1.0");
        check_near((float)puf_ini_get(&v3, "train", "vf_clip_coef"), 1.50f, 1e-6f, "v3 train.vf_clip_coef == 1.50");
        check_near((float)puf_ini_get(&v3, "train", "max_grad_norm"), 0.50f, 1e-6f, "v3 train.max_grad_norm == 0.50");
        puf_ini_free(&v3);

        init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
        BtState* s = &g_env.state;
        check(g_env.action_repeat == 2, "v3 action_repeat == 2");
        check(s->difficulty == 6 && s->endless == 1 && s->shop_action_budget == 64 && s->shop_lock_toggle_cap == 2,
              "v3 D6 endless, shop_action_budget == 64, shop_lock_toggle_cap == 2");
        check_near(s->rew.buy, 0.0f, 1e-6f, "v3 rw_buy == 0.0");
        check_near(s->rew.upgrade, 0.0f, 1e-6f, "v3 rw_upgrade == 0.0");
        check_near(s->rew.regen, 0.0f, 1e-6f, "v3 rw_regen == 0.0");
        check_near(s->rew.herd, 0.0f, 1e-6f, "v3 rw_herd == 0.0");
        check_near(s->rew.dodge, 0.0f, 1e-6f, "v3 rw_dodge == 0.0");
        check_near(s->rew.win, 0.0f, 1e-6f, "v3 rw_win == 0.0");
        check_near(s->rew.scale, 1.0f, 1e-6f, "v3 rw_scale == 1.0");
        check_near(s->rew.gamma, 0.9995f, 1e-6f, "v3 rw_gamma == 0.9995");
        check_near(s->rew.wave, 0.45f, 1e-6f, "v3 rw_wave == 0.45");
        check_near(s->rew.wave_scale, 1.78f, 1e-6f, "v3 rw_wave_scale == 1.78");
        check_near(s->rew.wave_drip_max, 0.20f, 1e-6f, "v3 rw_wave_drip_max == 0.20");
        check_near(s->rew.kill, 0.0020f, 1e-6f, "v3 rw_kill == 0.0020");
        check_near(s->rew.gold, 0.0015f, 1e-6f, "v3 rw_gold == 0.0015");
        check_near(s->rew.dmg, -0.08f, 1e-6f, "v3 rw_dmg == -0.08");
        check(s->rew.dmg_norm == 1, "v3 rw_dmg_norm == 1");
        check_near(s->rew.death, -0.70f, 1e-6f, "v3 rw_death == -0.70");
        check_near(s->rew.terminal_phi_cap, 0.20f, 1e-6f, "v3 rw_terminal_phi_cap == 0.20");
        check_near(s->rew.hp, 0.080f, 1e-6f, "v3 rw_hp == 0.080");
        check_near(s->rew.harvest, 0.055f, 1e-6f, "v3 rw_harvest == 0.055");
        check_near(s->rew.luck, 0.028f, 1e-6f, "v3 rw_luck == 0.028");
        check_near(s->rew.materials, 0.022f, 1e-6f, "v3 rw_materials == 0.022");
        check(s->rew.late_wave == 12, "v3 rw_late_wave == 12");
        check_near(s->rew.items, 0.045f, 1e-6f, "v3 rw_items == 0.045");
        check_near(s->rew.pivot, 0.060f, 1e-6f, "v3 rw_pivot == 0.060");
        check_near(s->rew.damage, 0.025f, 1e-6f, "v3 rw_damage == 0.025");
        check_near(s->rew.auto_role, 0.05f, 1e-6f, "v3 rw_auto_role == 0.05");
        const float want_item_w[BT_RW_NITEMS] = {
            0.048f, 0.052f, 0.036f, 0.028f,
            0.026f, 0.026f, 0.018f, 0.032f,
            0.060f, 0.030f, 0.020f, 0.020f,
            0.022f, 0.016f, 0.020f, 0.020f,
        };
        int all_items_ok = 1;
        for (int k = 0; k < BT_RW_NITEMS; k++) {
            if (std::fabs(s->rew.item_w[k] - want_item_w[k]) > 1e-6f) all_items_ok = 0;
        }
        check(all_items_ok, "v3 loads all 16 rw_item_* weights into BtReward.item_w");

        // Run an identical episode scenario under v2 vs v3:
        // floor material pickup -> heavy hit -> wave clear -> buy guide item (Padding) -> death.
        auto run_clamp_scenario = [&](const char* cfg_path, float* out_loss, float* out_frac, float* out_gold) {
            init_and_reset_from_ini(cfg_path, 0, NULL);
            BtState* st = &g_env.state;
            st->e_used = 0;
            // High max HP to expose unnormalized rw_dmg in v2.
            st->stat_raw[BT_RW_STAT_MAX_HP] = 200.0f;
            st->p_max_hp = 200.0f;
            st->max_hp = 200.0f;
            st->hp = 200.0f;
            // Floor material pickup.
            st->matalive[0] = 1;
            st->matcount = 1;
            st->mat_used = 1;
            st->matx[0] = st->px;
            st->maty[0] = st->py;
            st->matval[0] = 12;
            st->mat_mob[0] = -1;
            st->mat_by[0] = 0;
            st->mat_attr[0] = 1;
            st->mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
            st->mat_rot[0] = 0.0f;
            g_act[0] = (float)BT_ACT_HOLD;
            puf_step(&g_env);
            // Heavy hit (60 dmg -> -4.8 in v2, -0.024 in v3).
            st->e_used = 1;
            bt_enemy_set_alive(st, 0, 1);
            st->edmg[0] = 60.0f;
            st->epend = 0;
            st->iframe = 0.0f;
            st->p_hurtbox_frames = 0.0f;
            puf_step(&g_env);
            // Wave clear.
            st->e_used = 0;
            st->time_left = 0.0f;
            for (int t = 0; t < 150 && st->phase == 0; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            // Resolve any level-ups and buy a guide staple item (Padding) in shop.
            for (int t = 0; t < 16 && st->phase == 2; t++) {
                g_act[0] = (st->crate_kind != BT_SHOP_NONE) ? (float)BT_ACT_CRATE_TAKE : 0.0f;
                puf_step(&g_env);
            }
            if (st->phase == 1) {
                st->shop_timer = 0;
                st->shop_kind[0] = BT_SHOP_ITEM;
                st->shop_id[0] = BT_ITEM_IDX_PADDING;
                st->shop_cursed[0] = 0;
                st->shop_price_wave[0] = st->wave;
                st->materials = 500.0f;
                g_act[0] = (float)BT_ACT_BUY0;
                puf_step(&g_env);
                g_act[0] = (float)BT_ACT_SKIP;
                puf_step(&g_env);
                if (st->shop_go_pending) {
                    g_act[0] = (float)BT_ACT_HOLD;
                    puf_step(&g_env);
                }
            }
            // Lethal hit -> death.
            st->e_used = 1;
            bt_enemy_set_alive(st, 0, 1);
            st->edmg[0] = 500.0f;
            st->epend = 0;
            st->iframe = 0.0f;
            st->p_hurtbox_frames = 0.0f;
            st->hp = 1.0f;
            g_act[0] = (float)BT_ACT_HOLD;
            puf_step(&g_env);
            check(g_term[0] == 1.0f, "clamp comparison scenario reached death");
            Dict out = {0};
            Log avg = g_env.log;
            float* acc = (float*)&avg;
            for (size_t i = 0; i < sizeof(Log) / sizeof(float); i++) acc[i] /= g_env.log.n;
            puf_log(&avg, &out);
            puf_vec_log_extra(&g_env, 1, &out);
            *out_loss = (float)dict_get(&out, "rw_clamp_loss");
            *out_frac = (float)dict_get(&out, "rw_clamp_frac");
            *out_gold = (float)dict_get(&out, "rew_gold");
            dict_clear(&out);
        };

        float v2_loss = 0.0f, v2_frac = 0.0f, v2_gold = 0.0f;
        float v3_loss = 0.0f, v3_frac = 0.0f, v3_gold = 0.0f;
        run_clamp_scenario("config/brotato_d6_endless_v2.ini", &v2_loss, &v2_frac, &v2_gold);
        run_clamp_scenario("config/brotato_d6_endless_v3.ini", &v3_loss, &v3_frac, &v3_gold);
        check(v2_loss > 20.0f && v2_frac > 0.0f, "v2 incurs severe [-1, 1] clamp loss across hit/wave/death");
        check_near(v2_gold, 0.0f, 1e-6f, "v2 rw_gold == 0 produces rew_gold == 0");
        check_near(v3_loss, 0.0f, 1e-6f, "v3 achieves rw_clamp_loss == 0.0 across pickup/hit/wave/shop/death");
        check_near(v3_frac, 0.0f, 1e-6f, "v3 achieves rw_clamp_frac == 0.0 across pickup/hit/wave/shop/death");
        check(v3_gold > 0.0f, "v3 exports positive rew_gold via puf_log");
    }

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
