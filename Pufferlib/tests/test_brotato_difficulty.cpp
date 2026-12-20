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

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
