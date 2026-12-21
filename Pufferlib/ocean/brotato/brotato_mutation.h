/* brotato_mutation.h -- DLC 2 item mutation and the tumor for the shared Brotato core.
 *
 * OWNERSHIP
 *   The wave-end and on-equip mutations: picking the owned copy, removing one
 *   of its negative effects, or copying a scaled positive effect of an owned
 *   item into the tumor, and the tumor's stat_evolution -1 per mutation.  The
 *   per-row static gates come from extract_items.py (BT_ITEM_EFF_MUT,
 *   BT_ITEM_CAN_MUTATE, BT_MUT_*).
 *
 * SOURCE (recovered single-pack v1.2)
 *   singletons/run_data.gd:303-320 on_wave_end, :448-476 can_mutate_random_item /
 *     mutate_random_item / try_mutate_item_on_equip, :488-563 mutate_item and
 *     _add_mutation_to_tumor
 *   singletons/player_run_data.gd:753-760, item_service.gd:1362-1366
 *   dlcs/dlc_2/dlc_2_data.gd:621-1142 mutant_item, copy candidates, scaling,
 *     add_mutation_to_tumor_effects, add_effect_to_tumor_effects
 *
 * The core keeps an item's copies as counts, so a removed effect is counted per
 * row (row_mut_removed): the chosen copy may lose a negative row while some
 * copy still has it, and a copy candidate is weighted by the copies holding
 * the row.  A copied effect is one more applied instance of its source row with
 * the scaled value (value2 too for the scaled-value2 keys); the per-instance
 * chance / burning / explosion-damage rescales of ChanceStatDamageEffect,
 * ItemExplodingEffect, BurnChanceEffect and FireTrailEffect keep the source
 * row's own values, and the tumor's merge of two copies is their sum.
 * The remove-speed, enemy-speed,
 * projectile-damage, global-burning and consumable-stat-while-max saturation
 * gates are not modelled.
 */
#pragma once

#include "brotato_state.h"

/* dlc_2_data.gd:701-708 get_mutation_scale */
BT_HD static float bt_mut_scale(BT_DEVICE BtState* s) {
    float evo = bt_fabsf(s->stat_raw[BT_STAT_EVOLUTION]);
    float progress = bt_minf(evo / BT_MUT_SCALE_MAX_EVOLUTION, 1.0f);
    return BT_MUT_SCALE_BASE + (1.0f - BT_MUT_SCALE_BASE) * powf(progress, BT_MUT_SCALE_EXPONENT);
}

/* run_data.gd:448-457 can_mutate_random_item */
BT_HD static int bt_mut_can_mutate(BT_DEVICE BtState* s) {
    if (!s->evo_active) return 0;
    float evo = s->stat_raw[BT_STAT_EVOLUTION];
    if (bt_evo_dual(s)) return evo != 0.0f;
    return evo < 0.0f;
}

/* get_list_of_items_that_can_get_mutated: one entry per owned uncursed copy. */
BT_HD static int bt_mut_item_copies(BT_DEVICE BtState* s, int it) {
    if (!BT_ITEM_CAN_MUTATE[it]) return 0;
    int n = (int)s->item_owned[it] - (int)s->item_cursed_owned[it];
    return n > 0 ? n : 0;
}

/* The applied value of a key the saturation gate reads: a core stat, else the
 * scalar plus every owned bucket row of that key. */
BT_HD static float bt_mut_key_total(BT_DEVICE BtState* s, unsigned short key) {
    int id = bt_core_id_from_istr(key);
    if (id != 255) return bt_core_stat_read(s, id);
    float v = s->scalar_effect[key];
    for (int a = 0; a < s->n_bk_active; a++) {
        BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[s->bk_active[a]];
        if (E->key == key) v += bt_row_sum_v(s, (int)s->bk_active[a], E);
    }
    return v;
}

