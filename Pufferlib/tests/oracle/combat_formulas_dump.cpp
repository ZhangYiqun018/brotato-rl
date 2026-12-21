#include "../../ocean/brotato/brotato_core.h"
#include <array>
#include <cassert>
#include <iomanip>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

static BtState s, initial;
static std::map<std::string, int> items, kinds;

static void row(std::initializer_list<double> fields, const std::vector<int>& values) {
    std::cout << '[';
    for (auto it = fields.begin(); it != fields.end(); ++it)
        std::cout << (it == fields.begin() ? "" : ",") << *it;
    if (!values.empty()) {
        std::cout << ",[";
        for (size_t i = 0; i < values.size(); ++i) std::cout << (i ? "," : "") << values[i];
        std::cout << ']';
    }
    std::cout << "]\n";
}

static void row(std::initializer_list<double> fields) {
    row(fields, {});
}

static void player(int raw, int armor, int dodge, int cap, int charges, int avoid,
                   int hp, int gold, int mode, int wave, int roll, int flags) {
    s.wave = wave;
    s.stat_raw[0] = hp;
    s.stat_raw[2] = armor;
    s.stat_raw[4] = dodge;
    s.stat_cap[4] = cap;
    s.scalar_effect[BT_ISTR_MATERIALS_AS_HEALTH] = mode == 1;
    s.scalar_effect[BT_ISTR_DAMAGE_TAKEN_ON_MATERIALS] = mode == 2;
    s.scalar_effect[BT_ISTR_DIE_IN_ONE_HIT] = mode == 3;
    s.materials = gold;
    bt_core_stat_sync(&s);
    bt_player_stats_reset(&s);
    s.hit_prot = charges;
    bt_rng_seed(&s.rng, roll);
    auto bypass = bt_player_damage_value(&s, raw, 0, 0);
    s.hit_prot = charges;
    int apply_armor = flags < 4 || raw <= 0;
    auto hit = bt_player_damage_value(&s, raw, avoid, apply_armor);
    s.hit_prot = charges;
    bt_rng_seed(&s.rng, roll);
    float reward = 0;
    if (flags == 5 || flags == 6) s.iframe = bt_iframe_frames(1.0f);
    float taken = bt_player_take_damage(&s, raw, avoid, apply_armor, flags == 6, -1, &reward);
    float wait = bt_iframes(&s, taken, s.p_max_hp);
    float timer = s.iframe == bt_iframe_frames(1.0f) ? 1.0f : s.iframe > 0 ? wait : 0.0f;
    assert(s.iframe == bt_iframe_frames(timer));
    row({bypass.value, s.p_dodge, hit.value, double(hit.dodged), double(hit.protected_hit), taken, s.hp,
         s.materials, double(bt_player_dead(&s)), double(s.hit_prot), wait, timer});
}

static void enemy(int raw, int armor, int hp, int boss, int bonus, int crit, int mult, int burning,
                  int elemental, int debuff, int fish, int weapon, int belt, int greek, int wave) {
    s.wave = wave;
    s.ekind[0] = kinds.at(boss ? "predator" : "baby_alien");
    s.eelite[0] = bt_kind_class(s.ekind[0]);
    s.scalar_effect[BT_ISTR_DAMAGE_AGAINST_BOSSES] = bonus;
    s.scalar_effect[BT_ISTR_BONUS_NON_ELEMENTAL_DAMAGE_AGAINST_BURNING_TARGETS] = 25;
    for (int i = 0; i < fish; ++i) bt_apply_item(&s, items.at("small_fish"));
    if (belt) bt_apply_item(&s, items.at("giant_belt"));
    if (greek) bt_apply_item(&s, items.at("greek_fire"));
    s.ehp[0] = hp * 1000 + (hp == 30 || hp == 75 ? 0 : 7);
    s.emax[0] = 100000;
    s.eburn[0] = burning;
    s.ehitfx.total[0] = debuff;
    unsigned short bonus_row = BT_ITEM_EFF_INDEX[BT_ITEMS[items.at("small_fish")].eff_first];
    BtEnemyHitContext ctx{};
    unsigned short rows[] = {bonus_row, (unsigned short)bt_weapon_effect_row(BT_WEAPON_IDX_WEAPON_SICKLE_1, 0)};
    ctx.rows = rows;
    ctx.count = weapon * 2;
    ctx.is_elemental = elemental;
    ctx.weapon_id = BT_WEAPON_NONE;
    int changed;
    float direct = bt_enemy_damage_value(&s, 0, raw, 0, armor, &ctx, 0, &changed);
    float hit = bt_enemy_hit_value(&s, 0, raw, crit, mult / 100.f, armor, &ctx);
    row({direct, double(changed), hit, bt_maxf(0, bt_minf(hit, s.ehp[0]))});
}

