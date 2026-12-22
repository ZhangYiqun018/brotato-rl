#pragma once

// builder_turret.gd:66-89. Compare value first, then damage, without decreasing tier.
BT_HD static unsigned short bt_builder_weapon(BT_DEVICE BtState* s) {
    unsigned short best = BT_WEAPON_NONE;
    BT_WEAPON_LOOP
    for (int i = 0; i < (int)s->wpn_count && i < BT_WEAPON_CAPACITY; i++) {
        unsigned short id = s->wpn_id[i];
        if (id >= BT_NWEAPONS || BT_WEAPONS[id].kind != BT_WEAPON_KIND_RANGED) continue;
        if (best == BT_WEAPON_NONE) { best = id; continue; }
        BT_CONST_PTR(BtWeaponDef) candidate = &BT_WEAPONS[id];
        BT_CONST_PTR(BtWeaponDef) previous = &BT_WEAPONS[best];
        if (candidate->tier < previous->tier) continue;
        if (candidate->value > previous->value ||
            (candidate->value == previous->value && candidate->damage > previous->damage)) best = id;
    }
    return best;
}

BT_HD static BT_CONST_PTR(BtItemWeaponStats) bt_summon_base(BT_DEVICE BtState* s, BT_CONST_PTR(BtItemEff) e) {
    if (e->opcode == BT_ITEMEFF_BUILDER_TURRET) {
        unsigned short id = bt_builder_weapon(s);
        if (id != BT_WEAPON_NONE) return &BT_WEAPON_STATS[BT_WEAPONS[id].stats];
    }
    return e->stats < BT_NITEM_WSTATS ? &BT_ITEM_WSTATS[e->stats] : 0;
}

typedef struct {
    int count;
    BtItemScaling rows[4 + 4 + 16]; // base, Beast Master, BtState.wss_key
} BtSummonScaling;

BT_HD static int bt_summon_scaling_index(BT_THREAD const BtSummonScaling* scaling, unsigned short key) {
    for (int i = 0; i < scaling->count; i++)
        if (scaling->rows[i].stat == key) return i;
    return -1;
}

BT_HD static void bt_summon_scaling(BT_DEVICE BtState* s, int first, int count, float mod,
                                     int pet, int weapon, BT_THREAD BtSummonScaling* out) {
    out->count = 0;
    if (count > 4) { s->stat_reg_overflow = 1; count = 4; }
    for (int i = 0; i < count && first + i < BT_NITEM_SCALING; i++) {
        BtItemScaling row = BT_ITEM_SCALING[first + i];
        row.ratio *= 1.0f + mod;
        out->rows[out->count++] = row;
    }
    // weapon_service.gd:213-217,341-342. Beast Master precedes weapon bonuses and also affects burns.
    if (!pet) return;
    if (out->count && s->scalar_effect[BT_ISTR_BEAST_MASTER_EFFECT] > 0.0f) {
        const unsigned short keys[] = {BT_ISTR_STAT_MELEE_DAMAGE, BT_ISTR_STAT_RANGED_DAMAGE,
                                       BT_ISTR_STAT_ELEMENTAL_DAMAGE, BT_ISTR_STAT_ENGINEERING};
        for (int i = 0; i < 4; i++) {
            if (bt_summon_scaling_index(out, keys[i]) >= 0) continue;
            BtItemScaling row = {keys[i], out->rows[0].ratio};
            out->rows[out->count++] = row;
        }
    }
    if (!weapon) return;
    for (int i = 0; i < s->n_wss; i++) {
        int index = bt_summon_scaling_index(out, s->wss_key[i]);
        if (index < 0) {
            index = out->count++;
            out->rows[index].stat = s->wss_key[i];
            out->rows[index].ratio = 0.0f;
        }
        out->rows[index].ratio += s->wss_pct[i] / 100.0f;
    }
}

BT_HD static int bt_summon_scaled_damage(BT_DEVICE BtState* s, int damage,
                                          BT_THREAD const BtSummonScaling* scaling) {
    float sum = 0.0f;
    for (int i = 0; i < scaling->count; i++) {
        int id = bt_core_id_from_istr(scaling->rows[i].stat);
        if (id != 255) sum += bt_core_stat_read(s, id) * scaling->rows[i].ratio;
    }
    int value = (int)((float)damage + sum);
    return value < 1 ? 1 : value;
}

