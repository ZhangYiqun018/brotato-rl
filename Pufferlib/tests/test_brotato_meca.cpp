/* tests/test_brotato_meca.cpp
 *
 * DLC 2 weapon mechanization.
 *   dlc_2_data.gd:236-503       dismantle price, meca power, stat values, meca_item
 *   dlc_2_data.gd:513-618       the two EffectOption rows
 *   dlc_2_data.gd:1156-1252     ModularEffect, the meca_power boosts
 *   item_service.gd:842-866     the DLC order of an offer's rolls
 *   item_service.gd:1380-1509   flavors, the combined weapon, the meca merge
 *   run_data.gd:2023-2163       combine partner, recycle refund, meca upgrade
 *   shop_item.gd / shop_items_container.gd / base_shop.gd  price, gates, actions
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

static int w_up = -1, w_turret = -1;
static void discover(void) {
    for (int i = 0; i < BT_NWEAPONS; i++) {
        const BtWeaponDef* W = &BT_WEAPONS[i];
        if (w_up < 0 && W->kind == BT_WEAPON_KIND_MELEE && W->tier >= 1 && W->can_be_looted &&
            W->upgrades_into != BT_WEAPON_NONE && BT_WEAPON_STATS[W->stats].damage >= 10)
            w_up = i;
        for (int e = 0; e < (int)W->fx_count && w_turret < 0; e++) {
            int row = bt_weapon_effect_row((unsigned short)i, (unsigned short)e);
            if (row != BT_WEAPON_NONE && row < BT_NITEM_EFF_ROWS &&
                BT_ITEM_EFF_ROWS[row].opcode == BT_ITEMEFF_TURRET)
                w_turret = i;
        }
    }
}

static void fresh(bt_u64 seed) {
    bt_core_init(&A, seed, 0, 0, BT_CHARACTER_KNIGHT, BT_WEAPON_NONE);
    bt_weapon_remove_all(&A);
    A.scalar_effect[BT_ISTR_WEAPON_SLOT] = 6.0f;
    A.evo_active = 1;
}

static int stat_pos(int stat) {
    for (int i = 0; i < BT_MECA_NSTATS; i++) if ((int)BT_MECA_STATS[i] == stat) return i;
    return -1;
}
static int stat_cat(int stat) {
    int p = stat_pos(stat);
    for (int c = 0; c < BT_MECA_NCATS; c++)
        if (p >= (int)BT_MECA_CAT_FIRST[c] && p < (int)(BT_MECA_CAT_FIRST[c] + BT_MECA_CAT_COUNT[c])) return c;
    return -1;
}

static void meca_copy(BtWeaponMeca* m, int power, int parts, int rank, int stat, int value) {
    bt_weapon_meca_clear(m);
    m->meca = 1;
    m->power = power;
    m->parts = parts;
    m->rank = rank;
    bt_weapon_meca_add_mod(m, stat, value);
}

/* A one-weapon-offer shop in slot 0, the rest empty. */
static void shop_with_offer(int wid, int meca) {
    bt_progress_open_shop(&A);
    for (int i = 0; i < 4; i++) { bt_wshop_clear_offer(&A, i); A.shop_cursed[i] = 0; A.shop_locked[i] = 0; }
    A.shop_kind[0] = BT_SHOP_WEAPON;
    A.shop_id[0] = (unsigned short)wid;
    A.shop_available = 1;
    A.shop_price_wave[0] = A.wave;
    A.shop_timer = 0;
    if (meca) {
        A.shop_meca[0] = 1;
        A.shop_mopt_stat[0][0] = 0;  A.shop_mopt_val[0][0] = 3;    /* max_hp +3 */
        A.shop_mopt_stat[0][1] = 15; A.shop_mopt_val[0][1] = 5;    /* attack speed +5 */
    }
}

