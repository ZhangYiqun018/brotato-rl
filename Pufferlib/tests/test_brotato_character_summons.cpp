#include "../ocean/brotato/brotato_core.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

static BtState state;

static void expect(float actual, float expected, const char* label) {
    if (bt_fabsf(actual - expected) <= 0.0001f) return;
    std::fprintf(stderr, "%s: got %g, expected %g\n", label, actual, expected);
    std::exit(1);
}

static void init(unsigned short character) {
    bt_core_init(&state, 1707, 0, 1, character, BT_WEAPON_NONE);
}

static void advance_wave() {
    float obs[BT_OBS_SIZE], reward, terminal;
    for (int i = 0; i < 180; i++) bt_core_step(&state, 0, obs, &reward, &terminal);
}

static int live_slot(int opcode) {
    for (int p = 0; p < state.pet_n; p++)
        if (state.pet_alive[p] && state.pet_opcode[p] == opcode) return p;
    std::fprintf(stderr, "missing live summon %d\n", opcode);
    std::exit(1);
}

static void group_structures() {
    // engineer_effect_3.tres:7-9, entity_spawner.gd:635-648, zone_service.gd:246-252,264-278.
    for (int count : {2, 22}) {
        init(BT_CHARACTER_ENGINEER);
        for (int i = 0; i < count; i++) bt_apply_item(&state, BT_ITEM_IDX_TURRET);
        auto rng = state.rng;
        float base_x = bt_rng_global_range_float(&rng, 1024 - 341, 1024 + 341);
        float base_y = bt_rng_global_range_float(&rng, 768 - 341, 768 + 341);
        float half = count == 2 ? 210.0f : 300.0f;
        bt_structure_timer(&state);
        expect(state.n_pend_struct, count, "group size");
        for (int i = 0; i < count; i++) {
            expect(state.pend_struct[i].x, bt_rng_global_range_float(&rng, base_x - half, base_x + half), "group x");
            expect(state.pend_struct[i].y, bt_rng_global_range_float(&rng, base_y - half, base_y + half), "group y");
        }
    }
    // landmines_effect_1.tres:23 excludes mines even for Engineer.
    init(BT_CHARACTER_ENGINEER);
    bt_apply_item(&state, BT_ITEM_IDX_LANDMINES);
    bt_apply_item(&state, BT_ITEM_IDX_TURRET);
    bt_structure_timer(&state);
    expect(state.n_pend_struct, 2, "engineer mine and turret");
    BtPending mine = state.pend_struct[0], turret = state.pend_struct[1];
    init(BT_CHARACTER_BULL);
    bt_apply_item(&state, BT_ITEM_IDX_LANDMINES);
    bt_apply_item(&state, BT_ITEM_IDX_TURRET);
    bt_structure_timer(&state);
    expect(state.n_pend_struct, 2, "control mine and turret");
    expect(state.pend_struct[0].x, mine.x, "ungrouped mine x");
    expect(state.pend_struct[0].y, mine.y, "ungrouped mine y");
    expect(state.pend_struct[1].x != turret.x, 1, "control turret outside grouped draw");
}

static void max_turret_count() {
    // builder_effect_0a.tres:7-10, builder_effect_0b.tres:7-11,
    // entity_spawner.gd:113,606-620, entity_service.gd:115-119,130-138.
    for (int character : {BT_CHARACTER_BUILDER, BT_CHARACTER_BULL}) {
        init(character);
        bt_apply_item(&state, BT_ITEM_IDX_TURRET);
        bt_apply_item(&state, BT_ITEM_IDX_TURRET_ROCKET);
        bt_apply_item(&state, BT_ITEM_IDX_GARDEN);
        bt_apply_item(&state, BT_ITEM_IDX_RATZILLA);
        bt_enter_wave(&state, 2);
        bt_structure_timer(&state);
        bool builder = character == BT_CHARACTER_BUILDER;
        expect(state.n_pend_struct, builder ? 2 : 3, "turret limit excludes garden");
        expect(state.n_pend_pet, 1, "pet retained");
        expect(BT_ITEM_EFF_ROWS[state.pend_struct[0].row].text_key, BT_ISTR_EFFECT_GARDEN, "garden first");
        expect(BT_ITEM_EFF_ROWS[state.pend_struct[1].row].text_key,
               builder ? BT_ISTR_EFFECT_BUILDER_TURRET_ALT : BT_ISTR_EFFECT_TURRET_ROCKET, "strongest turret");
        if (!builder)
            expect(BT_ITEM_EFF_ROWS[state.pend_struct[2].row].text_key, BT_ISTR_EFFECT_TURRET, "second turret");
    }
}

