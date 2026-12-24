/* tests/test_brotato_puddles.cpp
 *
 * DLC 2 evolution puddles.
 *   global/gpe_spawner.gd:31-110                 pools, eviction, sizes
 *   entities/gpe/acid_puddle, petrol_puddle      init, spawn tween, lifetime
 *   projectiles/bullet_enemy/enemy_projectile.gd:41-45, projectile.gd:189-215
 *   jungle/basic/ankylosaurus/ankylosaurus.gd:18-30
 *   entities/units/player/player.gd:237, 1348-1445
 */

#include "../ocean/brotato/brotato_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}
static void check_near(double got, double want, double tol, const char* msg) {
    g_checks++;
    if (!(fabs(got - want) <= tol)) {
        g_failures++;
        printf("  FAIL: %s (got %.6f want %.6f)\n", msg, got, want);
    }
}

static BtState A;

static int find_kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; i++)
        if (BT_KIND_NAME[i] && strcmp(BT_KIND_NAME[i], name) == 0) return i;
    return -1;
}

static void reset_arena(bt_u64 seed) {
    bt_core_init(&A, seed, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.n_live_groups = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    for (int i = 0; i < BT_MAX_PROJ; i++) A.pralive[i] = 0;
    A.ecount = 0;
    A.wave = 5;
    A.px = 1000.0f;
    A.py = 700.0f;
    A.hp = 1000.0f;
    bt_puddle_reset(&A);
}

static int live(int type) {
    int n = 0;
    for (int k = 0; k < BT_PUDDLE_SLOTS; k++) n += A.pud_state[type][k] == 1;
    return n;
}

static void steps(int n) {
    float r = 0.0f;
    for (int i = 0; i < n; i++) bt_puddle_step(&A, &r);
}

int main(void) {
    printf("[1] tables\n");
    {
        check(BT_PUDDLE_MAX[0] == 40 && BT_PUDDLE_MAX[1] == 40, "40 live puddles per type");
        check_near(BT_PUDDLE_RADIUS[0], 40.0, 1e-6, "acid radius 40");
        check_near(BT_PUDDLE_NORMAL[1], 3.0, 1e-6, "petrol NORMAL_PETROL_SCALE 3");
        check_near(BT_ACID_TICK_INTERVAL, 1.0, 1e-6, "acid tick_interval (scene override) 1.0");
        check_near(BT_ACID_DOT_AFTER_EXIT, 0.0, 1e-6, "acid dot_duration_after_exit (scene override) 0");
        check(BT_PUDDLE_CHARGE_PERIOD == 30, "a charge leaves a puddle every 30 frames");
        check_near(bt_puddle_grow(0.0f, 0.3f), 0.0, 1e-6, "the tween starts at scale 0");
        check_near(bt_puddle_grow(0.3f, 0.3f), 1.0, 1e-6, "and ends at the target scale");
        check(bt_puddle_grow(0.2f, 0.3f) > 1.0f, "TRANS_BACK overshoots");
    }

    printf("[2] acid DOT\n");
    {
        reset_arena(11u);
        BtRng r0 = A.rng;
        int k = bt_puddle_spawn(&A, BT_PUDDLE_ACID, A.px, A.py + BT_PLAYER_BODY_Y, 0);
        check(k >= 0 && A.rng.state != r0.state, "init draws its sprite and rotation");
        float dmg = bt_enemy_final_damage(&A, 1.0f + 0.12f * 4.0f, 0.0f);
        float hp0 = A.hp;
        steps(1);
        check(A.acid_in_puddle && A.acid_dot_active, "the player's body entered");
        check_near(A.acid_damage_per_tick, dmg, 1e-6, "tick damage = final enemy damage of 1 + 0.12 (wave - 1)");
        check(A.hp < hp0, "the first tick lands at once");
        float hp1 = A.hp;
        steps(59);
        check(A.hp == hp1, "no second tick within tick_interval");
        steps(1);
        check(A.hp < hp1, "the next tick after 1 s");
        A.px += 400.0f;
        float hp2 = A.hp;
        steps(1);
        check(!A.acid_in_puddle && !A.acid_dot_active, "leaving ends the DOT (dot_duration_after_exit 0)");
        steps(120);
        check(A.hp == hp2, "no damage outside");

        reset_arena(12u);
        A.scalar_effect[BT_ISTR_HAS_PLASTIC_BOOTS] = 1.0f;
        (void)bt_puddle_spawn(&A, BT_PUDDLE_ACID, A.px, A.py, 0);
        float hp3 = A.hp;
        steps(180);
        check(A.acid_in_puddle && A.hp == hp3, "plastic boots: in the puddle, no damage");
    }

    printf("[3] petrol malus\n");
    {
        reset_arena(21u);
        float v0 = bt_player_move_speed(&A);
        (void)bt_puddle_spawn(&A, BT_PUDDLE_PETROL, A.px, A.py, 1);
        steps(1);
        check(A.petrol_in_puddle && A.petrol_malus == 1.0f, "in petrol: malus 1");
        check_near(bt_player_move_speed(&A), v0 / 2.0, 1e-4, "speed / (1 + petrol_malus)");
        A.px += 400.0f;
        steps(1);
        check(A.petrol_malus == 0.0f, "out: malus 0");
        A.px -= 400.0f;
        A.scalar_effect[BT_ISTR_HAS_PLASTIC_BOOTS] = 1.0f;
        steps(1);
        check(A.petrol_in_puddle && A.petrol_malus == 0.0f, "plastic boots: no malus");
    }

    printf("[4] area shape and growth\n");
    {
        reset_arena(31u);
        int k = bt_puddle_spawn(&A, BT_PUDDLE_ACID, A.px + 80.0f + BT_PLAYER_BODY_R - 2.0f,
                                A.py + BT_PLAYER_BODY_Y, 0);
        check(!bt_puddle_overlaps_player(&A, BT_PUDDLE_ACID, k), "a fresh puddle has scale 0");
        A.pud_t[0][k] = 1.0;
        check(bt_puddle_overlaps_player(&A, BT_PUDDLE_ACID, k), "grown: 40 * 2 along x reaches the body");
        A.pud_x[0][k] = A.px;
        A.pud_y[0][k] = A.py + BT_PLAYER_BODY_Y + 56.0f + BT_PLAYER_BODY_R + 2.0f;
        check(!bt_puddle_overlaps_player(&A, BT_PUDDLE_ACID, k), "along y it is 40 * 2 * 0.7 = 56");
    }

    printf("[5] pool cap and lifetime\n");
    {
        reset_arena(41u);
        int first = -1;
        for (int i = 0; i < 40; i++) {
            int k = bt_puddle_spawn(&A, BT_PUDDLE_PETROL, 100.0f, 100.0f, 1);
            if (i == 0) first = k;
            steps(1);
        }
        check(live(1) == 40, "40 live");
        (void)bt_puddle_spawn(&A, BT_PUDDLE_PETROL, 100.0f, 100.0f, 1);
        check(live(1) == 40 && first >= 0 && A.pud_state[1][first] == 2,
              "the 41st evicts the one closest to its timeout");
        reset_arena(42u);
        int k = bt_puddle_spawn(&A, BT_PUDDLE_ACID, 100.0f, 100.0f, 1);
        steps(299);
        check(A.pud_state[0][k] == 1, "alive before 5 s");
        steps(1);
        check(A.pud_state[0][k] == 2, "despawning at 5 s");
        steps(30);
        check(A.pud_state[0][k] == 0, "back in the pool 0.5 s later");
    }

    printf("[6] sources\n");
    {
        reset_arena(51u);
        int chaser = find_kind("chaser");
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.eevo[0] = BT_EVO_MECA;
        bt_puddle_enemy_spawn(&A, 0, 0);
        check(live(1) == 1 && live(0) == 0, "a meca enemy leaves petrol");
        A.eevo[0] = BT_EVO_MUTANT;
        bt_puddle_enemy_spawn(&A, 0, 1);
        check(live(0) == 1, "a mutant enemy leaves acid");
        A.e_charmed[0] = 1;
        bt_puddle_enemy_spawn(&A, 0, 1);
        check(live(0) == 1, "a charmed enemy leaves nothing");
        A.e_charmed[0] = 0;
        int pj = bt_spawn_projectile(&A, 400.0f, 400.0f, 0.0f, 0.0f, 1.0f, BT_SHAPE_CIRCLE, 8.0f,
                                     0.0f, 0.0f, 0.0f, 0);
        check(pj >= 0 && A.pr_evo[pj] == 0, "a new shot carries no camp");
        A.pr_evo[pj] = BT_EVO_MUTANT;
        bt_puddle_projectile(&A, pj);
        int small = 0;
        for (int k = 0; k < BT_PUDDLE_SLOTS; k++)
            if (A.pud_state[0][k] == 1 && A.pud_x[0][k] == 400.0f) small = A.pud_small[0][k];
        check(live(0) == 2 && small, "the stopped shot leaves a SMALL puddle where it stopped");

        int anky = find_kind("ankylosaurus");
        check(anky >= 0 && BT_KIND_ACID_TRAIL[anky] && !BT_KIND_ACID_TRAIL[chaser], "the ankylosaurus scene");
        reset_arena(52u);
        bt_spawn_kind_at(&A, 0, anky, 600.0f, 600.0f, 0);
        steps(1);
        check(live(0) == 0, "a plain ankylosaurus leaves nothing");
        A.eevo[0] = BT_EVO_MUTANT;
        steps(1);
        int held = A.e_acid_pud[0];
        unsigned int held_seq = held >= 0 ? A.pud_seq[0][held] : 0u;
        check(held >= 0 && live(0) == 1, "a mutant one holds one puddle");
        steps(200);
        check(live(0) == 1 && A.e_acid_pud[0] == held, "and only one while it lives");
        steps(130);
        check(A.e_acid_pud[0] >= 0 && A.pud_state[0][A.e_acid_pud[0]] == 1 &&
              A.pud_seq[0][A.e_acid_pud[0]] != held_seq,
              "a new one once the old returned to the pool");
    }

    printf("[7] mud lover\n");
    {
        reset_arena(61u);
        bt_apply_item(&A, BT_ITEM_IDX_MUD_LOVER);
        float pd0 = bt_core_stat_read(&A, 5);
        (void)bt_puddle_spawn(&A, BT_PUDDLE_PETROL, A.px, A.py, 0);
        steps(1);
        check(A.puddle_bonus_on && bt_core_stat_read(&A, 5) > pd0, "temp stats while in a puddle");
        A.px += 500.0f;
        steps(1);
        check(!A.puddle_bonus_on && bt_core_stat_read(&A, 5) == pd0, "removed on leaving");
    }

    printf("[8] timed enemy projectile tstop evolution puddles (enemy_projectile.gd:41-45)\n");
    {
        float r = 0.0f;
        /* Mutant pillar_projectile reaching BT_PILLAR_STOP spawns a small acid puddle. */
        reset_arena(71u);
        int pj = bt_spawn_projectile(&A, 420.0f, 520.0f, 0.0f, 0.0f, 5.0,
                                     BT_SHAPE_PILLAR, 30.0f, 0.0f, 0.0f, 0.0f, 0);
        A.pr_evo[pj] = BT_EVO_MUTANT;
        A.prage[pj] = BT_PILLAR_STOP - 0.5f * BT_DT;
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[pj], "mutant pillar stops at tstop");
        check(live(BT_PUDDLE_ACID) == 1 && live(BT_PUDDLE_PETROL) == 0,
              "mutant pillar spawns an acid puddle on tstop expiry");
        int found_small_acid = 0;
        for (int k = 0; k < BT_PUDDLE_SLOTS; k++)
            if (A.pud_state[BT_PUDDLE_ACID][k] == 1 && A.pud_small[BT_PUDDLE_ACID][k] == 1 &&
                A.pud_x[BT_PUDDLE_ACID][k] == 420.0f && A.pud_y[BT_PUDDLE_ACID][k] == 520.0f)
                found_small_acid = 1;
        check(found_small_acid, "acid puddle is small and positioned at the expired pillar");

        /* Meca pillar_projectile reaching BT_PILLAR_STOP spawns a small petrol puddle. */
        reset_arena(72u);
        pj = bt_spawn_projectile(&A, 610.0f, 390.0f, 0.0f, 0.0f, 5.0,
                                 BT_SHAPE_PILLAR, 30.0f, 0.0f, 0.0f, 0.0f, 0);
        A.pr_evo[pj] = BT_EVO_MECA;
        A.prage[pj] = BT_PILLAR_STOP - 0.5f * BT_DT;
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[pj] && live(BT_PUDDLE_PETROL) == 1 && live(BT_PUDDLE_ACID) == 0,
              "meca pillar spawns a petrol puddle on tstop expiry");

        /* Plain (non-evolved) pillar spawns nothing on tstop. */
        reset_arena(73u);
        pj = bt_spawn_projectile(&A, 500.0f, 500.0f, 0.0f, 0.0f, 5.0,
                                 BT_SHAPE_PILLAR, 30.0f, 0.0f, 0.0f, 0.0f, 0);
        A.prage[pj] = BT_PILLAR_STOP - 0.5f * BT_DT;
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[pj] && live(BT_PUDDLE_ACID) == 0 && live(BT_PUDDLE_PETROL) == 0,
              "non-evolved pillar spawns no puddle on tstop");

        /* Friendly timed projectile never spawns an enemy evolution puddle. */
        reset_arena(74u);
        pj = bt_spawn_projectile(&A, 500.0f, 500.0f, 0.0f, 0.0f, 5.0,
                                 BT_SHAPE_PILLAR, 30.0f, 0.0f, 0.0f, 0.0f, 1);
        A.pr_evo[pj] = BT_EVO_MUTANT;
        A.prage[pj] = BT_PILLAR_STOP - 0.5f * BT_DT;
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[pj] && live(BT_PUDDLE_ACID) == 0,
              "friendly timed projectile spawns no puddle");

        /* EnemyLaser extends Projectile (not EnemyProjectile) and spawns no puddle. */
        reset_arena(75u);
        pj = bt_spawn_projectile(&A, 500.0f, 500.0f, 0.0f, 0.0f, 5.0,
                                 BT_SHAPE_LASER, 20.0f, 200.0f, 15.0f, 0.0f, 0);
        A.pr_evo[pj] = BT_EVO_MUTANT;
        A.prage[pj] = bt_proj_shape_stop(BT_SHAPE_LASER) - 0.5f * BT_DT;
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[pj] && live(BT_PUDDLE_ACID) == 0,
              "EnemyLaser spawns no puddle on tstop");

        /* Leaving screen border passes from_screen_border=true: no puddle (enemy_projectile.gd:43). */
        reset_arena(76u);
        pj = bt_spawn_projectile(&A, -200.0f, -300.0f, 0.0f, 0.0f, 5.0,
                                 BT_SHAPE_CIRCLE, 10.0f, 0.0f, 0.0f, 0.0f, 0);
        A.pr_evo[pj] = BT_EVO_MUTANT;
        bt_eproj_phase(&A, &r, 0);
        check(!A.pralive[pj] && live(BT_PUDDLE_ACID) == 0,
              "screen-border stop spawns no puddle");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
