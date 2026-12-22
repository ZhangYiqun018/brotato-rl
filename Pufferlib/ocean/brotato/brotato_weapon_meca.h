/* brotato_weapon_meca.h -- DLC 2 weapon mechanization for the shared Brotato core.
 *
 * OWNERSHIP
 *   The mechanized shop offer (its chance, its two EffectOption rows, the price
 *   markup), buying it with one option, dismantling it for a meca part, the
 *   owned copy's mechanize upgrade with its per-visit preview, and the
 *   meca_power boost arithmetic.  The copy's meca state itself lives with the
 *   weapon slot (brotato_weapon_inventory.h BtWeaponMeca); the tables come from
 *   extract_enemy_evolution.py (BT_MECA_*).
 *
 * SOURCE (recovered single-pack v1.2)
 *   dlcs/dlc_2/dlc_2_data.gd
 *     :236-244   get_dismantle_price
 *     :246-273   get_meca_power / apply_meca_power
 *     :276-296   meca upgrade cost, dismantle parts, parts refund
 *     :311-333   get_meca_stat_value
 *     :438-503   update_item_effects (the offer roll) and meca_item
 *     :513-618   get_random_2_meca_stats, _get_allowed_meca_stats,
 *                _pick_stat_in_category, _get_highest_scaling_stats
 *     :1228-1252 _boost_evolved_weapon_stats
 *   singletons/item_service.gd:842-866 apply_item_effect_modifications order
 *   ui/menus/shop/shop_item.gd:162-191 dismantle price, meca markup, currency
 *   ui/menus/shop/shop_items_container.gd:57-95 buy / dismantle gates
 *   ui/menus/shop/base_shop.gd:612-630 on_shop_item_dismantled, :901-935
 *                _on_item_meca_upgrade_selected
 *   ui/menus/shop/item_popup.gd:340-520 the mechanize button and preview
 *   singletons/run_data.gd:2091-2124 meca_upgrade_weapon
 */
#pragma once

#include "brotato_state.h"

/* --- meca_power arithmetic (dlc_2_data.gd:1228-1252) ----------------------- */
BT_HD static float bt_meca_power_mod(int power) {
#if BT_HAS_F64
    return (float)(BT_MECA_DAMAGE_PER_POWER * (double)power);
#else
    return (float)BT_MECA_DAMAGE_PER_POWER * (float)power;
#endif
}
/* int(ceil(damage * (1.0 + DAMAGE_PER_EVOLUTION_COUNT * count))) in binary64 */
BT_HD static int bt_meca_boost_damage(int damage, int power) {
    if (power <= 0) return damage;
#if BT_HAS_F64
    return (int)ceil((double)damage * (1.0 + BT_MECA_DAMAGE_PER_POWER * (double)power));
#else
    return (int)bt_ceilf((float)damage * (1.0f + (float)BT_MECA_DAMAGE_PER_POWER * (float)power));
#endif
}
/* stepify(crit_damage * (1.0 + CRIT_DAMAGE_PER_EVOLUTION_COUNT * count), 0.1) */
BT_HD static float bt_meca_boost_crit(float crit_damage, int power) {
    if (power <= 0) return crit_damage;
#if BT_HAS_F64
    double v = (double)crit_damage * (1.0 + BT_MECA_CRIT_PER_POWER * (double)power);
    return (float)(floor(v / 0.1 + 0.5) * 0.1);
#else
    float v = crit_damage * (1.0f + (float)BT_MECA_CRIT_PER_POWER * (float)power);
    return bt_floorf(v / 0.1f + 0.5f) * 0.1f;
#endif
}

/* --- EffectOption rows (dlc_2_data.gd:311-333, :513-618) ------------------- */
BT_HD static int bt_meca_stat_value(int stat, int cost) {
    int rank = cost < 1 ? 1 : (cost > BT_MECA_STAT_MAX_RANK ? BT_MECA_STAT_MAX_RANK : cost);
    for (int i = 0; i < BT_MECA_NSTATS; i++)
        if ((int)BT_MECA_STATS[i] == stat) return (int)BT_MECA_STAT_VALUE[i][rank - 1];
    return 0;
}

