#include "../../ocean/brotato/brotato_core.h"
#include <cstdio>
#include <iostream>
#include <map>
#include <string>

static BtState s;
#include "enemy_waves.h"

static void attack(const BtAttack& a) {
    printf(R"({"projectile_speed":%u,"projectile_speed_randomization":%d,"min_range":%u,"max_range":%u,"cooldown":%g,"max_cd_randomization":%d})",
           a.beh == 1 ? a.pspeed : 0, a.proj_speed_rand, a.min_range, a.max_range, a.beh == 4 ? a.jump_cd : (float)a.cooldown_f, a.max_cd_rand);
}

static void variants(const BtAttack& base, int row) {
    attack(base);
    if (row < 0) return;
    for (int i = 0; i < 2; ++i) {
        if (!BT_ATTACK_EVO_HAS[row][i]) continue;
        putchar(',');
        attack(BT_ATTACK_EVO_ROWS[row][i]);
    }
}

static void stats(int zone, int danger, int endless, int wave, int neutral, int kind, int item, int copies) {
    bt_core_init(&s, 1, zone, 1, bt_character_id_from_name("character_bull"), BT_WEAPON_NONE);
    s.difficulty = danger;
    bt_apply_difficulty(&s);
    for (int i = 0; i < copies; ++i) bt_apply_item(&s, item);
    s.wave = wave;
    s.endless = endless;
    bt_rng_seed(&s.rng, 123);
    int spawned = neutral ? bt_spawn_neutral(&s, kind, 0, 0) : bt_spawn_kind(&s, kind, 0, 0);
    const int j = 0;
    if (!spawned || !s.ealive[j]) std::abort();
    const auto* k = bt_kunit(&s, j);
    float value = bt_loot_gold_value(&s, neutral, bt_enemy_death_gold_value(&s, j, k->value));
    s.level = 100;
    s.xp_need = bt_xp_needed_pct(s.character, s.level);
    bt_progress_add_xp(&s, value);
    printf(R"({"category":%d,)", neutral ? 3 : s.eelite[j]);
    printf(R"("max_health":%.15g,"damage":%.15g,"speed":%g,"speed_randomization":%d,"armor":%g,"knockback_resistance":%g,"value":%g,"xp":%g,"attack_cd":%g,)",
           s.emax[j], s.edmg[j], s.espd[j], k->speed_rand, bt_enemy_armor(k, wave),
           k->knockback_res, value, s.xp, k->attack_cd);
    printf(R"("endless_factor":%.15g,"health_factor":%.15g,"damage_factor":%.15g,"attacks":[)",
           bt_endless_factor(wave),
           bt_enemy_health_factor(&s),
           bt_enemy_damage_factor(&s));
    if (!neutral) {
        variants(BT_ATTACKS[kind], BT_KIND_ATK_EVO_ROW[kind]);
        for (int i = 0; i < BT_NKIND_STATES[kind]; ++i) {
            putchar(',');
            variants(BT_ATTACK_STATES[kind][i].atk, BT_STATE_ATK_EVO_ROW[kind][i]);
        }
    }
    puts("]}");
}

int main(int argc, char** argv) {
    std::map<std::string,int> kinds, items;
    for (int i = 0; i < BT_NKINDS; ++i) kinds[BT_KIND_SCENE[i]] = i;
    for (int i = 0; i < BT_NNEUTRALS; ++i) kinds[BT_NEUTRAL_SCENE[i]] = BT_NKINDS + i;
    for (int i = 0; i < BT_NITEMS; ++i) items[std::string("item_") + BT_ITEMS[i].name] = i;
    if (argc > 1 && std::string(argv[1]) == "scenes") {
        for (const auto& pair : kinds) puts(pair.first.c_str());
        return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "waves") {
        for (int d = 0; d < BT_NDIFFICULTIES; ++d)
            for (int z = 0; z < BT_ZONES; ++z) waves(z, d);
        return 0;
    }
    std::string path, item;
    int zone, danger, endless, wave;
    while (std::cin >> path >> zone >> danger >> endless >> wave >> item) {
        int id = kinds.at(path);
        int copies = item == "-" ? 0 : (item == "snail_stack" ? 10 : 1);
        if (item == "snail_stack") item = "item_snail";
        stats(zone, danger, endless, wave, id >= BT_NKINDS, id % BT_NKINDS, copies ? items.at(item) : -1, copies);
    }
}