static void beast_master_start() {
    // run_data.gd:2378-2387, beast_master_effect_4.tres:7-11, beastmaster_effect_start_with_rat.tres:7-11.
    init(BT_CHARACTER_BULL);
    advance_wave();
    expect(state.pet_n, 0, "control starts without pets");
    init(BT_CHARACTER_BEAST_MASTER);
    expect(state.item_owned[BT_ITEM_IDX_LOOTWORM], 1, "starting lootworm");
    expect(state.item_owned[BT_ITEM_IDX_RATZILLA], 1, "starting ratzilla");
    expect(state.wpn_count, 0, "beast_master_effect_2.tres:9");
    advance_wave();
    expect(state.pet_n, 2, "two starting pets");
    live_slot(BT_ITEMEFF_LOOTWORM);
    live_slot(BT_ITEMEFF_RATZILLA);
    // beast_master_effect_5.tres:16-24, linked_stats.gd:38-39, run_data.gd:2284-2291.
    expect(state.speed_pct, 4, "two pets grant 2 speed each");
    bt_apply_item(&state, BT_ITEM_IDX_BOT_O_MINE);
    bt_apply_item(&state, BT_ITEM_IDX_WANDERING_BOT);
    bt_apply_item(&state, BT_ITEM_IDX_JELLYSHIELD);
    expect(state.speed_pct, 10, "structure pets and jellyshield also count once");
}

static void beast_master_effect() {
    // beast_master_effect_6.tres:7-11, weapon_service.gd:213-214,341-342,525-526,673-686.
    for (int character : {BT_CHARACTER_BEAST_MASTER, BT_CHARACTER_BULL}) {
        init(character);
        bool beast = character == BT_CHARACTER_BEAST_MASTER;
        if (!beast) bt_apply_item(&state, BT_ITEM_IDX_RATZILLA);
        bt_apply_item(&state, BT_ITEM_IDX_CATLING_GUN);
        bt_apply_item(&state, BT_ITEM_IDX_BLAZEMANDER);
        bt_apply_item(&state, BT_ITEM_IDX_MOSQUITOR);
        bt_apply_item(&state, BT_ITEM_IDX_HUNGRY_HUNGRY_DINOSAUR);
        bt_apply_item(&state, BT_ITEM_IDX_TURRET);
        for (int id : {6, 7, 8, 16}) bt_core_stat_add(&state, id, 10);
        advance_wave();
        // ratzilla_weapon_stats.tres:8,19, player_run_data.gd:4, bull_effect_1.tres:9.
        expect(state.pet_dmg[live_slot(BT_ITEMEFF_RATZILLA)], beast ? 4 + (10 + 40) * 0.1f : 4 + 30 * 0.1f, "rat");
        // catling_gun_weapon_stats.tres:17,28 and blazemander_burning_data.tres:8,11.
        expect(state.pet_dmg[live_slot(BT_ITEMEFF_CATLING_GUN)], 10 + (beast ? 40 : 10) * 0.6f, "ranged once");
        expect(state.pet_burn_dmg[live_slot(BT_ITEMEFF_BLAZEMANDER)], 3 + (beast ? 40 : 10) * 0.5f, "elemental once");
        // mosquitor_weapon_stats.tres:8,19 and hungry_hungry_dinosaur_weapon_stats.tres:8,19.
        expect(state.pet_dmg[live_slot(BT_ITEMEFF_MOSQUITOR)], (int)(5 + (beast ? 40 : 10) * 0.75f), "mosquitor");
        expect(state.pet_dmg[live_slot(BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR)],
               (int)(12 + (beast ? 10 + 40 : 30) * 0.25f), "dinosaur");
        expect(state.pet_dmg[live_slot(BT_ITEMEFF_TURRET)], 10 + 10 * 0.8f, "turret_stats.tres:17,28");
        if (beast) expect(state.pet_hit_dmg[live_slot(BT_ITEMEFF_LOOTWORM)], 1, "lootworm_weapon_stats.tres:8,19");
    }
}

static void cryptid() {
    // cryptid_effect_1.tres:7-9, main.gd:654,1622-1636,1820, run_data.gd:1388-1393.
    for (int character : {BT_CHARACTER_CRYPTID, BT_CHARACTER_BULL}) {
        for (int trees : {0, 1, 2}) {
            init(character);
            for (int i = 0; i <= trees; i++)
                expect(bt_spawn_neutral(&state, 0, 300 + 200 * i, 400), 1, "spawn tree");
            bt_credit_kill(&state, 0, 0);
            float initial = state.materials;
            bt_progress_end_wave(&state);
            int bonus = character == BT_CHARACTER_CRYPTID ? trees * 12 : 0;
            expect(state.materials - initial, bonus, "tree materials");
            expect(state.level, bonus >= 16, "tree level");
            expect(state.xp, bonus % 16, "tree xp");
        }
    }
}

int main() {
    group_structures();
    max_turret_count();
    beast_master_start();
    beast_master_effect();
    cryptid();
    return 0;
}