/* can_effect_be_copied_by_mutation: the static gates plus the run-state ones. */
BT_HD static int bt_mut_copyable(BT_DEVICE BtState* s, int row, float scale) {
    unsigned short f = BT_ITEM_EFF_MUT[row];
    if (!(f & BT_MUT_COPY)) return 0;
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    if ((f & BT_MUT_ENTITY) && scale < BT_MUT_ENTITY_MIN_SCALE) return 0;
    if ((f & BT_MUT_FOG) && s->difficulty <= BT_MUT_NIGHTMARE_MIN_DIFFICULTY &&
        s->scalar_effect[BT_ISTR_FOG_OF_WAR_PERMANENT] <= 0.0f) return 0;
    if ((f & BT_MUT_JELLYSHIELD) &&
        bt_mut_key_total(s, BT_ISTR_JELLYSHIELD_COUNT) >= (float)BT_MUT_MAX_JELLYSHIELD_COUNT) return 0;
    if (f & BT_MUT_CUMULATIVE_EXPL) {
        float total = 0.0f;
        for (int a = 0; a < s->n_bk_active; a++) {
            BT_CONST_PTR(BtItemEff) B = &BT_ITEM_EFF_ROWS[s->bk_active[a]];
            if (B->key == E->key) total += B->explode_chance * (float)s->bk_count[s->bk_active[a]];
        }
        if (total >= 1.0f) return 0;
    }
    if ((f & BT_MUT_SATURATING) && bt_mut_key_total(s, E->key) >= (float)BT_MUT_MAX_USEFUL_CHANCE) return 0;
    if ((f & BT_MUT_MIN_SCALE) && scale < BT_MUT_MIN_SCALE_VALUE) return 0;
    return 1;
}

/* One applied instance of a bucket/variant row leaves (effect.gd unapply). */
BT_HD static void bt_row_instance_remove(BT_DEVICE BtState* s, int row, int value, int value2) {
    int hit = -1;
    for (int v = 0; v < (int)s->nvar[row] && hit < 0; v++)
        if (bt_rvar(s, row)[v].value == value && bt_rvar(s, row)[v].value2 == value2) hit = v;
    for (int v = 0; v < (int)s->nvar[row] && hit < 0; v++)
        if (bt_rvar(s, row)[v].value == value) hit = v;
    if (hit >= 0 && --bt_rvar(s, row)[hit].count == 0) {
        for (int w = hit + 1; w < (int)s->nvar[row]; w++) bt_rvar(s, row)[w - 1] = bt_rvar(s, row)[w];
        s->nvar[row]--;
    }
    if (s->bk_count[row] > 0 && --s->bk_count[row] == 0) {
        int w = 0;
        for (int a = 0; a < s->n_bk_active; a++)
            if ((int)s->bk_active[a] != row) s->bk_active[w++] = s->bk_active[a];
        s->n_bk_active = w;
    }
}

/* mutant_item's removal branch: the copy loses one negative effect row, i.e.
 * that row's unapply.  Covers every storage the removable rows use. */
