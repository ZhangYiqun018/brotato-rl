#include "../ocean/brotato/brotato_core.h"
#include <cassert>
#include <cmath>
#include <cstdio>

static BtState s;

static void reset(unsigned int seed) {
    bt_core_init(&s, seed, 0, 1, BT_CHARACTER_WELL_ROUNDED, BT_WEAPON_NONE);
    s.n_live_groups = 0;
}

static void advance(int frames) {
    float obs[BT_OBS_SIZE], reward, terminal;
    for (int i = 0; i < frames; i++) {
        bt_core_step(&s, 0, obs, &reward, &terminal);
        assert(!terminal);
    }
}

static void enemy(int j, float x, float y, float hp) {
    bt_spawn_kind_at(&s, j, 0, x, y, 0);
    s.ehx[j] = x; s.ehy[j] = y;
    s.ehp[j] = s.emax[j] = hp;
}

static void equip(unsigned short weapon) {
    assert(bt_weapon_add(&s, weapon, 0, 0.0f) >= 0);
}

static void scanner_copies() {
    // run_data.gd:1537-1564, base_shop.gd:427-437, lifeform_scanner_effect_knockback.tres:9
    reset(12);
    s.curse_apply = 1;
    bt_apply_item(&s, BT_ITEM_IDX_LIFEFORM_SCANNER);
    s.curse_apply = 0;
    bt_apply_item(&s, BT_ITEM_IDX_LIFEFORM_SCANNER);
    assert(s.scalar_effect[BT_ISTR_KNOCKBACK] > 6);
    s.elite_type[0] = 0;
    s.elite_wave[0] = 2;
    for (int k = 1; k < BT_ELITE_EVENTS; k++) s.elite_type[k] = 1;
    bt_progress_shop_action(&s, 8);
    assert(s.scalar_effect[BT_ISTR_KNOCKBACK] == 6 && s.curse == 0);
    assert(s.item_owned[BT_ITEM_IDX_LIFEFORM_SCANNER] == 1);
    assert(s.item_owned[BT_ITEM_IDX_USED_LIFEFORM_SCANNER] == 1);
    assert(!s.curse_overflow);
}

static void burn_stacks() {
    // unit.gd:786-797,824-842,894-900, torch_burning_data.tres:7-10
    for (int enabled = 0; enabled <= 1; enabled++) {
        reset(10);
        if (enabled) bt_apply_item(&s, BT_ITEM_IDX_PYROMANIAC);
        equip(BT_WEAPON_IDX_WEAPON_TORCH_1);
        equip(BT_WEAPON_IDX_WEAPON_TORCH_1);
        bt_core_stat_add(&s, 8, -bt_core_stat_read(&s, 8));
        enemy(0, 700, 700, 5000);
        bt_melee_apply_hit(&s, 0, 0, 2);
        bt_melee_apply_hit(&s, 0, 0, 2);
        assert(s.eburndmg[0] == 3);
        float reward = 0;
        int period = 30;  // unit.tscn BurningTimer 0.5 s
        for (int t = 0; t < period; t++) bt_burn_tick(&s, &reward);
        bt_melee_apply_hit(&s, 1, 0, 2);
        float before = s.ehp[0];
        for (int t = 0; t < period * 2; t++) bt_burn_tick(&s, &reward);
        assert(before - s.ehp[0] == (enabled ? 12 : 6));
        for (int t = 0; t < period; t++) bt_burn_tick(&s, &reward);
        assert(before - s.ehp[0] == (enabled ? 15 : 9));
        assert(!s.eburn[0]);
    }
}

static void traps() {
    // dart_trap.gd:20-54, awl_*_effect_0.tres:23, dart_trap_effect_0.tres:23
    const int darts[] = {6, 6, 9, 12, 15};
    for (int i = 0; i < 5; i++) {
        reset(21);
        if (!i) bt_apply_item(&s, BT_ITEM_IDX_DART_TRAP);
        else equip(BT_WEAPON_IDX_WEAPON_AWL_1 + i - 1);
        assert(s.n_summon_fx == 1);
        s.tick_in_wave = 358;
        bt_structure_timer(&s);
        assert(s.n_pend_struct > 0);
        advance(72);
        assert(s.pet_n && s.pet_alive[0]);
        s.pet_x[0] = s.px; s.pet_y[0] = s.py + BT_PLAYER_BODY_Y - 16;
        advance(1);
        assert(s.pet_lm_pressed[0] && !s.wproj.n_spawned);
        s.pet_x[0] += 250;
        advance(1);
        assert(!s.pet_alive[0] && s.wproj.n_spawned == (unsigned)darts[i]);
        for (int k = 0; k < darts[i]; k++)
            assert(std::abs(s.wproj.p[k].rot - 6.283185307f*k/darts[i]) < 1e-5f);
    }
}