/* _get_allowed_meca_stats' banned list as bits of core stat ids: the
 * character's banned_meca_stats, dodge at its cap, crit chance at
 * min(crit_chance_cap, MAX_USEFUL_CHANCE). */
BT_HD static unsigned int bt_meca_banned_stats(BT_DEVICE BtState* s) {
    unsigned int banned = BT_CHARACTERS[bt_character_index(s->character)].ban_meca_stats;
    if (bt_core_stat_read(s, 4) >= bt_stat_cap(4, s->stat_cap[4])) banned |= 1u << 4;
    if (bt_core_stat_read(s, 9) >= 100.0f) banned |= 1u << 9;
    return banned;
}

/* _get_weapon_scaling_value: the first scaling row of `stat` on the weapon. */
BT_HD static float bt_meca_weapon_scaling(unsigned short wid, int stat) {
    if (wid >= BT_NWEAPONS || (int)BT_WEAPONS[wid].stats >= BT_NWEAPON_STATS) return 0.0f;
    BT_CONST_PTR(BtItemWeaponStats) W = &BT_WEAPON_STATS[BT_WEAPONS[wid].stats];
    for (int i = 0; i < (int)W->scaling_count; i++) {
        if ((int)(W->scaling_first + i) >= BT_NWEAPON_SCALING) break;
        BtItemScaling row = BT_WEAPON_SCALING[W->scaling_first + i];
        if (bt_core_id_from_istr(row.stat) == stat) return row.ratio;
    }
    return 0.0f;
}

/* _pick_stat_in_category: one Array.pick_random; BUILD_DAMAGE narrows the list
 * to the highest current stats, then, for a weapon, to its highest positive
 * scaling among them. */
BT_HD static int bt_meca_pick_in_category(BT_DEVICE BtState* s, int cat, unsigned int banned,
                                          unsigned short wid) {
    int list[BT_MECA_NSTATS];
    int n = 0;
    for (int k = 0; k < (int)BT_MECA_CAT_COUNT[cat]; k++) {
        int st = (int)BT_MECA_STATS[BT_MECA_CAT_FIRST[cat] + k];
        if (!(banned & (1u << st))) list[n++] = st;
    }
    if (cat == BT_MECA_CAT_BUILD_DAMAGE) {
        int best[BT_MECA_NSTATS];
        int nb = 0;
        float best_value = 0.0f;
        for (int k = 0; k < n; k++) {
            float v = bt_core_stat_read(s, list[k]);
            if (nb == 0 || v > best_value) { best_value = v; nb = 0; best[nb++] = list[k]; }
            else if (v == best_value) best[nb++] = list[k];
        }
        if (nb > 1 && wid < BT_NWEAPONS) {
            int top[BT_MECA_NSTATS];
            int nt = 0;
            float best_scaling = 0.0f;
            for (int k = 0; k < nb; k++) {
                float sc = bt_meca_weapon_scaling(wid, best[k]);
                if (sc > best_scaling) { best_scaling = sc; nt = 0; top[nt++] = best[k]; }
                else if (sc == best_scaling && sc > 0.0f) top[nt++] = best[k];
            }
            if (nt > 0) { nb = nt; for (int k = 0; k < nt; k++) best[k] = top[k]; }
        }
        for (int k = 0; k < nb; k++) list[k] = best[k];
        n = nb;
    }
    return list[(int)bt_rng_bounded(&s->rng, (unsigned int)n)];
}

/* get_random_2_meca_stats + get_meca_stat_value(stat, cost) for both rows:
 * categories.shuffle() over the allowed categories, one pick in each of the
 * first two; a single allowed category adds a pick among its other stats. */
