#include "../ocean/brotato/brotato_core.h"
#include <cmath>
#include <cstdio>

static int checks = 0;
static int failures = 0;
static void check(bool condition, const char* name) {
    checks++;
    if (!condition) { failures++; std::printf("FAIL %s\n", name); }
}

int main() {
    BtState s;
    bt_core_init(&s, 17u, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    bt_generation_set_map_size(&s, 33);
    check(bt_generation_map_width(&s) == 2688.0f && bt_generation_map_height(&s) == 1984.0f,
          "map_size scales the generation rectangle in 64 px tiles");
    bt_generation_set_dig_sites(&s, 2);
    bt_generation_add_periodic_dig_sites(&s, 1, 2);
    bt_generation_set_poacher_zones(&s, 0, 1, -50.0f);
    s.wave = 4;
    bt_wave_holes(&s);
    bt_generation_wave_start(&s);

    check(s.hole_layout >= BT_HOLE_SET_FIRST[2], "map_size 33 selects explorer hole layouts");
    check(s.hole_n == BT_HOLE_LAYOUT_N[s.hole_layout], "explorer layout keeps every hole");
    check(s.dig_site_n == 3, "dig_sites count uses the base effect plus matching periods");
    for (int i = 0; i < s.dig_site_n; i++)
        check(s.dig_sites[i].dig_time >= 5.0f && s.dig_sites[i].dig_time <= 6.0f,
              "dig_site.gd:29 samples dig_time in [5, 6]");
    check(s.poacher_zone_n == 1, "poacher zone count creates one owner zone");

    s.px = s.dig_sites[0].x;
    s.py = s.dig_sites[0].y;
    int steps = 0;
    while (!s.dig_sites[0].dug_up && steps++ < 500) bt_generation_step(&s);
    check(s.dig_sites[0].dug_up, "standing in the dig area completes the dig");
    check(s.con_used > 0 && s.conalive[0] && s.conkind[0] == 1,
          "dig completion spawns the item-box consumable at the site");

    s.poacher_zones[0].x = 400.0f;
    s.poacher_zones[0].y = 400.0f;
    check(std::fabs(bt_generation_poacher_material_factor(&s, 400.0f, 400.0f) - 0.5f) < 1e-5f,
          "poacher_zone_materials applies the source percentage inside the zone");
    check(std::fabs(bt_generation_poacher_material_factor(&s, 100.0f, 100.0f) - 1.0f) < 1e-5f,
          "poacher_zone_materials leaves distant kills unchanged");

    BtState trees;
    bt_core_init(&trees, 19u, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    trees.wave = 4;
    trees.generation.trees_start_wave = 1;
    bt_build_live_groups(&trees);
    bt_fire_groups(&trees, 0.0f);
    check(trees.n_pend_tree > 0, "trees_start_wave starts neutral groups at wave timer start");

    s.wave = 5;
    bt_wave_holes(&s);
    bt_generation_wave_start(&s);
    check(s.dig_site_n == 2, "periodic dig sites are absent on non-matching waves");

    std::printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
