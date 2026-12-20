/* tests/test_brotato_wave_groups.cpp
 *
 * Wave-group gating and the edge-of-map group spawn, against the generated
 * zone tables.
 *
 *   zones/wave_manager.gd:192-196   prevent_if_horde / prevent_if_elite, then
 *                                   min_difficulty <= current <= max_difficulty
 *   singletons/run_data.gd:1302-1310 is_elite_wave over elites_spawn, which also
 *                                   holds the endless reschedules
 *   global/entity_spawner.gd:199-206, 538-575
 *                                   spawn_edge_of_map_together: one request for
 *                                   the whole count at the left/right edge,
 *                                   level with the player when
 *                                   spawn_at_player_vertically
 *   entities/birth/entity_group_birth.gd + .tscn
 *                                   85-frame countdown, no rotation draw, every
 *                                   unit spawned at the birth position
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

static BtState A;

typedef int (*GroupPred)(BT_CONST_PTR(BtSpawnGroup) g);

static int find_group(GroupPred pred) {
    for (int i = 0; i < BT_NGROUPS; i++)
        if (BT_GROUPS[i].unit_count > 0 && pred(&BT_GROUPS[i])) return i;
    return -1;
}

static int pred_d5_only(BT_CONST_PTR(BtSpawnGroup) g) {
    return g->max_difficulty == 5 && g->min_difficulty <= 5 && !g->is_boss;
}
static int pred_d6_only(BT_CONST_PTR(BtSpawnGroup) g) {
    return g->min_difficulty == 6 && !g->prevent_if_elite && !g->prevent_if_horde && !g->is_boss;
}
static int pred_prevent_elite(BT_CONST_PTR(BtSpawnGroup) g) { return g->prevent_if_elite; }
static int pred_together(BT_CONST_PTR(BtSpawnGroup) g) {
    return g->spawn_edge_of_map_together && g->spawn_at_player_vertically;
}

static void setup(int zone, int difficulty, int wave) {
    bt_core_init(&A, 4242u, zone, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.difficulty = (unsigned char)difficulty;
    A.wave = wave;
    for (int i = 0; i < BT_ELITE_EVENTS; i++) { A.elite_wave[i] = 0; A.elite_type[i] = 0; }
    A.oe_n = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    A.ecount = 0;
    A.n_pend_enemy = 0;
    A.n_births = 0;
}

/* Put one table group on the live list and report whether it fired. */
static int fires(int gi) {
    BT_CONST_PTR(BtSpawnGroup) g = &BT_GROUPS[gi];
    A.n_live_groups = 1;
    A.n_group_repeats = 0;
    A.live_group[0] = (unsigned short)gi;
    A.live_mult[0] = 1;
    A.lg_dynamic[0] = 0;
    A.group_fired[0] = 0;
    bt_fire_groups(&A, (float)g->timing + 1.0f);
    return A.group_fired[0] != 0;
}

static int wave_in(int gi) {
    BT_CONST_PTR(BtSpawnGroup) g = &BT_GROUPS[gi];
    return (int)g->min_wave > 1 ? (int)g->min_wave : 1;
}

