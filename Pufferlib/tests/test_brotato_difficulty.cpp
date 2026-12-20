/* tests/test_brotato_difficulty.cpp
 *
 * The run's difficulty effects (ItemService.difficulties, applied to player 0 by
 * run_data.gd:944-948) as the core derives them at every reset:
 *   entity_service.gd:53/80/106  danger_factor = max(0.01, 1 + value/100)
 *   item_service.gd:1091-1094    base_inflation = (1 + inflation_modifier/100)/10
 *                                when the modifier is set, else 0.1
 *   run_data.gd:1027-1035        double_boss -> two final-wave bosses
 */

#include "../ocean/brotato/brotato_core.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}
static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(bt_fabsf(got - want) <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.6f want %.6f)\n", msg, got, want);
    }
}

static BtState A;

static void run_at(int difficulty) {
    bt_core_init(&A, 99u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.difficulty = (unsigned char)difficulty;
    bt_core_reset(&A);
}

int main(void) {
    printf("[1] every difficulty row reaches the run factors\n");
    for (int d = 0; d < BT_NDIFFICULTIES; d++) {
        run_at(d);
        BT_CONST_PTR(BtDifficulty) D = &BT_DIFFICULTIES[d];
        check_near(A.danger_hp, 1.0f + (float)D->enemy_health / 100.0f, 1e-6f, "danger_hp from danger_enemy_health");
        check_near(A.danger_dmg, 1.0f + (float)D->enemy_damage / 100.0f, 1e-6f, "danger_dmg from danger_enemy_damage");
        check_near(A.danger_speed, 1.0f + (float)D->enemy_speed / 100.0f, 1e-6f, "danger_speed from danger_enemy_speed");
        float infl = D->inflation_modifier > 0 ? (1.0f + (float)D->inflation_modifier / 100.0f) / 10.0f : 0.1f;
        check_near(A.base_inflation, infl, 1e-6f, "base_inflation from inflation_modifier");
    }

    printf("[2] Danger 6 against Danger 5\n");
    {
        check(BT_NDIFFICULTIES == 7, "difficulties 0..6");
        run_at(5);
        check_near(A.danger_hp, 1.4f, 1e-6f, "D5 enemy health +40%");
        check_near(A.danger_speed, 1.0f, 0.0f, "D5 has no enemy speed bonus");
        check_near(A.base_inflation, 0.1f, 0.0f, "D5 keeps the default inflation");
        float s5 = bt_enemy_final_speed(&A, 300.0f, 0.0f);
        run_at(6);
        check_near(A.danger_hp, 1.6f, 1e-6f, "D6 enemy health +60%");
        check_near(A.danger_dmg, 1.6f, 1e-6f, "D6 enemy damage +60%");
        check_near(A.danger_speed, 1.1f, 1e-6f, "D6 enemy speed +10%");
        check_near(A.base_inflation, 0.11f, 1e-7f, "D6 inflation 0.11");
        check_near(bt_enemy_final_speed(&A, 300.0f, 0.0f), bt_roundf(s5 * 1.1f), 0.0f,
                   "D6 final enemy speed = round(D5 speed * 1.1)");
        check(BT_DIFFICULTIES[6].double_boss && BT_DIFFICULTIES[5].double_boss &&
              !BT_DIFFICULTIES[4].double_boss, "double_boss from D5 up");
        check(BT_DIFFICULTIES[6].bullet_hell_event && BT_DIFFICULTIES[6].fog_of_war_event &&
              !BT_DIFFICULTIES[5].bullet_hell_event, "nightmare events only at D6");
        check(BT_ELITE_NB_BY_DIFFICULTY[6] == 3 && BT_ELITE_NB_BY_DIFFICULTY[1] == 0 &&
              BT_ELITE_NB_BY_DIFFICULTY[3] == 1, "elites per batch by difficulty");
    }

    printf("[3] endless extra groups draw from the nightmare roster above Danger 5\n");
    for (int zone = 0; zone < BT_ZONES; zone++) {
        int outside[2] = { 0, 0 }, generated[2] = { 0, 0 };
        for (int roster = 0; roster < 2; roster++) {
            bt_core_init(&A, 500u + (bt_u64)zone, zone, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
            A.difficulty = (unsigned char)(roster ? 6 : 5);
            A.endless = 1;
            bt_core_reset(&A);
            for (int w = 21; w <= 40; w++) {
                A.wave = w;
                bt_build_live_groups(&A);
                for (int g = 0; g < A.n_live_groups; g++) {
                    if (A.lg_dynamic[g] != 1) continue;
                    generated[roster]++;
                    int in_own = 0, in_default = 0;
                    for (int r = 0; r < (int)BT_ZONE_NENDLESS_KINDS[roster][zone]; r++)
                        if (BT_ZONE_ENDLESS_KINDS[roster][zone][r] == A.lg_kind[g]) in_own = 1;
                    for (int r = 0; r < (int)BT_ZONE_NENDLESS_KINDS[0][zone]; r++)
                        if (BT_ZONE_ENDLESS_KINDS[0][zone][r] == A.lg_kind[g]) in_default = 1;
                    check(in_own, "a generated kind comes from the roster of its difficulty");
                    if (!in_default) outside[roster]++;
                }
            }
        }
        check(generated[0] > 0 && generated[1] > 0, "endless waves generate extra groups");
        check(outside[0] == 0, "Danger 5 never leaves the default roster");
        check(outside[1] > 0, "Danger 6 draws nightmare-only kinds");
    }

    printf("[4] nightmare event schedule (run_data.gd:1067-1123)\n");
    {
        int ok_first = 1, ok_batch = 1, ok_disjoint = 1, ok_elite = 1, ok_tenth = 1;
        int fog_counts[20] = { 0 };
        for (int seed = 0; seed < 200; seed++) {
            bt_core_init(&A, 900u + (bt_u64)seed, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
            A.difficulty = 6;
            bt_core_reset(&A);
            int fog_lo = 0, fog_hi = 0, bh_hi = 0, fog1 = 0;
            for (int w = 1; w <= 19; w++) {
                int fog = bt_nm_has(A.nm_fog_mask, A.nm_origin, w);
                int bh = bt_nm_has(A.nm_bh_mask, A.nm_origin, w);
                if (fog) fog_counts[w]++;
                if (fog && w >= 5 && w <= 7) { fog_lo++; fog1 = w; }
                if (fog && w >= 11) fog_hi++;
                if (bh && w >= 11) bh_hi++;
                if (w >= 11 && fog && bh) ok_disjoint = 0;
                if (w >= 11 && (fog || bh) &&
                    (bt_wave_has_elite_event(&A, w, 0) || bt_wave_has_elite_event(&A, w, 1))) ok_elite = 0;
                if ((fog || bh) && w % 10 == 0 && w != 10) ok_tenth = 0;
            }
            int bh_groups[4][2] = { { 1, 2 }, { 3, 4 }, { 5, 7 }, { 8, 10 } };
            for (int g = 0; g < 4; g++) {
                int hits = 0;
                for (int w = bh_groups[g][0]; w <= bh_groups[g][1]; w++)
                    hits += bt_nm_has(A.nm_bh_mask, A.nm_origin, w);
                if (hits != 1) ok_first = 0;
            }
            if (fog_lo != 1 || bt_nm_has(A.nm_bh_mask, A.nm_origin, fog1)) ok_first = 0;
            if (fog_hi != 2 || bh_hi != 3) ok_batch = 0;
        }
        check(ok_first, "first batch: fog in 5-7, one bullet hell in each of 1-2, 3-4, 5-7 (not the fog wave), 8-10");
        check(ok_batch, "decade batch: two fog and three bullet-hell waves in 11-19");
        check(ok_disjoint, "a decade wave carries at most one event");
        check(ok_elite, "no event on an elite or horde wave");
        check(ok_tenth, "wave 20 never carries an event");
        check(fog_counts[5] > 0 && fog_counts[6] > 0 && fog_counts[7] > 0, "every first fog wave occurs");

        bt_core_init(&A, 77u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        A.difficulty = 5;
        bt_core_reset(&A);
        check(A.nm_fog_mask == 0u && A.nm_bh_mask == 0u, "Danger 5 schedules no nightmare events");

        bt_core_init(&A, 78u, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        A.difficulty = 6;
        bt_core_reset(&A);
        int pending = 0;
        for (int w = 11; w <= 19; w++)
            pending += bt_nm_has(A.nm_fog_mask, A.nm_origin, w) + bt_nm_has(A.nm_bh_mask, A.nm_origin, w);
        A.wave = 10;
        bt_schedule_elites_endless(&A, 20, 0.0f);
        int kept = 0, next = 0;
        for (int w = 11; w <= 19; w++)
            kept += bt_nm_has(A.nm_fog_mask, A.nm_origin, w) + bt_nm_has(A.nm_bh_mask, A.nm_origin, w);
        for (int w = 21; w <= 29; w++)
            next += bt_nm_has(A.nm_fog_mask, A.nm_origin, w) + bt_nm_has(A.nm_bh_mask, A.nm_origin, w);
        check(kept == pending && pending == 5, "the wave-10 reschedule keeps waves 11-19");
        check(next == 5, "and adds two fog plus three bullet-hell waves in 21-29");
        unsigned int fog_before = A.nm_fog_mask;
        bt_schedule_elites_endless(&A, 20, 0.0f);
        check(A.nm_fog_mask == fog_before, "a base already generated is a no-op");
    }

    printf("[5] wave start: fog excludes bullet hell, holes suppress it\n");
    {
        bt_core_init(&A, 79u, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
        A.difficulty = 6;
        bt_core_reset(&A);
        A.nm_origin = 0;
        A.nm_fog_mask = 1u << 3;
        A.nm_bh_mask = (1u << 3) | (1u << 4) | (1u << 5);
        A.wave = 3;
        bt_nightmare_wave_start(&A);
        check(A.wave_fog && !A.wave_bullet_hell, "a fog wave never starts a bullet hell");
        A.wave = 5;
        bt_nightmare_wave_start(&A);
        check(!A.wave_fog && A.wave_bullet_hell, "a scheduled bullet-hell wave starts one");
        check(BT_ZONE_WAVES[2][3].spawn_holes, "jungle wave 4 spawns holes");
        A.wave = 4;
        bt_nightmare_wave_start(&A);
        check(!A.wave_bullet_hell, "a hole wave suppresses the scheduled bullet hell");
        A.constant_projectile = 2;
        bt_nightmare_wave_start(&A);
        check(A.wave_bullet_hell, "constant_projectile 2 keeps it on a hole wave");
        A.difficulty = 5;
        A.constant_projectile = 1;
        bt_nightmare_wave_start(&A);
        check(!A.wave_bullet_hell && !A.wave_fog, "no nightmare events below Danger 6");
    }

    printf("[6] boss.gd:44-54 low-wave discounts and _damage_percent_modifier\n");
    {
        int garg = -1;
        for (int i = 0; i < BT_NKINDS; i++)
            if (BT_KIND_NAME[i] && !strcmp(BT_KIND_NAME[i], "gargoyle")) garg = i;
        int waves[3] = { 8, 12, 13 };
        float hp_f[3] = { 0.5f, 0.75f, 1.0f };
        float pct[3] = { 0.0f, -25.0f, 0.0f };
        for (int c = 0; c < 3; c++) {
            run_at(6);
            A.wave = waves[c];
            for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
            bt_spawn_kind_at(&A, 0, garg, 600.0f, 600.0f, 0);
            BT_CONST_PTR(BtUnitKind) K = &BT_KINDS[garg];
            float w1 = (float)(waves[c] - 1);
            float hp = bt_enemy_final_health(&A, bt_floorf(K->hp + K->hp_grow * w1), 0.0f);
            if (hp_f[c] != 1.0f) hp = bt_roundf(hp * hp_f[c]);
            check_near(A.emax[0], hp, 0.5f, "elite hp factor by wave");
            check_near(A.e_dmg_pct[0], pct[c], 0.0f, "reset_damage_stat(-25) only for waves 9-12");
            check_near(A.edmg[0], bt_enemy_final_damage(&A, K->dmg + K->dmg_grow * w1, pct[c]), 0.0f,
                       "contact damage follows the percent");
        }
        run_at(6);
        A.wave = 10;
        for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
        bt_spawn_kind_at(&A, 0, garg, 600.0f, 600.0f, 0);
        BtAttack S = BT_ATTACKS[garg];
        int before = A.pr_used;
        bt_fire_shot(&A, 0, S, 1.0f, 0.0f);
        float want = bt_maxf(1.0f, bt_enemy_final_damage(&A, S.damage + S.damage_grow * 9.0f, -25.0f));
        check(S.beh == BT_BEH_SHOOT && A.pr_used > before && A.prdmg[before] == want,
              "set_attack_behavior_damage: projectile_damage uses _damage_percent_modifier");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
