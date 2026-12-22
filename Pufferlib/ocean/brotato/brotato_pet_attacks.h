#pragma once

// bonk_dog.tscn:799-800, catling_gun.tscn:1110.
#define BT_BONK_JUMP_MIN_D2 2000.0f
#define BT_BONK_CHARGE_FRAMES 30

BT_HD static float bt_roll_turret_cooldown(BT_DEVICE BtState* s, int p) {
    float mc = (float)bt_turret_cooldown(s, p);
    return bt_rand_range(s, bt_maxf(1.0f, mc * 0.7f), mc * 1.3f) / 60.0f;
}

// turret.gd:68–75,88–97,154–158，turret_shoot_animation.tres:5,37–41。
BT_HD static int bt_turret_animation_shoot(BT_DEVICE BtState* s, int p, int has_target) {
    float elapsed = s->pet_lm_timer[p];
    if (elapsed == 0.0f && !has_target) return 0;
    float speed = BT_ITEM_EFF_ROWS[s->pet_row[p]].shooting_animation_speed;
    float cooldown = bt_maxf(1.0f, (float)bt_turret_cooldown(s, p));
    // builder_turret.gd:166–168 覆盖普通炮塔的动画速度上限。
    float limit = s->pet_opcode[p] == BT_ITEMEFF_BUILDER_TURRET ? 5.0f : 3.0f;
    speed = bt_maxf(speed, bt_minf(limit, 18.0f / cooldown));
    float next = elapsed + speed;
    s->pet_lm_timer[p] = next;
    if (next >= 18.0f) {
        s->pet_lm_timer[p] = 0.0f;
        s->pet_timer[p] = bt_roll_turret_cooldown(s, p);
    }
    if (elapsed >= 12.0f || next < 12.0f) return 0;
    if (!has_target) s->pet_timer[p] = bt_roll_turret_cooldown(s, p);
    return 1;
}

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

BT_HD static void bt_ratzilla_attack(BT_DEVICE BtState* s, int p, BT_THREAD float* reward) {
    // ratzilla.gd:58–73，冷却结束启用 Hitbox，下一帧处理碰撞并重置冷却。
    if (!s->pet_melee[p]) {
        s->pet_timer[p] -= BT_DT;
        if (s->pet_timer[p] <= 1e-6f) s->pet_melee[p] = 1;
        return;
    }
    s->pet_melee[p] = 0;
    s->pet_timer[p] = s->pet_cd[p];
    int geom = bt_pet_scene_geom(s->pet_row[p]);
    if (geom < 0) return;
    BT_CONST_PTR(BtItemSceneGeom) hit = &BT_ITEM_SCENES[geom];
    BtVec2 center = bt_v2(s->pet_hx[p] + hit->hit_x, s->pet_hy[p] + hit->hit_y);
    for (int j = bt_enemy_next(s, 0, BT_ENEMY_SCAN_HITTABLE); j < s->e_used;
         j = bt_enemy_next(s, j + 1, BT_ENEMY_SCAN_HITTABLE)) {
        if (s->epend_die[j] || bt_enemy_charmed(s, j)) continue;
        BT_CONST_PTR(BtBodyPhysics) g = bt_kgeom(s, j);
        if (!bt_phys_shape_overlap(center, hit->hit_radius, 0.0f, 0.0f, BT_PHYS_SHAPE_CIRCLE,
                                  bt_v2(s->ehx[j] + g->hurt_x, s->ehy[j] + g->hurt_y),
                                  g->hurt_radius, g->hurt_height, g->hurt_rotation,
                                  g->hurt_shape ? BT_PHYS_SHAPE_CAPSULE : BT_PHYS_SHAPE_CIRCLE, 0)) continue;
        bt_enemy_hurtbox_entered(s, j, BT_HIT_FROM_OTHER);
        if (bt_chance(s, s->pet_burn_chance[p]))
            bt_apply_burn_from(s, j, 0x80000000u + (unsigned int)p, s->pet_burn_dmg[p], s->pet_burn_dur[p]);
        int killed = 0;
        int crit = !(s->e_box[j] & BT_EBOX_NO_DAMAGE) && bt_chance(s, s->pet_crit_chance[p]);
        bt_item_expl_hit_enemy(s, j, s->pet_dmg[p], crit, s->pet_crit_dmg[p],
                               0, 0, 0, 0, 0, 0, 1, &killed, 0);
        float kr = s->rew.kill * killed;
        *reward += kr;
        s->ep_rew_kill += kr;
        bt_wfx_lifesteal(s, &s->player_lifesteal_cd, bt_core_stat_read(s, 17) * 0.01f);
    }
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
