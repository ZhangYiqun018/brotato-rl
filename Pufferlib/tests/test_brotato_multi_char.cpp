/* tests/test_brotato_multi_char.cpp
 *
 * Integration tests for:
 *   1. Per-environment character and starting-weapon roster assignment (env i -> i % K),
 *      single-character backward compatibility, and reset persistence.
 *   2. Per-character grouped perf logging (puf_vec_log_extra -> perf_<char>).
 *   3. Single-character v6 observation fields and owned-item changes on shop buy/remove.
 *   4. Three-layer reward shaping (universal, auto-generated character layer, manual Demon
 *      layer gated by rw_guide_character), rw_scale default/override, and rw_decay_steps
 *      linear decay.
 *
 * Build and run:
 *     c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib -o build/test_brotato_multi_char tests/test_brotato_multi_char.cpp -lm
 *     ./build/test_brotato_multi_char
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "ini.h"
#include "brotato.h"

typedef struct {
    const char* name;
    size_t off;
    size_t size;
} BtField;

#include "brotato_state_fields.inc"

static int g_checks = 0;
static int g_failures = 0;

static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) {
        g_failures++;
        std::printf("  FAIL: %s\n", msg);
    }
}

static void check_near(float got, float want, float tol, const char* msg) {
    g_checks++;
    if (!(std::fabs(got - want) <= tol)) {
        g_failures++;
        std::printf("  FAIL: %s (got %.6f want %.6f tol %g)\n", msg, got, want, tol);
    }
}

static Env g_envs[8];
static float g_obs_buf[8][OBS_SIZE];
static float g_act_buf[8][NUM_ATNS];
static float g_rew_buf[8][1];
static float g_term_buf[8][1];
static unsigned char g_mask_buf[8][BT_ACTIONS];

static void init_env(Env* env, int idx, Dict* kwargs) {
    std::memset(env, 0, sizeof(*env));
    env->rng = (unsigned int)idx;
    env->agents[0].observations = g_obs_buf[idx];
    env->agents[0].actions = g_act_buf[idx];
    env->agents[0].rewards = g_rew_buf[idx];
    env->agents[0].terminals = g_term_buf[idx];
    env->agents[0].action_mask = g_mask_buf[idx];
    puf_init(env, kwargs);
    env->agents[0].action_mask = g_mask_buf[idx];
}

int main(int argc, char** argv) {
    std::setbuf(stdout, NULL);
    if (argc == 3 && std::strcmp(argv[1], "--try-invalid-zones") == 0) {
        Ini ini = {0};
        char arg[128];
        std::snprintf(arg, sizeof(arg), "--env.zones=%s", argv[2]);
        char* av[] = { arg };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 1, av);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        BtZoneRoster zr;
        bt_zone_roster_resolve(ek, &zr);
        puf_ini_free(&ini);
        return 0;
    }

    printf("[1] multi-character roster assignment, starting weapons, reset persistence\n");
    {
        Ini ini = {0};
        char arg_chars[] = "--env.characters=demon,bull,knight";
        char* argv[] = { arg_chars };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 1, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        for (int i = 0; i < 6; i++) init_env(&g_envs[i], i, ek);

        check(g_envs[0].state.character == BT_CHARACTER_DEMON, "env 0 -> demon");
        check(g_envs[1].state.character == BT_CHARACTER_BULL, "env 1 -> bull");
        check(g_envs[2].state.character == BT_CHARACTER_KNIGHT, "env 2 -> knight");
        check(g_envs[3].state.character == BT_CHARACTER_DEMON, "env 3 -> demon (3 % 3)");
        check(g_envs[4].state.character == BT_CHARACTER_BULL, "env 4 -> bull (4 % 3)");
        check(g_envs[5].state.character == BT_CHARACTER_KNIGHT, "env 5 -> knight (5 % 3)");

        /* Demon keeps preferred weapon_ghost_scepter from [env] starting_weapon;
         * Bull has weapon_slot = 0 -> BT_WEAPON_NONE; Knight starts with a melee tier-2 weapon. */
        unsigned short ghost_scepter = (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter");
        check(g_envs[0].state.starting_weapon == ghost_scepter, "demon env 0 starts with ghost scepter");
        check(g_envs[1].state.starting_weapon == BT_WEAPON_NONE, "bull env 1 starts weaponless");
        check(g_envs[1].state.wpn_id[0] == BT_WEAPON_NONE, "bull env 1 equips no weapon");
        check(g_envs[2].state.starting_weapon != BT_WEAPON_NONE &&
              BT_WEAPONS[g_envs[2].state.starting_weapon].kind == BT_WEAPON_KIND_MELEE &&
              BT_WEAPONS[g_envs[2].state.starting_weapon].tier >= 1,
              "knight env 2 starts with a tier>=1 melee weapon (knight_effect_3/4)");

        /* Reset preserves character and starting weapon. */
        unsigned short w0 = g_envs[0].state.starting_weapon;
        unsigned short w2 = g_envs[2].state.starting_weapon;
        puf_reset(&g_envs[0]);
        puf_reset(&g_envs[1]);
        puf_reset(&g_envs[2]);
        check(g_envs[0].state.character == BT_CHARACTER_DEMON && g_envs[0].state.starting_weapon == w0,
              "reset preserves demon character and starting weapon");
        check(g_envs[1].state.character == BT_CHARACTER_BULL && g_envs[1].state.starting_weapon == BT_WEAPON_NONE,
              "reset preserves bull character and weaponless loadout");
        check(g_envs[2].state.character == BT_CHARACTER_KNIGHT && g_envs[2].state.starting_weapon == w2,
              "reset preserves knight character and starting weapon");

        /* Grouped perf logging reports per-character mean wave reached. */
        g_envs[0].state.wave = 10; bt_core_add_log(&g_envs[0].state);
        g_envs[3].state.wave = 14; bt_core_add_log(&g_envs[3].state);
        g_envs[1].state.wave = 6;  bt_core_add_log(&g_envs[1].state);
        g_envs[4].state.wave = 8;  bt_core_add_log(&g_envs[4].state);
        g_envs[2].state.wave = 20; bt_core_add_log(&g_envs[2].state);
        Dict grouped = {0};
        puf_vec_log_extra(g_envs, 6, &grouped);
        check_near((float)dict_get(&grouped, "perf_demon"), 12.0f, 1e-5f, "perf_demon == (10+14)/2");
        check_near((float)dict_get(&grouped, "perf_bull"), 7.0f, 1e-5f, "perf_bull == (6+8)/2");
        check_near((float)dict_get(&grouped, "perf_knight"), 20.0f, 1e-5f, "perf_knight == 20");
        check(dict_find(&grouped, "perf_captain") == NULL, "unplayed character has no perf entry");
        dict_clear(&grouped);
        puf_ini_free(&ini);
    }

    printf("[2] single-character backward compatibility and v6 observation fields\n");
    {
        Ini ini = {0};
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 0, NULL);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        init_env(&g_envs[0], 0, ek);
        init_env(&g_envs[1], 1, ek);
        unsigned short ghost_scepter = (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter");
        check(g_envs[0].state.character == BT_CHARACTER_DEMON && g_envs[1].state.character == BT_CHARACTER_DEMON,
              "empty [env] characters keeps single-character demon on every env");
        check(g_envs[0].state.starting_weapon == ghost_scepter,
              "single-character config keeps starting_weapon = weapon_ghost_scepter");

        /* Check v6 observation fields on single-character Demon state. */
        float* o = g_obs_buf[0];
        check_near(o[139], (float)(BT_CHARACTER_DEMON + 1), 1e-6f, "obs[139] == demon id + 1 (3)");
        check_near(o[79], (float)((ghost_scepter & BT_OBS_ID_LO_MASK) + 1u), 1e-6f,
                   "obs[79] == starting weapon lo");
        check_near(o[473], (float)(ghost_scepter >> BT_OBS_ID_HI_SHIFT), 1e-6f,
                   "obs[473] == starting weapon hi");
        check_near(o[174 + BT_ITEM_IDX_PADDING], 0.0f, 1e-6f, "unowned item padding == 0.0");

        /* Buy Padding in the shop and verify obs[174 + id] updates to 1/(1+4). */
        BtState* s = &g_envs[0].state;
        s->phase = 1;
        s->stat_raw[BT_RW_STAT_MAX_HP] = 200.0f;
        bt_core_stat_sync(s);
        s->hp = s->max_hp;
        s->shop_kind[0] = BT_SHOP_ITEM;
        s->shop_id[0] = BT_ITEM_IDX_PADDING;
        s->shop_cursed[0] = 0;
        s->shop_available = 1;
        s->shop_timer = 0;
        bt_progress_shop_action(s, 0);
        check(s->item_owned[BT_ITEM_IDX_PADDING] == 1, "buying padding increments item_owned to 1");
        bt_core_observe(s, o);
        check_near(o[174 + BT_ITEM_IDX_PADDING], 1.0f / 5.0f, 1e-6f,
                   "after buying 1 padding: obs == 1/(1+4) = 0.2");

        /* Acquire two copies of consumable shop item Mirror, then remove both via bt_item_remove. */
        bt_apply_item(s, BT_ITEM_IDX_MIRROR);
        bt_apply_item(s, BT_ITEM_IDX_MIRROR);
        bt_core_observe(s, o);
        check_near(o[174 + BT_ITEM_IDX_MIRROR], 2.0f / 6.0f, 1e-6f,
                   "after owning 2 mirrors: obs == 2/(2+4)");
        bt_item_remove(s, BT_ITEM_IDX_MIRROR);
        bt_core_observe(s, o);
        check_near(o[174 + BT_ITEM_IDX_MIRROR], 1.0f / 5.0f, 1e-6f,
                   "after removing 1 mirror: obs == 1/(1+4)");
        bt_item_remove(s, BT_ITEM_IDX_MIRROR);
        bt_core_observe(s, o);
        check_near(o[174 + BT_ITEM_IDX_MIRROR], 0.0f, 1e-6f,
                   "after removing last mirror: obs == 0.0");

        /* Recycle owned weapon slot 0 in shop and verify both lo and hi drop to 0. */
        s->wpn_id[1] = (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter");
        s->wpn_count = 2;
        bt_core_observe(s, o);
        check(o[87] > 0.0f, "second weapon slot observed before recycle");
        bt_progress_shop_action(s, BT_ACT_RECYCLE0 + 1);
        bt_core_observe(s, o);
        check(o[87] == 0.0f && o[474] == 0.0f, "recycled weapon slot lo and hi return to 0.0");
        puf_ini_free(&ini);
    }

    printf("[3] auto-generated character reward table assertions (source-backed)\n");
    {
        /* Captain (captain_data.tres wanted_tags = ["xp_gain"]):
         * xp_gain items like bean_teacher / diploma get positive weights. */
        const BtCharRewardDef* cap = &BT_CHAR_REWARDS[BT_CHARACTER_CAPTAIN];
        check(cap->item_count == 7, "captain wanted_tags=['xp_gain'] matches 7 xp_gain items");
        int found_bean = 0, found_diploma = 0;
        for (int k = 0; k < (int)cap->item_count; k++) {
            unsigned short idx = BT_CHAR_RW_ITEMS[cap->item_first + k].item;
            float w = BT_CHAR_RW_ITEMS[cap->item_first + k].weight;
            if (idx == BT_ITEM_IDX_BEAN_TEACHER && w > 0.0f) found_bean = 1;
            if (idx == BT_ITEM_IDX_DIPLOMA && w > 0.0f) found_diploma = 1;
        }
        check(found_bean && found_diploma, "captain auto table gives positive weights to bean_teacher and diploma");

        /* Knight (knight_effect_1 stat_armor +3, effect_5 stat_attack_speed -50%, effect_6 stat_harvesting -80%). */
        const BtCharRewardDef* kn = &BT_CHAR_REWARDS[BT_CHARACTER_KNIGHT];
        check(kn->stat_w[2] > 0.0f, "knight armor bonus gets positive stat weight");
        check(kn->stat_w[15] == 0.0f && (kn->penalized_stat_mask & (1u << 15)) != 0u,
              "knight penalized stat_attack_speed gets 0 weight and penalized bit");
        check(kn->stat_w[12] == 0.0f && (kn->penalized_stat_mask & (1u << 12)) != 0u,
              "knight penalized stat_harvesting gets 0 weight and penalized bit");

        /* Engineer (engineer_effect_1 stat_engineering +10, effect_2 +25% gain; damage stats -50%). */
        const BtCharRewardDef* eng = &BT_CHAR_REWARDS[BT_CHARACTER_ENGINEER];
        check(eng->stat_w[16] > 0.0f, "engineer stat_engineering gets positive stat weight");
        check(eng->stat_w[5] == 0.0f && eng->stat_w[6] == 0.0f &&
              eng->stat_w[7] == 0.0f && eng->stat_w[8] == 0.0f,
              "engineer penalized damage stats get 0 weight");

        /* Brawler (brawler_effect_1 ClassBonusEffect set_unarmed, value 50). */
        const BtCharRewardDef* br = &BT_CHAR_REWARDS[BT_CHARACTER_BRAWLER];
        check(br->weapon_class_w > 0.0f && br->wanted_set_mask != 0u,
              "brawler weapon_class_bonus (set_unarmed) sets weapon_class_w > 0 and wanted_set_mask");

        /* Ghost (ghost_effect_0 stat_dodge +30, effect_1 stat_armor -100, effect_2 set_ethereal). */
        const BtCharRewardDef* gh = &BT_CHAR_REWARDS[BT_CHARACTER_GHOST];
        check(gh->stat_w[4] > 0.0f, "ghost stat_dodge bonus gets positive stat weight");
        check(gh->stat_w[2] == 0.0f && (gh->penalized_stat_mask & (1u << 2)) != 0u,
              "ghost penalized stat_armor gets 0 weight");
        check(gh->weapon_class_w > 0.0f && gh->wanted_set_mask != 0u,
              "ghost weapon_class_bonus (set_ethereal) sets weapon_class_w > 0");
    }

    printf("[4] three-layer reward shaping, rw_guide_character gating, rw_scale and rw_decay_steps\n");
    {
        Ini ini = {0};
        char a1[] = "--env.characters=demon,captain,knight,ranger";
        char a2[] = "--env.rw_auto_role=1.0";
        char a3[] = "--env.rw_damage=0.5";
        char a4[] = "--env.rw_harvest_max_wave=5";
        char a5[] = "--env.rw_decay_steps=1000";
        char* argv[] = { a1, a2, a3, a4, a5 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 5, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        for (int i = 0; i < 4; i++) init_env(&g_envs[i], i, ek);

        /* Default rw_scale from config/brotato.ini is 0.1f. */
        check_near(g_envs[0].state.rew.scale, 0.1f, 1e-6f, "rw_scale defaults to 0.1");
        check(g_envs[0].state.rew.guide_char == BT_CHARACTER_DEMON,
              "rw_guide_character=demon restricts manual guide layer to Demon");

        /* Manual Demon items/pivot pay on Demon, 0 on Captain and Knight. */
        float p_demon[BT_RW_NTERMS], p_cap[BT_RW_NTERMS], p_knight[BT_RW_NTERMS], p_ranger[BT_RW_NTERMS];
        g_envs[0].state.item_owned[BT_ITEM_IDX_PADDING] = 2;
        g_envs[1].state.item_owned[BT_ITEM_IDX_PADDING] = 2;
        g_envs[1].state.item_owned[BT_ITEM_IDX_BEAN_TEACHER] = 2;
        g_envs[2].state.stat_raw[BT_RW_STAT_MELEE_DAMAGE] = 10.0f;
        g_envs[2].state.stat_raw[BT_RW_STAT_HARVESTING] = 20.0f;
        g_envs[3].state.stat_raw[BT_RW_STAT_RANGED_DAMAGE] = 10.0f;

        bt_reward_phi(&g_envs[0].state, p_demon);
        bt_reward_phi(&g_envs[1].state, p_cap);
        bt_reward_phi(&g_envs[2].state, p_knight);
        bt_reward_phi(&g_envs[3].state, p_ranger);

        check(p_demon[4] > 0.0f, "Demon manual rw_items pays for Padding");
        check(p_cap[4] == 0.0f && p_cap[5] == 0.0f, "Captain manual rw_items/rw_pivot are gated to 0");
        check(p_cap[7] > 0.0f, "Captain auto role layer pays for xp_gain item bean_teacher");
        check(p_knight[6] > 0.0f, "Knight universal rw_damage pays for melee damage matching starting weapon");
        check(p_knight[1] == 0.0f, "Knight penalized harvesting is suppressed under auto_role");
        check(p_ranger[6] > 0.0f, "Ranger universal rw_damage pays for ranged damage matching starting weapon");

        /* Early harvesting gate: wave 6 > harvest_max_wave(5) zeroes harvest term. */
        g_envs[0].state.stat_raw[BT_RW_STAT_HARVESTING] = 20.0f;
        g_envs[0].state.wave = 5;
        bt_reward_phi(&g_envs[0].state, p_demon);
        check(p_demon[1] > 0.0f, "harvesting pays at wave <= rw_harvest_max_wave");
        g_envs[0].state.wave = 6;
        bt_reward_phi(&g_envs[0].state, p_demon);
        check(p_demon[1] == 0.0f, "harvesting is zero past rw_harvest_max_wave");

        /* Linear decay over train steps via puf_on_step. */
        float phi_full = bt_reward_phi(&g_envs[0].state, p_demon);
        puf_on_step(g_envs, 4, 500);
        float phi_half = bt_reward_phi(&g_envs[0].state, p_demon);
        check_near(phi_half, phi_full * 0.5f, 1e-5f, "at 50% of rw_decay_steps, Phi scales to 0.5x");
        puf_on_step(g_envs, 4, 1000);
        float phi_zero = bt_reward_phi(&g_envs[0].state, p_demon);
        check_near(phi_zero, 0.0f, 1e-6f, "at 100% of rw_decay_steps, Phi decays to 0");
        puf_on_step(g_envs, 4, 2500);
        check_near(bt_reward_phi(&g_envs[0].state, p_demon), 0.0f, 1e-6f,
                   "past rw_decay_steps, Phi stays 0");
        puf_ini_free(&ini);
    }

    printf("[5] source starting weapons, observation and fresh reset bytes\n");
    {
        Ini ini = {0};
        char a[] = "--env.characters=ghost,bull";
        char b[] = "--env.starting_weapons=auto";
        char* argv[] = {a, b};
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 2, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        init_env(g_envs, 0, ek);
        init_env(g_envs + 1, 1, ek);
        // items/characters/ghost/ghost_data.tres:5,12-14,44
        const char* names[] = {"weapon_ghost_flint_1", "weapon_ghost_axe_1",
                               "weapon_ghost_scepter_1", "weapon_rail_gun_1"};
        int seen[4] = {};
        for (int t = 0; t < 400; t++) {
            puf_reset(g_envs);
            const BtState& s = g_envs->state;
            for (int i = 0; i < 4; i++) seen[i] += s.starting_weapon == bt_weapon_id_from_name(names[i]);
            check(s.wpn_id[0] == s.starting_weapon && (int)g_obs_buf[0][79] - 1 +
                  ((int)g_obs_buf[0][473] << 7) == s.starting_weapon, "v7 equipped weapon");
        }
        for (int n : seen) check(n >= 65 && n <= 135, "four uniformly sampled Ghost weapons");
        // weapons/ranged/rail_gun/1/rail_gun_1_data.tres:15
        g_envs->state.lock_default_items = 1;
        for (int t = 0; t < 32; t++) {
            puf_reset(g_envs);
            check(g_envs->state.starting_weapon != bt_weapon_id_from_name(names[3]) &&
                  g_envs->state.starting_weapon != BT_WEAPON_NONE, "fresh save excludes locked rail gun");
        }
        puf_reset(g_envs + 1);
        check(g_envs[1].state.wpn_count == 0 && g_envs[1].state.starting_weapon == BT_WEAPON_NONE,
              "bull_effect_5.tres: no weapon slots");
        puf_ini_free(&ini);
    }
    printf("[6] adaptive reset vs direct init, completed character, window and floor\n");
    {
        Ini ini = {0};
        char a[] = "--env.characters=ghost,bull";
        char b[] = "--env.starting_weapons=auto";
        char c[] = "--env.roster_weighting=adaptive";
        char d[] = "--env.roster_interval=2";
        char e[] = "--env.roster_window=1";
        char f[] = "--env.particles_rng=1";
        char g[] = "--env.endless=0";
        char h[] = "--env.shop_action_budget=7";
        char k[] = "--env.rw_kill=0.2";
        char w[] = "--env.rw_wave=8";
        char v[] = "--env.rw_death=-15";
        char* argv[] = {a,b,c,d,e,f,g,h,k,w,v};
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 11, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        init_env(g_envs, 0, ek);
        Env* env = g_envs;
        BtState& s = env->state;
        static BtState direct;
        int changes = 0;
        for (int i = 0; i < 24; i++) {
            unsigned short prev = s.character;
            puf_step(env);
            std::memset(&s.log, 0, sizeof(s.log));
            puf_reset(env);
            if (s.character == prev) continue;
            changes++;
            std::memset(&direct, 0, sizeof(direct));
            bt_core_init_rng(&direct, s.seed, 0, 1, s.character, s.starting_weapon, 0);
            direct.shop_action_budget = 7;
            bt_reward_cfg_init(&direct, ek);
            check(!std::memcmp(&direct, &s, sizeof(s)), "changed character matches direct init byte for byte");
        }
        check(changes > 2, "multiple character switches");
        BtEnvRoster& cfg = env->roster.config;
        const unsigned short first = s.character;
        bt_enemy_set_alive(&s, BT_MAX - 1, 1);
        bt_enemy_set_alive(&s, BT_MAX - 1, 0);
        check(s.e_used == BT_MAX && s.phys.gap_begin == BT_MAX, "released high slot retains scan bounds");
        s.wave = 11;
        s.hp = 0;
        s.episode_return = 12;
        puf_step(env);
        check(g_term_buf[0][0] == 1, "finished first wave-1 start");
        check(s.shop_action_budget == 7 && !s.shop_actions_used, "autoreset preserves configured shop budget");
        check(s.rew.kill == 0.2f && s.rew.wave == 8 && s.rew.death == -15,
              "autoreset preserves v2 reward configuration");
        check(s.log.rew_death == -15 && !s.ep_rew_death && !s.ep_rew_kill,
              "completed reward remains in log, new episode counters reset");
        check(s.e_used == 0 && s.phys.gap_begin == 0 && s.phys.gap_end == BT_MAX &&
              bt_phys_next_body(&s.phys, 0) == BT_MAX, "terminal reset clears prior physics bounds");
        bt_enemy_set_alive(&s, 9, 1);
        check(s.e_used == 10 && s.phys.gap_begin == 10 && bt_phys_next_body(&s.phys, 9) == 9 &&
              bt_phys_next_body(&s.phys, 10) == BT_MAX, "first post-reset allocation reopens scan range");
        bt_enemy_set_alive(&s, 9, 0);
        float ret = s.log.episode_return;
        for (int i = 0; i < 32 && s.character == first; i++) puf_reset(env);
        unsigned short other = s.character;
        s.ep_from_snapshot = 1;
        s.ep_start_wave = 8;
        s.wave = 15;
        s.hp = 0;
        puf_step(env);
        Dict log = {};
        puf_vec_log_extra(env, 1, &log);
        check(first != other && env->report[first].wave1_n == 1 && env->report[first].waves == 11 &&
              env->report[first].returns == ret, "return and wave credited to finished character");
        check(env->report[other].episodes == 1 && env->report[other].wave1_n == 0, "snapshot excluded");
        puf_clear_chars(env, 1);
        std::memset(&s.log, 0, sizeof(s.log));
        puf_on_step(env, 1, 128);
        check(cfg.cdf[0] == 2147483648ULL, "interval not reached");
        puf_on_step(env, 1, 256);
        double p = cfg.cdf[0] / 4294967296.0;
        double strong = cfg.chars[0] == first ? p : 1 - p;
        check_near(strong, 0.1 + 0.8 / (1 + std::exp(5.0)), 1e-6f, "softmax plus floor survives clear");
        puf_on_step(env, 1, 384);
        puf_on_step(env, 1, 512);
        check(cfg.cdf[0] == 2147483648ULL, "expired window clears old samples");
        dict_clear(&log);
        puf_close(env);
        puf_ini_free(&ini);
    }

    printf("[7] cross-zone bt_core_reset purity (zone 2 -> 0 -> 1 -> 2 -> 0)\n");
    {
        auto find_hole_wave = [](int z) -> int {
            for (int w = 1; w <= BT_WAVES; w++) {
                if (BT_ZONE_WAVES[z][w - 1].spawn_holes) return w;
            }
            return -1;
        };
        int z2_hole_wave = find_hole_wave(2);
        check(z2_hole_wave >= 1, "zone 2 has a spawn_holes wave");

        static BtState dirty;
        static BtState fresh;
        std::memset(&dirty, 0, sizeof(dirty));
        bt_core_init_rng(&dirty, 777ull, 2, 1, BT_CHARACTER_DEMON,
                         (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter"), 0u);
        dirty.particles_rng = 0;
        dirty.difficulty = 6;
        dirty.endless = 1;

        auto pollute_zone2 = [&](BtState& s) {
            s.zone = 2;
            bt_enter_wave(&s, z2_hole_wave);
            check(s.hole_n > 0, "zone 2 hole wave spawns holes");
            check(s.phys.body_count == BT_MAX + 4 + (int)s.hole_n, "zone 2 phys registers hole capsules");
            check(s.phys.bodies[BT_MAX + 4].active == 1, "zone 2 phys hole body 0 active");
            check(s.phys_pet.bodies[BT_PET_HOLE_BASE].active == 1, "zone 2 phys_pet hole body 0 active");
            (void)bt_puddle_spawn(&s, BT_PUDDLE_ACID, s.px, s.py + BT_PLAYER_BODY_Y, 0);
            (void)bt_puddle_spawn(&s, BT_PUDDLE_PETROL, s.px, s.py + BT_PLAYER_BODY_Y, 1);
            float r = 0.0f;
            bt_puddle_step(&s, &r);
            check(s.acid_in_puddle == 1 && s.petrol_in_puddle == 1 && s.petrol_malus == 1.0f,
                  "zone 2 puddles activate acid DOT and petrol malus");
            s.puddle_bonus_on = 1;
            s.hole_overflow = 1;
            s.pud_overflow = 1;
            s.all_last_wave_bosses_killed = 1;
            s.spawn_evo = 2;
            s.wave_elite_camp = 2;
            bt_generation_add_periodic_dig_sites(&s, 2, 3);
            bt_enemy_set_alive(&s, 0, 1);
            s.eevo[0] = BT_EVO_MUTANT;
            s.ecurse[0] = 1;
            s.e_acid_pud[0] = 0;
            s.pralive[0] = 1;
            s.pr_evo[0] = BT_EVO_MECA;
            if (s.pr_used < 1) s.pr_used = 1;
            float obs_tmp[OBS_SIZE], rew_tmp = 0.0f, term_tmp = 0.0f;
            for (int t = 0; t < 10; t++) bt_core_step(&s, t % 9, obs_tmp, &rew_tmp, &term_tmp);
        };

        auto assert_clean_zone0 = [&](BtState& s, const char* tag) {
            s.zone = 0;
            s.rng_ready = 0;
            s.seed = 424242ull;
            bt_core_reset(&s);

            std::memset(&fresh, 0, sizeof(fresh));
            bt_core_init_rng(&fresh, 424242ull, 0, 1, BT_CHARACTER_DEMON,
                             (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter"), 0u);
            fresh.particles_rng = 0;
            fresh.difficulty = 6;
            fresh.endless = 1;
            fresh.rng_ready = 0;
            bt_core_reset(&fresh);

            check(s.zone == 0, tag);
            check(s.hole_n == 0 && s.hole_layout == 0 && s.hole_overflow == 0,
                  "zone 0 reset clears hole_n, hole_layout, hole_overflow");
            check(s.valid_cells_n == (unsigned short)(BT_CELLS_X * BT_CELLS_Y),
                  "zone 0 reset restores full 768 valid sampling cells");
            check(s.phys.body_count == BT_MAX + 4, "zone 0 reset restores phys.body_count == BT_MAX + 4");
            int hole_bodies_clean = 1;
            for (int k = 0; k < BT_MAX_HOLES; k++) {
                if (s.hole_x[k] != 0.0f || s.hole_y[k] != 0.0f ||
                    s.phys.bodies[BT_MAX + 4 + k].active != 0 ||
                    s.phys.bodies[BT_MAX + 4 + k].shape != 0 ||
                    s.phys_pet.bodies[BT_PET_HOLE_BASE + k].active != 0) {
                    hole_bodies_clean = 0;
                }
            }
            check(hole_bodies_clean == 1, "zone 0 reset zeroes all hole coords and phys/pet hole bodies");
            int pud_clean = (s.pud_seq_next == 0u && s.pud_overflow == 0 &&
                             s.acid_dot_active == 0 && s.acid_in_puddle == 0 &&
                             s.petrol_in_puddle == 0 && s.petrol_malus == 0.0f &&
                             s.puddle_bonus_on == 0);
            for (int t = 0; t < 2; t++) {
                for (int k = 0; k < BT_PUDDLE_SLOTS; k++) {
                    if (s.pud_state[t][k] != 0 || s.pud_in[t][k] != 0 || s.pud_owner[t][k] != -1 ||
                        s.pud_x[t][k] != 0.0f || s.pud_y[t][k] != 0.0f || s.pud_seq[t][k] != 0u) {
                        pud_clean = 0;
                    }
                }
            }
            check(pud_clean == 1, "zone 0 reset clears all acid/petrol puddle state and flags");
            check(s.all_last_wave_bosses_killed == 0 && s.spawn_evo == 0 &&
                  s.wave_elite_camp == 0 && s.generation.dig_period_n == 0,
                  "zone 0 reset clears evolution, endless boss flag, and periodic dig sites");
            check(s.boss_kind[0] == fresh.boss_kind[0] && s.boss_kind[1] == fresh.boss_kind[1],
                  "zone 0 reset rebuilds zone 0 boss schedule identically to fresh init");
            int elites_match = 1;
            for (int e = 0; e < BT_ELITE_EVENTS; e++) {
                if (s.elite_wave[e] != fresh.elite_wave[e] ||
                    s.elite_type[e] != fresh.elite_type[e] ||
                    s.elite_kind[e] != fresh.elite_kind[e]) elites_match = 0;
            }
            check(elites_match == 1, "zone 0 reset rebuilds zone 0 elite schedule identically to fresh init");

            float o_dirty[OBS_SIZE], o_fresh[OBS_SIZE];
            bt_core_observe(&s, o_dirty);
            bt_core_observe(&fresh, o_fresh);
            check(std::memcmp(o_dirty, o_fresh, sizeof(o_dirty)) == 0,
                  "zone 0 reset observation is bit-exact with fresh zone 0 init");

            float rew_a = 0.0f, term_a = 0.0f, rew_b = 0.0f, term_b = 0.0f;
            int step_exact = 1;
            for (int t = 0; t < 60; t++) {
                bt_core_step(&s, (t % 8) + 1, o_dirty, &rew_a, &term_a);
                bt_core_step(&fresh, (t % 8) + 1, o_fresh, &rew_b, &term_b);
                if (std::memcmp(o_dirty, o_fresh, sizeof(o_dirty)) != 0 ||
                    std::memcmp(&rew_a, &rew_b, sizeof(float)) != 0 ||
                    term_a != term_b) {
                    step_exact = 0;
                    break;
                }
            }
            check(step_exact == 1, "60 post-reset steps on zone 0 stay bit-exact with fresh zone 0 init");
        };

        /* Cycle: 2 -> 0 -> 1 -> 2 -> 0 */
        pollute_zone2(dirty);
        assert_clean_zone0(dirty, "switch 2 -> 0 resets cleanly");

        dirty.zone = 1;
        bt_core_reset(&dirty);
        check(dirty.zone == 1 && dirty.hole_n == 0, "switch 0 -> 1 enters Abyss cleanly");
        float obs_z1[OBS_SIZE], rew_z1 = 0.0f, term_z1 = 0.0f;
        for (int t = 0; t < 40; t++) bt_core_step(&dirty, (t % 8) + 1, obs_z1, &rew_z1, &term_z1);

        pollute_zone2(dirty);
        assert_clean_zone0(dirty, "switch 2 -> 0 -> 1 -> 2 -> 0 resets cleanly");
    }

    printf("[8] zones config parsing, uniformity, rw_clamp_loss == 0, and fail-closed validation\n");
    {
        /* Default empty zones degrades to scalar zone and saves 0 env-state bytes. */
        Ini ini_def = {0};
        puf_ini_load_env_with_config(&ini_def, "brotato", "config/brotato_d6_endless.ini", 0, NULL);
        Dict* ek_def = puf_ini_section(&ini_def, "env", 0);
        init_env(&g_envs[0], 0, ek_def);
        check(g_envs[0].zones.dynamic == 0 && g_envs[0].zones.count == 1 && g_envs[0].state.zone == 0,
              "empty zones degrades to scalar zone=0");
        void* blob = NULL;
        check(puf_env_state_save(&g_envs[0], 1, &blob) == 0 && blob == NULL,
              "single-zone single-char saves 0 env-state bytes");
        puf_close(&g_envs[0]);
        puf_ini_free(&ini_def);

        /* Subset zones = 0,2 only samples {0, 2}. */
        Ini ini_sub = {0};
        char az[] = "--env.zones=0,2";
        char* avz[] = { az };
        puf_ini_load_env_with_config(&ini_sub, "brotato", NULL, 1, avz);
        Dict* ek_sub = puf_ini_section(&ini_sub, "env", 0);
        init_env(&g_envs[0], 0, ek_sub);
        check(g_envs[0].zones.dynamic == 1 && g_envs[0].zones.count == 2, "zones=0,2 enables dynamic sampling");
        int csub[BT_ZONES] = {0, 0, 0};
        csub[g_envs[0].state.zone]++;
        for (int k = 0; k < 59; k++) {
            puf_reset(&g_envs[0]);
            check(g_envs[0].state.zone == 0 || g_envs[0].state.zone == 2, "zones=0,2 never samples zone 1");
            csub[g_envs[0].state.zone]++;
        }
        check(csub[0] > 15 && csub[2] > 15 && csub[1] == 0, "zones=0,2 covers both 0 and 2 uniformly");
        puf_close(&g_envs[0]);
        puf_ini_free(&ini_sub);

        /* all74_allzones_v3: uniform 3-zone coverage + rw_clamp_loss == 0.0. */
        Ini ini_az = {0};
        puf_ini_load_env_with_config(&ini_az, "brotato", "config/brotato_d6_endless_all74_allzones_v3.ini", 0, NULL);
        Dict* ek_az = puf_ini_section(&ini_az, "env", 0);
        int zcounts[BT_ZONES] = {0, 0, 0};
        for (int i = 0; i < 6; i++) {
            init_env(&g_envs[i], i, ek_az);
            check(g_envs[i].zones.dynamic == 1 && g_envs[i].zones.count == 3,
                  "all74_allzones_v3 enables 3-zone dynamic sampling");
            zcounts[g_envs[i].state.zone]++;
        }
        for (int ep = 0; ep < 99; ep++) {
            for (int i = 0; i < 6; i++) {
                g_envs[i].state.hp = 0.0f;
                g_act_buf[i][0] = 0.0f;
                puf_step(&g_envs[i]);
                check(g_term_buf[i][0] == 1.0f, "all74_allzones_v3 terminal triggers auto-reset");
                check(g_envs[i].state.zone >= 0 && g_envs[i].state.zone < BT_ZONES,
                      "all74_allzones_v3 zone in range");
                zcounts[g_envs[i].state.zone]++;
            }
        }
        int total_draws = zcounts[0] + zcounts[1] + zcounts[2];
        check(total_draws == 600, "600 zone draws recorded");
        check(zcounts[0] >= 150 && zcounts[1] >= 150 && zcounts[2] >= 150,
              "zones=all covers zones 0, 1, 2 uniformly across 600 episodes");
        Dict extra = {0};
        puf_vec_log_extra(g_envs, 6, &extra);
        check_near((float)dict_get(&extra, "rw_clamp_loss"), 0.0f, 1e-6f,
                   "all74_allzones_v3 CPU rw_clamp_loss == 0.0");
        dict_clear(&extra);
        for (int i = 0; i < 6; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini_az);

        /* Invalid zones values must fail closed. */
        const char* bad_vals[] = { "3", "-1", "foo", "0,9", "0,,2" };
        for (size_t b = 0; b < sizeof(bad_vals) / sizeof(bad_vals[0]); b++) {
            char cmd[1024];
            std::snprintf(cmd, sizeof(cmd), "'%s' --try-invalid-zones '%s' >/dev/null 2>&1",
                          argv[0], bad_vals[b]);
            int rc = std::system(cmd);
            check(rc != 0, "invalid [env] zones fails closed");
        }
    }

    printf("[9] zones=all + snapshot_pool preserves snap.zone on restore\n");
    {
        Ini ini = {0};
        char a1[] = "--env.zones=all";
        char a2[] = "--env.snapshot_pool_size=8";
        char a3[] = "--env.snapshot_min_wave=1";
        char a4[] = "--env.snapshot_start_prob=1.0";
        char a5[] = "--env.snapshot_every_waves=1";
        char* av[] = { a1, a2, a3, a4, a5 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 5, av);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        init_env(&g_envs[0], 0, ek);
        init_env(&g_envs[1], 1, ek);

        /* Save one zone=2 snapshot into the shared CPU snapshot pool. */
        g_envs[0].state.zone = 2;
        bt_core_reset(&g_envs[0].state);
        g_envs[0].state.wave = 5;
        g_envs[0].state.phase = 1;
        bt_cpu_snap_save(g_envs[0].snap_pool, &g_envs[0].state);

        /* Reset env 1 repeatedly until its zone draw is != 2, verify restored snapshot keeps zone == 2. */
        int verified_preserve = 0;
        for (int k = 0; k < 20; k++) {
            BtZoneDraw probe = g_envs[1].zone_draw;
            int next_drawn = bt_zone_pick(&g_envs[1].zones, &probe);
            puf_reset(&g_envs[1]);
            check(g_envs[1].state.ep_from_snapshot == 1, "snapshot pool restores snapshot");
            check(g_envs[1].state.zone == 2, "restored snapshot preserves snap.zone == 2");
            if (next_drawn != 2) verified_preserve = 1;
        }
        check(verified_preserve == 1, "verified snap.zone == 2 preserved even when fresh draw != 2");

        puf_close(&g_envs[0]);
        puf_close(&g_envs[1]);
        puf_ini_free(&ini);
    }

    printf("[10] CPU env_state save/load: legacy v1 -> zones=all hot-start and exact v2 roundtrip\n");
    {
        /* Save v1 env_state from all74 + zone=0. */
        Ini ini_v1 = {0};
        puf_ini_load_env_with_config(&ini_v1, "brotato", "config/brotato_d6_endless_all74_v3.ini", 0, NULL);
        Dict* ek_v1 = puf_ini_section(&ini_v1, "env", 0);
        for (int i = 0; i < 4; i++) init_env(&g_envs[i], i, ek_v1);
        for (int i = 0; i < 4; i++) puf_reset(&g_envs[i]);
        void* v1_blob = NULL;
        size_t v1_bytes = puf_env_state_save(g_envs, 4, &v1_blob);
        BtEnvStateView v1_view;
        check(v1_bytes > 0 && bt_env_state_unpack(v1_blob, v1_bytes, &v1_view) == 1 &&
              v1_view.has_roster == 1 && v1_view.has_zones == 0,
              "single-zone all74 emits v1 blob without SEC_ZONES");
        BtRosterDraw saved_rdraw0 = g_envs[0].draw;
        for (int i = 0; i < 4; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini_v1);

        /* Hot-start v1 blob into all74 + zones=all: succeeds gracefully without error. */
        Ini ini_v2 = {0};
        puf_ini_load_env_with_config(&ini_v2, "brotato", "config/brotato_d6_endless_all74_allzones_v3.ini", 0, NULL);
        Dict* ek_v2 = puf_ini_section(&ini_v2, "env", 0);
        for (int i = 0; i < 4; i++) init_env(&g_envs[i], i, ek_v2);
        puf_env_state_load(g_envs, 4, v1_blob, v1_bytes);
        BtZoneDraw fresh_z0;
        bt_zone_seed(&fresh_z0, 0u);
        int want_z0 = bt_zone_pick(&g_envs[0].zones, &fresh_z0);
        check(g_envs[0].state.zone == want_z0,
              "loading legacy v1 .state into zones=all seeds deterministic zone stream");
        check(g_envs[0].draw.rng.state != saved_rdraw0.rng.state,
              "loading legacy v1 .state restores roster draws and executes post-load reset");
        free(v1_blob);

        /* Advance zone draws and save v2 blob with SEC_ROSTER | SEC_ZONES. */
        for (int k = 0; k < 5; k++) {
            for (int i = 0; i < 4; i++) puf_reset(&g_envs[i]);
        }
        BtZoneDraw expected_z[4];
        int next_zones[4];
        for (int i = 0; i < 4; i++) {
            expected_z[i] = g_envs[i].zone_draw;
            BtZoneDraw probe = expected_z[i];
            next_zones[i] = bt_zone_pick(&g_envs[i].zones, &probe);
        }
        void* v2_blob = NULL;
        size_t v2_bytes = puf_env_state_save(g_envs, 4, &v2_blob);
        BtEnvStateView v2_view;
        check(v2_bytes > 0 && bt_env_state_unpack(v2_blob, v2_bytes, &v2_view) == 1 &&
              v2_view.has_roster == 1 && v2_view.has_zones == 1,
              "all74 + zones=all emits v2 blob with SEC_ROSTER | SEC_ZONES");
        for (int i = 0; i < 4; i++) puf_close(&g_envs[i]);

        /* Restore v2 blob into fresh 6-env batch (cross-count 4 -> 6). */
        for (int i = 0; i < 6; i++) init_env(&g_envs[i], i, ek_v2);
        puf_env_state_load(g_envs, 6, v2_blob, v2_bytes);
        for (int i = 0; i < 4; i++) {
            check(g_envs[i].state.zone == next_zones[i],
                  "v2 resume restores exact zone sequence for saved envs");
        }
        for (int i = 4; i < 6; i++) {
            BtZoneDraw extra_z;
            bt_zone_seed(&extra_z, (unsigned int)i);
            int want_extra = bt_zone_pick(&g_envs[i].zones, &extra_z);
            check(g_envs[i].state.zone == want_extra,
                  "v2 cross-count resume deterministically seeds new envs");
        }
        free(v2_blob);
        for (int i = 0; i < 6; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini_v2);
    }

    printf("[11] multi-rank (_dp_rank) and seed_offset isolation plus cross-rank .state resume\n");
    {
        /* rank 0, seed_offset=0 baseline vs explicit seed_offset=0 must be bit-identical. */
        Ini ini_r0 = {0};
        puf_ini_load_env_with_config(&ini_r0, "brotato", "config/brotato_d6_endless_all74_allzones_v3.ini", 0, NULL);
        Dict* ek_r0 = puf_ini_section(&ini_r0, "env", 0);

        const int N = 6;
        struct CpuSample {
            unsigned short ch;
            unsigned short wpn;
            int zone;
            bt_u64 seed;
            bt_u64 snap_rng_state;
        };
        CpuSample r0_init[N];
        for (int i = 0; i < N; i++) {
            init_env(&g_envs[i], i, ek_r0);
            r0_init[i] = {
                g_envs[i].state.character,
                g_envs[i].state.starting_weapon,
                g_envs[i].state.zone,
                g_envs[i].state.seed,
                g_envs[i].snap_rng.state,
            };
        }
        /* Verify bit-exact equivalence against direct bt_roster_seed / bt_zone_seed baseline. */
        for (int i = 0; i < N; i++) {
            BtRosterDraw rd;
            bt_roster_seed(&rd, (unsigned int)i);
            int slot = bt_roster_slot(&g_envs[i].roster.config, &rd);
            BtZoneDraw zd;
            bt_zone_seed(&zd, (unsigned int)i);
            int z_want = bt_zone_pick(&g_envs[i].zones, &zd);
            bt_u64 want_seed = (i == 0) ? (bt_u64)1 : (bt_u64)i;
            check(r0_init[i].ch == g_envs[i].roster.config.chars[slot] &&
                  r0_init[i].zone == z_want &&
                  r0_init[i].seed == want_seed,
                  "dp_rank=0, seed_offset=0 matches legacy baseline bit-for-bit");
        }

        /* Make adaptive CDF strongly non-uniform on rank 0 and save .state blob. */
        BtCharStats inbox[BT_NCHARACTERS];
        std::memset(inbox, 0, sizeof(inbox));
        for (int c = 0; c < BT_NCHARACTERS; c++) {
            inbox[c].wave1_n = 10.0;
            inbox[c].waves = (c < 10) ? 160.0 : 12.0;
        }
        bt_roster_update(&g_envs[0].roster.config, &g_envs[0].roster_window, inbox);
        for (int i = 1; i < N; i++) g_envs[i].roster.config = g_envs[0].roster.config;
        bt_u64 saved_cdf[BT_NCHARACTERS];
        std::memcpy(saved_cdf, g_envs[0].roster.config.cdf, sizeof(saved_cdf));
        for (int i = 0; i < N; i++) puf_reset(&g_envs[i]);

        void* r0_blob = NULL;
        size_t r0_bytes = puf_env_state_save(g_envs, N, &r0_blob);
        check(r0_blob != NULL && r0_bytes > 0, "rank 0 saved non-empty v2 env_state blob");
        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);

        /* Rank 0 reload: baseline post-resume draws. */
        CpuSample r0_after[N];
        for (int i = 0; i < N; i++) init_env(&g_envs[i], i, ek_r0);
        puf_env_state_load(g_envs, N, r0_blob, r0_bytes);
        for (int i = 0; i < N; i++) {
            r0_after[i] = {
                g_envs[i].state.character,
                g_envs[i].state.starting_weapon,
                g_envs[i].state.zone,
                g_envs[i].state.seed,
                g_envs[i].snap_rng.state,
            };
        }
        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);

        /* Rank 1 (simulated env_setup: env->rng = rank*N + i and _dp_rank = 1). */
        Dict ek_r1 = {0};
        dict_copy(&ek_r1, ek_r0);
        dict_set(&ek_r1, "_dp_rank", 1.0);
        CpuSample r1_init[N];
        for (int i = 0; i < N; i++) {
            std::memset(&g_envs[i], 0, sizeof(g_envs[i]));
            g_envs[i].rng = (unsigned int)(N + i);
            g_envs[i].agents[0].observations = g_obs_buf[i];
            g_envs[i].agents[0].actions = g_act_buf[i];
            g_envs[i].agents[0].rewards = g_rew_buf[i];
            g_envs[i].agents[0].terminals = g_term_buf[i];
            g_envs[i].agents[0].action_mask = g_mask_buf[i];
            puf_init(&g_envs[i], &ek_r1);
            g_envs[i].agents[0].action_mask = g_mask_buf[i];
            r1_init[i] = {
                g_envs[i].state.character,
                g_envs[i].state.starting_weapon,
                g_envs[i].state.zone,
                g_envs[i].state.seed,
                g_envs[i].snap_rng.state,
            };
        }
        int init_seed_overlap = 0;
        int init_tuple_diff = 0;
        for (int i = 0; i < N; i++) {
            for (int j = 0; j < N; j++) {
                if (r1_init[i].seed == r0_init[j].seed) init_seed_overlap++;
            }
            if (r1_init[i].ch != r0_init[i].ch || r1_init[i].zone != r0_init[i].zone ||
                r1_init[i].seed != r0_init[i].seed || r1_init[i].snap_rng_state != r0_init[i].snap_rng_state) {
                init_tuple_diff++;
            }
        }
        check(init_seed_overlap == 0 && init_tuple_diff == N,
              "dp_rank=1 initial (seed, character, zone, snap_rng) has zero overlap with dp_rank=0");

        /* Rank 1 loads rank 0's .state blob: inherits exact adaptive cdf, diverges on draws! */
        puf_env_state_load(g_envs, N, r0_blob, r0_bytes);
        check(std::memcmp(saved_cdf, g_envs[0].roster.config.cdf, sizeof(saved_cdf)) == 0,
              "dp_rank=1 loading dp_rank=0 .state inherits byte-exact adaptive cdf");
        int post_seed_overlap = 0;
        int post_char_or_zone_diff = 0;
        for (int i = 0; i < N; i++) {
            for (int j = 0; j < N; j++) {
                if (g_envs[i].state.seed == r0_after[j].seed) post_seed_overlap++;
            }
            if (g_envs[i].state.character != r0_after[i].ch || g_envs[i].state.zone != r0_after[i].zone) {
                post_char_or_zone_diff++;
            }
        }
        check(post_seed_overlap == 0 && post_char_or_zone_diff > 0,
              "dp_rank=1 post-resume sampling stream diverges from dp_rank=0 with zero seed collision");
        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);
        dict_clear(&ek_r1);

        /* Explicit seed_offset > 0 on rank 0 isolates env seeds and sampling streams. */
        Ini ini_so = {0};
        char so_arg[] = "--env.seed_offset=50000";
        char* so_av[] = { so_arg };
        puf_ini_load_env_with_config(&ini_so, "brotato", "config/brotato_d6_endless_all74_allzones_v3.ini", 1, so_av);
        Dict* ek_so = puf_ini_section(&ini_so, "env", 0);
        int so_overlap = 0;
        for (int i = 0; i < N; i++) {
            init_env(&g_envs[i], i, ek_so);
            check(g_envs[i].state.seed == (bt_u64)(50000 + i),
                  "seed_offset=50000 shifts env initial seed to 50000 + i");
            for (int j = 0; j < N; j++) {
                if (g_envs[i].state.seed == r0_init[j].seed) so_overlap++;
            }
        }
        check(so_overlap == 0, "seed_offset=50000 has zero seed overlap with default seed_offset=0");
        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini_so);

        free(r0_blob);
        puf_ini_free(&ini_r0);
    }

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
