#include "../../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

static BtState s, initial;
using std::cout;

static void horde(std::istream& in) {
    int seed, wave, at = 0;
    in >> seed;
    bt_rng_seed(&s.rng, seed);
    auto utils = s.utils_rng.state;
    for (auto& w : s.elite_wave) w = 0;
    while (in >> wave) s.elite_wave[at++] = wave;
    int start = at;
    bt_add_more_horde_waves(&s, 9, 10, 1, &at, s.elite_wave, s.elite_type, s.elite_kind);
    bt_add_more_horde_waves(&s, 11, 19, 2, &at, s.elite_wave, s.elite_type, s.elite_kind);
    assert(utils == s.utils_rng.state);
    cout << "[[";
    for (int i = start; i < at; ++i) {
        assert(s.elite_type[i] == 1);
        cout << (i == start ? "" : ",") << int(s.elite_wave[i]);
    }
    cout << "]," << bt_rng_next(&s.rng) << "]\n";
}

static void profile(std::istream& in) {
    int extra, range;
    in >> s.stat_raw[16] >> s.structure_attack_speed >> s.scalar_effect[BT_ISTR_STRUCTURE_PERCENT_DAMAGE]
       >> s.scalar_effect[BT_ISTR_STRUCTURE_RANGE] >> s.stat_raw[3] >> range >> s.stat_raw[5]
       >> s.stat_raw[6] >> s.stat_raw[7] >> s.stat_raw[8] >> s.scalar_effect[BT_ISTR_BEAST_MASTER_EFFECT]
       >> s.scalar_effect[BT_ISTR_PROJECTILES] >> s.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE] >> extra;
    assert(in);
    if (extra) bt_wstats_scaling_add(&s, BT_ISTR_STAT_RANGED_DAMAGE, extra);
    int weapons;
    if (in >> weapons) {
        assert(bt_weapon_add(&s, BT_WEAPON_IDX_WEAPON_SMG_1, 0, 0) >= 0);
        if (weapons == 2) assert(bt_weapon_add(&s, BT_WEAPON_IDX_WEAPON_PISTOL_1, 0, 0) >= 0);
    }
    s.stat_raw[18] = range;
    bt_core_stat_sync(&s);
    bt_rng_seed(&s.rng, 4711);
}

static void weapon(const BtSummonWeapon& w, int minimum) {
    cout << "{\"damage\":" << w.damage << ",\"cooldown\":" << w.cooldown << ",\"min_range\":" << minimum
         << ",\"range\":" << w.range << ",\"projectiles\":" << w.projectiles
         << ",\"projectile_speed\":" << w.speed << ",\"spread\":" << w.spread << ",\"scaling_stats\":[";
    for (int i = 0; i < w.scaling.count; ++i) {
        auto sc = w.scaling.rows[i];
        cout << (i ? "," : "") << "[\"" << BT_ITEM_STR_NAMES[sc.stat] << "\"," << sc.ratio << "]";
    }
    cout << "]}";
}

static const char* target(const BtPetAI& a) {
    if (a.target == BT_PET_TARGET_PLAYER) return "closest_player_target_behavior.gd";
    if (a.target == BT_PET_TARGET_LOOT) return "lootworm_target_behavior.gd";
    if (a.target == BT_PET_TARGET_NONE) return "target_behavior.gd";
    if (a.fallback_any) return "closest_enemy_target_behavior.gd";
    if (a.opcode == BT_ITEMEFF_BLAZEMANDER) return "closest_non_burning_enemy_target_behavior.gd";
    if (a.opcode == BT_ITEMEFF_MOSQUITOR) return "closest_non_debuffed_enemy_target_behavior.gd";
    assert(a.opcode == BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR);
    return "hungry_hungry_dinosaur_target_behavior.gd";
}

