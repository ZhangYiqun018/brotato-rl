#pragma once

BT_HD static int bt_mosquitor_debuffed(BT_DEVICE BtState* s, int enemy, int row) {
    for (int i = 0; i < (int)s->ehitfx.n_rec[enemy]; i++)
        if (s->ehitfx.src[enemy][i] == BT_ITEM_EFF_ROWS[row].scene &&
            s->ehitfx.timer[enemy][i] > 0) return 1;
    return 0;
}

BT_HD static int bt_dinosaur_feed(BT_DEVICE BtState* s, int p, BT_CONST_PTR(BtPetAI) ai,
                                  int enemy, BT_THREAD float* tx, BT_THREAD float* ty) {
    int fx = bt_pet_fx_of(s, p);
    if (fx < 0 || s->end_wave_active) return 0;
    float x = s->pet_x[p], y = s->pet_y[p];
    int target = -1;
    float best = 1e30f;
    for (int i = 0; i < (int)s->con_used; i++) {
        if (!s->conalive[i] || s->conkind[i] != BT_CONS_FRUIT) continue;
        float cx = s->conx[i], cy = s->cony[i];
        int visible = s->con_arc[i][BT_LOOT_ARC_MON] != 0.0f;
        if (visible && bt_loot_circle_item_overlap(x, y + ai->zone_y[BT_PET_Z_PICKUP],
                                                  ai->zone_r[BT_PET_Z_PICKUP], cx, cy, 0.0f)) {
            s->conalive[i] = 0;
            s->summon_fx[fx].fruits_eaten++;
            continue;
        }
        if (enemy >= 0 && (!visible || !bt_loot_circle_item_overlap(x, y - 18.0f, s->pet_range[p], cx, cy, 0.0f))) continue;
        float d = (cx-x)*(cx-x) + (cy-y)*(cy-y);
        if (d >= best) continue;
        best = d;
        target = i;
    }
    if (target < 0) return 0;
    *tx = s->conx[target];
    *ty = s->cony[target];
    return 1;
}

BT_HD static void bt_dinosaur_attack(BT_DEVICE BtState* s, int p, BT_THREAD float* reward) {
    int fx = bt_pet_fx_of(s, p);
    if (fx < 0 || s->end_wave_active || s->pet_dead[p]) return;
    if (s->pet_lm_pressed[p]) {
        s->pet_lm_pressed[p] = 0;
        s->pet_timer[p] = s->pet_cd[p];
        return;
    }
    s->pet_timer[p] -= BT_DT;
    if (s->pet_timer[p] > 1e-6f) return;
    s->pet_lm_pressed[p] = 1;
    float fruit = (float)s->summon_fx[fx].fruits_eaten;
    float damage = s->pet_dmg[p] + fruit * (float)BT_ITEM_EFF_ROWS[s->pet_row[p]].value2;
    float scale = 1.0f + bt_minf(1.0f, fruit / 20.0f);
    float y = s->pet_y[p] + 1.0269f * (1.0f - scale) - 18.0f * scale;
    for (int j = 0; j < (int)s->e_used; j++) {
        if (!s->ealive[j] || s->e_charmed[j] || s->epend_die[j]) continue;
        BT_CONST_PTR(BtBodyPhysics) g = bt_kgeom(s, j);
        if (!bt_circle_overlap(bt_v2(s->pet_x[p], y), 40.0f * scale,
                               bt_v2(s->ex[j] + g->hurt_x, s->ey[j] + g->hurt_y), g->hurt_radius)) continue;
        int killed = 0;
        int crit = bt_chance(s, s->pet_crit_chance[p]);
        bt_item_expl_hit_enemy(s, j, damage, crit, s->pet_crit_dmg[p], 0, 0, 0, 0, 0, 0, 1, &killed, 0);
        if (bt_chance(s, s->pet_burn_chance[p]))
            bt_apply_burn_from(s, j, 0x80000000u + (unsigned int)p, s->pet_burn_dmg[p], s->pet_burn_dur[p]);
        if (killed) { *reward += s->rew.kill; s->ep_rew_kill += s->rew.kill; }
    }
}
