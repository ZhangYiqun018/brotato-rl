#include "../ocean/brotato/brotato_core.h"
#include <cmath>
#include <cstdio>
#include <initializer_list>

static int checks = 0;
static int failures = 0;
static void check(bool condition, const char* name) {
    checks++;
    if (!condition) { failures++; std::printf("FAIL %s\n", name); }
}

int main() {
    BtState s;
    // zone_crash_data.tres:71-72、old_effect_3.tres:9、main.gd:25、166-172、utils.gd:35
    bt_core_init(&s, 2408u, 0, 1, BT_CHARACTER_OLD, BT_WEAPON_IDX_WEAPON_SCREWDRIVER_1);
    check(s.px == 672.0f && s.py == 512.0f, "老者出生在 21 × 16 格地图中心");
    check(bt_valid_cells_n(&s) == 336, "小地图采样格总数");
    float x, y;
    bt_valid_cell(&s, 335, &x, &y);
    check(x == 1280.0f && y == 960.0f, "zone_service.gd:69-80 最后一格的左上角");
    check(bt_limit_edge(&s, 400.0f) == 204.0f, "zone_service.gd:297-300 按短边截断边距");
    check(s.phys.bodies[BT_MAX + 1].offset.x == 1472.0f &&
          s.phys.bodies[BT_MAX + 3].offset.y == 1152.0f, "my_tile_map_limits.gd:13-35 小地图外墙");
    check(s.phys_pet.bodies[BT_PET_WALL_BASE + 1].offset.x == 1472.0f &&
          s.phys_pet.bodies[BT_PET_WALL_BASE + 3].offset.y == 1152.0f, "宠物在同一地图边界内移动");
    // main.gd:223-226、my_camera.gd:229-241、project.godot:3437-3438
    check(bt_map_camera_contains(&s, -288.0f, -192.0f) &&
          !bt_map_camera_contains(&s, 1632.0f, 0.0f) &&
          !bt_map_camera_contains(&s, 0.0f, 1120.0f), "小地图相机横向扩展和半开边界");
    for (int i = 0; i < 128; ++i) {
        bt_pos_in_area(&s, 0.0f, 0.0f, -1.0f, 64.0f, i % 2, &x, &y);
        check(x >= 64.0f && x <= 1280.0f && y >= 64.0f && y <= 960.0f,
              "entity_spawner.gd:470-477 全图和边界生成均使用缩放范围");
    }
    bt_generation_set_map_size(&s, -75);
    check(bt_generation_map_width(&s) == 768.0f && bt_generation_map_height(&s) == 768.0f,
          "main.gd:25、167-168 地图每边至少 12 格");
    // explorer_effect_6.tres:9、main.gd:166-168
    bt_core_init(&s, 17u, 0, 1, BT_CHARACTER_EXPLORER, BT_WEAPON_NONE);
    check(s.px == 1344.0f && s.py == 992.0f && bt_valid_cells_n(&s) == 1302,
          "探险家出生在 42 × 31 格地图中心");
    check(bt_map_camera_contains(&s, 2783.0f, 2079.0f) && !bt_map_camera_contains(&s, 2784.0f, 0.0f),
          "大地图相机按地图边界外扩");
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

    // dig_site.tscn:74–75、98–104，player.tscn:63、1242–1245，身体半径 24，中心向上偏移 12。
    s.px = s.dig_sites[0].x + 108;
    s.py = s.dig_sites[0].y + 120;
    bt_generation_step(&s);
    check(s.dig_sites[0].progress == 0, "玩家圆形碰撞体尚未接触挖掘区的角");
    s.px = s.dig_sites[0].x + 106;
    s.py = s.dig_sites[0].y + 118;
    bt_generation_step(&s);
    float progress = s.dig_sites[0].progress;
    check(progress > 0, "玩家身体接触矩形角点时开始挖掘");
    s.px = s.dig_sites[0].x;
    s.py = s.dig_sites[0].y - 103;
    bt_generation_step(&s);
    check(s.dig_sites[0].progress == progress, "离开矩形后暂停并保留进度");
    s.py = s.dig_sites[0].y - 101;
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
    // zone_3_jungle/0000_all/unit_1.tres:11–13，entity_spawner.gd:192–197，增加 3 棵后，(1..2 + 3) × 0.33 至少生成一棵。
    bt_core_init(&trees, 19u, 2, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    trees.wave = 4;
    trees.scalar_effect[BT_ISTR_TREES] = 3.0f;
    bt_build_live_groups(&trees);
    bt_fire_groups(&trees, 0.0f);
    check(trees.n_pend_tree == 0, "普通树木组在第 10 秒之前不触发");
    trees.generation.trees_start_wave = 1;
    // wave_manager.gd:190-203，提前生成的条件包含第 5 秒。
    bt_build_live_groups(&trees);
    bt_fire_groups(&trees, 5.01f);
    check(trees.n_pend_tree == 0, "超过 5 秒后须等待原定生成时间");
    for (float elapsed : {0.0f, 5.0f}) {
        trees.n_pend_tree = 0;
        bt_build_live_groups(&trees);
        bt_fire_groups(&trees, elapsed);
        check(trees.n_pend_tree == 1 || trees.n_pend_tree == 2, "开局树木组按整数部分加余数抽样");
    }

    s.wave = 5;
    bt_wave_holes(&s);
    bt_generation_wave_start(&s);
    check(s.dig_site_n == 2, "periodic dig sites are absent on non-matching waves");

    std::printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