BT_HD static void bt_mut_unapply_row(BT_DEVICE BtState* s, unsigned short it, unsigned short row) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    int nv = E->value, nv2 = E->value2;
    switch (E->opcode) {
    case BT_ITEMEFF_STAT_CAP: {
        int id = bt_cap_key_to_stat(E->key);
        if (id != 255 && !s->item_owned[it]) s->stat_cap[id] = id == 4 ? BT_DODGE_CAP_DEFAULT : BT_STAT_CAP_NONE;
        break;
    }
    case BT_ITEMEFF_TEMP_STATS_PER_INTERVAL:
        for (int k = 0; k < s->n_tsi; k++)
            if (s->tsi_id[k] == bt_core_id_from_istr(E->key) && s->tsi_interval[k] == E->interval &&
                s->tsi_reset[k] == E->reset_on_hit) s->tsi_val[k] -= (float)nv;
        break;
    case BT_ITEMEFF_BURN_CHANCE:
    case BT_ITEMEFF_BURNING:
        if (E->burning < BT_NITEM_BURNING) {
            BT_CONST_PTR(BtItemBurning) burn = &BT_ITEM_BURNING[E->burning];
            s->burn_chance = bt_maxf(0.0f, s->burn_chance - burn->chance);
            s->scalar_effect[BT_ISTR_BURN_CHANCE] -= (float)burn->damage;
            if (s->burn_chance <= 0.0f) s->burn_dmg = s->burn_dur = 0.0f;
        }
        break;
    case BT_ITEMEFF_EXTRA_ENEMY:
        if (s->exg_count[row]) s->exg_count[row]--;
        bt_row_instance_remove(s, row, nv, nv2);
        break;
    case BT_ITEMEFF_GAIN_STAT_FOR_KILLED_ENEMIES_WHILE_BURNING:
        for (int k = 0; k < s->n_gwb; k++)
            if (s->gwb_row[k] == row && s->gwb_count[k]) s->gwb_count[k]--;
        break;
    case BT_ITEMEFF_WEAPON_COOLDOWN:
        if (E->key == (unsigned short)BT_ISTR_MINIMUM_WEAPON_COOLDOWNS) bt_wstats_min_cd_remove(s, nv);
        else if (E->key == (unsigned short)BT_ISTR_MAXIMUM_WEAPON_COOLDOWNS) bt_wstats_max_cd_remove(s, nv);
        break;
    case BT_ITEMEFF_GAIN_STAT_FOR_EVERY_STAT:
        if (bt_core_id_from_istr(E->key) == 255 || E->nb_stat_scaled == 0) break;
        bt_row_instance_remove(s, row, nv, nv2);
        if (s->lk_count[row] > 0) s->lk_count[row]--;
        break;
    case BT_ITEMEFF_DOUBLE_VALUE:
    case BT_ITEMEFF_DOUBLE_KEY_VALUE:
        bt_row_instance_remove(s, row, nv, nv2);
        break;
    case BT_ITEMEFF_EFFECT:
    case BT_ITEMEFF_NULL: {
        if (E->storage == 2 && E->key != BT_ISTR_NONE) {
            if (!s->item_owned[it]) s->scalar_effect[E->key] = 0.0f;
            break;
        }
        if (E->storage == 1) {
            int iwb = bt_iwb_bucket_of_custom_key(E->custom_key);
            if (iwb >= 0) { bt_iwb_remove(s, iwb, E->key, nv); break; }
            if (E->custom_key == BT_ISTR_WEAPON_SCALING_STATS) { bt_wstats_scaling_remove(s, E->key, (float)nv); break; }
            if (E->custom_key == BT_ISTR_STATS_ON_LEVEL_UP || E->custom_key == BT_ISTR_STATS_END_OF_WAVE) {
                bt_row_instance_remove(s, row, nv, nv2);
                break;
            }
            bt_row_instance_remove(s, row, nv, 0);
            break;
        }
        BtShopItemCopy copy = {0, 0, 0, 0};
        int cep = 0;
        bt_apply_effect_row(s, it, row, -nv, -nv2, -E->value3, 0, 0.0f, &copy, -1, &cep, 1);
        break;
    }
    default:
        if (s->bk_count[row]) bt_row_instance_remove(s, row, nv, 0);
        if (E->flags & (BT_ITFLAG_STRUCTURE | BT_ITFLAG_PET)) {
            for (int k = 0; k < s->n_summon_fx; k++) {
                if (s->summon_fx[k].row != row || s->summon_fx[k].cursed) continue;
                for (int j = k + 1; j < s->n_summon_fx; j++) s->summon_fx[j - 1] = s->summon_fx[j];
                s->n_summon_fx--;
                for (int p = 0; p < s->pet_n; p++) {
                    if (s->pet_fx[p] == k) s->pet_fx[p] = 0xFFFFu;
                    else if (s->pet_fx[p] > k && s->pet_fx[p] != 0xFFFFu) s->pet_fx[p]--;
                }
                break;
            }
        }
        break;
    }
}

/* _scale_copied_effect + add_effect_to_tumor_effects: one more applied
 * instance of the source row. */
BT_HD static void bt_mut_copy_row(BT_DEVICE BtState* s, unsigned short row, float scale) {
    BT_CONST_PTR(BtItemEff) E = &BT_ITEM_EFF_ROWS[row];
    unsigned short f = BT_ITEM_EFF_MUT[row];
    int nv = E->value, nv2 = E->value2;
    if (!(f & BT_MUT_UNSCALED) && nv != 0) {
        int scaled = (int)bt_ceilf((float)(nv < 0 ? -nv : nv) * scale);
        nv = nv < 0 ? -scaled : scaled;
        if (f & BT_MUT_SCALE_V2) nv2 = (int)bt_ceilf((float)nv2 * scale);
    }
    BtShopItemCopy copy = {0, 0, 0, 0};
    int cep = 0;
    bt_apply_effect_row(s, E->item, row, nv, nv2, E->value3, 0, 0.0f, &copy, -1, &cep, 1);
}

/* _add_mutation_to_tumor: the counter and stat_evolution -1 (its absolute
 * value under dual_evolution, effect.gd:93-97), plus the copied effect. */
