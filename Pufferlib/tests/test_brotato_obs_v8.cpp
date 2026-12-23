#include <cmath>
#include <cstdio>
#include <cstring>

#include "brotato_gpu_observe.cuh"

static int g_checks = 0, g_failures = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) {
        g_failures++;
        printf("FAIL: %s\n", msg);
    }
}

static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (std::isnan(got) || std::fabs(got - want) > tol) {
        g_failures++;
        printf("FAIL: %s (got=%.7g want=%.7g tol=%.3g)\n", msg, (double)got, (double)want, (double)tol);
    }
}

static BtState S;
static float O_CPU[BT_OBS_SIZE];
static float O_WARP[BT_OBS_SIZE];
static BtgoScratch SCR;

static void observe_and_parity(const char* label) {
    bt_core_observe(&S, O_CPU);
    btgo_observe_warp(&S, O_WARP, &SCR, 0, 0, 1);
    int eq = (std::memcmp(O_CPU, O_WARP, sizeof(O_CPU)) == 0);
    if (!eq) {
        for (int i = 0; i < BT_OBS_SIZE; i++) {
            if (std::memcmp(&O_CPU[i], &O_WARP[i], sizeof(float)) != 0) {
                printf("PARITY MISMATCH [%s] idx=%d cpu=%.9g warp=%.9g\n",
                       label, i, (double)O_CPU[i], (double)O_WARP[i]);
                break;
            }
        }
    }
    check(eq, label);
}

static unsigned short find_weapon(unsigned char kind, unsigned char tier) {
    for (unsigned short i = 0; i < (unsigned short)BT_NWEAPONS; i++) {
        if (BT_WEAPONS[i].kind == kind && BT_WEAPONS[i].tier == tier) return i;
    }
    return 0;
}

static void place_structure(int p, unsigned char op, unsigned short row,
                            float x, float y, float cd, float timer) {
    if (p >= S.pet_n) S.pet_n = p + 1;
    S.pet_alive[p] = 1;
    S.pet_isstruct[p] = 1;
    S.pet_pool_pending[p] = 0;
    S.pet_opcode[p] = op;
    S.pet_row[p] = row;
    S.pet_x[p] = x;
    S.pet_y[p] = y;
    S.pet_cd[p] = cd;
    S.pet_timer[p] = timer;
}

