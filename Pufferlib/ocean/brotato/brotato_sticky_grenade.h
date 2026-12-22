#pragma once

BT_HD static void bt_grenade_start_fuse(BT_DEVICE BtState* s, BT_DEVICE BtWProj* p, int target) {
    p->flags |= BT_WPROJ_F_FUSING;
    p->vx = p->vy = p->rot = 0.0f;
    p->grenade_target = (short)target;
    p->grenade_uid = target >= 0 ? bt_wproj_eid(s, target) : 0u;
    if (target >= 0) {
        p->offx = p->x - s->ex[target];
        p->offy = p->y - s->ey[target];
    }
}

BT_HD static void bt_grenade_explode(BT_DEVICE BtState* s, int i) {
    BT_DEVICE BtWProj* p = &s->wproj.p[i];
    for (int k = 0; k < p->fx_count; k++) {
        int row = BT_WEAPON_EFF_INDEX[p->fx_first + k];
        if (BT_ITEM_EFF_ROWS[row].opcode != BT_ITEMEFF_DELAYED_EXPLODING) continue;
        float mod = k < BT_WEAPON_FX_CURSE_MAX ? p->src_fxcurse[k] : 0.0f;
        int explosion = bt_wfx_weapon_explode_src(s, (unsigned short)row, p->x, p->y, p->dmg,
            p->crit_chance, p->crit_dmg, p->burn_chance, p->burn_dmg, p->burn_dur, mod);
        int slot = bt_weapon_slot_from_uid(s, p->owner_uid);
        if (explosion >= 0 && slot >= 0)
            bt_item_expl_set_source(s, explosion, p->owner_uid, p->fx_first, p->fx_count, slot,
                                    bt_hit_from_weapon(p->src_weapon_id));
        break;
    }
    bt_wproj_finish(s, i);
}

BT_HD static int bt_grenade_bounce(BT_DEVICE float* position, BT_DEVICE float* speed, float extent) {
    if (*position < 16.0f && *speed < 0.0f) *position = 16.0f;
    else if (*position > extent - 16.0f && *speed > 0.0f) *position = extent - 16.0f;
    else return 0;
    *speed = -*speed;
    return 1;
}

BT_HD static void bt_grenade_step(BT_DEVICE BtState* s, int i) {
    BT_DEVICE BtWProj* p = &s->wproj.p[i];
    if (p->flags & BT_WPROJ_F_FUSING) {
        int target = p->grenade_target;
        if (target >= 0 && s->ealive[target] && bt_wproj_eid(s, target) == p->grenade_uid) {
            p->x = s->ex[target] + p->offx;
            p->y = s->ey[target] + p->offy;
        } else p->grenade_target = -1;
        p->delay -= 1.0f;
        if (p->delay <= 0.0f) bt_grenade_explode(s, i);
        return;
    }
    int bounced = bt_grenade_bounce(&p->x, &p->vx, bt_generation_map_width(s));
    bounced |= bt_grenade_bounce(&p->y, &p->vy, bt_generation_map_height(s));
    if (bounced && ++p->wall_bounces > 3) {
        bt_grenade_start_fuse(s, p, -1);
        return;
    }
    if (bounced) p->rot = bt_atan2f(p->vy, p->vx);
    int target = -1;
    float best = 40.0f * 40.0f;
    for (int j = 0; j < (int)s->e_used; j++) {
        if (!s->ealive[j] || s->e_charmed[j] || s->epend_die[j]) continue;
        if (bt_wproj_ignored(p, bt_wproj_eid(s, j))) continue;
        float dx = s->ex[j] - p->x, dy = s->ey[j] - p->y;
        float d = dx * dx + dy * dy;
        if (d > best) continue;
        best = d;
        target = j;
    }
    if (target >= 0) {
        bt_wproj_ignore(s, p, bt_wproj_eid(s, target));
        if (p->piercing <= 0) { bt_grenade_start_fuse(s, p, target); return; }
        p->piercing--;
        BtWProjArgs a = {};
        a.x = p->x; a.y = p->y;
        a.rot = p->rot; a.scene_istr = s->wproj.cache_scene[i];
        a.speed = p->speed; a.dmg = p->dmg;
        a.crit_chance = p->crit_chance; a.crit_dmg = p->crit_dmg;
        a.burn_chance = p->burn_chance; a.burn_dmg = p->burn_dmg; a.burn_dur = p->burn_dur;
        a.owner_uid = p->owner_uid; a.src_weapon_id = p->src_weapon_id;
        a.attack_id = p->attack_id; a.fx_first = p->fx_first; a.fx_count = p->fx_count;
        for (int k = 0; k < BT_WEAPON_FX_CURSE_MAX; k++) a.src_fxcurse[k] = p->src_fxcurse[k];
        int child = bt_wproj_spawn_impl(s, a, -1, 1);
        if (child < 0) { bt_grenade_start_fuse(s, p, target); return; }
        bt_grenade_start_fuse(s, &s->wproj.p[child], target);
        p->dmg = bt_maxf(1.0f, (float)(int)(p->dmg * (1.0f - p->pierce_reduce)));
    }
    if (p->range_timer <= 0.0f) { bt_grenade_start_fuse(s, p, -1); return; }
    p->range_timer -= BT_DT;
    p->x += p->vx * BT_DT;
    p->y += p->vy * BT_DT;
}
