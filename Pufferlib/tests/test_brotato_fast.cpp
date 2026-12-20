/* Unit tests & single-thread SPS benchmark for ocean/brotato_fast. */
#include <assert.h>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "../ocean/brotato_fast/brotato_fast_core.h"

static void check_obs_finite(const float* obs) {
    for (int i = 0; i < BT_OBS_SIZE; i++) {
        assert(std::isfinite(obs[i]));
    }
}

int main() {
    /* 1. Layout & footprint invariants */
    static_assert(offsetof(BtFastState, log) == 0, "Log must sit at offset 0");
    static_assert(BT_OBS_SIZE == 448, "BT_OBS_SIZE must be 448 (7 x 64)");
    static_assert(BT_OBS_SIZE == BT_OBS_SIZE_PINNED, "BT_OBS_SIZE must match BT_OBS_SIZE_PINNED");
    static_assert(BT_ACTIONS == 35, "BT_ACTIONS must be 35");
    std::printf("sizeof(BtFastState) = %zu bytes (%.2f KiB)\n",
                sizeof(BtFastState), (double)sizeof(BtFastState) / 1024.0);
    assert(sizeof(BtFastState) < 32768);

    BtFastState s;
    std::memset(&s, 0, sizeof(s));
    bt_core_init_defaults(&s);
    s.init_seed = 42ULL;
    bt_core_reset(&s);

    /* 2. Demon initial conditions */
    assert(s.cfg_character == BT_CHARACTER_DEMON);
    assert(s.wave == 1);
    assert(s.phase == 0);
    assert(s.max_hp == 10.0f);
    assert(s.hp == 10.0f);
    assert(s.materials == 30.0f);
    assert(s.wpn_count == 1);
    assert(s.wpn_id[0] == BTF_WPN_GHOST_SCEPTER_1);

    /* 3. Observation & action mask checks in combat */
    float obs[BT_OBS_SIZE];
    unsigned char mask[BT_ACTIONS];
    bt_core_observe(&s, obs);
    check_obs_finite(obs);
    bt_action_mask(&s, mask);
    for (int a = 0; a < BT_ACT_MOVE_COUNT; a++) assert(mask[a] == 1);
    for (int a = BT_ACT_MOVE_COUNT; a < BT_ACTIONS; a++) assert(mask[a] == 0);
    assert(obs[6] == 1.0f); /* combat phase one-hot */
    assert(obs[11] > 0.0f); /* projected end-of-wave HP gain from 30 gold */

    /* 3b. Exact Endless factor + 6x Ghost Scepter Ethereal +30% Dodge + Piggy Bank */
    assert(std::fabs(btf_endless_factor(50) - 23.25f) < 1e-4f);
    for (int w = 1; w < 6; w++) s.wpn_id[w] = BTF_WPN_GHOST_SCEPTER_1;
    s.wpn_count = 6;
    btf_recompute_stats(&s);
    assert(std::fabs(s.stat_eff[4] - 30.0f) < 1e-4f); /* Ethereal 6-set = +30% Dodge! */
    bt_core_observe(&s, obs);
    assert(std::fabs(obs[23] - 0.5f) < 1e-4f); /* Dodge / 60 == 0.5 */
    bt_core_reset(&s);

    /* 4. Demon end-of-wave 50% gold -> +1 Max HP per 13 gold conversion */
    s.materials = 130.0f; /* 50% = 65 -> 5 chunks * 13 = 65 gold spent, +5 Max HP */
    float hp_before = s.stat_raw[0];
    btf_finish_wave(&s);
    assert(s.stat_raw[0] == hp_before + 5.0f);
    assert(s.materials == 65.0f);
    assert(s.phase == 1 || s.phase == 2);

    /* 5. Shop observation & Demon HP-shop purchase */
    while (s.phase == 2) {
        float rew = 0.0f, term = 0.0f;
        bt_core_observe(&s, obs);
        check_obs_finite(obs);
        bt_action_mask(&s, mask);
        int chosen = -1;
        for (int a = 0; a < BT_ACTIONS; a++) if (mask[a]) { chosen = a; break; }
        assert(chosen >= 0);
        bt_core_step(&s, chosen, &rew, &term);
    }
    assert(s.phase == 1);
    bt_core_observe(&s, obs);
    check_obs_finite(obs);
    assert(std::fabs(obs[7] - 1.0f) < 1e-5f); /* shop phase one-hot */
    bt_action_mask(&s, mask);
    for (int a = 0; a < BT_ACT_BUY0; a++) assert(mask[a] == 0); /* zero combat collision in shop! */
    assert(mask[BT_ACT_SKIP] == 1);
    assert(mask[BT_ACT_RECYCLE0] == 0); /* cannot recycle sole starting weapon! */

    /* 6. Ghost Scepter permanent +1 Max HP every 20 kills (Tier 1) */
    bt_core_reset(&s);
    float base_hp = s.stat_raw[0];
    for (int k = 0; k < 20; k++) {
        int slot = btf_activate_enemy(&s, 24, s.px + 100.0f, s.py, 0);
        assert(slot >= 0);
        btf_kill_enemy(&s, slot, 0, 0);
    }
    assert(s.stat_raw[0] == base_hp + 1.0f);

    /* 7. ArosRising Endless stack: Padding + Spicy Sauce + Tardigrade + Wave 20->21 */
    bt_core_reset(&s);
    btf_grant_item(&s, BT_ITEM_IDX_PADDING);
    btf_grant_item(&s, BT_ITEM_IDX_SPICY_SAUCE);
    btf_grant_item(&s, BT_ITEM_IDX_TARDIGRADE);
    btf_grant_item(&s, BT_ITEM_IDX_GARDEN);
    s.materials = 800.0f; /* Padding: +10 Max HP */
    btf_recompute_stats(&s);
    assert(s.max_hp >= 20.0f);
    s.wave = 20;
    btf_enter_wave(&s);
    assert(s.tardigrade_charges == 1);
    float hp_tard = s.hp;
    btf_damage_player(&s, 999.0f); /* Tardigrade must block! */
    assert(s.hp == hp_tard && s.tardigrade_charges == 0 && !s.done);
    btf_finish_wave(&s);
    assert(!s.done); /* Endless mode continues past wave 20! */
    while (s.phase != 0) {
        float rew = 0.0f, term = 0.0f;
        bt_action_mask(&s, mask);
        int act = (s.phase == 1) ? BT_ACT_SKIP : 0;
        if (!mask[act]) {
            for (int a = 0; a < BT_ACTIONS; a++) if (mask[a]) { act = a; break; }
        }
        bt_core_step(&s, act, &rew, &term);
    }
    assert(s.wave == 21);

    /* 8. v1.2 polar radar response (enemy + birth + floor gold) */
    bt_core_reset(&s);
    btf_activate_enemy(&s, 24, s.px + 64.0f, s.py, 0);    /* E, band 0, enemy channel */
    btf_spawn_birth(&s, 24, s.px - 185.0f, s.py, 0);       /* W, band 1, birth channel */
    btf_spawn_mat(&s, s.px, s.py + 64.0f, 5.0f);           /* S, band 0, gold channel */
    bt_core_observe(&s, obs);
    check_obs_finite(obs);
    assert(obs[BTF_OBS_RAD_OFF + 2] > 0.0f);  /* ch0, band0, E octant */
    assert(obs[BTF_OBS_RAD_OFF + 38] > 0.0f); /* ch1, band1, W octant */
    assert(obs[BTF_OBS_RAD_OFF + 76] > 0.0f); /* ch3, band0, S octant */
    assert(obs[BTF_OBS_EN_OFF] > 0.0f);       /* nearest enemy record */
    assert(obs[BTF_OBS_PK_OFF] > 0.0f);       /* nearest pickup record */

    /* 8b. Wave-200 scaling + 3-stream curriculum archetype test */
    s.cfg_start_wave = 200;
    bt_core_reset(&s);
    assert(s.wave == 199 && (s.phase == 1 || s.phase == 2));
    assert(s.max_hp > 500000.0f && s.materials > 5000000.0f && s.wpn_count == 6);
    bt_core_observe(&s, obs);
    check_obs_finite(obs);
    assert(obs[1] > 8.0f && obs[10] > 1.2f); /* v1.2 log-scaled max HP and materials */
    while (s.phase != 0) {
        float rew = 0.0f, term = 0.0f;
        bt_action_mask(&s, mask);
        int act = (s.phase == 1) ? BT_ACT_SKIP : 0;
        if (!mask[act]) {
            for (int a = 0; a < BT_ACTIONS; a++) if (mask[a]) { act = a; break; }
        }
        bt_core_step(&s, act, &rew, &term);
    }
    assert(s.wave == 200 && s.wave_has_boss == 1);
    s.cfg_start_wave = 1;
    btf_init_endless_curric(&s);
    assert(s.from_frontier == 1 && s.wave >= 11 && s.wave <= 210);
    s.cfg_start_wave = 1;

    /* 9. Single-thread CPU SPS benchmark (200,000 RL steps at K=4) */
    bt_core_reset(&s);
    const int N_STEPS = 200000;
    auto t0 = std::chrono::steady_clock::now();
    int waves_max = 1;
    long long episodes = 0;
    for (int step = 0; step < N_STEPS; step++) {
        bt_action_mask(&s, mask);
        int act = 0;
        if (s.phase == 0) {
            act = 1 + ((step >> 3) & 7); /* circular kiting */
        } else if (s.phase == 1) {
            act = BT_ACT_SKIP;
            for (int i = 0; i < 4; i++) {
                if (mask[BT_ACT_BUY0 + i] && s.max_hp > 6.0f) { act = BT_ACT_BUY0 + i; break; }
            }
        } else {
            for (int a = 0; a < BT_ACTIONS; a++) if (mask[a]) { act = a; break; }
        }
        float rew = 0.0f, term = 0.0f;
        bt_core_step(&s, act, &rew, &term);
        bt_core_observe(&s, obs);
        if (s.wave > waves_max) waves_max = s.wave;
        if (term > 0.5f) episodes++;
    }
    auto t1 = std::chrono::steady_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    double rl_sps = (double)N_STEPS / sec;
    std::printf("Single-thread CPU: %d RL steps in %.3f s -> %.0f RL SPS (%.0f sim ticks/s at K=4), max_wave=%d, episodes=%lld\n",
                N_STEPS, sec, rl_sps, rl_sps * 4.0, waves_max, episodes);
    std::printf("ALL BROTATO_FAST TESTS PASSED\n");
    return 0;
}