static void trap_exchange() {
    // dart_trap.gd:28-36
    reset(103);
    bt_apply_item(&s, BT_ITEM_IDX_DART_TRAP);
    s.tick_in_wave = 358;
    bt_structure_timer(&s);
    advance(72);
    s.pet_x[0] = 500;
    s.pet_y[0] = 500;
    enemy(0, 500, 516, 500);
    s.ey[0] -= bt_kgeom(&s, 0)->body_y;
    bt_dart_trap_step(&s, 0);
    assert(s.pet_alive[0] && s.pet_lm_pressed[0]);
    s.ex[0] = 800;
    s.px = 500;
    s.py = 516 - BT_PLAYER_BODY_Y;
    bt_dart_trap_step(&s, 0);
    assert(!s.pet_alive[0] && s.wproj.n_spawned == 6);
}

static void crowbar() {
    // weapon.gd:234-243, crowbar_*_effect_0.tres:10
    const int threshold[] = {16, 14, 12, 10};
    for (int i = 0; i < 4; i++) {
        reset(51);
        equip(BT_WEAPON_IDX_WEAPON_CROWBAR_1 + i);
        for (int k = 0; k < threshold[i]; k++) {
            assert(s.n_pend_struct == 0);
            enemy(k, 500 + (float)k, 600, 1);
            bt_melee_apply_hit(&s, 0, k, 1);
        }
        assert(s.n_pend_struct == 1);
        assert(s.pend_struct[0].x == 499 + threshold[i] && s.pend_struct[0].y == 600);
        assert(BT_ITEM_EFF_ROWS[s.pend_struct[0].row].opcode == BT_ITEMEFF_TURRET);
    }
}

static void saber() {
    // light_saber.gd:44-54,95-136, light_saber_3/4_deflect_stats.tres
    for (int tier = 3; tier <= 4; tier++) {
        reset(21);
        equip(BT_WEAPON_IDX_WEAPON_LIGHT_SABER_3 + tier - 3);
        int hostile = bt_spawn_projectile(&s, 700, 600, 0, 500, 2, BT_SHAPE_CIRCLE, 4, 0, 0, 0, 0);
        int idle = bt_spawn_projectile(&s, 700, 600, 0, 0, 2, BT_SHAPE_CIRCLE, 4, 0, 0, 0, 0);
        bt_melee_scan_slot(&s, 0, 700, 600, 0, 700, 600, 0);
        assert(!s.pralive[hostile] && s.pralive[idle] && s.wproj.n_spawned == 0);
        enemy(0, 1000, 600, 200);
        bt_spawn_projectile(&s, 700, 600, 0, 500, 2, BT_SHAPE_CIRCLE, 4, 0, 0, 0, 0);
        bt_melee_scan_slot(&s, 0, 700, 600, 0, 700, 600, 0);
        assert(s.wproj.n_spawned == 1);
        assert(s.wproj.p[0].dmg == (tier == 3 ? 18 : 25));
        assert(s.wproj.p[0].vx == 1500);
    }
}

static void grenade() {
    // grenade_mine_projectile.gd:36-69,169-204, sticky_grenade_*_effect_0.tres fuse_duration=0.4
    for (int i = 0; i < 4; i++) {
        reset(33);
        int wid = BT_WEAPON_IDX_WEAPON_STICKY_GRENADE_1 + i;
        equip(wid);
        BtPlayerWeaponStats st;
        assert(bt_weapon_stats(&s, 0, &st));
        bt_ranged_shoot(&s, 0, 1, wid, &st, 0);
        auto& p = s.wproj.p[0];
        float x = p.x, y = p.y, reward = 0;
        enemy(0, x + 40, y, 1000);
        bt_wproj_step(&s, &reward);
        assert(p.alive && p.grenade_target == 0 && !s.expl.n_spawned);
        s.ex[0] += 15;
        for (int t = 0; t < 23; t++) bt_wproj_step(&s, &reward);
        assert(!s.expl.n_spawned && p.x == x + 15 && s.ehp[0] == 1000);
        bt_wproj_step(&s, &reward);
        assert(s.expl.n_spawned == 1 && s.expl.e[0].src_uid == s.wpn_uid[0]);
        for (int t = 0; t < 5; t++) bt_item_expl_tick(&s, &reward);
        assert(s.ehp[0] < 1000);
    }
}