int main(void) {
    discover();
    check(w_up >= 0 && w_turret >= 0, "an upgradable melee weapon and a turret weapon exist");

    printf("[1] extracted tables\n");
    {
        int hp = stat_pos(0);
        check(hp >= 0 && BT_MECA_STAT_VALUE[hp][0] == 3 && BT_MECA_STAT_VALUE[hp][7] == 12,
              "max_hp rank 1 = tier-1 upgrade 3, rank 8 = legendary 12");
        check(bt_meca_stat_value(0, 0) == 3 && bt_meca_stat_value(0, 99) == 12, "rank clamps to 1..8");
        check(BT_MECA_NSTATS == 16 && BT_MECA_NCATS == 4, "16 stats in 4 categories");
        check(stat_cat(17) == BT_MECA_CAT_DEFENSE && stat_cat(6) == BT_MECA_CAT_BUILD_DAMAGE,
              "lifesteal is DEFENSE, melee damage BUILD_DAMAGE");
        check((BT_CHARACTERS[bt_character_index(BT_CHARACTER_BULL)].ban_meca_stats >> 17) & 1u,
              "Bull bans lifesteal");
        check((BT_CHARACTERS[bt_character_index(BT_CHARACTER_KNIGHT)].ban_meca_stats >> 7) & 1u,
              "Knight bans ranged damage");
    }

    printf("[2] offer chance and DLC order\n");
    {
        fresh(11u);
        A.stat_raw[BT_STAT_EVOLUTION] = 10.0f;
        check_near(bt_meca_offer_chance(&A), 0.81 * (1.0 - 1.0 / (1.0 + 10.0 / 70.0)), 1e-5,
                   "chance = 81 * (1 - 1/(1 + evo/70)) / 100");
        A.stat_raw[BT_STAT_EVOLUTION] = 0.0f;
        check(bt_meca_offer_chance(&A) == 0.0f, "no evolution: base_item_meca_chance 0");
        /* zero chance draws nothing */
        A.shop_kind[0] = BT_SHOP_WEAPON; A.shop_id[0] = (unsigned short)w_up;
        A.stat_raw[BT_STAT_CURSE] = 0.0f; A.curse = 0.0f;
        BtRng before = A.rng;
        bt_meca_offer_modify(&A, 0);
        check(A.rng.state == before.state && !A.shop_meca[0] && !A.shop_cursed[0],
              "evolution 0 and curse 0: no draw, plain offer");
        /* items never mechanize */
        A.stat_raw[BT_STAT_EVOLUTION] = 1000.0f;
        int meca = 0, n = 4000;
        for (int k = 0; k < n; k++) {
            A.shop_kind[0] = BT_SHOP_ITEM; A.shop_id[0] = 0;
            bt_meca_offer_modify(&A, 0);
            meca += A.shop_meca[0];
        }
        check(meca == 0, "an item offer is never mechanized");
        meca = 0;
        for (int k = 0; k < n; k++) {
            A.shop_kind[0] = BT_SHOP_WEAPON; A.shop_id[0] = (unsigned short)w_up;
            bt_meca_offer_modify(&A, 0);
            meca += A.shop_meca[0];
            if (A.shop_meca[0]) check(!A.shop_cursed[0], "a meca offer is never cursed");
        }
        double want = bt_meca_offer_chance(&A);
        check_near((double)meca / n, want, 4.0 * sqrt(want * (1 - want) / n), "meca frequency = chance");
        /* stat_evolution < stat_curse: abyssal first */
        A.stat_raw[BT_STAT_EVOLUTION] = 5.0f;
        A.stat_raw[BT_STAT_CURSE] = 200.0f; A.curse = 200.0f;
        int cursed = 0; meca = 0;
        for (int k = 0; k < n; k++) {
            A.shop_kind[0] = BT_SHOP_WEAPON; A.shop_id[0] = (unsigned short)w_up;
            bt_meca_offer_modify(&A, 0);
            cursed += A.shop_cursed[0]; meca += A.shop_meca[0];
        }
        double pc = BT_DLC1_CURSE_MAX_CURSE_ITEM_CHANCE * (1.0 - 1.0 / (1.0 + 200.0 / 50.0));
        double pm = (1.0 - pc) * bt_meca_offer_chance(&A);
        check_near((double)cursed / n, pc, 4.0 * sqrt(pc * (1 - pc) / n), "curse rolls first");
        check_near((double)meca / n, pm, 4.0 * sqrt(pm * (1 - pm) / n), "meca only on an uncursed offer");
    }

    printf("[3] EffectOption rows\n");
    {
        fresh(21u);
        unsigned char st[2]; int val[2];
        int same_cat = 0, ranged = 0, value_ok = 1, n = 3000;
        for (int k = 0; k < n; k++) {
            bt_meca_roll_options(&A, (unsigned short)w_up, 1, st, val);
            same_cat += stat_cat(st[0]) == stat_cat(st[1]);
            ranged += st[0] == 7 || st[1] == 7;
            value_ok &= val[0] == bt_meca_stat_value(st[0], 1) && val[1] == bt_meca_stat_value(st[1], 1);
        }
        check(same_cat == 0, "the two rows come from two shuffled categories");
        check(ranged == 0, "Knight's banned_meca_stats never appear");
        check(value_ok, "values are get_meca_stat_value(stat, cost)");
        /* BUILD_DAMAGE takes the highest current stat */
        A.stat_raw[16] = 50.0f;
        int build = 0, eng = 0;
        for (int k = 0; k < n; k++) {
            bt_meca_roll_options(&A, (unsigned short)w_up, 1, st, val);
            for (int o = 0; o < 2; o++) if (stat_cat(st[o]) == BT_MECA_CAT_BUILD_DAMAGE) { build++; eng += st[o] == 16; }
        }
        check(build > 0 && eng == build, "BUILD_DAMAGE picks the highest build stat (engineering 50)");
        A.stat_raw[16] = 0.0f;
        /* dodge at its cap is excluded */
        A.stat_raw[4] = 100.0f;
        int dodge = 0;
        for (int k = 0; k < n; k++) {
            bt_meca_roll_options(&A, (unsigned short)w_up, 1, st, val);
            dodge += st[0] == 4 || st[1] == 4;
        }
        check(dodge == 0, "dodge at dodge_cap is not offered");
    }

    printf("[4] buying a meca offer\n");
    {
        fresh(31u);
        A.materials = 1000.0f;
        shop_with_offer(w_up, 1);
        float gold = (float)bt_weapon_price_at(&A, A.wave, (unsigned short)w_up);
        int dis = bt_meca_dismantle_gold(&A, A.wave, 1);
        check_near(bt_shop_slot_price(&A, 0), gold + (float)dis, 1e-4, "price = weapon value + dismantle price");
        check(bt_action_legal(&A, 0) && bt_action_legal(&A, BT_ACT_BUY_OPT1_0), "both options are legal");
        check(!bt_action_legal(&A, BT_ACT_BUY_OPT1_0 + 1), "option 1 of a non-meca slot is masked");
        float hp0 = A.stat_raw[0], as0 = A.stat_raw[15];
        float before = A.materials;
        bt_progress_shop_action(&A, BT_ACT_BUY_OPT1_0);
        check(A.wpn_count == 1 && A.wpn_id[0] == (unsigned short)w_up, "bought into the loadout");
        check(A.wpn_meca[0] == 1 && A.wpn_meca_rank[0] == 1 && A.wpn_meca_power[0] == 1 &&
              A.wpn_meca_parts[0] == 1, "meca_item at rank 0: rank 1, power 1, parts 1");
        check(A.wpn_mod_n[0] == 1 && A.wpn_mod_stat[0][0] == 15 && A.wpn_mod_val[0][0] == 5,
              "the chosen option became the ModularEffect");
        check_near(A.stat_raw[15] - as0, 5.0, 1e-6, "the ModularEffect applies its stat");
        check_near(A.stat_raw[0] - hp0, 0.0, 1e-6, "the other option does not");
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 1.0, 1e-6, "meca_item adds stat_evolution +1");
        check_near(before - A.materials, gold + (float)dis, 1e-4, "paid the marked-up price");
        bt_weapon_remove(&A, 0);
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 0.0, 1e-6, "removal unapplies stat_evolution");
        check_near(A.stat_raw[15] - as0, 0.0, 1e-6, "removal unapplies the ModularEffect");
    }

    printf("[5] dismantle\n");
    {
        fresh(41u);
        A.materials = 1000.0f;
        shop_with_offer(w_up, 1);
        int parts = A.meca_parts;
        float units = bt_meca_dismantle_units(&A, 0);
        check(bt_action_legal(&A, BT_ACT_DISMANTLE0) && !bt_action_legal(&A, BT_ACT_DISMANTLE0 + 1),
              "dismantle needs a live meca offer");
        bt_progress_shop_action(&A, BT_ACT_DISMANTLE0);
        check(A.meca_parts == parts + 1, "get_dismantle_meca_parts = 1");
        check_near(1000.0f - A.materials, units, 1e-4, "paid the dismantle price");
        check(A.shop_kind[0] == BT_SHOP_NONE && !(A.shop_available & 1u), "the offer is gone");
        check(A.has_bonus_free_reroll == 1, "an emptied shop arms the bonus reroll");
        check(A.shop_timer > 0 && !bt_action_legal(&A, 0), "dismantle starts the buy delay");
        A.scalar_effect[BT_ISTR_DISMANTLE_PRICE] = -50.0f;
        int p = bt_weapon_value_from_at(&A, A.wave, BT_DLC2_DISMANTLE_BASE_PRICE, 1);
        check(bt_meca_dismantle_gold(&A, A.wave, 1) == (int)roundf((float)p * 0.5f),
              "dismantle_price scales the price");
        check(bt_meca_dismantle_gold(&A, A.wave, 0) == p, "without the price effect");
    }

    printf("[6] mechanize an owned copy\n");
    {
        fresh(51u);
        bt_weapon_add(&A, (unsigned short)w_up, 0, 0.0f);
        bt_weapon_add(&A, (unsigned short)w_up, 0, 0.0f);
        A.wpn_tracked[0] = 3; A.wpn_tracked[1] = 9;
        bt_progress_open_shop(&A);
        check(!A.wpn_mopt_ok[0] && !bt_action_legal(&A, BT_ACT_MECHANIZE0),
              "no parts: no preview, no mechanize");
        BtRng r0 = A.rng;
        bt_meca_refresh_previews(&A);
        check(A.rng.state == r0.state, "a copy the player cannot pay for draws nothing");
        A.meca_parts = 10;
        bt_meca_refresh_previews(&A);
        check(A.wpn_mopt_ok[0] && A.wpn_mopt_ok[1], "the previews are drawn once parts suffice");
        int st1 = A.wpn_mopt_stat[1][1], v1 = A.wpn_mopt_val[1][1];
        float sv = A.stat_raw[st1];
        bt_progress_shop_action(&A, BT_ACT_MECHANIZE0 + 2 * 1 + 1);
        check(A.wpn_meca[0] == 1 && A.wpn_meca[1] == 0,
              "the first identical copy is the one upgraded (is_same_weapon)");
        check(A.wpn_tracked[0] == 3, "the upgraded copy keeps its tracked value");
        check(A.wpn_meca_rank[0] == 1 && A.wpn_meca_power[0] == 1 && A.wpn_meca_parts[0] == 1,
              "plain -> rank 1, power 1, parts 1");
        check(A.meca_parts == 9, "cost meca_rank + 1 = 1");
        check_near(A.stat_raw[st1] - sv, (double)v1, 1e-6, "the chosen option is applied");
        check(A.wpn_mopt_ok[0] == 1, "the new copy gets a fresh preview");
        int c2 = A.wpn_mopt_stat[0][0], v2 = A.wpn_mopt_val[0][0];
        check(v2 == bt_meca_stat_value(c2, 2), "the next preview is valued at cost 2");
        bt_progress_shop_action(&A, BT_ACT_MECHANIZE0);
        check(A.wpn_meca_rank[0] == 2 && A.wpn_meca_power[0] == 3 && A.wpn_meca_parts[0] == 3,
              "re-mechanize: rank 2, power 1+2, parts 1+2");
        check(A.meca_parts == 7, "cost 2");
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 1.0, 1e-6, "re-mechanizing adds no second stat_evolution");
        A.wpn_cursed[1] = 1;
        check(!bt_meca_can_mechanize(&A, 1), "a cursed copy cannot be mechanized");
        A.wpn_cursed[1] = 0;
    }

    printf("[7] meca_power boosts\n");
    {
        fresh(61u);
        BtWeaponMeca m;
        meca_copy(&m, 10, 10, 3, 0, 3);
        bt_weapon_add(&A, (unsigned short)w_up, 0, 0.0f);
        bt_weapon_add_meca(&A, (unsigned short)w_up, 0, 0.0f, &m);
        BtPlayerWeaponStats p0, p1;
        bt_weapon_stats(&A, 0, &p0);
        bt_weapon_stats(&A, 1, &p1);
        const BtItemWeaponStats* B = &BT_WEAPON_STATS[BT_WEAPONS[w_up].stats];
        check(bt_meca_boost_damage(B->damage, 10) == (int)ceil(B->damage * 1.3), "damage ceil(d * 1.3)");
        check(p1.damage >= p0.damage, "the meca copy hits at least as hard");
        check_near(p1.crit_damage, floor(B->crit_damage * 1.2 / 0.1 + 0.5) * 0.1, 1e-5,
                   "crit damage stepify(c * 1.2, 0.1)");
        if (p0.n_scaling > 0) check_near(p1.sc_ratio[0], p0.sc_ratio[0] * 1.3, 1e-5, "scaling ratio * 1.3");
    }

    printf("[8] combine flavors and the meca merge\n");
    {
        fresh(71u);
        int up = (int)BT_WEAPONS[w_up].upgrades_into;
        BtWeaponMeca a, b;
        meca_copy(&a, 3, 3, 2, 15, 5);
        meca_copy(&b, 1, 1, 1, 15, 2);
        bt_weapon_meca_add_mod(&b, 0, 4);
        bt_weapon_add_meca(&A, (unsigned short)w_up, 0, 0.0f, &a);
        bt_weapon_add_meca(&A, (unsigned short)w_up, 0, 0.0f, &b);
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 2.0, 1e-6, "two meca copies: evolution 2");
        float as0 = A.stat_raw[15], hp0 = A.stat_raw[0];
        int slot = bt_weapon_combine(&A, 0);
        check(slot >= 0 && A.wpn_count == 1 && A.wpn_id[slot] == (unsigned short)up, "combined");
        check(A.wpn_meca[slot] && A.wpn_meca_power[slot] == 4 && A.wpn_meca_parts[slot] == 4 &&
              A.wpn_meca_rank[slot] == 2, "summed power and parts, the larger rank");
        check(A.wpn_mod_n[slot] == 2 && A.wpn_mod_stat[slot][0] == 15 && A.wpn_mod_val[slot][0] == 7 &&
              A.wpn_mod_stat[slot][1] == 0 && A.wpn_mod_val[slot][1] == 4, "ModularEffects merged by key");
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 1.0, 1e-6, "the product carries one stat_evolution");
        check_near(A.stat_raw[15], as0, 1e-6, "merged stats are unchanged by the combine");
        check_near(A.stat_raw[0], hp0, 1e-6, "merged stats are unchanged by the combine (hp)");

        fresh(72u);
        BtWeaponMeca c;
        meca_copy(&c, 2, 2, 1, 15, 5);
        bt_weapon_add(&A, (unsigned short)w_up, 1, 0.0f);
        bt_weapon_add_meca(&A, (unsigned short)w_up, 0, 0.0f, &c);
        check(!bt_weapon_can_combine(&A, 0) && !bt_weapon_can_combine(&A, 1), "cursed + meca never combine");
        bt_weapon_add(&A, (unsigned short)w_up, 0, 0.0f);
        A.stat_raw[BT_STAT_EVOLUTION] = 50.0f;   /* |evolution| > curse: MECA is preferred */
        check(bt_weapon_can_combine(&A, 1), "meca + plain combine");
        slot = bt_weapon_combine(&A, 2);
        check(slot >= 0 && A.wpn_meca[slot] && A.wpn_meca_power[slot] == 2,
              "plain source takes the meca partner's flavor and power");
        check(A.wpn_cursed[0] == 1 && A.wpn_count == 2, "the cursed copy stays");

        /* partner order: plain source, plain candidates, preferred CURSED */
        fresh(73u);
        for (int k = 0; k < 3; k++) bt_weapon_add(&A, (unsigned short)w_up, 0, 0.0f);
        A.wpn_tracked[0] = 1; A.wpn_tracked[1] = 10; A.wpn_tracked[2] = 100;
        slot = bt_weapon_combine(&A, 0);
        check(A.wpn_tracked[slot] == 11, "the FIRST candidate in the top bucket is the partner");
        fresh(74u);
        for (int k = 0; k < 3; k++) bt_weapon_add(&A, (unsigned short)w_up, k == 2, 0.0f);
        A.wpn_tracked[0] = 1; A.wpn_tracked[1] = 10; A.wpn_tracked[2] = 100;
        slot = bt_weapon_combine(&A, 0);
        check(A.wpn_tracked[slot] == 101 && A.wpn_cursed[slot], "the other flavor scores higher");
    }

    printf("[9] recycle refunds the parts\n");
    {
        fresh(81u);
        BtWeaponMeca m;
        meca_copy(&m, 6, 6, 3, 15, 5);
        bt_weapon_add_meca(&A, (unsigned short)w_up, 0, 0.0f, &m);
        bt_progress_open_shop(&A);
        int parts = A.meca_parts;
        bt_progress_shop_action(&A, BT_ACT_RECYCLE0);
        check(A.wpn_count == 0 && A.meca_parts == parts + 6, "refund_weapon_meca_parts");
    }

    printf("[10] weapon structure rows follow the copy\n");
    {
        fresh(91u);
        int n0 = A.n_summon_fx;
        bt_weapon_add(&A, (unsigned short)w_turret, 0, 0.0f);
        bt_weapon_add(&A, (unsigned short)w_turret, 0, 0.0f);
        int n2 = A.n_summon_fx;
        check(n2 >= n0 + 2, "each copy registers its turret row");
        check(A.summon_fx[n2 - 1].wuid == A.wpn_uid[1], "the row carries its copy's uid");
        bt_weapon_remove(&A, 0);
        check(A.n_summon_fx == n2 - (n2 - n0) / 2, "removing a copy withdraws its rows");
        check(A.summon_fx[A.n_summon_fx - 1].wuid == A.wpn_uid[0], "the survivor's rows stay");
        BtWeaponMeca m;
        meca_copy(&m, 5, 5, 2, 15, 5);
        bt_weapon_add_meca(&A, (unsigned short)w_turret, 0, 0.0f, &m);
        check(A.summon_fx[A.n_summon_fx - 1].meca == 5, "a meca copy's rows carry its meca_power");
    }

    printf("[11] crate weapon mechanization (roll, U07 obs, take opt0/opt1, auto-combine, recycle)\n");
    {
        /* 11a: zero evolution and zero curse draws nothing and keeps crate plain */
        fresh(101u);
        A.stat_raw[BT_STAT_EVOLUTION] = 0.0f;
        A.stat_raw[BT_STAT_CURSE] = 0.0f; A.curse = 0.0f;
        A.crate_kind = BT_SHOP_WEAPON; A.crate_id = (unsigned short)w_up;
        BtRng before = A.rng;
        bt_meca_crate_modify(&A);
        check(A.rng.state == before.state && !A.crate_meca && !A.crate_cursed,
              "crate weapon with evo=0 and curse=0 draws no RNG and stays plain");

        /* 11b: item crates never mechanize even at high evolution */
        A.stat_raw[BT_STAT_EVOLUTION] = 1000.0f;
        int meca = 0, n = 4000;
        for (int k = 0; k < n; k++) {
            A.crate_kind = BT_SHOP_ITEM; A.crate_id = 0;
            bt_meca_crate_modify(&A);
            meca += A.crate_meca;
        }
        check(meca == 0, "an item crate never mechanizes");

        /* 11c: weapon crate mechanization frequency matches bt_meca_offer_chance and options are valid */
        meca = 0;
        int opt_ok = 1;
        for (int k = 0; k < n; k++) {
            A.crate_kind = BT_SHOP_WEAPON; A.crate_id = (unsigned short)w_up;
            bt_meca_crate_modify(&A);
            if (A.crate_meca) {
                meca++;
                if (A.crate_cursed) opt_ok = 0;
                if (stat_cat(A.crate_mopt_stat[0]) == stat_cat(A.crate_mopt_stat[1])) opt_ok = 0;
                if (A.crate_mopt_val[0] != bt_meca_stat_value(A.crate_mopt_stat[0], 1) ||
                    A.crate_mopt_val[1] != bt_meca_stat_value(A.crate_mopt_stat[1], 1)) opt_ok = 0;
            }
        }
        double want = bt_meca_offer_chance(&A);
        check_near((double)meca / n, want, 4.0 * sqrt(want * (1.0 - want) / n),
                   "weapon crate meca frequency matches bt_meca_offer_chance");
        check(opt_ok, "meca crate weapon is uncursed and has 2 distinct-category rank-1 EffectOptions");

        /* 11d: stat_evolution < stat_curse rolls curse first */
        A.stat_raw[BT_STAT_EVOLUTION] = 5.0f;
        A.stat_raw[BT_STAT_CURSE] = 200.0f; A.curse = 200.0f;
        int cursed = 0; meca = 0;
        for (int k = 0; k < n; k++) {
            A.crate_kind = BT_SHOP_WEAPON; A.crate_id = (unsigned short)w_up;
            bt_meca_crate_modify(&A);
            cursed += A.crate_cursed;
            meca += A.crate_meca;
        }
        double pc = BT_DLC1_CURSE_MAX_CURSE_ITEM_CHANCE * (1.0 - 1.0 / (1.0 + 200.0 / 50.0));
        double pm = (1.0 - pc) * bt_meca_offer_chance(&A);
        check_near((double)cursed / n, pc, 4.0 * sqrt(pc * (1.0 - pc) / n),
                   "crate curse rolls first when evo < curse");
        check_near((double)meca / n, pm, 4.0 * sqrt(pm * (1.0 - pm) / n),
                   "crate meca only rolls on uncursed weapon crate");

        /* 11e: end-to-end bt_progress_next_crate_offer with effect_crate_give_weapon */
        fresh(102u);
        A.scalar_effect[BT_ISTR_EFFECT_CRATE_GIVE_WEAPON] = 1.0f;
        A.stat_raw[BT_STAT_EVOLUTION] = 500.0f;
        int got_meca_crate = 0;
        for (int k = 0; k < 20 && !got_meca_crate; k++) {
            A.pending_items = 1;
            A.pending_item_kind[0] = BT_CONS_ITEM_BOX;
            bt_progress_next_crate_offer(&A);
            if (A.crate_kind == BT_SHOP_WEAPON && A.crate_meca) got_meca_crate = 1;
        }
        check(got_meca_crate, "pending item box with crate_give_weapon rolls a mechanized weapon crate");

        /* 11f: U07 obs, legality and taking option 0 vs option 1 */
        fresh(103u);
        float obs[BT_OBS_SIZE];
        A.phase = 2;
        A.crate_kind = BT_SHOP_WEAPON;
        A.crate_id = (unsigned short)w_up;
        A.crate_cursed = 0;
        A.crate_meca = 0;
        bt_core_observe(&A, obs);
        check(bt_action_legal(&A, BT_ACT_CRATE_TAKE) && !bt_action_legal(&A, BT_ACT_CRATE_TAKE_OPT1),
              "plain weapon crate allows TAKE (29) and masks TAKE_OPT1 (51)");
        check(obs[732] == 0.0f && obs[733] == 0.0f && obs[734] == 0.0f &&
              obs[735] == 0.0f && obs[736] == 0.0f,
              "plain weapon crate keeps U07 [732..736] at 0");

        A.crate_meca = 1;
        A.crate_mopt_stat[0] = 0; A.crate_mopt_val[0] = 3;   /* max_hp +3 */
        A.crate_mopt_stat[1] = 15; A.crate_mopt_val[1] = 5; /* attack_speed +5 */
        bt_core_observe(&A, obs);
        check(bt_action_legal(&A, BT_ACT_CRATE_TAKE) && bt_action_legal(&A, BT_ACT_CRATE_TAKE_OPT1),
              "meca weapon crate exposes both TAKE (29) and TAKE_OPT1 (51)");
        check(obs[732] == 1.0f, "U07[0] crate.can_take_opt1 == 1");
        check_near(obs[733], 1.0 / 20.0, 1e-6, "U07[1] mopt0_stat (0+1)/20");
        check_near(obs[734], 3.0 / 20.0, 1e-6, "U07[2] mopt0_val 3/20");
        check_near(obs[735], 16.0 / 20.0, 1e-6, "U07[3] mopt1_stat (15+1)/20");
        check_near(obs[736], 5.0 / 20.0, 1e-6, "U07[4] mopt1_val 5/20");

        float hp0 = A.stat_raw[0], as0 = A.stat_raw[15];
        bt_progress_choose_upgrade(&A, BT_ACT_CRATE_TAKE_OPT1);
        check(A.wpn_count == 1 && A.wpn_id[0] == (unsigned short)w_up,
              "TAKE_OPT1 adds the crate weapon");
        check(A.wpn_meca[0] == 1 && A.wpn_meca_rank[0] == 1 &&
              A.wpn_meca_power[0] == 1 && A.wpn_meca_parts[0] == 1,
              "TAKE_OPT1 produces a rank-1 meca copy");
        check(A.wpn_mod_n[0] == 1 && A.wpn_mod_stat[0][0] == 15 && A.wpn_mod_val[0][0] == 5,
              "TAKE_OPT1 turns option 1 into the ModularEffect");
        check_near(A.stat_raw[15] - as0, 5.0, 1e-6, "TAKE_OPT1 applies option 1 stat");
        check_near(A.stat_raw[0] - hp0, 0.0, 1e-6, "TAKE_OPT1 does not apply option 0 stat");
        check_near(A.stat_raw[BT_STAT_EVOLUTION], 1.0, 1e-6, "TAKE_OPT1 adds stat_evolution +1");

        /* option 0 via BT_ACT_CRATE_TAKE (29) */
        fresh(104u);
        A.phase = 2;
        A.crate_kind = BT_SHOP_WEAPON; A.crate_id = (unsigned short)w_up;
        A.crate_meca = 1;
        A.crate_mopt_stat[0] = 0; A.crate_mopt_val[0] = 3;
        A.crate_mopt_stat[1] = 15; A.crate_mopt_val[1] = 5;
        hp0 = A.stat_raw[0]; as0 = A.stat_raw[15];
        bt_progress_choose_upgrade(&A, BT_ACT_CRATE_TAKE);
        check(A.wpn_count == 1 && A.wpn_meca[0] == 1 &&
              A.wpn_mod_stat[0][0] == 0 && A.wpn_mod_val[0][0] == 3,
              "TAKE (29) on meca crate applies option 0");
        check_near(A.stat_raw[0] - hp0, 3.0, 1e-6, "TAKE (29) applies option 0 stat");
        check_near(A.stat_raw[15] - as0, 0.0, 1e-6, "TAKE (29) does not apply option 1 stat");

        /* 11g: full slots + auto-combine on TAKE_OPT1 (main.gd:1489-1500) */
        fresh(105u);
        A.scalar_effect[BT_ISTR_WEAPON_SLOT] = 1.0f;
        A.weapon_slot_limit = 1;
        bt_weapon_add(&A, (unsigned short)w_up, 0, 0.0f);
        A.phase = 2;
        A.crate_kind = BT_SHOP_WEAPON; A.crate_id = (unsigned short)w_up;
        A.crate_meca = 1;
        A.crate_mopt_stat[0] = 0; A.crate_mopt_val[0] = 3;
        A.crate_mopt_stat[1] = 15; A.crate_mopt_val[1] = 5;
        bt_core_observe(&A, obs);
        check(bt_action_legal(&A, BT_ACT_CRATE_TAKE) && bt_action_legal(&A, BT_ACT_CRATE_TAKE_OPT1) &&
              obs[732] == 1.0f,
              "full slots with compatible combine partner still allows TAKE and TAKE_OPT1");
        as0 = A.stat_raw[15];
        bt_progress_choose_upgrade(&A, BT_ACT_CRATE_TAKE_OPT1);
        check(A.wpn_count == 1 && A.wpn_id[0] == BT_WEAPONS[w_up].upgrades_into,
              "full-slot TAKE_OPT1 auto-combines into upgrades_into");
        check(A.wpn_meca[0] == 1 && A.wpn_meca_rank[0] == 1 && A.wpn_meca_parts[0] == 1 &&
              A.wpn_mod_n[0] == 1 && A.wpn_mod_stat[0][0] == 15 && A.wpn_mod_val[0][0] == 5,
              "auto-combined crate weapon keeps meca flavor and option 1 ModularEffect");
        check_near(A.stat_raw[15] - as0, 5.0, 1e-6, "auto-combined option 1 stat is applied");

        /* 11h: recycling a meca weapon crate refunds 1 meca_part (main.gd:1512) */
        fresh(106u);
        A.phase = 2;
        A.crate_kind = BT_SHOP_WEAPON; A.crate_id = (unsigned short)w_up;
        A.crate_meca = 1;
        A.crate_mopt_stat[0] = 0; A.crate_mopt_val[0] = 3;
        A.crate_mopt_stat[1] = 15; A.crate_mopt_val[1] = 5;
        int parts0 = A.meca_parts;
        float mat0 = A.materials;
        bt_progress_choose_upgrade(&A, BT_ACT_CRATE_RECYCLE);
        check(A.meca_parts == parts0 + 1 && A.materials > mat0,
              "recycling a meca weapon crate awards gold and refunds 1 meca_part");
    }

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