typedef struct {
    BtSummonScaling scaling;
    int damage, cooldown, range, projectiles, speed;
    float spread;
} BtSummonWeapon;

BT_HD static void bt_summon_weapon(BT_DEVICE BtState* s, BT_CONST_PTR(BtItemWeaponStats) w,
                                    int op, int structure, int pet, int exploding, int damage,
                                    int cooldown, float range, float mod, BT_THREAD BtSummonWeapon* out) {
    if (op == BT_ITEMEFF_BUILDER_TURRET && bt_builder_weapon(s) != BT_WEAPON_NONE) {
        out->scaling.count = w->scaling_count;
        if (out->scaling.count > 4) { s->stat_reg_overflow = 1; out->scaling.count = 4; }
        for (int i = 0; i < out->scaling.count; i++)
            out->scaling.rows[i] = BT_WEAPON_SCALING[w->scaling_first + i];
    } else {
        bt_summon_scaling(s, w->scaling_first, w->scaling_count, mod, pet, 1, &out->scaling);
    }
    int level = 0;
    if (op == BT_ITEMEFF_BUILDER_TURRET) {
        // builder_turret.gd:92-115,139-148,188-190.
        float xp = bt_structure_range(s);
        level = (xp >= 30) + (xp >= 150) + (xp >= 300);
        cooldown = cooldown < 8 ? 8 : cooldown > 100 ? 100 : cooldown;
        float ratio = 0;
        for (int i = 0; i < out->scaling.count; i++) {
            BtItemScaling row = out->scaling.rows[i];
            ratio += row.ratio * (row.stat == BT_ISTR_STAT_RANGE ? 5.0f : 1.0f);
        }
        out->scaling.count = 1;
        out->scaling.rows[0].stat = BT_ISTR_STAT_ENGINEERING;
        out->scaling.rows[0].ratio = ratio;
    }
    int scaled = bt_summon_scaled_damage(s, damage, &out->scaling);
    double bonus = 1.0;
    if (!structure || pet) bonus += (double)bt_core_stat_read(s, 5) / 100.0;
    if (structure) bonus += (double)bt_structure_percent_damage(s) / 100.0;
    if (exploding) bonus += (double)bt_explosion_damage(s) / 100.0;
    out->damage = bonus > 0 ? (int)(scaled * bonus + 0.5) : 1;
    if (out->damage < 1) out->damage = 1;
    out->cooldown = cooldown < 2 ? 2 : cooldown;
    float player_range = bt_core_stat_read(s, 18);
    float add = structure ? bt_structure_range(s) : player_range * (w->kind == 1 ? 0.5f : 1.0f);
    float minimum = structure ? 25.0f : (float)(25 + w->min_range);
    out->range = w->kind == 0 ? (int)range : (int)bt_maxf(minimum, range + add);
    int extra = w->kind == 2 ? (int)s->scalar_effect[BT_ISTR_PROJECTILES] : 0;
    out->projectiles = w->kind == 1 ? 0 : w->nb_projectiles > 0 ? w->nb_projectiles + level + extra : 1;
    out->spread = w->projectile_spread + level * (level > 1 ? 0.15f : 0.25f) + extra * 0.1f;
    out->speed = w->kind == 1 ? 0 : w->projectile_speed;
    if (w->increase_proj_speed) {
        int speed = (int)(w->projectile_speed + w->projectile_speed / 300.0 * player_range);
        out->speed = speed < 50 ? 50 : speed > 6000 ? 6000 : speed;
    }
}

BT_HD static int bt_turret_cooldown(BT_DEVICE BtState* s, int p) {
    BT_CONST_PTR(BtItemEff) e = &BT_ITEM_EFF_ROWS[s->pet_row[p]];
    // wandering_bot stores 999999999 ticks, beyond the integer precision of float seconds.
    int base = e->key == BT_ISTR_WANDERING_BOT ? BT_ITEM_WSTATS[e->stats].cooldown
                                               : (int)bt_roundf(s->pet_cd[p] * 60.0f);
    return bt_apply_structure_attack_speed(s, base);
}
