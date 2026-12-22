#pragma once

/* weapons_container.gd:33-65, weapon.gd attach(), player.tscn Weapons (0, -24). */
BT_HD static void bt_weapon_origin(BT_DEVICE const BtState* s, int count, int slot,
                                   BT_CONST_PTR(BtWeaponGeom) geom,
                                   BT_THREAD float* ox, BT_THREAD float* oy) {
    float x, y;
    if (count > BT_WEAPON_ATTACH_MAX) {
        float radius = 60.0f + (count - 6) * 5.0f;
        float angle = (float)slot * (6.283185307179586f / (float)count);
        x = radius * bt_cosf(angle);
        y = radius * bt_sinf(angle);
    } else {
        int row = count > 0 ? count : 1;
        int col = slot >= 0 && slot < row ? slot : 0;
        x = BT_WEAPON_ATTACH_X[row][col];
        y = BT_WEAPON_ATTACH_Y[row][col];
    }
    *ox = s->px + x - geom->attach_x;
    *oy = s->py - 24.0f + y - geom->attach_y;
}