static void summon(int row) {
    auto& e = BT_ITEM_EFF_ROWS[row];
    int op = e.opcode;
    bool pet = bt_eff_is_pet_class(op);
    if (op == BT_ITEMEFF_PROJECTILE) {
        BtPlayerWeaponStats st;
        bt_ws_resolve_core(&s, &BT_ITEM_WSTATS[e.stats], 1, 0, 0, 0, 0, BT_ITEM_SCALING, BT_NITEM_SCALING,
                           BT_ITEM_SCALING, BT_NITEM_SCALING, BT_WSFLAG_SPECIAL_SPAWN, 0, &st);
        BtSummonWeapon w{};
        for (int i = 0; i < st.n_scaling; ++i)
            w.scaling.rows[w.scaling.count++] = {st.sc_key[i], st.sc_ratio[i]};
        w.damage = bt_scalar_special_proj_damage(&s, e.stats, 0);
        w.speed = bt_scalar_special_proj_speed(&s, e.stats);
        w.range = st.max_range;
        w.cooldown = st.cooldown;
        w.projectiles = st.nb_projectiles;
        w.spread = st.projectile_spread;
        cout << "{\"count\":" << e.value << ",\"auto_target\":" << bool(e.auto_target)
             << ",\"interval\":" << e.projectile_cooldown << ",\"weapon\":";
        weapon(w, st.min_range);
        cout << "}\n";
        return;
    }
    if (!e.scene) {
        bt_register_summon_row(&s, row, 0);
        assert(!s.n_summon_fx);
        cout << "null\n";
        return;
    }
    int p = bt_spawn_summon_row(&s, row, 0, 0, !pet, 0, 0, 0, 0);
    assert(p >= 0 && s.pet_alive[p]);
    int ai = bt_pet_ai_index_row(op, row);
    assert((ai >= 0) == pet);
    auto a = pet ? &BT_PET_AI[ai] : nullptr;
    cout << "{\"scene\":\"" << BT_ITEM_STR_NAMES[e.scene] << "\",\"lifetime\":null,\"weapon\":";
    if (e.stats < BT_NITEM_WSTATS || (a && a->subclass == 2)) {
        BtSummonWeapon w{};
        int minimum;
        if (a && a->subclass == 2) {
            BtPlayerWeaponStats current;
            bt_ammosaurus_weapon(&s, p, ai, &current);
            minimum = current.min_range;
            for (int i = 0; i < current.n_scaling; ++i)
                w.scaling.rows[w.scaling.count++] = {current.sc_key[i], current.sc_ratio[i]};
        } else {
            auto& base = *bt_summon_base(&s, &e);
            minimum = base.min_range;
            bt_summon_weapon(&s, &base, op, !pet || e.is_structure, pet || e.is_pet, bt_eff_is_exploding(&e),
                             base.damage, base.cooldown, base.max_range, 0, &w);
        }
        w.damage = s.pet_dmg[p];
        if (e.key != BT_ISTR_WANDERING_BOT) w.cooldown = std::lround(s.pet_cd[p] * 60);
        w.range = s.pet_range[p];
        w.projectiles = s.pet_nproj[p];
        w.speed = s.pet_pspeed[p];
        w.spread = s.pet_spread[p];
        weapon(w, minimum);
    } else if (a && a->melee_wstats < BT_NITEM_WSTATS) {
        auto& base = BT_ITEM_WSTATS[a->melee_wstats];
        BtSummonWeapon w;
        bt_summon_weapon(&s, &base, op, 0, 1, 0, base.damage, base.cooldown, base.max_range, 0, &w);
        w.damage = s.pet_hit_dmg[p];
        w.cooldown = std::lround(s.pet_melee_cd[p] * 60);
        weapon(w, base.min_range);
    } else {
        assert(!s.pet_dmg[p] && !s.pet_nproj[p]);
        cout << "null";
    }
    if (op == BT_ITEMEFF_BONK_DOG || op == BT_ITEMEFF_BLAZEMANDER) {
        bool explosion = op == BT_ITEMEFF_BONK_DOG;
        auto& base = BT_ITEM_WSTATS[explosion ? BT_ITEM_EFF_ROWS[e.child].stats : e.stats2];
        BtSummonWeapon w;
        bt_pet_secondary_stats(&s, p, &w);
        cout << ",\"initial\":" << s.pet_melee_cd[p];
        if (explosion)
            cout << ",\"jump_distance_squared\":" << BT_BONK_JUMP_MIN_D2
                 << ",\"charge_duration\":" << BT_BONK_CHARGE_FRAMES / 60.0;
        else cout << ",\"trigger_radius\":" << a->zone_r[BT_PET_Z_DETECT];
        cout << ",\"secondary\":";
        weapon(w, base.min_range);
    }
    if (op == BT_ITEMEFF_CATLING_GUN)
        cout << ",\"boosted_interval\":" << bt_catling_interval(s.pet_cd[p], 1);
    if (e.is_burning || op == BT_ITEMEFF_BLAZEMANDER) cout << ",\"burn\":" << s.pet_burn_dmg[p];
    if (pet) {
        cout << ",\"speed\":" << bt_pet_speed(&s, p, a) << ",\"target\":\"" << target(*a)
             << "\",\"exclude_elite\":" << bool(a->exclude_elite_boss)
             << ",\"player_fallback\":" << bool(a->target_player_if_none)
             << ",\"stop_close\":" << bool(a->stop_close)
             << ",\"target_radius\":" << a->zone_r[BT_PET_Z_TARGET] << ",\"distance\":";
        if (a->move == BT_PET_MOVE_FOLLOW_TARGET || a->stop_close || a->move == BT_PET_MOVE_STATIC)
            cout << a->stop_dist;
        else cout << "null";
    } else {
        if (op == BT_ITEMEFF_TURRET || op == BT_ITEMEFF_BUILDER_TURRET)
            cout << ",\"interval\":" << bt_turret_cooldown(&s, p)
                 << ",\"requires_target\":" << !e.is_spawning;
        if (op == BT_ITEMEFF_DART_TRAP) cout << ",\"darts\":" << e.value2;
        if (e.key == BT_ISTR_WANDERING_BOT)
            cout << ",\"orbit\":[" << s.pet_wb_dist[p] << "," << s.pet_wb_rots[p] << "]";
        bt_struct_pool_release(&s, p, 1);
        cout << ",\"deferred_death\":" << (s.pet_pool_die_at[p] - s.ticks) / 60.0
             << ",\"spawn_interval\":" << (e.is_pet ? e.spawn_cooldown : bt_apply_structure_attack_speed(&s, e.spawn_cooldown));
    }
    bt_clear_wave_summons(&s);
    assert(!s.pet_n);
    cout << "}\n";
}

int main() {
    bt_core_init(&initial, 1, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
    cout << std::setprecision(10) << std::boolalpha;
    std::string line;
    while (std::getline(std::cin, line)) {
        s = initial;
        std::istringstream in(line);
        std::string key;
        in >> key;
        if (key == "horde") horde(in);
        else {
            profile(in);
            summon(std::stoi(key));
        }
    }
}
