/* tests/test_brotato_evolution.cpp
 *
 * DLC 2 evolved enemies.
 *   team_evolution.gd:26-88                         chance, camps, magnitude
 *   evolution_scene_effect_behavior.gd:36-146       the spawn decision and boost
 *   detect_evolution_attack_behavior.gd:15-36       the camp's attack child
 *   meca/mutant_enemy_effect_behavior.gd            gold modifier, kill payouts
 *   spawn_request.gd:25-31                          children inherit the camp
 *   multiply_value_effect.gd, effect.gd:93-97       the evolution stat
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

static void reset_arena(bt_u64 seed, int zone) {
    bt_core_init(&A, seed, zone, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.n_live_groups = 0;
    for (int i = 0; i < BT_MAX; i++) bt_enemy_set_alive(&A, i, 0);
    for (int i = 0; i < BT_MAX_PROJ; i++) A.pralive[i] = 0;
    A.ecount = 0;
    A.invulnerable = 1;
}

static void kill_slot(int slot) {
    if (A.e_instance[slot] != BT_POOL_NO_INST) bt_enemy_pool_release(&A, A.e_instance[slot]);
    A.e_instance[slot] = (unsigned short)BT_POOL_NO_INST;
    bt_enemy_set_alive(&A, slot, 0);
    A.phys.bodies[slot].active = 0;
}

int main(void) {
    int chaser = find_kind("chaser"), looter = find_kind("looter"), predator = find_kind("predator");
    int bary = find_kind("baryonyx_meca"), quetz = find_kind("quetzalcoatlus");
    int trice = find_kind("triceratops"), spawner = find_kind("spawner");
    check(chaser >= 0 && looter >= 0 && predator >= 0 && bary >= 0 && quetz >= 0 && trice >= 0 &&
          spawner >= 0, "kinds exist");

    printf("[1] extracted tables\n");
    {
        check(BT_KIND_EVO_SCENE[bary] == BT_EVO_MECA && BT_KIND_EVO_SCENE[quetz] == BT_EVO_MUTANT &&
              BT_KIND_EVO_SCENE[chaser] == 0, "scene camps");
        check(BT_ZONE_EVO_ELITES[0] == 0 && BT_ZONE_EVO_ELITES[1] == 0 && BT_ZONE_EVO_ELITES[2] == 1,
              "only the jungle has evolved elites");
        check(BT_KIND_EVO_ROLLS[looter] == 0 && BT_KIND_EVO_ROLLS[chaser] == 1, "loot aliens never evolve");
        check(BT_KIND_ATK_EVO_ROW[trice] >= 0 && BT_KIND_ATK_EVO_ROW[chaser] < 0, "wrapper variant rows");
    }

    printf("[2] TeamEvolution\n");
    {
        reset_arena(81u, 0);
        A.stat_raw[BT_STAT_EVOLUTION] = 10.0f;
        BtTeamEvo T = bt_evo_team(&A);
        double f = 100.0 * (1.0 - 1.0 / (1.0 + 10.0 / 50.0));
        check_near(T.chance, f / 200.0, 1e-6, "chance = factor/100/2");
        check_near(T.elite_chance, f / 200.0 * 4.0, 1e-6, "elite chance x4");
        check(T.meca_w == 10.0f && T.mutant_w == 0.0f && T.meca_mag == 10.0f, "positive: meca camp");
        A.stat_raw[BT_STAT_EVOLUTION] = -5.0f;
        A.scalar_effect[BT_ISTR_ENEMY_EVOLUTION_CHANCE] = 100.0f;
        T = bt_evo_team(&A);
        check_near(T.chance, 100.0 * (1.0 - 1.0 / 1.2) / 200.0, 1e-6, "enemy_evolution_chance weights |evo|");
        check(T.mutant_w == 5.0f && T.meca_w == 0.0f, "negative: mutant camp, unweighted magnitude");
    }

    printf("[3] no evolution: the spawn draws nothing extra\n");
    {
        reset_arena(82u, 0);
        A.evo_active = 0;
        BtRng r_off;
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        r_off = A.rng;
        reset_arena(82u, 0);
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        check(A.rng.state == r_off.state && A.eevo[0] == 0, "evo 0: no camp weight, no draw");
    }

    printf("[4] meca: rate and boost\n");
    {
        reset_arena(83u, 0);
        A.stat_raw[BT_STAT_EVOLUTION] = 60.0f;
        BtTeamEvo T = bt_evo_team(&A);
        int n = 1200, evolved = 0, meca = 0;
        for (int t = 0; t < n; t++) {
            bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
            evolved += A.eevo[0] != 0;
            meca += A.eevo[0] == BT_EVO_MECA;
            kill_slot(0);
        }
        double p = (double)evolved / n;
        check_near(p, T.chance, 4.0 * sqrt(T.chance * (1.0 - T.chance) / n), "evolved fraction = chance");
        check(meca == evolved, "every evolved chaser is meca");
        int dmg = bt_evo_scaled_boost(25, 50, 60.0f), spd = bt_evo_scaled_boost(5, 25, 60.0f);
        check(dmg == (int)lround(25.0 + 25.0 * sqrt(59.0 / 99.0)) && spd == (int)lround(5.0 + 20.0 * sqrt(59.0 / 99.0)),
              "square-root curves");
        do { bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0); if (!A.eevo[0]) kill_slot(0); } while (!A.eevo[0]);
        BT_CONST_PTR(BtUnitKind) K = bt_kunit(&A, 0);
        float w1 = (float)(A.wave - 1);
        check(A.emax[0] == bt_enemy_final_health(&A, bt_floorf(K->hp + K->hp_grow * w1), 50.0f + 60.0f * 2.0f),
              "hp boost 50 + 2 per evolution");
        check(A.e_dmg_pct[0] == (float)dmg && A.eboosted[0] && A.eboost_spd[0] == (float)spd, "damage / speed boost");
        check_near(bt_enemy_curse_gold_value_mult(&A, 0), 1.33, 1e-6, "gold +0.33");
        A.ecurse[0] = 1;
        check_near(bt_enemy_curse_gold_value_mult(&A, 0), 1.66, 1e-6, "curse and evolution modifiers add");
        kill_slot(0);
    }

    printf("[5] mutant boost; a cursed unit keeps its stats\n");
    {
        reset_arena(84u, 0);
        A.stat_raw[BT_STAT_EVOLUTION] = -60.0f;
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        bt_enemy_evo_apply(&A, 0, chaser, 0, 60.0f);
        check(A.eevo[0] == BT_EVO_MUTANT && A.eboost_hp[0] == 25.0f + 144.0f, "hp 25 + round(60 * 2.4)");
        check(A.eboost_dmg[0] == (float)(int)lround(15.0 + 65.0 * 59.0 / 149.0), "linear damage curve");
        kill_slot(0);
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.ecurse[0] = 1;
        float hp = A.emax[0];
        A.eboosted[0] = 0;
        bt_enemy_evo_apply(&A, 0, chaser, 1, 60.0f);
        check(A.eevo[0] == BT_EVO_MECA && A.emax[0] == hp && !A.eboosted[0], "can_be_boosted false: no boost");
    }

    printf("[6] bosses past the threshold always evolve; jungle elites carry their camp\n");
    {
        reset_arena(85u, 0);
        A.stat_raw[BT_STAT_EVOLUTION] = 40.0f;
        int all = 1;
        for (int t = 0; t < 20; t++) {
            bt_spawn_kind_at(&A, 0, predator, 900.0f, 500.0f, 0);
            all &= A.eevo[0] == BT_EVO_MECA;
            kill_slot(0);
        }
        check(all, "|evo| > 30: every boss evolves, meca");
        reset_arena(86u, 2);
        BtRng r0 = A.rng;
        bt_spawn_kind_at(&A, 0, quetz, 900.0f, 500.0f, 0);
        check(A.eevo[0] == BT_EVO_MUTANT, "quetzalcoatlus evolves mutant at evolution 0");
        kill_slot(0);
        reset_arena(86u, 2);
        A.evo_active = 0;
        bt_spawn_kind_at(&A, 0, quetz, 900.0f, 500.0f, 0);
        check(A.eevo[0] == 0, "inactive: no camp");
        (void)r0;
    }

    printf("[7] the camp's attack child, and children inherit the camp\n");
    {
        reset_arena(87u, 2);
        bt_spawn_kind_at(&A, 0, trice, 900.0f, 500.0f, 0);
        check(bt_enemy_root_attack(&A, 0, trice) == &BT_ATTACKS[trice], "plain: Normal child");
        bt_enemy_evo_apply(&A, 0, trice, 1, 5.0f);
        short er = BT_KIND_ATK_EVO_ROW[trice];
        check(bt_enemy_root_attack(&A, 0, trice) == &BT_ATTACK_EVO_ROWS[er][0], "meca: Meca child");
        reset_arena(88u, 0);
        bt_spawn_kind_at(&A, 3, spawner, 900.0f, 500.0f, 0);
        A.eevo[3] = BT_EVO_MUTANT;
        bt_queue_summon_src(&A, chaser, 950.0f, 500.0f, 3, -1);
        check(A.pend_summons[A.n_pend_summons - 1].evo == BT_EVO_MUTANT, "the request copies the source's camp");
        BtRng r0 = A.rng;
        bt_spawn_kind_src(&A, chaser, 950.0f, 500.0f, 3, -1, BT_EVO_MUTANT);
        int child = -1;
        for (int i = 0; i < (int)A.e_used; i++) if (A.ealive[i] && i != 3) child = i;
        check(child >= 0 && A.eevo[child] == BT_EVO_MUTANT && A.spawn_evo == 0, "the child evolves mutant");
        (void)r0;
    }

    printf("[8] the evolution stat\n");
    {
        reset_arena(89u, 0);
        A.stat_raw[BT_STAT_EVOLUTION] = 3.0f;
        bt_apply_item(&A, BT_ITEM_IDX_MECA_EVOLVED_LEAP);
        check(A.stat_raw[BT_STAT_EVOLUTION] == 8.0f, "evolved leap: x2, then +2");
        check(bt_core_stat_read(&A, BT_STAT_EVOLUTION) == 8.0f, "stat id 19 reads it");
    }

    printf("[9] lethal player hits on evolved enemies pay out\n");
    {
        reset_arena(90u, 0);
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.e_hold_tick[0] = -1;
        A.eevo[0] = BT_EVO_MECA;
        A.scalar_effect[BT_ISTR_MATERIAL_ON_EVOLVED_ENEMY_KILL] = 1.0f;
        float m0 = A.materials;
        int k = 0;
        (void)bt_item_expl_hit_enemy(&A, 0, 100000.0f, 0, 1.5f, 0, 0, 0, 0, 0, 0, 1, &k, 0);
        check(k == 1 && A.materials == m0 + 1.0f, "material_on_evolved_enemy_kill");
    }

    printf("[10] evolution fruits: 2%% of plain kills; Bull's ban leaves the mutant fruit\n");
    {
        reset_arena(91u, 0);
        check(bt_evo_banned(&A, BT_CONS_MECA_FRUIT) && !bt_evo_banned(&A, BT_CONS_MUTANT_FRUIT),
              "bull_data.tres bans meca_consumable_fruit");
        int n = 1200, meca = 0, mutant = 0;
        for (int t = 0; t < n; t++) {
            bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
            bt_mark_enemy_dead(&A, 0, 1, 0);
            for (int c = 0; c < (int)A.con_used; c++) {
                if (!A.conalive[c]) continue;
                meca += A.conkind[c] == BT_CONS_MECA_FRUIT;
                mutant += A.conkind[c] == BT_CONS_MUTANT_FRUIT;
                A.conalive[c] = 0;
            }
        }
        double sd = sqrt(n * 0.02 * 0.98);
        check(meca == 0 && fabs(mutant - n * 0.02) <= 4.0 * sd, "every fruit is mutant, at the 2% rate");
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.eevo[0] = BT_EVO_MECA;
        int before = 0;
        A.evo_meca_misses = 0;
        bt_mark_enemy_dead(&A, 0, 1, 0);
        for (int c = 0; c < (int)A.con_used; c++) {
            before += A.conalive[c] && (A.conkind[c] == BT_CONS_MECA_FRUIT || A.conkind[c] == BT_CONS_MUTANT_FRUIT);
            A.conalive[c] = 0;
        }
        check(before == 0, "an evolved enemy drops no evolution fruit");
    }

    printf("[11] meca parts: pity and the per-wave diminishing\n");
    {
        reset_arena(92u, 0);
        int n = 1200, drops = 0, max_miss = 0;
        for (int t = 0; t < n; t++) {
            bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
            A.eevo[0] = BT_EVO_MECA;
            A.evo_meca_dropped = 0;
            bt_mark_enemy_dead(&A, 0, 1, 0);
            if ((int)A.evo_meca_misses > max_miss) max_miss = A.evo_meca_misses;
            for (int c = 0; c < (int)A.con_used; c++) {
                drops += A.conalive[c] && A.conkind[c] == BT_CONS_MECA_PARTS;
                A.conalive[c] = 0;
            }
        }
        /* p_k = min(1, 0.025 (1 + k/20)) while k misses are pending: the mean
         * spacing is the expectation of the first success of that chain */
        double surv = 1.0, mean = 0.0;
        for (int k = 0; k < 200; k++) {
            double p = 0.025 * (1.0 + k / 20.0);
            if (p > 1.0) p = 1.0;
            mean += surv;
            surv *= 1.0 - p;
        }
        check(fabs((double)n / drops - mean) <= 0.25 * mean, "mean spacing of the pity chain");
        check(max_miss < 400, "the pity counter resets on a drop");
        reset_arena(93u, 0);
        A.item_owned[BT_ITEM_IDX_POWER_GENERATOR] = 1;
        A.evo_meca_dropped = 1;
        A.evo_meca_misses = 1000;   /* pity saturates: chance = 1 / (1 + 0.5) */
        int got = 0;
        for (int t = 0; t < 600; t++) {
            bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
            A.eevo[0] = BT_EVO_MECA;
            A.evo_meca_dropped = 1;
            A.evo_meca_misses = 1000;
            bt_mark_enemy_dead(&A, 0, 1, 0);
            for (int c = 0; c < (int)A.con_used; c++) {
                got += A.conalive[c] && A.conkind[c] == BT_CONS_MECA_PARTS;
                A.conalive[c] = 0;
            }
        }
        check(fabs(got / 600.0 - 1.0 / 1.5) <= 4.0 * sqrt((2.0 / 9.0) / 600.0),
              "one drop this wave divides the chance by 1.5");
    }

    printf("[12] mutation fruit needs three mutable items\n");
    {
        reset_arena(94u, 0);
        check(bt_evo_mutable_items(&A) == 0, "no items");
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.eevo[0] = BT_EVO_MUTANT;
        bt_mark_enemy_dead(&A, 0, 1, 0);
        check(A.evo_mut_misses == 0, "under three items no roll, no miss");
        A.item_owned[BT_ITEM_IDX_POWER_GENERATOR] = 3;
        A.item_owned[BT_ITEM_IDX_TUMOR] = 1;
        check(bt_evo_mutable_items(&A) == 3, "the tumor does not count");
        check_near(bt_evo_mutation_base_chance(20), 0.04, 1e-7, "0.04 through wave 20");
        check_near(bt_evo_mutation_base_chance(35), 0.03, 1e-7, "0.03 for waves 30-39");
        check_near(bt_evo_mutation_base_chance(80), 0.01, 1e-7, "never below 0.01");
    }

    printf("[13] pickup gate and effects\n");
    {
        reset_arena(95u, 0);
        check(!bt_evo_can_pick_up(&A, BT_CONS_MECA_FRUIT), "Bull: the banned meca fruit");
        check(bt_evo_can_pick_up(&A, BT_CONS_MUTANT_FRUIT), "mutant fruit at evolution 0");
        check(!bt_evo_can_pick_up(&A, BT_CONS_MECA_PARTS) && !bt_evo_can_pick_up(&A, BT_CONS_MUTATION_FRUIT),
              "parts and mutation fruit need a camp");
        A.stat_raw[BT_STAT_EVOLUTION] = 3.0f;
        check(!bt_evo_can_pick_up(&A, BT_CONS_MUTANT_FRUIT) && bt_evo_can_pick_up(&A, BT_CONS_MECA_PARTS),
              "evolution 3: the camp lock refuses the mutant fruit, parts pass");
        A.stat_raw[BT_STAT_EVOLUTION] = -1.0f;
        bt_evo_consumable_effects(&A, BT_CONS_MUTANT_FRUIT);
        bt_evo_consumable_effects(&A, BT_CONS_MUTATION_FRUIT);
        bt_evo_consumable_effects(&A, BT_CONS_MECA_PARTS);
        check(A.stat_raw[BT_STAT_EVOLUTION] == -2.0f && A.pending_mutations == 1 && A.meca_parts == 2,
              "mutant fruit -1, mutation fruit queues, parts +2");
    }

    printf("[14] Droid meca-only pickup behavior\n");
    {
        bt_core_init(&A, 95u, 0, 1, BT_CHARACTER_DROID, BT_WEAPON_NONE);
        /* run_data.gd:419-445 routes meca-only pickup gates by camp, and
         * player.gd:1116-1117 suppresses mutation-fruit queueing. */
        check(bt_evo_can_pick_up(&A, BT_CONS_MECA_FRUIT) &&
              bt_evo_can_pick_up(&A, BT_CONS_MECA_PARTS),
              "Droid accepts meca fruit and parts");
        check(!bt_evo_can_pick_up(&A, BT_CONS_MUTANT_FRUIT) &&
              !bt_evo_can_pick_up(&A, BT_CONS_MUTATION_FRUIT),
              "Droid rejects mutant and mutation fruits");
        bt_evo_consumable_effects(&A, BT_CONS_MUTATION_FRUIT);
        check(A.pending_mutations == 0, "Droid mutation fruit does not queue mutation");
        bt_evo_consumable_effects(&A, BT_CONS_MECA_PARTS);
        check(A.meca_parts == 2, "Droid meca parts pickup adds the source value 2");
    }

    // Godot 3.7-dev1，Gangster 种子 702，第 9 波扣血 1，进化值 −1 / +1 的吸取结果为 11000000 / 10100000。
    // player.gd:575–577,1178–1190，run_data.gd:419–445，item_attract_area.gd:6–7。
    for (int camp = -1; camp <= 1; camp += 2) {
        bt_core_init(&A, 702u, 0, 1, BT_CHARACTER_GANGSTER, BT_WEAPON_IDX_WEAPON_SMG_1);
        A.wave = 9;
        A.stat_raw[BT_STAT_EVOLUTION] = (float)camp;
        const int kinds[] = {BT_CONS_FRUIT, BT_CONS_MUTATION_FRUIT, BT_CONS_MECA_PARTS, BT_CONS_MUTANT_FRUIT,
                             BT_CONS_MECA_FRUIT, BT_CONS_POISONED_FRUIT, BT_CONS_FRUIT, BT_CONS_FRUIT};
        A.con_used = 8;
        for (int i = 0; i < 8; ++i) {
            A.conalive[i] = 1;
            A.conkind[i] = kinds[i];
            A.con_attr[i] = 0;
            A.conx[i] = A.px + (i == 6 ? 300.0f : 100.0f);
            A.cony[i] = A.py;
            A.con_arc[i][BT_LOOT_ARC_MON] = i != 7;
        }
        float reward = 0.0f;
        A.hit_prot = 1;
        bt_player_damage(&A, 1.0f, 0, -1, &reward);
        check(!A.con_attr[0] && !A.con_attr[1] && !A.con_attr[2], "护盾抵消伤害时不吸取消耗品");
        bt_player_damage(&A, 1.0f, 0, -1, &reward);
        check(A.con_attr[0] && A.con_attr[1] == (camp < 0) && A.con_attr[2] == (camp > 0),
              "扣血后吸取普通果实及阵营允许的突变果实或机械零件");
        check(!A.con_attr[3] && !A.con_attr[4] && !A.con_attr[5], "进化果实和毒果不受吸引");
        check(!A.con_attr[6] && !A.con_attr[7], "排除范围外和未启用碰撞检测的掉落物");
    }

    printf("[15] wave end: fruits stay unless instant attraction lands\n");
    {
        reset_arena(96u, 0);
        A.stat_raw[BT_STAT_EVOLUTION] = -1.0f;
        BtRng r0 = A.rng;
        check(bt_evo_wave_end_attract(&A, BT_CONS_MUTANT_FRUIT) == 0 && A.rng.state == r0.state,
              "no instant attraction: no draw, stays");
        A.scalar_effect[BT_ISTR_INSTANT_MUTANT_FRUIT_ATTRACTING] = 100.0f;
        check(bt_evo_wave_end_attract(&A, BT_CONS_MUTANT_FRUIT) == 1, "100%: flies to the player");
        check(bt_evo_wave_end_attract(&A, BT_CONS_MUTATION_FRUIT) == 1 &&
              bt_evo_wave_end_attract(&A, BT_CONS_MECA_PARTS) == 0, "mutation fruit to a mutant player only");
    }

    printf("[15] camp item pools\n");
    {
        int meca = BT_ITEM_IDX_MECA_EVOLVED_LEAP, mut = BT_ITEM_IDX_MUT_EVOLVED_LEAP;
        int boots = BT_ITEM_IDX_PLASTIC_BOOTS, flare = BT_ITEM_IDX_FLARE;
        check(BT_ITEM_EVO_CAMP[meca] == 1 && BT_ITEM_EVO_CAMP[mut] == 2 && BT_ITEM_EVO_CAMP[boots] == 3,
              "dlc2_primal_dread_set camp lists");
        check(BT_ITEM_REQ_EVO[flare] && BT_ITEM_EVO_CAMP[flare] == 0, "flare: a regular item that needs evolution");
        reset_arena(97u, 0);
        check(!bt_loot_item_pool_ok(&A, meca) && !bt_loot_item_pool_ok(&A, boots) && bt_loot_item_pool_ok(&A, flare),
              "evolution 0: no camp item");
        A.stat_raw[BT_STAT_EVOLUTION] = 3.0f;
        check(bt_loot_item_pool_ok(&A, meca) && !bt_loot_item_pool_ok(&A, mut) && bt_loot_item_pool_ok(&A, boots),
              "evolution 3: meca and evolution lists");
        A.stat_raw[BT_STAT_EVOLUTION] = -3.0f;
        check(!bt_loot_item_pool_ok(&A, meca) && bt_loot_item_pool_ok(&A, mut), "evolution -3: mutant list");
        A.evo_active = 0;
        check(!bt_loot_item_pool_ok(&A, mut) && !bt_loot_item_pool_ok(&A, flare), "inactive: none of them");
    }

    printf("[16] elite camps\n");
    {
        int jungle = 2;
        unsigned short list[BT_MAX_ELITES];
        reset_arena(101u, jungle);
        int neutral_n = bt_zone_elites_by_camp(&A, 0, 0, list);
        int meca_n = bt_zone_elites_by_camp(&A, 1, 0, list);
        check(neutral_n > 0 && meca_n > 0 && bt_zone_elites_by_camp(&A, 2, 0, list) > 0,
              "the jungle has neutral, meca and mutant elites");
        int only_neutral = 1;
        for (bt_u64 seed = 1; seed <= 60; seed++) {
            reset_arena(seed, jungle);
            A.difficulty = 5;
            bt_schedule_elites(&A);
            for (int i = 0; i < BT_ELITE_EVENTS; i++)
                if (A.elite_type[i] == 0 && A.elite_wave[i] && bt_zone_elite_camp_of(&A, A.elite_kind[i]) != 0)
                    only_neutral = 0;
            int r = bt_progress_random_elite(&A);
            if (bt_zone_elite_camp_of(&A, r) != 0) only_neutral = 0;
        }
        check(only_neutral, "init_elites_spawn and the candy bag pick the NEUTRAL list");

        reset_arena(102u, jungle);
        A.difficulty = 5;
        bt_schedule_elites(&A);
        int ev = -1;
        for (int i = 0; i < BT_ELITE_EVENTS; i++) if (A.elite_type[i] == 0) { ev = i; break; }
        check(ev >= 0, "an ELITE event exists");
        A.wave = A.elite_wave[ev];
        A.stat_raw[BT_STAT_EVOLUTION] = 0.0f;
        BtRng r0 = A.rng;
        bt_elite_evo_apply(&A);
        check(A.wave_elite_camp == 0 && A.elite_evo[ev] == 1 && A.rng.state == r0.state,
              "no camp: the roll is spent without a draw");
        A.elite_evo[ev] = 0;
        A.stat_raw[BT_STAT_EVOLUTION] = 100.0f;
        BtTeamEvo T = bt_evo_team(&A);
        check(T.elite_chance == 1.0f, "evolution 100: elite chance x4 saturates");
        bt_elite_evo_apply(&A);
        check(A.wave_elite_camp == 1 && bt_zone_elite_camp_of(&A, A.elite_kind[ev]) == 1,
              "positive evolution: the elite becomes a meca elite");
        unsigned short k1 = A.elite_kind[ev];
        r0 = A.rng;
        bt_elite_evo_apply(&A);
        check(A.elite_kind[ev] == k1 && A.wave_elite_camp == 1 && A.rng.state == r0.state,
              "a rolled event keeps its elite and camp (hourglass replay)");
        A.evo_active = 0;
        bt_elite_evo_apply(&A);
        check(A.wave_elite_camp == 0, "evolution inactive: neutral camp");
        A.evo_active = 1;

        A.wave = 35;
        A.wave_elite_camp = 1;
        int extra[BT_ELITE_GROUP_MAX];
        int ne = bt_elite_endless_extras(&A, extra, BT_ELITE_GROUP_MAX);
        int all_meca = 1;
        for (int i = 0; i < ne; i++) all_meca &= bt_zone_elite_camp_of(&A, extra[i]) == 1;
        check(ne == 2 && all_meca, "wave 35: ceil(15/10) extras from the wave's camp");
        A.wave = 20;
        check(bt_elite_endless_extras(&A, extra, BT_ELITE_GROUP_MAX) == 0, "no extras within the campaign");
        A.wave = 95;
        int same = 0, n = 0;
        for (int k = 0; k < 200; k++) {
            ne = bt_elite_endless_extras(&A, extra, BT_ELITE_GROUP_MAX);
            for (int i = 1; i < ne; i++) { n++; same += extra[i] == extra[0]; }
        }
        check(n > 0 && same > 0, "extras are drawn with replacement");
    }

    printf("[17] evolution item effects\n");
    {
        reset_arena(111u, 0);
        bt_apply_item(&A, BT_ITEM_IDX_JAMMING_BACKPACK);
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        bt_spawn_kind_at(&A, 1, chaser, 950.0f, 500.0f, 0);
        A.eevo[0] = BT_EVO_MECA;
        A.eevo[1] = 0;
        A.ehp[0] = A.emax[0] = 1000.0f;
        A.ehp[1] = A.emax[1] = 1000.0f;
        int killed = 0;
        float spd = A.espd[0];
        (void)bt_item_expl_hit_enemy(&A, 0, 1.0f, 0, 1.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 1, &killed, 0);
        (void)bt_item_expl_hit_enemy(&A, 1, 1.0f, 0, 1.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 1, &killed, 0);
        check(A.edecay[0] < 0.0 && A.e_slow_hold[0] == 2.0, "slow_meca_on_hit: a meca enemy is slowed and held 2 s");
        check_near((double)A.edecay[0], (double)(int)(-(spd * 30.0f / 100.0f)), 1e-6, "by speed * 30 %");
        check(A.edecay[1] == 0.0 && A.e_slow_hold[1] == 0.0, "a plain enemy is not");

        reset_arena(112u, 0);
        for (int k = 0; k < 4; k++) bt_apply_item(&A, BT_ITEM_IDX_VIRUS);
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.eevo[0] = BT_EVO_MUTANT;
        A.ehp[0] = 1.0f;
        killed = 0;
        (void)bt_item_expl_hit_enemy(&A, 0, 50.0f, 0, 1.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 1, &killed, 0);
        check(killed == 0 && A.e_charmed[0] && A.ehp[0] == A.emax[0],
              "charm_evolved_on_hit 4 x 25 %: the lethal hit charms at full health");
        bt_spawn_kind_at(&A, 1, chaser, 950.0f, 500.0f, 0);
        A.eevo[1] = 0;
        A.ehp[1] = 1.0f;
        (void)bt_item_expl_hit_enemy(&A, 1, 50.0f, 0, 1.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 1, &killed, 0);
        check(killed == 1 && !A.e_charmed[1], "a plain enemy dies");

        reset_arena(113u, 0);
        bt_apply_item(&A, BT_ITEM_IDX_EXOTHERMIC_REACTION);
        int registered = 0;
        for (int a = 0; a < A.n_bk_active; a++)
            if (BT_ITEM_EFF_ROWS[A.bk_active[a]].key == BT_ISTR_EXPLODE_ON_EVOLVED_DEATH) registered = 1;
        check(registered, "explode_on_evolved_death joins the position-based explosion bucket");
        int fired = 0, n = 600;
        for (int k = 0; k < n; k++)
            if (bt_item_expl_on_key(&A, BT_ISTR_EXPLODE_ON_EVOLVED_DEATH, 500.0f, 500.0f) >= 0) fired++;
        check_near((double)fired / n, 0.33, 4.0 * sqrt(0.33 * 0.67 / n), "fires with its 33 % chance");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
