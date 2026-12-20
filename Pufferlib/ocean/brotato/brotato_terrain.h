#pragma once

/* Generation effects are supplied by character/runtime integration.  Keeping
 * these setters explicit lets that integration provide the source's per-player
 * arrays without changing the observation layout. */
BT_HD static void bt_generation_set_map_size(BT_DEVICE BtState* s, int value);
BT_HD static float bt_generation_map_width(BT_DEVICE BtState* s);
BT_HD static float bt_generation_map_height(BT_DEVICE BtState* s);
BT_HD static void bt_generation_set_trees_start_wave(BT_DEVICE BtState* s, int value);
BT_HD static void bt_generation_set_dig_sites(BT_DEVICE BtState* s, int value);
BT_HD static void bt_generation_add_periodic_dig_sites(BT_DEVICE BtState* s, int count, int period);
BT_HD static void bt_generation_set_poacher_zones(BT_DEVICE BtState* s, int player,
                                                   int count, float materials_modifier);
BT_HD static void bt_generation_wave_start(BT_DEVICE BtState* s);
BT_HD static void bt_generation_step(BT_DEVICE BtState* s);
BT_HD static float bt_generation_poacher_material_factor(BT_DEVICE BtState* s, float x, float y);
