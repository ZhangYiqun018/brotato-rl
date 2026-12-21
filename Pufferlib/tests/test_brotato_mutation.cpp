/* tests/test_brotato_mutation.cpp
 *
 * DLC 2 item mutation and the tumor.
 *   run_data.gd:303-320, 448-563          triggers, the pick, the tumor
 *   dlc_2_data.gd:621-1142                removal, copy candidates, scaling
 *   item_service.gd:1362-1366             can_item_be_mutated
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

static int find_kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; i++)
        if (BT_KIND_NAME[i] && strcmp(BT_KIND_NAME[i], name) == 0) return i;
    return -1;
}

static BtState A;

static void fresh(bt_u64 seed) {
    bt_core_init(&A, seed, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    A.evo_active = 1;
}

static void fresh_character(bt_u64 seed, unsigned short character) {
    bt_core_init(&A, seed, 0, 1, character, BT_WEAPON_NONE);
    A.evo_active = 1;
}

static void advance_wave_end(void) {
    bt_progress_end_wave(&A);
    for (int i = 0; i < BT_END_WAVE_TICKS; i++) {
        bt_enemy_dying_step(&A);
        bt_progress_wave_end_step(&A);
    }
}

static int plain_stat_row(int row) {
    const BtItemEff* E = &BT_ITEM_EFF_ROWS[row];
    return E->opcode == BT_ITEMEFF_EFFECT && E->storage == 0 && bt_core_id_from_istr(E->key) != 255 &&
           bt_core_id_from_istr(E->key) != BT_STAT_EVOLUTION;
}

/* An item whose removable rows are plain stat rows, with at least one. */
static int find_removable_item(int* row_out) {
    for (int it = 0; it < BT_NITEMS; it++) {
        if (!BT_ITEM_CAN_MUTATE[it]) continue;
        const BtItem* I = &BT_ITEMS[it];
        int rem = -1, ok = 1;
        for (int e = 0; e < (int)I->eff_count; e++) {
            int row = (int)BT_ITEM_EFF_INDEX[I->eff_first + e];
            if (!(BT_ITEM_EFF_MUT[row] & BT_MUT_REMOVE)) continue;
            if (!plain_stat_row(row)) ok = 0;
            rem = row;
        }
        if (ok && rem >= 0) { *row_out = rem; return it; }
    }
    return -1;
}

/* An item with exactly one top-level row, a copyable plain stat row. */
static int find_copy_item(int* row_out) {
    for (int it = 0; it < BT_NITEMS; it++) {
        if (!BT_ITEM_CAN_MUTATE[it] || BT_ITEMS[it].eff_count != 1) continue;
        int row = (int)BT_ITEM_EFF_INDEX[BT_ITEMS[it].eff_first];
        if ((BT_ITEM_EFF_MUT[row] & BT_MUT_COPY) && plain_stat_row(row) &&
            !(BT_ITEM_EFF_MUT[row] & (BT_MUT_UNSCALED | BT_MUT_MIN_SCALE)) && BT_ITEM_EFF_ROWS[row].value >= 3) {
            *row_out = row;
            return it;
        }
    }
    return -1;
}