BT_HD static void bt_meca_roll_options(BT_DEVICE BtState* s, unsigned short wid, int cost,
                                       BT_DEVICE unsigned char* stat, BT_DEVICE int* val) {
    unsigned int banned = bt_meca_banned_stats(s);
    int cats[BT_MECA_NCATS];
    int ncat = 0, nallowed = 0;
    for (int c = 0; c < BT_MECA_NCATS; c++) {
        int n = 0;
        for (int k = 0; k < (int)BT_MECA_CAT_COUNT[c]; k++)
            if (!(banned & (1u << BT_MECA_STATS[BT_MECA_CAT_FIRST[c] + k]))) n++;
        if (n > 0) cats[ncat++] = c;
        nallowed += n;
    }
    if (nallowed < 2) {
        banned = 0u;
        ncat = 0;
        for (int c = 0; c < BT_MECA_NCATS; c++) cats[ncat++] = c;
    }
    for (int k = ncat - 1; k > 0; k--) {
        int j = (int)(bt_rng_next(&s->rng) % (unsigned int)(k + 1));
        int t = cats[k]; cats[k] = cats[j]; cats[j] = t;
    }
    int res[2] = { 0, 0 };
    int nres = 0;
    for (int i = 0; i < ncat && i < 2; i++) res[nres++] = bt_meca_pick_in_category(s, cats[i], banned, wid);
    if (nres < 2) {
        int rest[BT_MECA_NSTATS];
        int nr = 0;
        for (int i = 0; i < ncat; i++)
            for (int k = 0; k < (int)BT_MECA_CAT_COUNT[cats[i]]; k++) {
                int st = (int)BT_MECA_STATS[BT_MECA_CAT_FIRST[cats[i]] + k];
                if (!(banned & (1u << st)) && st != res[0]) rest[nr++] = st;
            }
        if (nr > 0) res[nres++] = rest[(int)bt_rng_bounded(&s->rng, (unsigned int)nr)];
    }
    for (int k = 0; k < 2; k++) {
        stat[k] = (unsigned char)res[k < nres ? k : 0];
        val[k] = bt_meca_stat_value((int)stat[k], cost);
    }
}

/* --- the shop offer (dlc_2_data.gd:438-445, item_service.gd:842-866) ------- */
BT_HD static float bt_meca_offer_chance(BT_DEVICE BtState* s) {
    float evo = s->stat_raw[BT_STAT_EVOLUTION];
    int meca_chance = (int)(evo > 0.0f ? evo : 0.0f);
    float v = bt_maxf(BT_DLC2_BASE_ITEM_MECA_CHANCE * 100.0f, (float)meca_chance);
    float pct = BT_DLC2_MAX_MECA_ITEM_CHANCE * 100.0f *
                (1.0f - 1.0f / (1.0f + v / BT_DLC2_MECA_ITEM_CHANCE_SCALE));
    return bt_minf(1.0f, pct / 100.0f);
}

BT_HD static void bt_meca_clear_offer(BT_DEVICE BtState* s, int slot) {
    s->shop_meca[slot] = 0;
    s->shop_mopt_stat[slot][0] = s->shop_mopt_stat[slot][1] = 0;
    s->shop_mopt_val[slot][0] = s->shop_mopt_val[slot][1] = 0;
}

/* DLC2Data.update_item_effects: only weapons roll; a success is meca_item at
 * meca_rank 0 (cost 1). */
BT_HD static int bt_meca_offer_try(BT_DEVICE BtState* s, int slot) {
    if (s->shop_kind[slot] != BT_SHOP_WEAPON) return 0;
    if (!bt_chance(s, bt_meca_offer_chance(s))) return 0;
    s->shop_meca[slot] = 1;
    bt_meca_roll_options(s, s->shop_id[slot], 1, s->shop_mopt_stat[slot], s->shop_mopt_val[slot]);
    return 1;
}

/* apply_item_effect_modifications for one generated offer: primal_dread then
 * abyssal_terrors (inverted while stat_evolution < stat_curse), stopping at the
 * first meca or cursed result. */