BT_HD static void bt_mut_tumor_add(BT_DEVICE BtState* s, int copied_row, float scale) {
    s->item_owned[BT_ITEM_IDX_TUMOR] = 1;
    s->tumor_mutations++;
    bt_core_stat_add(s, BT_STAT_EVOLUTION, bt_evo_dual(s) ? 1.0f : -1.0f);
    if (copied_row >= 0) bt_mut_copy_row(s, (unsigned short)copied_row, scale);
}

BT_HD static int bt_mut_copy_original(BT_DEVICE BtState* s, int it, float scale) {
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    int count = 0;
    for (int i = 0; i < item->eff_count; i++)
        count += bt_mut_copyable(s, BT_ITEM_EFF_INDEX[item->eff_first + i], scale);
    if (!count) return -1;
    int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)count);
    for (int i = 0; i < item->eff_count; i++) {
        int row = BT_ITEM_EFF_INDEX[item->eff_first + i];
        if (bt_mut_copyable(s, row, scale) && pick-- == 0) return row;
    }
    return -1;
}

BT_HD static int bt_mut_replacement(BT_DEVICE BtState* s, int it) {
    int tier = (int)BT_ITEMS[it].tier + 1;
    if (BT_ITEMS[it].tag_count) {
        int dst = bt_loot_pick_item(s, s->wave, tier, it, 1);
        if (dst < BT_NITEMS && BT_ITEM_CAN_MUTATE[dst] && bt_loot_shares_tag(it, dst)) return dst;
    }
    int dst = bt_loot_pick_item(s, s->wave, tier, -1, 1);
    return dst < BT_NITEMS && BT_ITEM_CAN_MUTATE[dst] ? dst : -1;
}

BT_HD static void bt_mut_forget_shop_copy(BT_DEVICE BtState* s, int it) {
    int type = bt_consumable_copy_type((unsigned short)it);
    if (type < 0) return;
    int count = s->shop_copy_count[type], head = s->shop_copy_head[type];
    for (int i = 0; i < count; i++) {
        int q = (head + i) % BT_MAX_PENDING;
        int curse = type == 3 ? s->scanner_curse[q] : s->shop_copies[type][q].curse;
        if (curse) continue;
        for (int j = i + 1; j < count; j++) {
            int next = (head + j) % BT_MAX_PENDING;
            if (type == 3) {
                s->scanner_curse[q] = s->scanner_curse[next];
                s->scanner_knockback[q] = s->scanner_knockback[next];
            } else s->shop_copies[type][q] = s->shop_copies[type][next];
            q = next;
        }
        s->shop_copy_count[type]--;
        return;
    }
}