static void grenade_bounds() {
    // grenade_mine_projectile.gd:5-8,72-107,126-166
    reset(14);
    equip(BT_WEAPON_IDX_WEAPON_STICKY_GRENADE_1);
    BtPlayerWeaponStats st;
    assert(bt_weapon_stats(&s, 0, &st));
    float reward = 0;
    bt_ranged_shoot(&s, 0, 1, s.wpn_id[0], &st, 0);
    auto& p = s.wproj.p[0];
    for (int i = 0; i < 4; i++) {
        p.x = 15;
        p.vx = -900;
        bt_wproj_step(&s, &reward);
        if (i < 3) assert(p.vx == 900 && p.x > 16);
    }
    assert(p.vx == 0 && !s.expl.n_spawned);
    for (int i = 0; i < 24; i++) bt_wproj_step(&s, &reward);
    assert(s.expl.n_spawned == 1);

    reset(14);
    equip(BT_WEAPON_IDX_WEAPON_STICKY_GRENADE_1);
    st.piercing = 1;
    bt_ranged_shoot(&s, 0, 1, s.wpn_id[0], &st, 0);
    enemy(0, p.x, p.y, 1000);
    bt_wproj_step(&s, &reward);
    assert(s.wproj.n_spawned == 2 && s.wproj.p[1].grenade_target == 0);
    assert(p.piercing == 0 && p.dmg == 5 && s.wproj.p[1].dmg == 10);
    bt_wproj_step(&s, &reward);
    assert(p.grenade_target == -1);
}

static void turret_debuff() {
    // blood_turret_damage_taken_effect.tres:9-17, turret_effect_1.tres:effects
    for (int bleeding = 0; bleeding <= 1; bleeding++) {
        reset(201);
        bt_apply_item(&s, bleeding ? BT_ITEM_IDX_BLEEDING_TURRET : BT_ITEM_IDX_TURRET);
        bt_structure_timer(&s);
        advance(72);
        assert(s.pet_n && s.pet_alive[0]);
        enemy(0, s.pet_x[0] + 140, s.pet_y[0], 500);
        advance(15);
        assert(bt_enemy_hit_percent_taken(&s, 0) == 10 * bleeding);
    }
}

static void shovel() {
    // shovel.gd:5-14, crate_dig_chance_effect.gd:10-11, main.gd:719-760
    for (int i = 0; i < 4; i++) {
        reset(42);
        equip(BT_WEAPON_IDX_WEAPON_SHOVEL_1 + i);
        enemy(0, 500, 600, 500);
        bt_melee_apply_hit(&s, 0, 0, 1);
        assert(!s.crate_dig[0]);
        s.ehp[0] = 1;
        bt_melee_apply_hit(&s, 0, 0, 1);
        assert(s.crate_dig[0] == 50);
    }
}

static void shovel_drops() {
    // main.gd:719-760, shovel_1_effect_dig.tres:9
    int boxes = 0;
    for (int i = 0; i < 1600; i++) {
        reset(1000+i);
        equip(BT_WEAPON_IDX_WEAPON_SHOVEL_1);
        s.luck = -100;
        enemy(0, 500, 600, 1);
        bt_melee_apply_hit(&s, 0, 0, 1);
        bt_drain_kill_q(&s);
        if (!s.items_spawned_this_wave) continue;
        assert(s.conkind[0] == BT_CONS_ITEM_BOX);
        boxes++;
    }
    assert(boxes > 0 && boxes < 25);
}

