#pragma once

BT_HD static int bt_effect_shot(BT_DEVICE BtState* s, float x, float y, float angle, unsigned short row,
                                BT_THREAD const BtPlayerWeaponStats* st, unsigned int uid, unsigned short wid) {
    BtWProjArgs a = {};
    BT_CONST_PTR(BtWeaponProjSpec) spec = bt_weapon_proj_spec(st->projectile_scene);
    a.x = x; a.y = y; a.rot = angle;
    a.dmg = (float)st->damage; a.speed = (float)st->projectile_speed;
    a.max_range = (float)st->max_range;
    a.crit_chance = st->crit_chance; a.crit_dmg = st->crit_damage;
    a.burn_chance = st->burn_chance; a.burn_dmg = st->burn_dmg; a.burn_dur = (float)st->burn_dur;
    a.piercing = st->piercing; a.pierce_reduce = st->piercing_dmg_reduction;
    a.bounce = st->bounce; a.bounce_reduce = st->bounce_dmg_reduction;
    a.knockback = (float)st->knockback; a.lifesteal = st->lifesteal;
    a.scene_istr = st->projectile_scene;
    a.rad = spec->hit_radius; a.offx = spec->hit_x; a.offy = spec->hit_y;
    a.shape = BT_SHAPE_CIRCLE; a.rot_speed = spec->rot_speed; a.stop_delay = spec->stop_delay;
    a.owner_uid = uid; a.src_weapon_id = wid; a.attack_id = -1;
    a.flags = BT_WPROJ_F_LEAVE | BT_WPROJ_F_SKEY;
    int n = 0;
    a.is_elemental = (unsigned char)bt_wproj_onhit_scaling(row, a.s_key, BT_WPROJ_MAX_SKEY, &n);
    a.s_nscaling = (unsigned char)n;
    return bt_wproj_spawn(s, a);
}

// flame_turret_stats.tres:38 和 player_projectile.gd:103-116，穿透弹要逐目标去重并按射程停止。
BT_HD static void bt_flame_turret_shot(BT_DEVICE BtState* s, int p, float x, float y, float angle) {
    unsigned short row = BT_ITEM_EFF_ROWS[s->pet_row[p]].stats;
    BT_CONST_PTR(BtItemWeaponStats) w = &BT_ITEM_WSTATS[row];
    BtPlayerWeaponStats st = {};
    st.damage = (int)s->pet_dmg[p];
    st.projectile_speed = (int)s->pet_pspeed[p];
    st.max_range = (int)s->pet_range[p];
    st.crit_chance = s->pet_crit_chance[p];
    st.crit_damage = s->pet_crit_dmg[p];
    st.burn_chance = s->pet_burn_chance[p];
    st.burn_dmg = s->pet_burn_dmg[p];
    st.burn_dur = (int)s->pet_burn_dur[p];
    st.piercing = w->piercing;
    st.piercing_dmg_reduction = w->piercing_dmg_reduction;
    st.projectile_scene = w->projectile_scene;
    bt_effect_shot(s, x, y, angle, row, &st, 0x80000000u + (unsigned int)p, BT_WEAPON_NONE);
}

BT_HD static int bt_dart_overlap(BT_DEVICE BtState* s, int p, int target) {
    float x = s->px, y = s->py + BT_PLAYER_BODY_Y, radius = BT_PLAYER_BODY_R;
    if (target >= 0) {
        BT_CONST_PTR(BtBodyPhysics) g = bt_kgeom(s, target);
        x = s->ex[target] + g->body_x;
        y = s->ey[target] + g->body_y;
        radius = g->body_radius;
    }
    return bt_circle_overlap(bt_v2(s->pet_x[p], s->pet_y[p] + 16.0f), 16.0f, bt_v2(x, y), radius);
}