BT_HD static void bt_meca_offer_modify(BT_DEVICE BtState* s, int slot) {
    s->shop_cursed[slot] = 0;
    bt_meca_clear_offer(s, slot);
    if (s->shop_kind[slot] == BT_SHOP_NONE) return;
    int meca_first = s->evo_active &&
                     !(s->stat_raw[BT_STAT_EVOLUTION] < s->stat_raw[BT_STAT_CURSE]);
    if (meca_first && bt_meca_offer_try(s, slot)) return;
    s->shop_cursed[slot] = (unsigned char)bt_wshop_offer_cursed(s);
    if (!meca_first && !s->shop_cursed[slot] && s->evo_active) (void)bt_meca_offer_try(s, slot);
}

/* get_dismantle_price in gold: get_value(wave, dismantle_base_price, weapon) *
 * max(0, 1 + dismantle_price%) * max(0, 1 - recycling_gains%), rounded, >= 1. */
BT_HD static long long bt_meca_dismantle_gold(BT_DEVICE BtState* s, int wave, int with_price_effect) {
    long long price = bt_weapon_value_from_at(s, wave, BT_DLC2_DISMANTLE_BASE_PRICE, 1);
    float effect = with_price_effect ? s->scalar_effect[BT_ISTR_DISMANTLE_PRICE] : 0.0f;
    double price_factor = 1.0 + effect / 100.0;
    double recycling_factor = 1.0 - s->scalar_effect[BT_ISTR_RECYCLING_GAINS] / 100.0;
    if (price_factor <= 0 || recycling_factor <= 0) return 1;
    long long v = (long long)(price * price_factor * recycling_factor + 0.5);
    return v < 1 ? 1 : v;
}
BT_HD static double bt_meca_to_currency(BT_DEVICE BtState* s, double gold) {
    return bt_wshop_hp_shop(s) ? -bt_ws_floor_d(-gold / 20.0) : gold;
}
BT_HD static int bt_meca_slot_wave(BT_DEVICE BtState* s, int slot) {
    int wave = (int)s->shop_price_wave[slot];
    return wave > 0 ? wave : (int)s->wave;
}
/* shop_item.gd:267-278 set_shop_item: the weapon value plus the dismantle
 * price, then the shop currency. */
BT_HD static double bt_meca_offer_price(BT_DEVICE BtState* s, int wave, unsigned short id) {
    double gold = bt_weapon_price_at(s, wave, id) + bt_meca_dismantle_gold(s, wave, 1);
    return bt_meca_to_currency(s, gold);
}
BT_HD static double bt_meca_dismantle_units(BT_DEVICE BtState* s, int slot) {
    return bt_meca_to_currency(s, bt_meca_dismantle_gold(s, bt_meca_slot_wave(s, slot), 1));
}

BT_HD static int bt_meca_offer_live(BT_DEVICE BtState* s, int slot) {
    return slot >= 0 && slot < 4 && (s->shop_available & (1u << slot)) &&
           s->shop_kind[slot] == BT_SHOP_WEAPON && s->shop_meca[slot];
}

/* shop_items_container.gd:75-89 on_shop_item_dismantle_button_pressed. */
BT_HD static int bt_meca_can_dismantle(BT_DEVICE BtState* s, int slot) {
    if (s->shop_timer > 0 || !bt_meca_offer_live(s, slot)) return 0;
    return bt_wshop_currency(s) >= bt_meca_dismantle_units(s, slot);
}

/* base_shop.gd:612-630 on_shop_item_dismantled. */
BT_HD static void bt_meca_dismantle(BT_DEVICE BtState* s, int slot) {
    if (!bt_meca_can_dismantle(s, slot)) return;
    double units = bt_meca_dismantle_units(s, slot);
    bt_wshop_unlock_offer(s, slot);
    bt_wshop_pay(s, units);
    s->meca_parts += 1;                          /* get_dismantle_meca_parts */
    s->shop_available &= (unsigned char)~(1u << slot);
    bt_wshop_clear_offer(s, slot);
    s->has_bonus_free_reroll = (s->shop_available == 0) ? 1 : 0;
    bt_wshop_refresh_reroll_price(s);
    bt_wshop_sound_draw(s);
    s->shop_timer = s->shop_steps - 1;
}