int main(void) {
    printf("[1] max_difficulty / min_difficulty gate\n");
    {
        int d5 = find_group(pred_d5_only);
        int d6 = find_group(pred_d6_only);
        check(d5 >= 0, "a Danger<=5-only group exists");
        check(d6 >= 0, "a Danger-6-only group exists");
        setup((int)BT_GROUPS[d5].zone, 5, wave_in(d5));
        check(fires(d5), "the D<=5 group fires at Danger 5");
        setup((int)BT_GROUPS[d5].zone, 6, wave_in(d5));
        check(!fires(d5), "the D<=5 group is skipped at Danger 6");
        setup((int)BT_GROUPS[d6].zone, 6, wave_in(d6));
        check(fires(d6), "the D6 group fires at Danger 6");
        setup((int)BT_GROUPS[d6].zone, 5, wave_in(d6));
        check(!fires(d6), "the D6 group is skipped at Danger 5");
    }

    printf("[2] prevent_if_elite on an elite wave\n");
    {
        int gi = find_group(pred_prevent_elite);
        check(gi >= 0, "a prevent_if_elite group exists");
        int d = (int)BT_GROUPS[gi].min_difficulty;
        int w = wave_in(gi);
        setup((int)BT_GROUPS[gi].zone, d, w);
        check(fires(gi), "fires on a plain wave");
        setup((int)BT_GROUPS[gi].zone, d, w);
        A.elite_wave[0] = (unsigned char)w; A.elite_type[0] = 0;
        check(!fires(gi), "skipped when the wave holds an ELITE event");
        setup((int)BT_GROUPS[gi].zone, d, w);
        A.elite_wave[0] = (unsigned char)w; A.elite_type[0] = 1;
        check(fires(gi) == !BT_GROUPS[gi].prevent_if_horde,
              "a HORDE event skips the group exactly when prevent_if_horde is set");
    }

    printf("[3] endless reschedules count as elite/horde waves\n");
    {
        setup(0, 6, 25);
        A.oe_n = 1; A.oe_wave[0] = 25; A.oe_type[0] = 1;
        check(bt_wave_is_horde(&A, 25), "an endless HORDE reschedule makes the wave a horde wave");
        check(!bt_wave_has_elite_event(&A, 25, 0), "and not an elite wave");
        check(!bt_wave_is_horde(&A, 26), "other waves stay plain");
    }

    printf("[4] spawn_edge_of_map_together: one group request at the edge\n");
    {
        int gi = find_group(pred_together);
        check(gi >= 0, "an edge-together group exists");
        BT_CONST_PTR(BtSpawnGroup) g = &BT_GROUPS[gi];
        BT_CONST_PTR(BtSpawnUnit) su = BT_ZONE_UNIT(g->zone, g->unit_first);
        setup((int)g->zone, 6, wave_in(gi));
        A.px = 1000.0f; A.py = 900.0f;
        check(bt_spawn_group(&A, (unsigned short)gi) == 1, "the group queued");
        check(A.n_pend_enemy == 1, "exactly one request for the whole group");
        BtPending q = A.pend_enemy[0];
        check(q.kind == su->index, "the request carries the first unit's kind");
        int left = bt_fabsf(q.x - BT_EDGE_MAP_DIST) <= 25.0f;
        int right = bt_fabsf(q.x - (BT_ARENA_W - BT_EDGE_MAP_DIST)) <= 25.0f;
        check(left || right, "x is the left/right edge +/- 25");
        check(bt_fabsf(q.y - A.py) <= 50.0f, "y is the player's y +/- 50");
        check(q.group_count >= su->min_n, "group_count is the rolled unit count");

        BtRng before = A.rng;
        check(bt_pop_to_birth(&A, A.pend_enemy, &A.n_pend_enemy, 0) == 1, "popped to a birth");
        check(memcmp(&before, &A.rng, sizeof(BtRng)) == 0, "a group birth draws no rotation");
        check(A.n_births == 1 && A.births[0].timer == (float)BT_GROUP_BIRTH_FRAMES,
              "the group birth counts down 85 frames");

        int calls = 0;
        while (A.births[0].active != 2 && calls < 200) { bt_birth_advance(&A); calls++; }
        check(calls == 1 + BT_GROUP_BIRTH_FRAMES, "ready after the attach walk plus 85 frames");
        bt_birth_flush(&A);
        int born = 0, same = 1;
        for (int i = 0; i < BT_MAX; i++) {
            if (!A.ealive[i] || A.ekind[i] != q.kind) continue;
            born++;
            if (A.ex[i] != q.x || A.ey[i] != q.y) same = 0;
        }
        check(born == (int)q.group_count, "every unit of the group is born");
        check(same, "all of them at the birth position");

        setup((int)g->zone, 6, wave_in(gi));
        bt_queue_enemy(&A, (int)su->index, 500.0f, 500.0f);
        before = A.rng;
        bt_pop_to_birth(&A, A.pend_enemy, &A.n_pend_enemy, 0);
        check(memcmp(&before, &A.rng, sizeof(BtRng)) != 0, "a plain birth keeps its rotation draw");
        check(A.births[0].timer == (float)BT_BIRTH_FRAMES, "a plain birth counts down 60 frames");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