int main(void) {
    check(BT_OBS_SIZE == 875 && BT_OBS_SIZE_PINNED == 875 && BT_OBS_T_V8 == 138,
          "v8 layout size constants are 875 / 138");

    const unsigned short melee_t1 = find_weapon(0, 0);
    const unsigned short ranged_t1 = find_weapon(1, 0);
    const unsigned short melee_t4 = find_weapon(0, 3);
    const unsigned short ranged_t4 = find_weapon(1, 3);

    /* 1. Engineer: turrets + healing turret + landmine positions, types, cooldowns, struct stats. */
    bt_core_init(&S, 1001u, 0, 1, BT_CHARACTER_ENGINEER, BT_WEAPON_NONE);
    S.px = 500.0f; S.py = 400.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_TURRET, 441, 600.0f, 400.0f, 2.0f, 0.5f);   /* atk turret, d=100 */
    place_structure(1, BT_ITEMEFF_TURRET, 440, 500.0f, 550.0f, 4.0f, 2.0f);   /* heal turret, d=150 */
    place_structure(2, BT_ITEMEFF_STRUCTURE, 245, 700.0f, 400.0f, 1.0e9f, 1.0e9f); /* landmine, d=200 */
    S.structure_attack_speed = 40.0f;
    S.scalar_effect[BT_ISTR_STRUCTURE_RANGE] = 80.0f;
    observe_and_parity("1_engineer_parity");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 0], 3.0f / 20.0f, 1e-6f, "engineer total structs=3");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 1], 2.0f / 12.0f, 1e-6f, "engineer turrets=2");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 3], 1.0f / 12.0f, 1e-6f, "engineer traps=1");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 4], 1.0f, 1e-6f, "engineer nearest type=atk_turret");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 5], 100.0f / BT_ARENA_W, 1e-6f, "engineer nearest dx");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 7], 0.25f, 1e-6f, "engineer nearest cd_frac=0.25");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 8], 2.0f, 1e-6f, "engineer 2nd type=heal_turret");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 11], 0.5f, 1e-6f, "engineer 2nd cd_frac=0.5");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 12], 4.0f, 1e-6f, "engineer 3rd type=trap");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 20], 40.0f / 100.0f, 1e-6f, "engineer struct_atk_spd");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 21], 80.0f / 200.0f, 1e-6f, "engineer struct_range");

    /* 2. Builder: builder turret + bonus_gold + wave time_left_s. */
    bt_core_init(&S, 1002u, 0, 1, BT_CHARACTER_BUILDER, BT_WEAPON_NONE);
    S.px = 1000.0f; S.py = 700.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_BUILDER_TURRET, 441, 1120.0f, 700.0f, 1.0f, 0.4f);
    S.bonus_gold = 175;
    S.time_left = 18.0f;
    observe_and_parity("2_builder_parity");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 1], 1.0f / 12.0f, 1e-6f, "builder turret count=1");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 4], 1.0f, 1e-6f, "builder turret type=1");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 5], 120.0f / BT_ARENA_W, 1e-6f, "builder turret dx");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 7], 0.4f, 1e-6f, "builder turret cd_frac=0.4");
    check_near(O_CPU[BT_OBS_V8_ECON_BASE + 0], 175.0f / 100.0f, 1e-6f, "builder bonus_gold/100");
    check_near(O_CPU[BT_OBS_V8_ECON_BASE + 1], 18.0f / 60.0f, 1e-6f, "builder wave time_left_s/60");

    /* 3. Technomage: 2 turrets + elemental->structure attack speed link (+5% per elemental). */
    bt_core_init(&S, 1003u, 0, 1, BT_CHARACTER_TECHNOMAGE, BT_WEAPON_NONE);
    S.px = 800.0f; S.py = 600.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_TURRET, 441, 860.0f, 600.0f, 1.0f, 0.2f);
    place_structure(1, BT_ITEMEFF_TURRET, 441, 700.0f, 600.0f, 1.0f, 0.8f);
    bt_core_stat_add(&S, 8, 10.0f); /* +10 permanent elemental -> +50% structure_attack_speed */
    bt_recompute_links(&S);
    observe_and_parity("3_technomage_parity");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 1], 2.0f / 12.0f, 1e-6f, "technomage 2 turrets");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 20], 0.50f, 1e-6f, "technomage structure_attack_speed=50/100");

    /* 4. Streamer: structure + stationary/moving stance flags. */
    bt_core_init(&S, 1004u, 0, 1, BT_CHARACTER_STREAMER, BT_WEAPON_NONE);
    S.px = 500.0f; S.py = 500.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_TURRET, 441, 540.0f, 500.0f, 2.0f, 1.0f);
    S.moving_bonuses_applied = 0;
    S.not_moving_bonuses_applied = 1;
    observe_and_parity("4_streamer_parity");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 0], 1.0f / 20.0f, 1e-6f, "streamer struct count=1");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 0], 0.0f, 1e-6f, "streamer moving=0");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 1], 1.0f, 1e-6f, "streamer not_moving=1");

    /* 5. Farmer: garden structure (is_spawning turret -> type=3) position & cooldown. */
    bt_core_init(&S, 1005u, 0, 1, BT_CHARACTER_FARMER, BT_WEAPON_NONE);
    S.px = 600.0f; S.py = 600.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_TURRET, 189, 680.0f, 640.0f, 15.0f, 7.5f); /* row 189 = garden */
    observe_and_parity("5_farmer_parity");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 2], 1.0f / 8.0f, 1e-6f, "farmer gardens=1");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 4], 3.0f, 1e-6f, "farmer nearest type=garden(3)");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 5], 80.0f / BT_ARENA_W, 1e-6f, "farmer garden dx");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 7], 0.5f, 1e-6f, "farmer garden cd_frac=0.5");

    /* 6. Cyborg: turret + half_wave_converted transition 0 -> 1. */
    bt_core_init(&S, 1006u, 0, 1, BT_CHARACTER_CYBORG, BT_WEAPON_NONE);
    S.px = 500.0f; S.py = 500.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_TURRET, 441, 550.0f, 500.0f, 1.0f, 0.3f);
    S.half_wave_converted = 0;
    observe_and_parity("6_cyborg_before_parity");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 4], 0.0f, 1e-6f, "cyborg half_wave=0 before midpoint");
    S.half_wave_converted = 1;
    observe_and_parity("6_cyborg_after_parity");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 4], 1.0f, 1e-6f, "cyborg half_wave=1 after midpoint");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 1], 1.0f / 12.0f, 1e-6f, "cyborg turret count=1");

    /* 7. Dwarf: turret position & cooldown. */
    bt_core_init(&S, 1007u, 0, 1, BT_CHARACTER_DWARF, BT_WEAPON_NONE);
    S.px = 400.0f; S.py = 400.0f; S.pet_n = 0;
    place_structure(0, BT_ITEMEFF_TURRET, 441, 490.0f, 430.0f, 2.0f, 1.5f);
    observe_and_parity("7_dwarf_parity");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 0], 1.0f / 20.0f, 1e-6f, "dwarf struct total=1");
    check_near(O_CPU[BT_OBS_V8_STRUCT_BASE + 7], 0.75f, 1e-6f, "dwarf turret cd_frac=0.75");

    /* 8. Beast Master: live pets count, nearest pet position & dinosaur fruits_eaten / scapegoat hp. */
    bt_core_init(&S, 1008u, 0, 1, BT_CHARACTER_BEAST_MASTER, BT_WEAPON_NONE);
    S.px = 700.0f; S.py = 700.0f; S.pet_n = 2;
    S.pet_alive[0] = 1; S.pet_isstruct[0] = 0; S.pet_opcode[0] = BT_ITEMEFF_HUNGRY_HUNGRY_DINOSAUR;
    S.pet_x[0] = 760.0f; S.pet_y[0] = 730.0f; S.pet_fx[0] = 0; S.summon_fx[0].fruits_eaten = 8;
    S.pet_alive[1] = 1; S.pet_isstruct[1] = 0; S.pet_opcode[1] = BT_ITEMEFF_LOOTWORM;
    S.pet_x[1] = 950.0f; S.pet_y[1] = 700.0f; S.pet_cd[1] = 2.0f; S.pet_timer[1] = 1.0f;
    observe_and_parity("8_beast_master_parity");
    check_near(O_CPU[BT_OBS_V8_PET_BASE + 0], 2.0f / 10.0f, 1e-6f, "beast_master live pets=2");
    check_near(O_CPU[BT_OBS_V8_PET_BASE + 1], 60.0f / BT_ARENA_W, 1e-6f, "beast_master nearest pet dx");
    check_near(O_CPU[BT_OBS_V8_PET_BASE + 2], 30.0f / BT_ARENA_H, 1e-6f, "beast_master nearest pet dy");
    check_near(O_CPU[BT_OBS_V8_PET_BASE + 3], 8.0f / 20.0f, 1e-6f, "beast_master dinosaur fruits_eaten/20");

    /* 9. Archaeologist: dig sites remaining, nearest dx/dy, dig progress. */
    bt_core_init(&S, 1009u, 0, 1, BT_CHARACTER_ARCHAEOLOGIST, BT_WEAPON_NONE);
    S.px = 500.0f; S.py = 500.0f;
    S.dig_site_n = 3;
    S.dig_sites[0] = { 900.0f, 500.0f, 5.0f, 0.0f, 1, 0 };
    S.dig_sites[1] = { 580.0f, 520.0f, 5.0f, 2.5f, 1, 0 };
    S.dig_sites[2] = { 510.0f, 500.0f, 5.0f, 5.0f, 0, 1 }; /* already dug up */
    observe_and_parity("9_archaeologist_parity");
    check_near(O_CPU[BT_OBS_V8_DIG_BASE + 0], 2.0f / 4.0f, 1e-6f, "archaeologist remaining dig sites=2");
    check_near(O_CPU[BT_OBS_V8_DIG_BASE + 1], 80.0f / BT_ARENA_W, 1e-6f, "archaeologist nearest dig dx");
    check_near(O_CPU[BT_OBS_V8_DIG_BASE + 2], 20.0f / BT_ARENA_H, 1e-6f, "archaeologist nearest dig dy");
    check_near(O_CPU[BT_OBS_V8_DIG_BASE + 3], 0.5f, 1e-6f, "archaeologist dig progress=0.5");

    /* 10. Poacher: poacher zone outside (0.5) vs inside (1.0), nearest dx/dy, kill progress. */
    bt_core_init(&S, 1010u, 0, 1, BT_CHARACTER_POACHER, BT_WEAPON_NONE);
    S.px = 200.0f; S.py = 200.0f;
    S.poacher_zone_n = 1;
    S.poacher_zones[0] = { 800.0f, 200.0f, -50.0f, 0, 1 }; /* distance 600 > 350 */
    S.n_gwb = 1; S.gwb_every[0] = 3; S.gwb_kills[0] = 2;
    observe_and_parity("10_poacher_outside_parity");
    check_near(O_CPU[BT_OBS_V8_POACHER_BASE + 0], 0.5f, 1e-6f, "poacher outside zone -> 0.5");
    check_near(O_CPU[BT_OBS_V8_POACHER_BASE + 1], 600.0f / BT_ARENA_W, 1e-6f, "poacher zone dx");
    check_near(O_CPU[BT_OBS_V8_POACHER_BASE + 3], 2.0f / 3.0f, 1e-6f, "poacher kill_progress=2/3");
    S.px = 700.0f; /* distance 100 <= 350 */
    S.gwb_kills[0] = 3;
    observe_and_parity("10_poacher_inside_parity");
    check_near(O_CPU[BT_OBS_V8_POACHER_BASE + 0], 1.0f, 1e-6f, "poacher inside zone -> 1.0");
    check_near(O_CPU[BT_OBS_V8_POACHER_BASE + 3], 1.0f, 1e-6f, "poacher kill_progress clamped to 1.0");

    /* 11. Diver: enemy +300% vulnerability debuff (ehitfx) + enemy absolute HP squash. */
    bt_core_init(&S, 1011u, 0, 1, BT_CHARACTER_DIVER, BT_WEAPON_NONE);
    S.px = 500.0f; S.py = 500.0f; S.e_used = 1;
    bt_enemy_set_alive(&S, 0, 1);
    S.eneutral[0] = 0; S.e_charmed[0] = 0;
    S.ex[0] = 560.0f; S.ey[0] = 500.0f;
    S.ehp[0] = 300.0; S.emax[0] = 400.0;
    S.ehitfx.total[0] = 300;
    observe_and_parity("11_diver_parity");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 0], 1.0f, 1e-6f, "diver enemy0 vuln=300/300");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 1], 300.0f / 400.0f, 1e-6f, "diver enemy0 hp/(hp+100)=0.75");

    /* 12. Romantic: charmed ally flag, count, nearest charmed dx/dy + excluded from hostile obs. */
    bt_core_init(&S, 1012u, 0, 1, BT_CHARACTER_ROMANTIC, BT_WEAPON_NONE);
    S.px = 500.0f; S.py = 500.0f; S.e_used = 2;
    bt_enemy_set_alive(&S, 0, 1); S.eneutral[0] = 0; S.e_charmed[0] = 1;
    S.ex[0] = 540.0f; S.ey[0] = 470.0f; S.ehp[0] = 20.0; S.emax[0] = 20.0;
    bt_enemy_set_alive(&S, 1, 1); S.eneutral[1] = 0; S.e_charmed[1] = 0;
    S.ex[1] = 650.0f; S.ey[1] = 500.0f; S.ehp[1] = 50.0; S.emax[1] = 50.0;
    observe_and_parity("12_romantic_parity");
    check_near(O_CPU[35], 150.0f / BT_ARENA_W, 1e-6f, "romantic hostile slot0 skips charmed ally");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 12], 1.0f, 1e-6f, "romantic charmed.present=1");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 13], 1.0f / 10.0f, 1e-6f, "romantic charmed.count/10");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 14], 40.0f / BT_ARENA_W, 1e-6f, "romantic charmed.nearest_dx");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 15], -30.0f / BT_ARENA_H, 1e-6f, "romantic charmed.nearest_dy");

    /* 13. Time Shifter: global enemy time-shift factor, remaining frames, and mapped wave. */
    bt_core_init(&S, 1013u, 0, 1, BT_CHARACTER_TIME_SHIFTER, BT_WEAPON_NONE);
    S.wave = 3;
    S.time_shifter_wave_mapping[2] = 11;
    bt_slow_enemy_time(&S, 75, 5);
    observe_and_parity("13_time_shifter_parity");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 16], 0.25f, 1e-6f, "time_shifter enemy_time_factor=0.25");
    check_near(O_CPU[BT_OBS_V8_ENEXT_BASE + 17], 1.0f, 1e-6f, "time_shifter slow_frames=300/300");
    check_near(O_CPU[BT_OBS_V8_SPEC_BASE + 1], 11.0f / 20.0f, 1e-6f, "time_shifter mapped_cur_wave=11/20");

    /* 14. Soldier: moving vs not_moving stance flags. */
    bt_core_init(&S, 1014u, 0, 1, BT_CHARACTER_SOLDIER, BT_WEAPON_NONE);
    S.moving_bonuses_applied = 1; S.not_moving_bonuses_applied = 0;
    observe_and_parity("14_soldier_moving_parity");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 0], 1.0f, 1e-6f, "soldier moving=1");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 1], 0.0f, 1e-6f, "soldier not_moving=0");
    S.moving_bonuses_applied = 0; S.not_moving_bonuses_applied = 1;
    observe_and_parity("14_soldier_still_parity");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 0], 0.0f, 1e-6f, "soldier moving=0");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 1], 1.0f, 1e-6f, "soldier not_moving=1");

    /* 15. Droid: materials_as_health=1.0, obs[0]=materials/30, camp_lock=+1.0 (meca_only). */
    bt_core_init(&S, 1015u, 0, 1, BT_CHARACTER_DROID, BT_WEAPON_NONE);
    S.materials = 15.0f;
    observe_and_parity("15_droid_parity");
    check_near(O_CPU[0], 0.5f, 1e-6f, "droid obs[0] = materials/30");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 2], 1.0f, 1e-6f, "droid materials_as_health flag=1.0");
    check_near(O_CPU[BT_OBS_V8_MUT_BASE + 3], 1.0f, 1e-6f, "droid evo.camp_lock=+1.0 (meca_only)");

    /* 16. Multitasker: 12 weapons (6 in slots 0..5 + 6 in slots 6..11). */
    bt_core_init(&S, 1016u, 0, 1, BT_CHARACTER_MULTITASKER, BT_WEAPON_NONE);
    S.wpn_count = 12;
    for (int i = 0; i < 12; i++) {
        S.wpn_id[i] = (i % 2 == 0) ? melee_t1 : ranged_t4;
        S.wpn_tier[i] = BT_WEAPONS[S.wpn_id[i]].tier;
        S.wpn_cursed[i] = (unsigned char)(i == 7 ? 1 : 0);
    }
    observe_and_parity("16_multitasker_parity");
    check_near(O_CPU[140], 12.0f / 6.0f, 1e-6f, "multitasker slot cap=12/6");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 3], 0.0f, 1e-6f, "multitasker free_slots=0");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 5], 6.0f / 18.0f, 1e-6f, "multitasker extra_wpn.count=6/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 6], 1.5f / 4.0f, 1e-6f, "multitasker extra_wpn.avg_tier");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 7], 3.0f / 18.0f, 1e-6f, "multitasker extra melee=3/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 8], 3.0f / 18.0f, 1e-6f, "multitasker extra ranged=3/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 9], 1.0f / 18.0f, 1e-6f, "multitasker extra cursed=1/18");
    check(O_CPU[BT_OBS_V8_WPNSUM_BASE + 10] > 0.0f, "multitasker extra dps_proxy > 0");

    /* 17. Survivor: 8 weapon slots (2 extra weapons in slots 6..7). */
    bt_core_init(&S, 1017u, 0, 1, BT_CHARACTER_SURVIVOR, BT_WEAPON_NONE);
    S.wpn_count = 8;
    for (int i = 0; i < 8; i++) {
        S.wpn_id[i] = ranged_t1;
        S.wpn_tier[i] = 0;
        S.wpn_cursed[i] = 0;
    }
    observe_and_parity("17_survivor_parity");
    check_near(O_CPU[140], 8.0f / 6.0f, 1e-6f, "survivor slot cap=8/6");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 5], 2.0f / 18.0f, 1e-6f, "survivor extra_wpn.count=2/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 8], 2.0f / 18.0f, 1e-6f, "survivor extra ranged=2/18");
    check(O_CPU[BT_OBS_V8_WPNSUM_BASE + 10] > 0.0f, "survivor extra dps_proxy > 0");

    /* 18. Baby: starts with 1 slot, expands to 24 slots (18 extra weapons in slots 6..23). */
    bt_core_init(&S, 1018u, 0, 1, BT_CHARACTER_BABY, BT_WEAPON_NONE);
    observe_and_parity("18_baby_start_parity");
    check_near(O_CPU[140], 1.0f / 6.0f, 1e-6f, "baby starts with 1 slot");
    S.scalar_effect[BT_ISTR_WEAPON_SLOT] = 24.0f;
    S.weapon_slot_limit = 24;
    S.wpn_count = 24;
    for (int i = 0; i < 24; i++) {
        S.wpn_id[i] = (i < 12) ? melee_t4 : ranged_t1;
        S.wpn_tier[i] = BT_WEAPONS[S.wpn_id[i]].tier;
        S.wpn_cursed[i] = (unsigned char)(i >= 20 ? 1 : 0);
    }
    observe_and_parity("18_baby_24_parity");
    check_near(O_CPU[140], 24.0f / 6.0f, 1e-6f, "baby expanded cap=24/6");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 5], 18.0f / 18.0f, 1e-6f, "baby extra_wpn.count=18/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 7], 6.0f / 18.0f, 1e-6f, "baby extra melee=6/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 8], 12.0f / 18.0f, 1e-6f, "baby extra ranged=12/18");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 9], 4.0f / 18.0f, 1e-6f, "baby extra cursed=4/18");
    check(O_CPU[BT_OBS_V8_WPNSUM_BASE + 10] > 0.0f, "baby extra dps_proxy > 0");

    /* 19. One-Arm: starts with 1 weapon slot and free_slots tracks occupancy. */
    bt_core_init(&S, 1019u, 0, 1, BT_CHARACTER_ONE_ARM, BT_WEAPON_NONE);
    observe_and_parity("19_one_arm_empty_parity");
    check_near(O_CPU[140], 1.0f / 6.0f, 1e-6f, "one_arm slot cap=1/6");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 3], 1.0f / 6.0f, 1e-6f, "one_arm free_slots=1/6 when empty");
    S.wpn_count = 1; S.wpn_id[0] = melee_t1; S.wpn_tier[0] = 0;
    observe_and_parity("19_one_arm_full_parity");
    check_near(O_CPU[BT_OBS_V8_WPNSUM_BASE + 3], 0.0f, 1e-6f, "one_arm free_slots=0 when 1 weapon equipped");

    /* 20. Extended enemy projectiles (12 slots total) & Bullet Hell intensity. */
    bt_core_init(&S, 1020u, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE);
    S.phase = 0; S.px = 500.0f; S.py = 500.0f;
    S.bh_active = 1; S.bh_n = 10; S.bh_spawn_rate = 0.5;
    S.pr_used = 16;
    for (int i = 0; i < 16; i++) {
        S.pralive[i] = 1;
        S.prfriendly[i] = (unsigned char)(i == 15 ? 1 : 0);
        S.prsrc[i] = (i == 15) ? 0xFFFFu : 0; /* slot 15 is friendly pet shot -> excluded */
        /* 2 projectiles inside sqrt(70000)=264.6 (dx=50, 100), 13 outside (300..900) */
        float dx = (i < 2) ? (50.0f * (float)(i + 1)) : (300.0f + 50.0f * (float)(i - 2));
        S.prx[i] = S.px + dx;
        S.pry[i] = S.py;
        S.prvx[i] = -100.0f * (float)(i + 1);
        S.prvy[i] = 25.0f * (float)i;
        S.prdmg[i] = 10.0 + (double)i;
        S.pr_bhgen[i] = (unsigned char)(i >= 2 && i < 12 ? 0 : BT_BH_NOT_HELL);
    }
    observe_and_parity("20_proj12_bh_parity");
    check_near(O_CPU[68], 50.0f / BT_ARENA_W, 1e-6f, "proj0 (v7) = 50px");
    check_near(O_CPU[71], 100.0f / BT_ARENA_W, 1e-6f, "proj1 (v7) = 100px");
    check_near(O_CPU[74], 0.0f, 1e-6f, "proj2 (v7) empty because 3rd bullet is beyond 70000");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 0], 300.0f / BT_ARENA_W, 1e-6f, "v8 extra proj0 = 300px");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 2], -300.0f / 500.0f, 1e-6f, "v8 extra proj0 vx");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 4], 12.0f / 10.0f, 1e-6f, "v8 extra proj0 dmg");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 5 * 8 + 0], 700.0f / BT_ARENA_W, 1e-6f, "v8 extra proj8 = 700px");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 45], 1.0f, 1e-6f, "bh.active=1");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 46], 15.0f / 50.0f, 1e-6f, "bh.enemy_proj_count=15/50");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 47], 10.0f / 50.0f, 1e-6f, "bh.bh_proj_count=10/50");
    check_near(O_CPU[BT_OBS_V8_PROJ_BASE + 48], 1.0f, 1e-6f, "bh.intensity=10/(0.5*20)=1.0");

    /* 21. Veteran shop real_hp_ratio + Variant/Mad Scientist M8 + Gangster/Explorer/Old/Fisherman M9. */
    bt_core_init(&S, 1021u, 0, 1, BT_CHARACTER_VETERAN, BT_WEAPON_NONE);
    S.phase = 1; S.max_hp = 20.0f; S.hp = 6.0f;
    observe_and_parity("21_veteran_shop_hp_parity");
    check_near(O_CPU[0], 1.0f, 1e-6f, "veteran shop obs[0] stays 1.0");
    check_near(O_CPU[BT_OBS_V8_STANCE_BASE + 3], 0.3f, 1e-6f, "veteran shop real_hp_ratio=0.3");

    bt_core_init(&S, 1022u, 0, 1, BT_CHARACTER_VARIANT, BT_WEAPON_NONE);
    S.tumor_mutations = 4; S.item_mutant_owned[0] = 3;
    observe_and_parity("22_variant_m8_parity");
    check_near(O_CPU[BT_OBS_V8_MUT_BASE + 0], 4.0f / 20.0f, 1e-6f, "variant tumor_mutations");
    check_near(O_CPU[BT_OBS_V8_MUT_BASE + 1], 3.0f / 20.0f, 1e-6f, "variant mutated_items");
    check_near(O_CPU[BT_OBS_V8_MUT_BASE + 3], -1.0f, 1e-6f, "variant camp_lock=-1.0");

    bt_core_init(&S, 1023u, 0, 1, BT_CHARACTER_MAD_SCIENTIST, BT_WEAPON_NONE);
    observe_and_parity("23_mad_scientist_m8_parity");
    check_near(O_CPU[BT_OBS_V8_MUT_BASE + 3], 0.5f, 1e-6f, "mad_scientist camp_lock=0.5");

    bt_core_init(&S, 1024u, 0, 1, BT_CHARACTER_EXPLORER, BT_WEAPON_NONE);
    S.pending_steal_elite_count = 2;
    S.n_exg_active = 1; S.exg_active[0] = 10; S.exg_count[10] = 4;
    observe_and_parity("24_m9_spec_parity");
    check_near(O_CPU[BT_OBS_V8_SPEC_BASE + 0], 2.0f / 4.0f, 1e-6f, "pending_steal_elites=2/4");
    check_near(O_CPU[BT_OBS_V8_SPEC_BASE + 2], 1.33f, 1e-5f, "explorer map_size_scale=1.33");
    check_near(O_CPU[BT_OBS_V8_SPEC_BASE + 3], 4.0f / 10.0f, 1e-6f, "next_wave_extra_groups=4/10");

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