int main(void) {
    int rrow = -1, crow = -1;
    int ritem = find_removable_item(&rrow);
    int citem = find_copy_item(&crow);
    check(ritem >= 0 && citem >= 0, "a removable-negative item and a single-effect copy item exist");
    int chaser = find_kind("chaser");

    printf("[0] character mutation and evolution entrances\n");
    {
        fresh_character(700u, BT_CHARACTER_VARIANT);
        A.stat_raw[BT_STAT_EVOLUTION] = 0.0f;
        check(bt_evo_mutant_only(&A) && !bt_evo_can_pick_up(&A, BT_CONS_MECA_FRUIT) &&
              bt_evo_can_pick_up(&A, BT_CONS_MUTANT_FRUIT),
              "Variant mutant_only forces the mutant fruit pickup gate (run_data.gd:387-391, 406-441)");
        check_near(A.scalar_effect[BT_ISTR_MUTATE_ITEM_ON_EQUIP_CHANCE], 25.0, 0.0,
                   "Variant mutate_item_on_equip_chance is 25% (variant_effect_mutate_on_equip.tres:7-10)");
        int on_equip_mutated = 0;
        for (bt_u64 seed = 701u; seed < 901u && !on_equip_mutated; seed++) {
            fresh_character(seed, BT_CHARACTER_VARIANT);
            A.stat_raw[BT_STAT_EVOLUTION] = -20.0f;
            A.phase = 1;
            A.materials = 10000.0f;
            A.shop_available = 1;
            A.shop_kind[0] = BT_SHOP_ITEM;
            A.shop_id[0] = (unsigned short)citem;
            A.shop_price_wave[0] = A.wave;
            bt_progress_shop_action(&A, 0);
            on_equip_mutated = A.tumor_mutations == 1;
        }
        check(on_equip_mutated,
              "Variant mutate_item_on_equip_chance mutates an item through the real shop purchase entrance (run_data.gd:479-486)");
        fresh(901u);
        A.stat_raw[BT_STAT_EVOLUTION] = 6.0f;
        check(!bt_evo_can_pick_up(&A, BT_CONS_MUTANT_FRUIT),
              "Bull without mutant_only rejects mutant fruit on positive evolution (run_data.gd:436-441)");
    }
    {
        fresh_character(702u, BT_CHARACTER_MAD_SCIENTIST);
        A.stat_raw[BT_STAT_EVOLUTION] = -1.0f;
        check(bt_evo_dual(&A), "Mad Scientist dual_evolution enables both evolution camps (run_data.gd:394-398)");
        bt_evo_consumable_effects(&A, BT_CONS_MUTANT_FRUIT);
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 0.0, 0.0,
                   "dual_evolution applies mutant fruit as positive evolution (effect.gd:93-97)");
        fresh(703u);
        A.stat_raw[BT_STAT_EVOLUTION] = -1.0f;
        bt_evo_consumable_effects(&A, BT_CONS_MUTANT_FRUIT);
        check_near(A.stat_raw[BT_STAT_EVOLUTION], -2.0, 0.0,
                   "ordinary evolution applies mutant fruit as negative evolution (effect.gd:93-97)");
    }
    {
        fresh_character(704u, BT_CHARACTER_DROID);
        float evo0 = A.stat_raw[BT_STAT_EVOLUTION];
        advance_wave_end();
        check_near(A.stat_raw[BT_STAT_EVOLUTION], evo0 + 1.0, 0.0,
                   "Droid stat_evolution gains 1 at wave end (droid_effect_evolution_end_of_wave.tres:7-10, run_data.gd:303-320)");
        fresh(705u);
        evo0 = A.stat_raw[BT_STAT_EVOLUTION];
        advance_wave_end();
        check_near(A.stat_raw[BT_STAT_EVOLUTION], evo0, 0.0,
                   "Bull without stat_evolution leaves evolution unchanged at wave end");
    }
    {
        fresh_character(706u, BT_CHARACTER_VARIANT);
        A.stat_raw[BT_STAT_EVOLUTION] = -20.0f;
        advance_wave_end();
        check(A.tumor_mutations == 1 && A.pending_mutations == 0,
              "Variant effect_mutate_end_of_wave creates one tumor mutation at the real wave-end entrance (run_data.gd:313-320, 460-476)");
        fresh(707u);
        A.stat_raw[BT_STAT_EVOLUTION] = -20.0f;
        advance_wave_end();
        check(A.tumor_mutations == 0,
              "Bull without effect_mutate_end_of_wave creates no automatic tumor mutation");
    }
    {
        fresh_character(708u, BT_CHARACTER_MAD_SCIENTIST);
        check_near(A.scalar_effect[BT_ISTR_MUTATION_FRUIT_CHANCE], 100.0, 0.0,
                   "Mad Scientist mutation_fruit_chance is 100% bonus (mad_scientist_effect_mutation_fruit_chance.tres:7-10)");
        bt_apply_item(&A, (unsigned short)citem);
        bt_apply_item(&A, (unsigned short)citem);
        bt_apply_item(&A, (unsigned short)citem);
        A.wave = 20;
        A.evo_mut_misses = 1000;
        bt_spawn_kind_at(&A, 0, chaser, 900.0f, 500.0f, 0);
        A.eevo[0] = BT_EVO_MUTANT;
        bt_mark_enemy_dead(&A, 0, 1, 0);
        int mutation_fruit = 0;
        for (int c = 0; c < (int)A.con_used; c++)
            mutation_fruit += A.conalive[c] && A.conkind[c] == BT_CONS_MUTATION_FRUIT;
        check(mutation_fruit == 1,
              "Mad Scientist mutation_fruit_chance participates in mutant kill drop at the real kill entrance (dlc_2_data.gd:347-362)");
    }

    printf("[1] tables\n");
    {
        check(!BT_ITEM_CAN_MUTATE[BT_ITEM_IDX_AXOLOTL] && !BT_ITEM_CAN_MUTATE[BT_ITEM_IDX_TUMOR],
              "axolotl and the tumor cannot mutate");
        int rem = 0, cp = 0, both = 0;
        for (int r = 0; r < BT_NITEM_EFF_ROWS; r++) {
            rem += (BT_ITEM_EFF_MUT[r] & BT_MUT_REMOVE) != 0;
            cp += (BT_ITEM_EFF_MUT[r] & BT_MUT_COPY) != 0;
            both += (BT_ITEM_EFF_MUT[r] & (BT_MUT_REMOVE | BT_MUT_COPY)) == (BT_MUT_REMOVE | BT_MUT_COPY);
        }
        check(rem > 100 && cp > 300 && both == 0, "removable rows are negative, copyable rows positive");
        check(BT_ITEM_EFF_ROWS[rrow].value != 0 && bt_core_id_from_istr(BT_ITEM_EFF_ROWS[rrow].key) != 255,
              "the removable row is a stat row");
    }

    printf("[2] scale and gate\n");
    {
        fresh(1u);
        A.stat_raw[BT_STAT_EVOLUTION] = 0.0f;
        check_near(bt_mut_scale(&A), 0.1, 1e-6, "evolution 0: MUTATION_SCALE_BASE");
        A.stat_raw[BT_STAT_EVOLUTION] = -32.5f;
        check_near(bt_mut_scale(&A), 0.1 + 0.9 * 0.5, 1e-5, "|evolution| 32.5: 0.1 + 0.9 sqrt(0.25)");
        A.stat_raw[BT_STAT_EVOLUTION] = -500.0f;
        check_near(bt_mut_scale(&A), 1.0, 1e-6, "capped at MUTATION_SCALE_MAX_EVOLUTION");
        check(bt_mut_can_mutate(&A), "negative evolution mutates");
        A.stat_raw[BT_STAT_EVOLUTION] = 5.0f;
        check(!bt_mut_can_mutate(&A), "positive evolution does not");
        A.stat_raw[BT_STAT_EVOLUTION] = -5.0f;
        A.evo_active = 0;
        check(!bt_mut_can_mutate(&A), "evolution inactive");
    }

    printf("[3] copy into the tumor\n");
    {
        fresh(2u);
        bt_apply_item(&A, (unsigned short)citem);
        int sid = bt_core_id_from_istr(BT_ITEM_EFF_ROWS[crow].key);
        A.stat_raw[BT_STAT_EVOLUTION] = -32.5f;
        float before = A.stat_raw[sid];
        float scale = bt_mut_scale(&A);
        int v = BT_ITEM_EFF_ROWS[crow].value;
        A.pending_mutations = 1;
        bt_mut_wave_end(&A);
        check(A.pending_mutations == 0 && A.tumor_mutations == 1 && A.item_owned[BT_ITEM_IDX_TUMOR] == 1,
              "one pending mutation grows the tumor");
        check_near(A.stat_raw[BT_STAT_EVOLUTION], -33.5, 1e-5, "the tumor adds stat_evolution -1");
        check_near(A.stat_raw[sid] - before, ceil(v * scale), 1e-5, "the copied effect: ceil(value * scale)");
        check(A.item_owned[citem] == 1, "the source item stays");
    }

    printf("[4] remove a negative effect\n");
    {
        int removed = 0, copied = 0, n = 200;
        int sid = bt_core_id_from_istr(BT_ITEM_EFF_ROWS[rrow].key);
        int v = BT_ITEM_EFF_ROWS[rrow].value;
        for (int k = 0; k < n; k++) {
            fresh(100u + (bt_u64)k);
            bt_apply_item(&A, (unsigned short)ritem);
            A.stat_raw[BT_STAT_EVOLUTION] = -60.0f;
            float before = A.stat_raw[sid];
            A.pending_mutations = 1;
            bt_mut_wave_end(&A);
            if (A.row_mut_removed[rrow] == 1) {
                removed++;
                check_near(A.stat_raw[sid] - before, -(double)v, 1e-4, "the removed row is unapplied");
            } else copied++;
        }
        check(removed > 0 && copied > 0, "removal and copy both happen when both are possible");
        fresh(300u);
        bt_apply_item(&A, (unsigned short)ritem);
        A.stat_raw[BT_STAT_EVOLUTION] = -60.0f;
        A.row_mut_removed[rrow] = 1;
        int rows_left = 0;
        for (int e = 0; e < (int)BT_ITEMS[ritem].eff_count; e++) {
            int row = (int)BT_ITEM_EFF_INDEX[BT_ITEMS[ritem].eff_first + e];
            if ((BT_ITEM_EFF_MUT[row] & BT_MUT_REMOVE) && A.row_mut_removed[row] < A.item_owned[ritem]) rows_left++;
        }
        float before = A.stat_raw[sid];
        A.pending_mutations = 1;
        bt_mut_wave_end(&A);
        if (rows_left == 0) check(A.stat_raw[sid] == before && A.row_mut_removed[rrow] == 1,
                                  "a copy that lost its negative row cannot lose it twice");
    }

    printf("[5] gates\n");
    {
        fresh(4u);
        bt_apply_item(&A, (unsigned short)citem);
        A.stat_raw[BT_STAT_EVOLUTION] = 3.0f;
        A.pending_mutations = 2;
        bt_mut_wave_end(&A);
        check(A.tumor_mutations == 0 && A.pending_mutations == 0, "positive evolution: no mutation, count reset");
        fresh(5u);
        A.stat_raw[BT_STAT_EVOLUTION] = -10.0f;
        A.pending_mutations = 1;
        bt_mut_wave_end(&A);
        check(A.tumor_mutations == 0, "no mutable item: no mutation");
        fresh(6u);
        A.curse_apply = 1;
        bt_apply_item(&A, (unsigned short)citem);
        A.curse_apply = 0;
        A.stat_raw[BT_STAT_EVOLUTION] = -10.0f;
        check(bt_mut_mutable_total(&A) == 0, "a cursed copy is not mutable");
    }

    printf("[6] on equip\n");
    {
        fresh(7u);
        A.stat_raw[BT_STAT_EVOLUTION] = -20.0f;
        A.scalar_effect[BT_ISTR_MUTATE_ITEM_ON_EQUIP_CHANCE] = 100.0f;
        bt_apply_item(&A, (unsigned short)citem);
        bt_mut_on_equip(&A, citem, 0);
        check(A.tumor_mutations == 1, "mutate_item_on_equip_chance 100: the taken item mutates");
        bt_mut_on_equip(&A, citem, 1);
        check(A.tumor_mutations == 1, "a cursed copy does not");
        A.scalar_effect[BT_ISTR_MUTATE_ITEM_ON_EQUIP_CHANCE] = 0.0f;
        BtRng r0 = A.rng;
        bt_mut_on_equip(&A, citem, 0);
        check(A.tumor_mutations == 1 && A.rng.state == r0.state, "no chance: no draw");
    }

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