static void weapon(int raw, int melee, int ranged, int pct, int mb, int rb, int primitive, int gun, int m, int r) {
    s.stat_raw[5] = pct;
    s.stat_raw[6] = melee;
    s.stat_raw[7] = ranged;
    s.n_wtb = s.n_wcb = 2;
    s.wtb_type[0] = BT_WEAPON_KIND_MELEE;
    s.wtb_type[1] = BT_WEAPON_KIND_RANGED;
    s.wtb_key[0] = s.wtb_key[1] = BT_ISTR_DAMAGE;
    s.wtb_val[0] = mb;
    s.wtb_val[1] = rb;
    s.wcb_set[0] = BT_ISTR_SET_PRIMITIVE;
    s.wcb_set[1] = BT_ISTR_SET_GUN;
    s.wcb_key[0] = s.wcb_key[1] = BT_ISTR_STAT_PERCENT_DAMAGE;
    s.wcb_val[0] = primitive;
    s.wcb_val[1] = gun;
    BtPlayerWeaponStats custom{}, stick{}, pistol{};
    bt_ws_scaling_add_row(&custom, BT_ISTR_STAT_MELEE_DAMAGE, m * 25);
    bt_ws_scaling_add_row(&custom, BT_ISTR_STAT_RANGED_DAMAGE, r * 25);
    int scaled = bt_ws_scaled_damage(raw, bt_ws_scaling_sum(&s, &custom));
    bt_weapon_stats_resolve(&s, BT_WEAPON_IDX_WEAPON_STICK_1, 0, 0, &stick);
    bt_weapon_stats_resolve(&s, BT_WEAPON_IDX_WEAPON_PISTOL_1, 0, 0, &pistol);
    row({double(scaled), double(bt_ws_damage_bonus(&s, scaled, 0, 0)), double(stick.damage), double(pistol.damage)});
}

static void burn(int elemental, int pct, int extra, int duration, int spread, int base,
                 int other, int length, int stacks, int same, int greek) {
    if (greek) bt_apply_item(&s, items.at("greek_fire"));
    s.stat_raw[8] = elemental;
    s.stat_raw[5] = pct;
    s.burn_dur = duration;
    s.burn_chance = duration > 0;
    s.scalar_effect[BT_ISTR_BURN_CHANCE] = extra;
    s.scalar_effect[BT_ISTR_BURNING_SPREAD] = spread;
    s.scalar_effect[BT_ISTR_BURNING_STACKS] = stacks;
    BtPlayerWeaponStats st{};
    bt_weapon_stats_resolve(&s, base ? BT_WEAPON_IDX_WEAPON_WAND_1 : BT_WEAPON_IDX_WEAPON_PISTOL_1, 0, 0, &st);
    assert(bt_spawn_kind(&s, kinds.at("baby_alien"), 0, 0));
    s.ehp[0] = s.emax[0] = 1000000;
    if (st.burn_dur > 0) bt_apply_burn_from(&s, 0, 1, st.burn_dmg, st.burn_dur);
    bt_apply_burn_from(&s, 0, same ? 1 : 2, other, length);
    assert(bt_spawn_kind(&s, kinds.at("baby_alien"), 50, 0));
    bt_burn_spread(&s);
    float transferred = s.eburndmg[1], remaining = s.eburn_spread[1];
    float first = s.eburndmg[0], longest = s.eburn[0] / bt_burn_period_frames(&s);
    std::vector<int> ticks;
    float reward = 0;
    for (int i = 0; s.eburn[0] > 0 && i < 12; ++i) {
        float old = s.ehp[0];
        for (int t = 0; t < bt_burn_period_frames(&s); ++t) bt_burn_tick(&s, &reward);
        ticks.push_back(int(old - s.ehp[0]));
    }
    row({st.burn_dmg, double(st.burn_dur), st.burn_spread, first, longest, transferred, remaining}, ticks);
}

static void explosion(int raw, int ranged, int pct, int damage, int size, int area) {
    s.stat_raw[5] = pct;
    s.stat_raw[7] = ranged;
    s.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE] = damage;
    s.scalar_effect[BT_ISTR_EXPLOSION_SIZE] = size;
    BtPlayerWeaponStats st{};
    bt_ws_scaling_add_row(&st, BT_ISTR_STAT_RANGED_DAMAGE, 75);
    int scaled = bt_ws_scaled_damage(raw, bt_ws_scaling_sum(&s, &st));
    float scale = bt_item_expl_node_scale(&s, area / 100.f);
    int scene = bt_item_expl_geom(BT_ISTR_RES___PROJECTILES_EXPLOSION_TSCN);
    assert(scene >= 0);
    row({double(bt_ws_damage_bonus(&s, scaled, 0, 1)), scale, scale * BT_ITEM_SCENES[scene].hit_radius});
}