/* The offer's copy after change_effect_option_to_modular_effect(option). */
BT_HD static void bt_meca_offer_copy(BT_DEVICE BtState* s, int slot, int option,
                                     BT_THREAD BtWeaponMeca* m) {
    bt_weapon_meca_clear(m);
    m->meca = 1;
    m->rank = 1;
    m->parts = 1;
    m->power = 1;
    bt_weapon_meca_add_mod(m, (int)s->shop_mopt_stat[slot][option], s->shop_mopt_val[slot][option]);
}

/* --- crate weapon mechanization (item_service.gd:349-364,689,842-867) ------ */
BT_HD static void bt_meca_clear_crate(BT_DEVICE BtState* s) {
    s->crate_meca = 0;
    s->crate_mopt_stat[0] = s->crate_mopt_stat[1] = 0;
    s->crate_mopt_val[0] = s->crate_mopt_val[1] = 0;
}

BT_HD static void bt_meca_crate_modify(BT_DEVICE BtState* s) {
    s->crate_cursed = 0;
    bt_meca_clear_crate(s);
    if (s->crate_kind == BT_SHOP_NONE) return;
    if (s->crate_kind != BT_SHOP_WEAPON) {
        s->crate_cursed = (unsigned char)bt_loot_item_cursed(s);
        return;
    }
    int meca_first = s->evo_active &&
                     !(s->stat_raw[BT_STAT_EVOLUTION] < s->stat_raw[BT_STAT_CURSE]);
    if (meca_first && bt_chance(s, bt_meca_offer_chance(s))) {
        s->crate_meca = 1;
        bt_meca_roll_options(s, s->crate_id, 1, s->crate_mopt_stat, s->crate_mopt_val);
        return;
    }
    s->crate_cursed = (unsigned char)bt_loot_item_cursed(s);
    if (!meca_first && !s->crate_cursed && s->evo_active &&
        bt_chance(s, bt_meca_offer_chance(s))) {
        s->crate_meca = 1;
        bt_meca_roll_options(s, s->crate_id, 1, s->crate_mopt_stat, s->crate_mopt_val);
    }
}

BT_HD static void bt_meca_crate_copy(BT_DEVICE BtState* s, int option,
                                     BT_THREAD BtWeaponMeca* m) {
    bt_weapon_meca_clear(m);
    m->meca = 1;
    m->rank = 1;
    m->parts = 1;
    m->power = 1;
    bt_weapon_meca_add_mod(m, (int)s->crate_mopt_stat[option], s->crate_mopt_val[option]);
}

/* run_data.gd:2013-2020 can_take_weapon for the open weapon crate. */
BT_HD static int bt_crate_can_take_weapon(BT_DEVICE BtState* s) {
    if (s->crate_kind != BT_SHOP_WEAPON || !bt_weapon_valid(s->crate_id)) return 0;
    if (bt_weapon_slot_available(s, s->crate_id)) return 1;
    if (s->scalar_effect[BT_ISTR_LOCK_CURRENT_WEAPONS] > 0.0f) return 0;
    if (bt_weapon_upgrades(s->crate_id) == BT_WEAPON_NONE ||
        bt_weapon_tier(s->crate_id) >= bt_weapon_max_tier(s)) return 0;
    int flavor = bt_weapon_flavor_of(s->crate_cursed ? 1 : 0, s->crate_meca ? 1 : 0);
    return bt_weapon_combine_partner(s, s->crate_id, flavor, -1, -1) >= 0;
}

/* --- the owned copy's mechanize upgrade ------------------------------------ */
/* item_popup.gd:349-358 can_meca_upgrade: a copy that can be mechanized
 * (item_service.gd:1373-1377, neither cursed nor mutant) and the
 * meca_rank + 1 parts. */