static void dinosaur() {
    // hungry_hungry_dinosaur.gd:36-50,109-119,217-230,282-288
    reset(71);
    bt_apply_item(&s, BT_ITEM_IDX_HUNGRY_HUNGRY_DINOSAUR);
    bt_structure_timer(&s);
    advance(72);
    assert(s.pet_n > 0 && s.pet_alive[0]);
    s.pet_x[0] = 500; s.pet_y[0] = 500;
    s.con_used = 2;
    for (int k = 0; k < 2; k++) {
        s.conalive[k] = 1;
        s.conkind[k] = k ? BT_CONS_ITEM_BOX : BT_CONS_FRUIT;
        s.conx[k] = 500; s.cony[k] = 482;
        s.con_arc[k][BT_LOOT_ARC_MON] = 1;
    }
    bt_step_pet_motion(&s);
    assert(!s.conalive[0] && s.conalive[1] && s.summon_fx[0].fruits_eaten == 1);
    enemy(0, s.pet_x[0], s.pet_y[0], 1000);
    s.pet_crit_chance[0] = 0;
    s.pet_timer[0] = 0;
    s.pet_lm_pressed[0] = 0;
    float reward = 0;
    bt_dinosaur_attack(&s, 0, &reward);
    assert(s.ehp[0] == 1000 - (12 + (int)(s.max_hp * 0.25f) + 1));
    bt_enter_wave(&s, 2);
    assert(s.summon_fx[0].fruits_eaten == 1);
}

static void mosquitor() {
    // mosquitor.gd:34-35,64-82, mosquitor_damage_taken_effect.tres:9-17
    reset(22);
    bt_apply_item(&s, BT_ITEM_IDX_MOSQUITOR);
    bt_structure_timer(&s);
    advance(72);
    assert(s.pet_n && s.pet_alive[0]);
    enemy(0, s.pet_x[0] + 140, s.pet_y[0], 500);
    assert(!bt_enemy_hit_percent_taken(&s, 0));
    advance(65);
    assert(bt_enemy_hit_percent_taken(&s, 0) == 30);
    for (int i = 0; i < 300; i++) bt_enemy_hit_tick(&s);
    assert(!bt_enemy_hit_percent_taken(&s, 0));
}

static void buy_lemonade() {
    s.phase = 1;
    s.materials = 10000;
    s.shop_available = 1;
    s.shop_kind[0] = BT_SHOP_ITEM;
    s.shop_id[0] = BT_ITEM_IDX_LEMONADE;
    s.shop_price_wave[0] = s.wave;
    s.evo_active = 1;
    s.stat_raw[BT_STAT_EVOLUTION] = -10;
    s.scalar_effect[BT_ISTR_MUTATE_ITEM_ON_EQUIP_CHANCE] = 100;
    bt_progress_shop_action(&s, 0);
}

static void wildfire() {
    // wildfire_mutation_effect_0.tres:9, run_data.gd:337-374,504-530
    int replaced = 0;
    for (int seed = 1; seed <= 400; seed++) {
        reset(seed);
        bt_apply_item(&s, BT_ITEM_IDX_WILDFIRE_MUTATION);
        buy_lemonade();
        assert(s.tumor_mutations == 1);
        if (s.item_owned[BT_ITEM_IDX_LEMONADE]) continue;
        replaced++;
        int destination = -1;
        for (int i = 0; i < BT_NITEMS; i++) if (s.item_mutant_owned[i]) destination = i;
        // lemonade_data.tres, garden_data.tres, fruit_basket_data.tres, jerky_data.tres
        assert(destination == BT_ITEM_IDX_GARDEN || destination == BT_ITEM_IDX_FRUIT_BASKET ||
               destination == BT_ITEM_IDX_JERKY);
        assert(s.scalar_effect[BT_ISTR_CONSUMABLE_HEAL] == (destination == BT_ITEM_IDX_JERKY ? 4 : 1));
        int before = s.item_owned[destination];
        s.scalar_effect[BT_ISTR_MUTATE_INTO_BETTER_TIER_CHANCE] = 100;
        bt_mut_mutate_copy(&s, destination, 1);
        assert(s.item_owned[destination] == before);
        bt_mut_on_equip(&s, BT_ITEM_IDX_WILDFIRE_MUTATION, 0);
        assert(s.item_owned[BT_ITEM_IDX_WILDFIRE_MUTATION] == 1);
    }
    assert(replaced >= 70 && replaced <= 130);
    reset(1);
    buy_lemonade();
    assert(s.item_owned[BT_ITEM_IDX_LEMONADE] == 1);
}

int main() {
    scanner_copies();
    burn_stacks();
    traps();
    trap_exchange();
    crowbar();
    saber();
    grenade();
    grenade_bounds();
    turret_debuff();
    shovel();
    shovel_drops();
    dinosaur();
    mosquitor();
    wildfire();
    std::puts("effect consumers v2 PASS");
}