static void healing(int regen, int chance, int roll, int doubled, int base, int flat, int percent) {
    s.scalar_effect[BT_ISTR_STAT_DOUBLE_LIFESTEAL_BONUS] = doubled;
    s.scalar_effect[BT_ISTR_CONSUMABLE_HEAL] = flat;
    s.scalar_effect[BT_ISTR_CONSUMABLE_HEAL_PERCENT] = percent;
    s.hp = 1;
    s.p_max_hp = 1000000;
    bt_rng_seed(&s.rng, roll);
    float first = bt_wfx_lifesteal(&s, &s.player_lifesteal_cd, chance / 100.f);
    if (first) bt_wfx_lifesteal(&s, &s.player_lifesteal_cd, 1.0f);
    float before = s.hp;
    std::vector<int> values;
    for (int i = 0; i < 4; ++i) {
        bt_scalar_consumable_heal(&s, base);
        values.push_back(int(s.hp - before));
    }
    row({bt_regen_period(regen), first, before - 1}, values);
}

static void knockback(int amount, int pierce, int resist, int distance, int speed, int speed2, int move, int move2) {
    s.ekind[0] = kinds.at("baby_alien");
    float p = pierce / 100.f, r = resist / 100.f;
    float adjusted = bt_piercing_knockback_amount(amount, p, r);
    float pull = bt_pull_knockback_amount(-std::abs(amount), bt_v2zero(), bt_kgeom(&s, 0)->hurt_radius,
            speed, bt_v2(move, 0), bt_v2(distance, 0), BT_PLAYER_HURT_R, speed2, bt_v2(move2, 0), p, r);
    BtVec2 stored = bt_v2(adjusted, 0);
    float velocity = bt_knockback_velocity(stored, r).x;
    double travel = 0;
    for (int i = 0; i < 60; ++i) {
        auto tick = bt_knockback_advance(stored, r);
        travel += tick.velocity.x / 60.0;
        stored = tick.stored;
    }
    row({adjusted, pull, velocity, travel});
}

static void economy(int base, int drops, int specific, int xp, int level, int profile, int harvest, int growth, int wave) {
    const char* names[] = {"character_demon", "character_mutant", "character_baby"};
    s.character = bt_character_id_from_name(names[profile]);
    s.wave = wave;
    s.scalar_effect[BT_ISTR_GOLD_DROPS] = drops;
    s.scalar_effect[BT_ISTR_ENEMY_GOLD_DROPS] = specific;
    s.scalar_effect[BT_ISTR_XP_GAIN] = xp;
    s.scalar_effect[BT_ISTR_HARVESTING_GROWTH] = growth;
    s.stat_raw[12] = harvest;
    bt_core_stat_sync(&s);
    float threshold = bt_xp_needed_pct(s.character, level);
    s.level = 1000;
    s.xp_need = bt_xp_needed_pct(s.character, s.level);
    float gold = bt_loot_gold_value(&s, 0, base);
    bt_progress_add_xp(&s, gold);
    float gained = s.xp;
    s.xp = 0;
    s.materials = 500;
    bt_progress_harvest(&s);
    bt_progress_harvest_timer(&s);
    row({gold, gained, threshold, s.materials, s.xp, s.harvest});
}

template<class... Args>
static void run(void (*formula)(Args...)) {
    std::array<int, sizeof...(Args)> params;
    for (int& x : params) if (!(std::cin >> x)) std::abort();
    s = initial;
    std::apply(formula, params);
}

int main() {
    bt_core_init(&initial, 1, 0, 1, bt_character_id_from_name("character_demon"), BT_WEAPON_NONE);
    for (int i = 0; i < BT_NITEMS; ++i) items[BT_ITEMS[i].name] = i;
    for (int i = 0; i < BT_NKINDS; ++i) {
        std::string path = BT_KIND_SCENE[i];
        for (std::string name : {"baby_alien", "predator"})
            if (path.find("/" + name + ".tscn") != std::string::npos) kinds[name] = i;
    }
    std::cout << std::setprecision(12);
    std::string group;
    while (std::cin >> group) {
        if (group == "player") run(player);
        else if (group == "enemy") run(enemy);
        else if (group == "weapon") run(weapon);
        else if (group == "burn") run(burn);
        else if (group == "explosion") run(explosion);
        else if (group == "healing") run(healing);
        else if (group == "knockback") run(knockback);
        else if (group == "economy") run(economy);
        else return 2;
    }
}
