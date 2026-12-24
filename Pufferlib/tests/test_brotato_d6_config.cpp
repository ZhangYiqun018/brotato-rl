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
    check(d5->rew.concave == 0, "default config/brotato.ini sets rw_concave == 0");
    check(d5->rew.anchor_init == 0, "default config/brotato.ini sets rw_anchor_init == 0");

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
        check_near((float)puf_ini_get(&v3, "train", "ent_coef"), 0.0005f, 1e-6f, "v3 train.ent_coef == 0.0005");
        check((int)puf_ini_get(&v3, "train", "anneal_ent_coef") == 1, "v3 train.anneal_ent_coef == 1");
        check_near((float)puf_ini_get(&v3, "train", "min_ent_coef_ratio"), 0.25f, 1e-6f, "v3 train.min_ent_coef_ratio == 0.25");
        check_near((float)puf_ini_get(&v3, "train", "menu_ent_mult"), 10.0f, 1e-6f, "v3 train.menu_ent_mult == 10.0");
        check_near((float)puf_ini_get(&v3, "train", "clip_coef"), 0.20f, 1e-6f, "v3 train.clip_coef == 0.20");
        check_near((float)puf_ini_get(&v3, "train", "vf_coef"), 1.0f, 1e-6f, "v3 train.vf_coef == 1.0");
        check_near((float)puf_ini_get(&v3, "train", "vf_clip_coef"), 1.50f, 1e-6f, "v3 train.vf_clip_coef == 1.50");
        check_near((float)puf_ini_get(&v3, "train", "max_grad_norm"), 0.50f, 1e-6f, "v3 train.max_grad_norm == 0.50");
        puf_ini_free(&v3);

        init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
        BtState* s = &g_env.state;
        check(g_env.action_repeat == 2, "v3 action_repeat == 2");
        check(s->difficulty == 6 && s->endless == 1 && s->shop_action_budget == 64 && s->shop_lock_toggle_cap == 1,
              "v3 D6 endless, shop_action_budget == 64, shop_lock_toggle_cap == 1");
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
        check(s->rew.concave == 1, "v3 rw_concave == 1");
        check(s->rew.anchor_init == 1, "v3 rw_anchor_init == 1");
        {
            float p0_v3[BT_RW_NTERMS];
            check_near(bt_reward_phi(s, p0_v3), 0.0f, 1e-6f, "v3 initial anchored Phi(s_0) == 0.0");
            // Verify snapshot restore re-anchors ep_phi0 to the restored state.
            s->stat_raw[BT_RW_STAT_MAX_HP] += 80.0f;
            s->item_owned[BT_ITEM_IDX_PADDING] = 2;
            check(bt_reward_phi(s, p0_v3) > 0.2f, "v3 pre-snapshot state has positive anchored Phi");
            BtSnapPreserve pres;
            bt_snap_capture_preserve(s, &pres);
            BtRng snap_rng;
            bt_snap_env_rng_init(&snap_rng, 377ull);
            bt_snap_post_restore(s, &pres, &snap_rng);
            check_near(bt_reward_phi(s, p0_v3), 0.0f, 1e-6f, "v3 bt_snap_post_restore re-anchors Phi(s_snap) == 0.0");
            puf_reset(&g_env);
        }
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

        // F21 Demon v3 deep-wave checks:
        // (a) 6-slot Ghost Scepter T1->T4 strictly increasing; 2xT1 -> 1xT2 decreasing.
        {
            init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
            BtState* st = &g_env.state;
            float part[BT_RW_NTERMS];
            st->wpn_count = 2;
            st->wpn_id[0] = st->wpn_id[1] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
            float phi_2t1 = bt_reward_phi(st, part);
            st->wpn_count = 1;
            st->wpn_id[0] = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_2;
            float phi_1t2 = bt_reward_phi(st, part);
            check(phi_2t1 > phi_1t2, "v3 Demon 2xT1 Ghost Scepter > 1xT2 (prevents premature combine)");

            const unsigned short gs_tiers[4] = {
                BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1,
                BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_2,
                BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_3,
                BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_4,
            };
            st->wpn_count = 6;
            for (int i = 0; i < 6; i++) st->wpn_id[i] = gs_tiers[0];
            float prev = bt_reward_phi(st, part);
            int strict_inc = 1;
            for (int tier = 1; tier <= 3; tier++) {
                for (int slot = 0; slot < 6; slot++) {
                    st->wpn_id[slot] = gs_tiers[tier];
                    float cur = bt_reward_phi(st, part);
                    if (!(cur > prev)) strict_inc = 0;
                    prev = cur;
                }
            }
            check(strict_inc, "v3 Demon 6-slot Ghost Scepter T1->T4 strictly increasing");
        }

        // (a2) F29 live Demon W1 HP-shop purchases: coupon, sharp_bullet, ghost_axe_1, ghost_flint_1
        //      all yield positive net step reward (g_rew[0] > 0) despite HP cost, with zero clamp loss.
        {
            const struct {
                int kind;
                unsigned short id;
                const char* label;
            } trades[] = {
                { BT_SHOP_ITEM, BT_ITEM_IDX_COUPON, "v3 Demon live W1 HP-shop buy Coupon yields reward > 0" },
                { BT_SHOP_ITEM, BT_ITEM_IDX_SHARP_BULLET, "v3 Demon live W1 HP-shop buy Sharp Bullet yields reward > 0" },
                { BT_SHOP_WEAPON, BT_WEAPON_IDX_WEAPON_GHOST_AXE_1, "v3 Demon live W1 HP-shop buy Ghost Axe 1 yields reward > 0" },
                { BT_SHOP_WEAPON, BT_WEAPON_IDX_WEAPON_GHOST_FLINT_1, "v3 Demon live W1 HP-shop buy Ghost Flint 1 yields reward > 0" },
            };
            for (int ti = 0; ti < 4; ti++) {
                init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
                BtState* st = &g_env.state;
                st->wave = 1;
                st->stat_raw[BT_RW_STAT_MAX_HP] = 12.0f;
                st->p_max_hp = 12.0f;
                st->max_hp = 12.0f;
                st->hp = 12.0f;
                st->materials = 0.0f;
                st->phase = 1;
                st->shop_timer = 0;
                st->shop_actions_used = 0;
                st->shop_available = 0xFu;
                st->shop_kind[0] = (unsigned char)trades[ti].kind;
                st->shop_id[0] = trades[ti].id;
                st->shop_cursed[0] = 0;
                st->shop_meca[0] = 0;
                st->shop_price_wave[0] = 1;
                st->shop_locked[0] = 0;
                g_act[0] = (float)BT_ACT_BUY0;
                puf_step(&g_env);
                check(st->shop_kind[0] == BT_SHOP_NONE, "v3 Demon live W1 HP-shop trade succeeded");
                check(g_rew[0] > 0.0f, trades[ti].label);
                check_near(g_env.steps.episode_clamp_sum, 0.0f, 1e-6f, "v3 Demon live W1 HP-shop trade zero clamp loss");
            }
        }

        // (b) Demon W11->W12 with 500 gold (without and with Padding) + W12 wave-end conversion:
        //     net potential non-negative and zero clamp loss.
        for (int has_pad = 0; has_pad <= 1; has_pad++) {
            init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
            BtState* st = &g_env.state;
            st->wave = 11;
            st->stat_raw[BT_RW_STAT_MAX_HP] = 200.0f;
            st->p_max_hp = 200.0f;
            st->max_hp = 200.0f;
            st->hp = 200.0f;
            st->materials = 500.0f;
            st->item_owned[BT_ITEM_IDX_PADDING] = (unsigned short)has_pad;
            st->e_used = 0;
            st->time_left = 0.0f;
            for (int t = 0; t < 150 && st->phase == 0; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            for (int t = 0; t < 16 && st->phase == 2; t++) {
                g_act[0] = (st->crate_kind != BT_SHOP_NONE) ? (float)BT_ACT_CRATE_TAKE : 0.0f;
                puf_step(&g_env);
            }
            if (st->phase == 1) {
                g_act[0] = (float)BT_ACT_SKIP;
                puf_step(&g_env);
                for (int t = 0; t < 8 && st->shop_go_pending; t++) {
                    g_act[0] = (float)BT_ACT_HOLD;
                    puf_step(&g_env);
                }
            }
            check(st->wave == 12, "v3 Demon transitioned W11 -> W12");
            st->materials = 500.0f;
            st->e_used = 0;
            float p_before[BT_RW_NTERMS], p_after[BT_RW_NTERMS];
            bt_reward_phi(st, p_before);
            st->time_left = 0.0f;
            for (int t = 0; t < 150 && st->phase == 0; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            bt_reward_phi(st, p_after);
            check((p_after[0] + p_after[3]) >= (p_before[0] + p_before[3]),
                  "v3 Demon W12 wave-end 50% gold->HP conversion does not invert potential");
            check_near(g_env.steps.episode_clamp_sum, 0.0f, 1e-6f,
                       "v3 Demon W11->W12 & W12 conversion incurs rw_clamp_loss == 0.0");
            check(g_env.steps.episode_clamp_cnt == 0,
                  "v3 Demon W11->W12 & W12 conversion incurs rw_clamp_frac == 0.0");
        }

        // (c) Demon W20->W21 with 500 harvesting decaying 20%: rw_clamp_loss == 0.0.
        {
            init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
            BtState* st = &g_env.state;
            st->wave = 21;
            st->stat_raw[BT_RW_STAT_MAX_HP] = 300.0f;
            st->p_max_hp = 300.0f;
            st->max_hp = 300.0f;
            st->hp = 300.0f;
            st->stat_raw[BT_RW_STAT_HARVESTING] = 500.0f;
            st->harvest = 500.0f;
            st->e_used = 0;
            st->time_left = 0.0f;
            for (int t = 0; t < 150 && st->phase == 0; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            check(st->harvest < 500.0f, "v3 Demon W21 harvesting decayed by 20%");
            check_near(g_env.steps.episode_clamp_sum, 0.0f, 1e-6f,
                       "v3 Demon W21 harvesting 500->400 decay incurs rw_clamp_loss == 0.0");
            check(g_env.steps.episode_clamp_cnt == 0,
                  "v3 Demon W21 harvesting 500->400 decay incurs rw_clamp_frac == 0.0");
        }
    }

    // Verify config/brotato_d6_endless_all74_v3.ini across all 74 characters:
    // config fields, combat kill/pickup, shop buy/combine, deep-wave injection, death,
    // zero clamp loss/frac, and bounded |dPhi| < 0.4 on single-step shop trades.
    {
        Ini a74 = {0};
        puf_ini_load_env_with_config(&a74, "brotato", "config/brotato_d6_endless_all74_v3.ini", 0, NULL);
        Dict* env_sec = puf_ini_section(&a74, "env", 0);
        check(std::strcmp(dict_get_str(env_sec, "characters"), "all") == 0,
              "all74_v3 env.characters == all");
        check(std::strcmp(dict_get_str(env_sec, "starting_weapons"), "auto") == 0,
              "all74_v3 env.starting_weapons == auto");
        check(std::strcmp(dict_get_str(env_sec, "roster_weighting"), "adaptive") == 0,
              "all74_v3 env.roster_weighting == adaptive");
        check(std::strcmp(dict_get_str(env_sec, "rw_guide_character"), "demon") == 0,
              "all74_v3 env.rw_guide_character == demon");
        check((int)puf_ini_get(&a74, "env", "rw_concave") == 1, "all74_v3 env.rw_concave == 1");
        check((int)puf_ini_get(&a74, "env", "rw_anchor_init") == 1, "all74_v3 env.rw_anchor_init == 1");
        check_near((float)puf_ini_get(&a74, "env", "rw_auto_role"), 0.05f, 1e-6f,
                   "all74_v3 env.rw_auto_role == 0.05");
        check((int)puf_ini_get(&a74, "vec", "total_agents") == 8192, "all74_v3 vec.total_agents == 8192");
        check_near((float)puf_ini_get(&a74, "train", "gamma"), 0.9995f, 1e-6f, "all74_v3 train.gamma == 0.9995");
        check_near((float)puf_ini_get(&a74, "train", "learning_rate"), 0.0025f, 1e-6f, "all74_v3 train.learning_rate == 0.0025");
        check_near((float)puf_ini_get(&a74, "train", "ent_coef"), 0.0005f, 1e-6f, "all74_v3 train.ent_coef == 0.0005");
        check_near((float)puf_ini_get(&a74, "train", "min_ent_coef_ratio"), 0.25f, 1e-6f, "all74_v3 train.min_ent_coef_ratio == 0.25");
        check_near((float)puf_ini_get(&a74, "train", "menu_ent_mult"), 10.0f, 1e-6f, "all74_v3 train.menu_ent_mult == 10.0");
        check((int)puf_ini_get(&a74, "env", "shop_lock_toggle_cap") == 1, "all74_v3 env.shop_lock_toggle_cap == 1");
        puf_ini_free(&a74);

        Ini az = {0};
        puf_ini_load_env_with_config(&az, "brotato", "config/brotato_d6_endless_all74_allzones_v3.ini", 0, NULL);
        check((int)puf_ini_get(&az, "env", "shop_lock_toggle_cap") == 1, "all74_allzones_v3 env.shop_lock_toggle_cap == 1");
        check_near((float)puf_ini_get(&az, "train", "menu_ent_mult"), 10.0f, 1e-6f, "all74_allzones_v3 train.menu_ent_mult == 10.0");
        puf_ini_free(&az);

        Ini def_ini = {0};
        puf_ini_load_env_with_config(&def_ini, "brotato", NULL, 0, NULL);
        check_near((float)puf_ini_get(&def_ini, "train", "menu_ent_mult"), 1.0f, 1e-6f, "default brotato.ini train.menu_ent_mult == 1.0");
        puf_ini_free(&def_ini);

        int all74_zero_clamp = 1;
        int all74_shop_bound = 1;
        int all74_died_clean = 1;
        int all74_anchor_zero = 1;
        for (int cid = 0; cid < BT_NCHARACTERS; cid++) {
            char arg_ch[96];
            std::snprintf(arg_ch, sizeof(arg_ch), "--env.characters=%s", BT_CHARACTERS[cid].name);
            char arg_rw[] = "--env.roster_weighting=uniform";
            char* argv_c[] = { arg_ch, arg_rw };
            init_and_reset_from_ini("config/brotato_d6_endless_all74_v3.ini", 2, argv_c);
            BtState* st = &g_env.state;
            if (st->character != (unsigned short)cid) {
                all74_zero_clamp = 0;
                break;
            }
            {
                float p0_c[BT_RW_NTERMS];
                if (std::fabs(bt_reward_phi(st, p0_c)) > 1e-6f) all74_anchor_zero = 0;
            }
            // Combat: floor gold pickup + low-HP enemy kill.
            st->stat_raw[BT_RW_STAT_MAX_HP] += 120.0f;
            st->p_max_hp = bt_maxf(st->p_max_hp, 120.0f);
            st->max_hp = st->p_max_hp;
            st->hp = st->p_max_hp;
            st->e_used = 1;
            bt_enemy_set_alive(st, 0, 1);
            st->ex[0] = st->px + 180.0f;
            st->ey[0] = st->py;
            st->ehp[0] = 1.0;
            st->emax[0] = 1.0;
            st->matalive[0] = 1;
            st->matcount = 1;
            st->mat_used = 1;
            st->matx[0] = st->px;
            st->maty[0] = st->py;
            st->matval[0] = 15;
            st->mat_mob[0] = -1;
            st->mat_by[0] = 0;
            st->mat_attr[0] = 1;
            st->mat_arc[0][BT_LOOT_ARC_MON] = 1.0f;
            st->mat_rot[0] = 0.0f;
            for (int t = 0; t < 6; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            // Deep-wave state injection (W21 high stats + high materials) & wave clear into shop.
            st->wave = 21;
            st->stat_raw[BT_RW_STAT_HARVESTING] = 450.0f;
            st->harvest = 450.0f;
            st->stat_raw[BT_RW_STAT_LUCK] = 250.0f;
            st->stat_raw[BT_RW_STAT_MELEE_DAMAGE] = 180.0f;
            st->stat_raw[BT_RW_STAT_RANGED_DAMAGE] = 180.0f;
            st->materials = 1200.0f;
            st->e_used = 0;
            st->time_left = 0.0f;
            for (int t = 0; t < 150 && st->phase == 0; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            for (int t = 0; t < 24 && st->phase == 2; t++) {
                g_act[0] = (st->crate_kind != BT_SHOP_NONE) ? (float)BT_ACT_CRATE_TAKE : 0.0f;
                puf_step(&g_env);
            }
            // Shop: inject high-tier matching weapon + high-value item trade and buy all 4 slots,
            // checking single-step |dPhi| < 0.4 on every purchase.
            if (st->phase == 1) {
                st->shop_timer = 0;
                st->materials = 2500.0f;
                if (BT_CHARACTERS[cid].hp_shop) {
                    st->stat_raw[BT_RW_STAT_MAX_HP] += 250.0f;
                    st->p_max_hp += 250.0f;
                    st->max_hp = st->p_max_hp;
                    st->hp = st->p_max_hp;
                }
                if (st->weapon_slot_limit > 0 &&
                    st->starting_weapon != BT_WEAPON_NONE &&
                    st->starting_weapon < (unsigned short)BT_NWEAPONS) {
                    unsigned short top_w = st->starting_weapon;
                    while (BT_WEAPONS[top_w].upgrades_into != BT_WEAPON_NONE) {
                        top_w = BT_WEAPONS[top_w].upgrades_into;
                    }
                    st->shop_kind[0] = BT_SHOP_WEAPON;
                    st->shop_id[0] = top_w;
                    st->shop_cursed[0] = 0;
                    st->shop_price_wave[0] = st->wave;
                }
                st->shop_kind[1] = BT_SHOP_ITEM;
                st->shop_id[1] = BT_ITEM_IDX_PADDING;
                st->shop_cursed[1] = 0;
                st->shop_price_wave[1] = st->wave;
                for (int slot = 0; slot < 4; slot++) {
                    if (st->phase != 1) break;
                    float pt[BT_RW_NTERMS];
                    float phi_before = bt_reward_phi(st, pt);
                    g_act[0] = (float)(BT_ACT_BUY0 + slot);
                    puf_step(&g_env);
                    float phi_after = bt_reward_phi(st, pt);
                    if (std::fabs(phi_after - phi_before) >= 0.4f) {
                        std::printf("  char %s shop slot %d |dPhi|=%.4f >= 0.4\n",
                                    BT_CHARACTERS[cid].name, slot, std::fabs(phi_after - phi_before));
                        all74_shop_bound = 0;
                    }
                }
                g_act[0] = (float)BT_ACT_SKIP;
                puf_step(&g_env);
                for (int t = 0; t < 8 && st->shop_go_pending; t++) {
                    g_act[0] = (float)BT_ACT_HOLD;
                    puf_step(&g_env);
                }
            }
            // Terminal death step.
            st->hp = 0.0f;
            g_act[0] = (float)BT_ACT_HOLD;
            puf_step(&g_env);
            if (g_term[0] != 1.0f) all74_died_clean = 0;
            Dict out = {0};
            puf_vec_log_extra(&g_env, 1, &out);
            float closs = (float)dict_get(&out, "rw_clamp_loss");
            float cfrac = (float)dict_get(&out, "rw_clamp_frac");
            dict_clear(&out);
            if (!(std::fabs(closs) <= 1e-6f && std::fabs(cfrac) <= 1e-6f)) {
                std::printf("  char %s clamp loss=%.6f frac=%.6f\n",
                            BT_CHARACTERS[cid].name, closs, cfrac);
                all74_zero_clamp = 0;
            }
        }
        check(all74_anchor_zero, "all74_v3 all 74 characters start with anchored Phi(s_0) == 0.0");
        check(all74_died_clean, "all74_v3 all 74 characters reach terminal death cleanly");
        check(all74_shop_bound, "all74_v3 all 74 characters keep single-step shop |dPhi| < 0.4");
        check(all74_zero_clamp, "all74_v3 all 74 characters achieve rw_clamp_loss == 0.0 and rw_clamp_frac == 0.0");
    }

    // F33: pacifist / survivor / beast_master reward shaping and shop_lock_toggle_cap=1 lifecycle.
    {
        float part[BT_RW_NTERMS];
        char arg_rw[] = "--env.roster_weighting=uniform";

        // 1. Pacifist: melee/attack_speed/crit do not raise Phi; armor/dodge/max_hp/harvesting strictly raise Phi.
        {
            char arg_ch[] = "--env.characters=pacifist";
            char* argv_c[] = { arg_ch, arg_rw };
            init_and_reset_from_ini("config/brotato_d6_endless_all74_v3.ini", 2, argv_c);
            BtState* st = &g_env.state;
            float phi0 = bt_reward_phi(st, part);
            st->stat_raw[BT_RW_STAT_MELEE_DAMAGE] += 20.0f;
            st->stat_raw[BT_RW_STAT_ATTACK_SPEED] += 30.0f;
            st->stat_raw[BT_RW_STAT_CRIT_CHANCE] += 25.0f;
            float phi_off = bt_reward_phi(st, part);
            check_near(phi_off, phi0, 1e-6f, "pacifist melee/attack_speed/crit do not increase bt_reward_phi");

            float prev = phi_off;
            st->stat_raw[BT_RW_STAT_ARMOR] += 4.0f;
            float p_arm = bt_reward_phi(st, part);
            check(p_arm > prev, "pacifist +armor strictly increases bt_reward_phi");
            prev = p_arm;
            st->stat_raw[BT_RW_STAT_DODGE] += 15.0f;
            float p_ddg = bt_reward_phi(st, part);
            check(p_ddg > prev, "pacifist +dodge strictly increases bt_reward_phi");
            prev = p_ddg;
            st->stat_raw[BT_RW_STAT_MAX_HP] += 15.0f;
            float p_hp = bt_reward_phi(st, part);
            check(p_hp > prev, "pacifist +max_hp strictly increases bt_reward_phi");
            prev = p_hp;
            st->stat_raw[BT_RW_STAT_HARVESTING] += 20.0f;
            float p_harv = bt_reward_phi(st, part);
            check(p_harv > prev, "pacifist +harvesting strictly increases bt_reward_phi");
        }

        // 2. Survivor: luck and defensive stats yield Layer 2 phi_role > 0.
        {
            char arg_ch[] = "--env.characters=survivor";
            char* argv_c[] = { arg_ch, arg_rw };
            init_and_reset_from_ini("config/brotato_d6_endless_all74_v3.ini", 2, argv_c);
            BtState* st = &g_env.state;
            st->stat_raw[BT_RW_STAT_LUCK] += 20.0f;
            bt_reward_phi(st, part);
            float role_luck = part[7];
            check(role_luck > 0.0f, "survivor +luck yields Layer 2 phi_role > 0");
            st->stat_raw[BT_RW_STAT_MAX_HP] += 15.0f;
            st->stat_raw[BT_RW_STAT_ARMOR] += 5.0f;
            bt_reward_phi(st, part);
            check(part[7] > role_luck, "survivor +defense further increases Layer 2 phi_role");
        }

        // 3. Beast Master: attack_speed does not increase Phi; melee/elemental or pet item strictly increase Phi.
        {
            char arg_ch[] = "--env.characters=beast_master";
            char* argv_c[] = { arg_ch, arg_rw };
            init_and_reset_from_ini("config/brotato_d6_endless_all74_v3.ini", 2, argv_c);
            BtState* st = &g_env.state;
            float phi0 = bt_reward_phi(st, part);
            st->stat_raw[BT_RW_STAT_ATTACK_SPEED] += 40.0f;
            float phi_aspd = bt_reward_phi(st, part);
            check_near(phi_aspd, phi0, 1e-6f, "beast_master +attack_speed does not increase bt_reward_phi");

            st->stat_raw[BT_RW_STAT_MELEE_DAMAGE] += 12.0f;
            float phi_melee = bt_reward_phi(st, part);
            check(phi_melee > phi_aspd, "beast_master +melee_damage strictly increases bt_reward_phi");
            st->stat_raw[BT_RW_STAT_ELEMENTAL_DAMAGE] += 12.0f;
            float phi_elem = bt_reward_phi(st, part);
            check(phi_elem > phi_melee, "beast_master +elemental_damage strictly increases bt_reward_phi");

            const BtCharRewardDef* bm_rw = &BT_CHAR_REWARDS[BT_CHARACTER_BEAST_MASTER];
            check(bm_rw->item_count > 0, "beast_master has pet reward items");
            unsigned short pet_idx = BT_CHAR_RW_ITEMS[bm_rw->item_first].item;
            st->item_owned[pet_idx] += 1;
            float phi_pet = bt_reward_phi(st, part);
            check(phi_pet > phi_elem, "beast_master +pet item strictly increases bt_reward_phi");
        }

        // 4. shop_lock_toggle_cap=1: same-visit lock blocks immediate unlock; next wave resets toggles
        //    so a carried locked slot can be bought directly or unlocked once.
        {
            auto enter_shop = [&](BtState* st) {
                st->e_used = 0;
                st->time_left = 0.0f;
                for (int t = 0; t < 150 && st->phase == 0; t++) {
                    g_act[0] = (float)BT_ACT_HOLD;
                    puf_step(&g_env);
                }
                for (int t = 0; t < 24 && st->phase == 2; t++) {
                    g_act[0] = (st->crate_kind != BT_SHOP_NONE) ? (float)BT_ACT_CRATE_TAKE : 0.0f;
                    puf_step(&g_env);
                }
            };

            init_and_reset_from_ini("config/brotato_d6_endless_v3.ini", 0, NULL);
            BtState* st = &g_env.state;
            st->stat_raw[BT_RW_STAT_MAX_HP] = 200.0f;
            st->p_max_hp = 200.0f;
            st->max_hp = 200.0f;
            st->hp = 200.0f;
            enter_shop(st);
            check(st->phase == 1 && st->shop_lock_toggle_cap == 1, "lock_cap=1 entered W1 shop");
            st->shop_timer = 0;
            st->shop_kind[0] = BT_SHOP_ITEM;
            st->shop_id[0] = BT_ITEM_IDX_COUPON;
            st->shop_locked[0] = 0;
            st->shop_kind[1] = BT_SHOP_ITEM;
            st->shop_id[1] = BT_ITEM_IDX_PADDING;
            st->shop_locked[1] = 0;
            check(bt_action_legal(st, BT_ACT_LOCK0) == 1 && bt_action_legal(st, BT_ACT_LOCK0 + 1) == 1,
                  "lock_cap=1 unlocked slots 0 and 1 can be locked on entry");
            g_act[0] = (float)BT_ACT_LOCK0;
            puf_step(&g_env);
            g_act[0] = (float)(BT_ACT_LOCK0 + 1);
            puf_step(&g_env);
            check(st->shop_locked[0] != 0 && st->shop_locked[1] != 0, "lock_cap=1 locked slots 0 and 1");
            check(bt_action_legal(st, BT_ACT_LOCK0) == 0 && bt_action_legal(st, BT_ACT_LOCK0 + 1) == 0,
                  "lock_cap=1 blocks same-visit unlock after lock");

            // Advance to next wave shop carrying locked offers in slots 0 and 1.
            g_act[0] = (float)BT_ACT_SKIP;
            puf_step(&g_env);
            for (int t = 0; t < 8 && st->shop_go_pending; t++) {
                g_act[0] = (float)BT_ACT_HOLD;
                puf_step(&g_env);
            }
            check(st->phase == 0 && st->wave == 2, "lock_cap=1 advanced to wave 2");
            enter_shop(st);
            check(st->phase == 1, "lock_cap=1 entered W2 shop");
            st->shop_timer = 0;
            st->stat_raw[BT_RW_STAT_MAX_HP] = 200.0f;
            st->p_max_hp = 200.0f;
            st->max_hp = 200.0f;
            st->hp = 200.0f;
            check(st->shop_kind[0] == BT_SHOP_ITEM && st->shop_id[0] == BT_ITEM_IDX_COUPON &&
                  st->shop_kind[1] == BT_SHOP_ITEM && st->shop_id[1] == BT_ITEM_IDX_PADDING &&
                  st->shop_lock_toggles == 0,
                  "lock_cap=1 preserved carried offers into W2 shop and reset shop_lock_toggles");
            check(bt_action_legal(st, BT_ACT_BUY0) == 1,
                  "lock_cap=1 carried slot 0 is directly buyable in W2 shop");
            check(bt_action_legal(st, BT_ACT_LOCK0 + 1) == 1,
                  "lock_cap=1 carried slot 1 has 1 toggle available in W2 shop");

            // Buy slot 0 (clears offer) and verify a locked slot in W2 can be unlocked once then blocked.
            g_act[0] = (float)BT_ACT_BUY0;
            puf_step(&g_env);
            check(st->shop_kind[0] == BT_SHOP_NONE && st->shop_locked[0] == 0,
                  "lock_cap=1 buying carried slot 0 clears offer and lock");
            st->shop_locked[1] = 1;
            check(bt_action_legal(st, BT_ACT_LOCK0 + 1) == 1,
                  "lock_cap=1 locked slot 1 with reset toggles can be unlocked once in W2 shop");
            g_act[0] = (float)(BT_ACT_LOCK0 + 1);
            puf_step(&g_env);
            check(st->shop_locked[1] == 0, "lock_cap=1 unlocked slot 1 once in W2 shop");
            check(bt_action_legal(st, BT_ACT_LOCK0 + 1) == 0,
                  "lock_cap=1 blocks re-locking slot 1 in same visit after unlock");
        }
    }

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