BT_HD static void bt_dart_trap_step(BT_DEVICE BtState* s, int p) {
    int player = bt_dart_overlap(s, p, -1);
    int exited = (s->pet_lm_pressed[p] & 1u) && !player;
    int pressed = player;
    for (int word = 0; word < (BT_MAX + 31) / 32; word++) {
        unsigned int current = 0;
        int end = (word + 1) * 32;
        if (end > (int)s->e_used) end = (int)s->e_used;
        for (int j = word * 32; j < end; j++)
            if (s->ealive[j] && !s->eneutral[j] && bt_dart_overlap(s, p, j)) current |= 1u << (j & 31);
        if (s->dart_inside[p][word] & ~current) exited = 1;
        s->dart_inside[p][word] = current;
        if (current) pressed |= 2;
    }
    s->pet_lm_pressed[p] = (unsigned char)pressed;
    if (!exited) return;
    BT_CONST_PTR(BtItemEff) e = &BT_ITEM_EFF_ROWS[s->pet_row[p]];
    if (e->stats >= BT_NITEM_WSTATS) return;
    BtPlayerWeaponStats st;
    bt_ws_resolve_core(s, &BT_ITEM_WSTATS[e->stats], 1, 0, 0.0f, 0, 0, BT_ITEM_SCALING, BT_NITEM_SCALING,
                       BT_ITEM_SCALING, BT_NITEM_SCALING, BT_WSFLAG_SPECIAL_SPAWN, 0, &st);
    st.damage = (int)s->pet_dmg[p];
    st.max_range = (int)s->pet_range[p];
    st.crit_chance = s->pet_crit_chance[p]; st.crit_damage = s->pet_crit_dmg[p];
    for (int i = 0; i < e->value2; i++) {
        bt_combat_audio_special_projectile(s, e->stats);
        bt_effect_shot(s, s->pet_x[p], s->pet_y[p], (2.0f * BT_PI / (float)e->value2) * (float)i,
                       e->stats, &st, 0x80000000u + (unsigned int)p, BT_WEAPON_NONE);
    }
    bt_struct_pool_release(s, p, 0);
}

BT_HD static int bt_saber_deflectable(BT_DEVICE BtState* s, int i) {
    return s->pralive[i] && !s->prfriendly[i] && s->prshape[i] == BT_SHAPE_CIRCLE &&
           (s->prvx[i] != 0.0f || s->prvy[i] != 0.0f);
}

BT_HD static int bt_saber_target(BT_DEVICE BtState* s, unsigned short wid, float ox, float oy,
                                 float minimum, float limit) {
    if (wid != BT_WEAPON_IDX_WEAPON_LIGHT_SABER_3 && wid != BT_WEAPON_IDX_WEAPON_LIGHT_SABER_4) return -1;
    int target = -1;
    float best = limit * limit;
    for (int i = 0; i < s->pr_used; i++) {
        if (!bt_saber_deflectable(s, i)) continue;
        float dx = s->prx[i] - ox, dy = s->pry[i] - oy;
        float d = dx * dx + dy * dy;
        if (d < minimum * minimum || d > best) continue;
        target = i;
        best = d;
    }
    return target;
}

BT_HD static void bt_saber_deflect(BT_DEVICE BtState* s, int slot, int i, unsigned short stats) {
    float x = s->prx[i], y = s->pry[i];
    s->pralive[i] = 0;
    int nearest = -1;
    float best = 1e30f;
    for (int j = 0; j < (int)s->e_used; j++) {
        if (!s->ealive[j] || s->eneutral[j] || s->e_charmed[j] || s->epend_die[j]) continue;
        float dx = s->ex[j] - x, dy = s->ey[j] - y;
        float d = dx * dx + dy * dy;
        if (d >= best) continue;
        best = d;
        nearest = j;
    }
    if (nearest < 0 || stats >= BT_NITEM_WSTATS) return;
    BtPlayerWeaponStats st;
    bt_ws_resolve_core(s, &BT_ITEM_WSTATS[stats], 1, 0, 0.0f, 0, 0, BT_ITEM_SCALING, BT_NITEM_SCALING,
                       BT_ITEM_SCALING, BT_NITEM_SCALING, BT_WSFLAG_SPECIAL_SPAWN, 0, &st);
    float angle = bt_atan2f(s->ey[nearest] - y, s->ex[nearest] - x);
    bt_effect_shot(s, x, y, angle, stats, &st, s->wpn_uid[slot], s->wpn_id[slot]);
}
