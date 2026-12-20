/* tests/test_brotato_jungle_enemies.cpp
 *
 * Jungle (zone 2) enemy scripts against the generated tables.
 *
 *   movement_behaviors/detect_evolution_attack_behavior.gd
 *       the root AttackBehavior wraps AttackBehaviorNormal/Mutant/Meca; each
 *       child's _ready draws get_cd() once; force_evolution picks Normal while
 *       evolution is off; a fresh node runs the wrapper on its first frame, and
 *       reset() never resets the children, so a pooled respawn draws nothing.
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

static int find_kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; i++)
        if (BT_KIND_NAME[i] && strcmp(BT_KIND_NAME[i], name) == 0) return i;
    return -1;
}

static void reset_arena(bt_u64 seed) {
    bt_core_init(&A, seed, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.n_live_groups = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    A.ecount = 0;
}

static void kill_slot(int slot) {
    if (A.e_instance[slot] != BT_POOL_NO_INST) bt_enemy_pool_release(&A, A.e_instance[slot]);
    A.e_instance[slot] = (unsigned short)BT_POOL_NO_INST;
    bt_enemy_set_alive(&A, slot, 0);
    if (A.ecount > 0) A.ecount--;
    A.phys.bodies[slot].active = 0;
}

static int count_ops(int kind, int fresh, int site, int dest) {
    int first = fresh ? (int)BT_KIND_INIT_FRESH_FIRST[kind] : (int)BT_KIND_INIT_REUSE_FIRST[kind];
    int n = fresh ? (int)BT_KIND_INIT_FRESH_N[kind] : (int)BT_KIND_INIT_REUSE_N[kind];
    int c = 0;
    for (int i = 0; i < n; i++) {
        BT_CONST_PTR(BtEnemyInitOp) op = &BT_ENEMY_INIT_OPS[first + i];
        if ((int)op->site == site && (dest < 0 || (int)op->dest == dest)) c++;
    }
    return c;
}

int main(void) {
    printf("[1] DetectEvolutionAttackBehavior: Normal variant, draws, first-frame delay\n");
    {
        const char* wrapped[] = { "dilophosaurus", "hesperosaurus", "stegosaurus", "triceratops",
                                  "enigmacursor", "giant_dragonfly", "pterosaur", "ankylosaurus" };
        for (int k = 0; k < 8; k++) {
            int kind = find_kind(wrapped[k]);
            char msg[128];
            snprintf(msg, sizeof msg, "%s: wrapper kind with a runnable attack", wrapped[k]);
            check(kind >= 0 && BT_KIND_ATK_EVO[kind] &&
                  (BT_ATTACKS[kind].beh == BT_BEH_SHOOT || BT_ATTACKS[kind].beh == BT_BEH_CHARGE), msg);
            if (kind < 0) continue;
            snprintf(msg, sizeof msg, "%s: one Normal _ready draw feeds the cooldown", wrapped[k]);
            check(count_ops(kind, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD) == 1, msg);
            snprintf(msg, sizeof msg, "%s: the variant draws land apart from it", wrapped[k]);
            check(count_ops(kind, 1, BT_INITSITE_ATK_READY, -1) ==
                  1 + count_ops(kind, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MUTANT) +
                      count_ops(kind, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MECA), msg);
            snprintf(msg, sizeof msg, "%s: a pooled respawn draws no cooldown", wrapped[k]);
            check(count_ops(kind, 0, BT_INITSITE_ATK_RESET, -1) == 0, msg);
        }
        int dilo = find_kind("dilophosaurus");
        check(count_ops(dilo, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MUTANT) == 1 &&
              count_ops(dilo, 1, BT_INITSITE_ATK_READY, BT_INITDEST_ATK_CD_MECA) == 1,
              "dilophosaurus carries Mutant and Meca variants");
        check(!BT_KIND_ATK_EVO[find_kind("gallimimus")], "gallimimus keeps a plain AttackBehavior");

        reset_arena(41u);
        bt_spawn_kind_at(&A, 0, dilo, 300.0f, 300.0f, 0);
        bt_u64 bits;
        check(bt_enemy_init_find(&A, 0, BT_INITDEST_ATK_CD, BT_INIT_ROOT_STATE, &bits), "Normal cooldown retained");
        float drawn = bt_rng_f64_to_float_bits(bits);
        check_near(A.eatk[0], (float)BT_ATTACKS[dilo].initial_cd_f + drawn + 1.0f, 1e-4f,
                   "fresh: initial cooldown + the Normal draw + the wrapper frame");
        unsigned short id0 = A.e_instance[0];
        kill_slot(0);
        for (int i = 0; i < 60; i++) bt_enemy_pool_step(&A);   /* the node returns to the pool */
        bt_spawn_kind_at(&A, 0, dilo, 300.0f, 300.0f, 0);
        check(A.e_instance[0] == id0, "the same pool instance came back");
        check_near(A.eatk[0], (float)BT_ATTACKS[dilo].initial_cd_f, 0.0f,
                   "pooled respawn: no reset draw and no wrapper frame");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