BT_HD static void bt_mut_mutate_copy(BT_DEVICE BtState* s, int it, int mutant) {
    float scale = bt_mut_scale(s);
    float chance = s->scalar_effect[BT_ISTR_MUTATE_INTO_BETTER_TIER_CHANCE];
    int upgraded = 0, original = -1;
    if (!mutant && BT_ITEMS[it].tier < 3 && chance > 0.0f && bt_chance(s, chance * 0.01f)) {
        original = bt_mut_copy_original(s, it, scale);
        bt_mut_forget_shop_copy(s, it);
        s->item_owned[it]--;
        for (int i = 0; i < BT_ITEMS[it].eff_count; i++)
            bt_mut_unapply_row(s, (unsigned short)it, BT_ITEM_EFF_INDEX[BT_ITEMS[it].eff_first + i]);
        bt_recompute_links(s);
        int dst = bt_mut_replacement(s, it);
        upgraded = dst >= 0;
        if (upgraded) it = dst;
        unsigned char saved = s->curse_apply;
        s->curse_apply = 0;
        bt_apply_item(s, (unsigned short)it);
        s->curse_apply = saved;
    }
    BT_CONST_PTR(BtItem) item = &BT_ITEMS[it];
    int nrem = 0;
    for (int e = 0; e < (int)item->eff_count; e++) {
        int row = (int)BT_ITEM_EFF_INDEX[item->eff_first + e];
        if ((BT_ITEM_EFF_MUT[row] & BT_MUT_REMOVE) && s->row_mut_removed[row] < s->item_owned[it]) nrem++;
    }
    int ncopy = 0;
    for (int j = 0; j < BT_NITEMS; j++) {
        if (!s->item_owned[j] || j == BT_ITEM_IDX_TUMOR) continue;
        BT_CONST_PTR(BtItem) src = &BT_ITEMS[j];
        for (int e = 0; e < (int)src->eff_count; e++) {
            int row = (int)BT_ITEM_EFF_INDEX[src->eff_first + e];
            if (bt_mut_copyable(s, row, scale)) ncopy += (int)s->item_owned[j];
        }
    }
    int copied = -1;
    int removed = 0;
    if (nrem > 0 && (ncopy == 0 || bt_math_randf(&s->rng) < 0.5f)) {
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)nrem);
        for (int e = 0; e < (int)item->eff_count; e++) {
            int row = (int)BT_ITEM_EFF_INDEX[item->eff_first + e];
            if (!(BT_ITEM_EFF_MUT[row] & BT_MUT_REMOVE) || s->row_mut_removed[row] >= s->item_owned[it]) continue;
            if (pick-- == 0) {
                s->row_mut_removed[row]++;
                removed = 1;
                bt_mut_unapply_row(s, (unsigned short)it, (unsigned short)row);
                break;
            }
        }
    } else if (ncopy > 0) {
        int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)ncopy);
        for (int j = 0; j < BT_NITEMS && copied < 0; j++) {
            if (!s->item_owned[j] || j == BT_ITEM_IDX_TUMOR) continue;
            BT_CONST_PTR(BtItem) src = &BT_ITEMS[j];
            for (int e = 0; e < (int)src->eff_count && copied < 0; e++) {
                int row = (int)BT_ITEM_EFF_INDEX[src->eff_first + e];
                if (!bt_mut_copyable(s, row, scale)) continue;
                pick -= (int)s->item_owned[j];
                if (pick < 0) copied = row;
            }
        }
    }
    if (!mutant && (removed || upgraded)) s->item_mutant_owned[it]++;
    bt_mut_tumor_add(s, upgraded ? original : copied, scale);
    bt_item_wbonus_refresh(s);
    bt_recompute_links(s);
}

BT_HD static int bt_mut_mutable_total(BT_DEVICE BtState* s) {
    int n = 0;
    for (int it = 0; it < BT_NITEMS; it++) n += bt_mut_item_copies(s, it);
    return n;
}

/* run_data.gd:460-476 mutate_random_item. */
BT_HD static void bt_mut_random_item(BT_DEVICE BtState* s) {
    int total = bt_mut_mutable_total(s);
    if (!bt_mut_can_mutate(s) || total == 0) {
#if defined(BT_ISTR_EFFECT_MUTATE_END_OF_WAVE)
        if (s->scalar_effect[BT_ISTR_EFFECT_MUTATE_END_OF_WAVE] > 0.0f) bt_mut_tumor_add(s, -1, 0.0f);
#endif
        return;
    }
    int pick = (int)bt_rng_bounded(&s->rng, (unsigned int)total);
    for (int it = 0; it < BT_NITEMS; it++) {
        int n = bt_mut_item_copies(s, it);
        if (pick < n) { bt_mut_mutate_copy(s, it, pick < s->item_mutant_owned[it]); return; }
        pick -= n;
    }
}

/* run_data.gd:303-320 on_wave_end: the pending mutations (plus
 * effect_mutate_end_of_wave's one) run, then the count resets. */
BT_HD static void bt_mut_wave_end(BT_DEVICE BtState* s) {
#if defined(BT_ISTR_EFFECT_MUTATE_END_OF_WAVE)
    if (s->scalar_effect[BT_ISTR_EFFECT_MUTATE_END_OF_WAVE] > 0.0f) s->pending_mutations++;
#endif
    for (int i = 0; i < s->pending_mutations; i++) bt_mut_random_item(s);
    s->pending_mutations = 0;
}

/* run_data.gd:479-486 try_mutate_item_on_equip, after an item is taken
 * (`cursed`: the taken copy is cursed, which can_item_be_mutated refuses). */
BT_HD static void bt_mut_on_equip(BT_DEVICE BtState* s, int it, int cursed) {
    float chance = s->scalar_effect[BT_ISTR_MUTATE_ITEM_ON_EQUIP_CHANCE];
    if (chance <= 0.0f || cursed || !bt_mut_can_mutate(s)) return;
    if (it < 0 || it >= BT_NITEMS || !BT_ITEM_CAN_MUTATE[it]) return;
    if (!bt_chance(s, chance / 100.0f)) return;
    bt_mut_mutate_copy(s, it, 0);
}
