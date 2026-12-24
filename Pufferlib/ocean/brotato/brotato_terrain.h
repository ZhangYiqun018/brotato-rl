#pragma once

/* Generation effects are supplied by character/runtime integration.  Keeping
 * these setters explicit lets that integration provide the source's per-player
 * arrays without changing the observation layout. */
BT_HD static void bt_generation_set_map_size(BT_DEVICE BtState* s, int value);

// main.gd:25、166-172 先按地图格数截断，再换算为像素。
BT_HD static int bt_map_tiles(int base, int percent) {
    int tiles = base * (100 + percent) / 100;
    return tiles < 12 ? 12 : tiles;
}

BT_HD static int bt_map_columns(BT_DEVICE BtState* s) {
    return bt_map_tiles(BT_CELLS_X, s->generation.map_size);
}

BT_HD static int bt_map_rows(BT_DEVICE BtState* s) {
    return bt_map_tiles(BT_CELLS_Y, s->generation.map_size);
}

BT_HD static float bt_generation_map_width(BT_DEVICE BtState* s) {
    return (float)bt_map_columns(s) * BT_TILE;
}

BT_HD static float bt_generation_map_height(BT_DEVICE BtState* s) {
    return (float)bt_map_rows(s) * BT_TILE;
}

// main.gd:223-226、my_camera.gd:229-241 小地图的相机范围至少覆盖项目窗口。
BT_HD static int bt_map_camera_contains(BT_DEVICE BtState* s, float x, float y) {
    if (!s->generation.map_size) return bt_cam_rect_has_point(x, y);
    float w = bt_generation_map_width(s), h = bt_generation_map_height(s);
    float dx = w + 192.0f < 1920.0f ? (1920.0f - w - 192.0f) * 0.5f : 0.0f;
    float dy = h + 288.0f < 1080.0f ? (1080.0f - h - 288.0f) * 0.5f : 0.0f;
    return x >= -96.0f - dx && x < w + 96.0f + dx &&
           y >= -192.0f - dy && y < h + 96.0f + dy;
}

BT_HD static void bt_generation_set_trees_start_wave(BT_DEVICE BtState* s, int value);
BT_HD static void bt_generation_set_dig_sites(BT_DEVICE BtState* s, int value);
BT_HD static void bt_generation_add_periodic_dig_sites(BT_DEVICE BtState* s, int count, int period);
BT_HD static void bt_generation_set_poacher_zones(BT_DEVICE BtState* s, int player,
                                                   int count, float materials_modifier);
BT_HD static void bt_generation_wave_start(BT_DEVICE BtState* s);
BT_HD static void bt_generation_step(BT_DEVICE BtState* s);
BT_HD static float bt_generation_poacher_material_factor(BT_DEVICE BtState* s, float x, float y);