BT_HD static int bt_meca_can_mechanize(BT_DEVICE BtState* s, int slot) {
    if (s->phase != 1 || !s->evo_active) return 0;
    if (slot < 0 || slot >= (int)s->wpn_count || s->wpn_id[slot] == BT_WEAPON_NONE) return 0;
    if (s->wpn_cursed[slot]) return 0;
    return s->meca_parts >= (int)s->wpn_meca_rank[slot] + 1;
}

/* _get_upgrade_preview: meca_item(copy) once per copy and shop visit, drawn as
 * soon as the upgrade button is usable (can_meca_upgrade) so the options are
 * visible before the choice; a copy the player cannot pay for draws nothing. */
BT_HD static void bt_meca_refresh_previews(BT_DEVICE BtState* s) {
    for (int k = 0; k < (int)s->wpn_count; k++) {
        if (s->wpn_mopt_ok[k] || !bt_meca_can_mechanize(s, k)) continue;
        bt_meca_roll_options(s, s->wpn_id[k], (int)s->wpn_meca_rank[k] + 1,
                             s->wpn_mopt_stat[k], s->wpn_mopt_val[k]);
        s->wpn_mopt_ok[k] = 1;
    }
}

/* ItemService.is_same_weapon: run_data.gd:2101-2105 relocates the upgraded copy
 * to the FIRST identical copy's index, and remove_weapon removes that one. */
BT_HD static int bt_meca_same_copy(BT_DEVICE BtState* s, int a, int b) {
    if (s->wpn_id[a] != s->wpn_id[b] || s->wpn_cursed[a] != s->wpn_cursed[b]) return 0;
    if (s->wpn_cursed[a] && s->wpn_wmod[a] != s->wpn_wmod[b]) return 0;
    if (s->wpn_meca[a] != s->wpn_meca[b] || s->wpn_meca_parts[a] != s->wpn_meca_parts[b]) return 0;
    if (s->wpn_mod_n[a] != s->wpn_mod_n[b]) return 0;
    for (int k = 0; k < (int)s->wpn_mod_n[a]; k++)
        if (s->wpn_mod_stat[a][k] != s->wpn_mod_stat[b][k] || s->wpn_mod_val[a][k] != s->wpn_mod_val[b][k])
            return 0;
    return 1;
}

BT_HD static int bt_meca_can_mechanize_option(BT_DEVICE BtState* s, int slot) {
    return bt_meca_can_mechanize(s, slot) && s->wpn_mopt_ok[slot];
}

/* item_popup.gd:510-520 _select_upgrade_effect -> base_shop.gd:901-935 ->
 * run_data.gd:2091-2124 meca_upgrade_weapon. */
BT_HD static void bt_meca_mechanize(BT_DEVICE BtState* s, int slot, int option) {
    if (!bt_meca_can_mechanize_option(s, slot)) return;
    int cost = (int)s->wpn_meca_rank[slot] + 1;
    BtWeaponMeca m;
    bt_weapon_meca_read(s, slot, &m);
    int was_meca = m.meca;
    m.power = bt_weapon_meca_power_of(&m) + cost;
    m.parts = was_meca ? m.parts + cost : cost;
    m.rank = m.rank + 1;
    m.meca = 1;
    bt_weapon_meca_add_mod(&m, (int)s->wpn_mopt_stat[slot][option], s->wpn_mopt_val[slot][option]);
    unsigned short id = s->wpn_id[slot];
    int at = slot;
    for (int k = 0; k < slot; k++) if (bt_meca_same_copy(s, k, slot)) { at = k; break; }
    BtWeaponCurse c;
    bt_weapon_curse_clear(&c);
    int tracked = s->wpn_tracked[at];
    bt_weapon_erase(s, at);
    (void)bt_weapon_insert(s, at, id, tracked, &c, &m);
    s->meca_parts -= cost;
    bt_wshop_sound_draw(s);
}
