#pragma once

// bonk_dog.tscn:799-800, catling_gun.tscn:1110.
#define BT_BONK_JUMP_MIN_D2 2000.0f
#define BT_BONK_CHARGE_FRAMES 30

BT_HD static float bt_catling_interval(float cooldown, int boosted) {
    return (float)((int)bt_roundf(cooldown * 60.0f) / 2) * (boosted ? 0.5f : 1.0f);
}

BT_HD static void bt_pet_secondary_stats(BT_DEVICE BtState* s, int p, BT_THREAD BtSummonWeapon* out) {
    BT_CONST_PTR(BtItemEff) e = &BT_ITEM_EFF_ROWS[s->pet_row[p]];
    int explosion = e->opcode == BT_ITEMEFF_BONK_DOG;
    BT_CONST_PTR(BtItemWeaponStats) base = &BT_ITEM_WSTATS[explosion ? BT_ITEM_EFF_ROWS[e->child].stats : e->stats2];
    bt_summon_weapon(s, base, e->opcode, 0, 1, explosion, base->damage, base->cooldown,
                     (float)base->max_range, 0, out);
}

BT_HD static int bt_bonk_attack(BT_DEVICE BtState* s, int p) {
    BT_CONST_PTR(BtItemEff) e = &BT_ITEM_EFF_ROWS[s->pet_row[p]];
    if (s->pet_melee[p]) {
        float remaining = (float)s->pet_melee[p];
        s->pet_x[p] += (s->pet_tx[p] - s->pet_x[p]) / remaining;
        s->pet_y[p] += (s->pet_ty[p] - s->pet_y[p]) / remaining;
        if (--s->pet_melee[p]) return 1;
        BtSummonWeapon attack;
        bt_pet_secondary_stats(s, p, &attack);
        bt_item_expl_spawn(s, e->child, s->pet_x[p], s->pet_y[p], (float)attack.damage,
                           s->pet_crit_chance[p], s->pet_crit_dmg[p], 0, 0, 0);
        s->pet_melee_cd[p] = (float)attack.cooldown;
        return 1;
    }
    s->pet_melee_cd[p] -= 1;
    if (s->pet_melee_cd[p] > 0) return 0;
    // bonk_dog.gd:114-148. A failed jump shortens the next wait only when enemies exist.
    int best = -1, any = 0;
    for (int i = bt_enemy_next(s, 0, 1); i < s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (s->eneutral[i] || bt_enemy_charmed(s, i) || s->epend_die[i]) continue;
        any = 1;
        float dx = s->ex[i] - s->pet_x[p], dy = s->ey[i] - s->pet_y[p];
        if (dx * dx + dy * dy <= BT_BONK_JUMP_MIN_D2) continue;
        if (best < 0 || s->emax[i] > s->emax[best] ||
            (s->emax[i] == s->emax[best] && s->e_act[i] < s->e_act[best])) best = i;
    }
    if (best < 0) {
        if (any) s->pet_melee_cd[p] = BT_ITEM_WSTATS[BT_ITEM_EFF_ROWS[e->child].stats].cooldown * 0.4f;
        return any;
    }
    (void)bt_rng_next(&s->rng); // bonk_dog.gd:136 sound_attack.pick_random()
    s->pet_melee[p] = BT_BONK_CHARGE_FRAMES;
    s->pet_tx[p] = s->ex[best];
    s->pet_ty[p] = s->ey[best];
    return 1;
}

BT_HD static int bt_blazemander_attack(BT_DEVICE BtState* s, int p) {
    s->pet_melee_cd[p] -= 1;
    if (s->pet_melee_cd[p] > 0) return 0;
    int ai = bt_pet_ai_index_row(s->pet_opcode[p], s->pet_row[p]);
    BT_CONST_PTR(BtPetAI) a = &BT_PET_AI[ai];
    BtVec2 center = bt_v2(s->pet_x[p] + a->zone_x[BT_PET_Z_DETECT], s->pet_y[p] + a->zone_y[BT_PET_Z_DETECT]);
    int inside = 0;
    for (int i = bt_enemy_next(s, 0, 1); i < s->e_used; i = bt_enemy_next(s, i + 1, 1)) {
        if (!(bt_enemy_body_layer(s, i) & BT_LBIT_ENEMIES) || s->epend_die[i]) continue;
        BT_CONST_PTR(BtBodyPhysics) g = bt_kgeom(s, i);
        BtVec2 pos = bt_v2(s->ex[i] + g->body_x, s->ey[i] + g->body_y);
        if (bt_phys_shape_overlap(center, a->zone_r[BT_PET_Z_DETECT], 0, 0, BT_PHYS_SHAPE_CIRCLE,
                pos, g->body_radius, g->body_height, g->body_rotation,
                g->body_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE, 0)) { inside = 1; break; }
    }
    if (!inside) return 1;
    BtSummonWeapon attack;
    bt_pet_secondary_stats(s, p, &attack);
    s->pet_melee_cd[p] = (float)attack.cooldown;
    float radius = bt_scalar_special_proj_radius(BT_ITEM_EFF_ROWS[s->pet_row[p]].stats2);
    // blazemander.gd:120-145. The ring uses six shots independently of nb_projectiles.
    for (int i = 0; i < 6; i++) {
        float dir = 2.0f * BT_PI * (float)i / 6.0f;
        float angle = bt_rand_range(s, dir - attack.spread, dir + attack.spread);
        int shot = bt_spawn_projectile(s, s->pet_x[p], s->pet_y[p], angle, (float)attack.speed,
                                       (float)attack.damage, BT_SHAPE_CIRCLE, radius, 0, 0, angle, 1);
        if (shot < 0) continue;
        s->pr_summon[shot] = (unsigned char)(p + 1);
        s->pr_data[shot].shot.burn_chance = s->pet_burn_chance[p];
        s->pr_data[shot].shot.burn_dmg = s->pet_burn_dmg[p];
        s->pr_data[shot].shot.burn_dur = s->pet_burn_dur[p];
        s->pr_data[shot].shot.crit_chance = s->pet_crit_chance[p];
        s->pr_data[shot].shot.crit_dmg = s->pet_crit_dmg[p];
    }
    return 1;
}
