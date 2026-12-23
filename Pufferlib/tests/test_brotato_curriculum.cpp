/* tests/test_brotato_curriculum.cpp
 *
 * Integration tests for per-environment difficulty assignment, grouped
 * env/perf_d<k> logging, auto danger-level curriculum scheduling, and F8
 * curriculum state save/restore.
 *
 * Expected difficulty factors come directly from the recovered .tres literals
 * (never read from generated tables):
 *   items/difficulties/0/difficulty_0.tres:               danger_hp=1.0, danger_dmg=1.0, danger_speed=1.0, base_inflation=0.1
 *   items/difficulties/3/difficulty_3_effect_2.tres:9     danger_enemy_health = 12 -> 1.12f
 *   items/difficulties/3/difficulty_3_effect_3.tres:9     danger_enemy_damage = 12 -> 1.12f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_2.tres:9  danger_enemy_health = 60 -> 1.6f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_5.tres:9  danger_enemy_damage = 60 -> 1.6f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_6.tres:9  danger_enemy_speed = 10 -> 1.1f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_9.tres:9  inflation_modifier = 10 -> 0.11f
 *
 * Build and run:
 *     c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib -o build/test_brotato_curriculum tests/test_brotato_curriculum.cpp -lm
 *     ./build/test_brotato_curriculum
 */

#include <cmath>
#include <cstddef>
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

static Env g_envs[20];
static float g_obs[20][OBS_SIZE];
static float g_act[20][NUM_ATNS];
static float g_rew[20][1];
static float g_term[20][1];
static unsigned char g_mask[20][BT_ACTIONS];

static void bind_and_init(int idx, Dict* kwargs, unsigned int seed_idx) {
    std::memset(&g_envs[idx], 0, sizeof(Env));
    g_envs[idx].rng = seed_idx;
    g_envs[idx].agents[0].observations = g_obs[idx];
    g_envs[idx].agents[0].actions = g_act[idx];
    g_envs[idx].agents[0].rewards = g_rew[idx];
    g_envs[idx].agents[0].terminals = g_term[idx];
    g_envs[idx].agents[0].action_mask = g_mask[idx];
    puf_init(&g_envs[idx], kwargs);
    g_envs[idx].agents[0].action_mask = g_mask[idx];
}

static int step_one(int idx, int action) {
    g_act[idx][0] = (float)action;
    g_rew[idx][0] = 0.0f;
    g_term[idx][0] = 0.0f;
    puf_step(&g_envs[idx]);
    return g_term[idx][0] != 0.0f ? 1 : 0;
}

static std::string compare_state_fields(const BtState& a, const BtState& b) {
    const unsigned char* pa = (const unsigned char*)&a;
    const unsigned char* pb = (const unsigned char*)&b;
    for (size_t i = 0; i < BT_NFIELDS; i++) {
        const BtField& f = BT_FIELDS[i];
        if (std::memcmp(pa + f.off, pb + f.off, f.size) != 0) {
            return std::string(f.name);
        }
    }
    return std::string();
}

static int count_at_diff(const Env* envs, int n, int d) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        if ((int)envs[i].state.difficulty == d) c++;
    }
    return c;
}

static int count_target_diff(const Env* envs, int n, int d) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        int eff = (envs[i].state.pending_difficulty > 0)
            ? ((int)envs[i].state.pending_difficulty - 1)
            : (int)envs[i].state.difficulty;
        if (eff == d) c++;
    }
    return c;
}

int main(void) {
    std::setbuf(stdout, NULL);

    std::printf("[1] per-env difficulties roster assignment, reset persistence, and perf_d<k> logging\n");
    {
        Ini ini = {0};
        char a1[] = "--env.difficulties=0,3,6";
        char* argv[] = { a1 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 1, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        for (int i = 0; i < 6; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }

        check(g_envs[0].state.difficulty == 0, "env 0 -> danger 0");
        check(g_envs[1].state.difficulty == 3, "env 1 -> danger 3");
        check(g_envs[2].state.difficulty == 6, "env 2 -> danger 6");
        check(g_envs[3].state.difficulty == 0, "env 3 -> danger 0 (3 % 3)");
        check(g_envs[4].state.difficulty == 3, "env 4 -> danger 3 (4 % 3)");
        check(g_envs[5].state.difficulty == 6, "env 5 -> danger 6 (5 % 3)");

        /* Source-backed .tres factors after puf_reset. */
        check_near(g_envs[0].state.danger_hp, 1.0f, 1e-6f, "D0 danger_hp == 1.0");
        check_near(g_envs[0].state.danger_dmg, 1.0f, 1e-6f, "D0 danger_dmg == 1.0");
        check_near(g_envs[1].state.danger_hp, 1.12f, 1e-6f, "D3 danger_hp == 1.12 (difficulty_3_effect_2.tres:9)");
        check_near(g_envs[1].state.danger_dmg, 1.12f, 1e-6f, "D3 danger_dmg == 1.12 (difficulty_3_effect_3.tres:9)");
        check_near(g_envs[2].state.danger_hp, 1.6f, 1e-6f, "D6 danger_hp == 1.6 (difficulty_6_effect_2.tres:9)");
        check_near(g_envs[2].state.danger_dmg, 1.6f, 1e-6f, "D6 danger_dmg == 1.6 (difficulty_6_effect_5.tres:9)");
        check_near(g_envs[2].state.danger_speed, 1.1f, 1e-6f, "D6 danger_speed == 1.1 (difficulty_6_effect_6.tres:9)");
        check_near(g_envs[2].state.base_inflation, 0.11f, 1e-6f, "D6 base_inflation == 0.11 (difficulty_6_effect_9.tres:9)");
        check(g_envs[2].state.nm_bh_mask != 0u && g_envs[0].state.nm_bh_mask == 0u,
              "D6 schedules nightmare bullet hell while D0 does not");

        /* Reset preserves per-env assigned difficulty. */
        puf_reset(&g_envs[0]);
        puf_reset(&g_envs[1]);
        puf_reset(&g_envs[2]);
        check(g_envs[0].state.difficulty == 0 && g_envs[1].state.difficulty == 3 &&
              g_envs[2].state.difficulty == 6,
              "puf_reset preserves assigned per-env difficulties");

        /* Grouped perf_d<k> logging (wave-1 only; snapshot starts excluded). */
        g_envs[0].state.ep_start_wave = 1; g_envs[0].state.ep_from_snapshot = 0; g_envs[0].state.wave = 10;
        bt_core_add_log(&g_envs[0].state);
        g_envs[0].state.ep_start_wave = 9; g_envs[0].state.ep_from_snapshot = 1; g_envs[0].state.wave = 25;
        bt_core_add_log(&g_envs[0].state);
        g_envs[3].state.ep_start_wave = 1; g_envs[3].state.ep_from_snapshot = 0; g_envs[3].state.wave = 14;
        bt_core_add_log(&g_envs[3].state);
        g_envs[1].state.ep_start_wave = 1; g_envs[1].state.ep_from_snapshot = 0; g_envs[1].state.wave = 7;
        bt_core_add_log(&g_envs[1].state);
        g_envs[4].state.ep_start_wave = 1; g_envs[4].state.ep_from_snapshot = 0; g_envs[4].state.wave = 9;
        bt_core_add_log(&g_envs[4].state);
        g_envs[2].state.ep_start_wave = 1; g_envs[2].state.ep_from_snapshot = 0; g_envs[2].state.wave = 4;
        bt_core_add_log(&g_envs[2].state);

        Dict extra = {0};
        puf_vec_log_extra(g_envs, 6, &extra);
        check_near((float)dict_get(&extra, "perf_d0"), 12.0f, 1e-5f, "perf_d0 == (10+14)/2 (snapshot excluded)");
        check_near((float)dict_get(&extra, "perf_d3"), 8.0f, 1e-5f, "perf_d3 == (7+9)/2");
        check_near((float)dict_get(&extra, "perf_d6"), 4.0f, 1e-5f, "perf_d6 == 4.0");
        check(dict_find(&extra, "perf_d1") == NULL && dict_find(&extra, "perf_d2") == NULL &&
              dict_find(&extra, "perf_d4") == NULL && dict_find(&extra, "perf_d5") == NULL,
              "unplayed difficulties emit no perf_d<k> entry");
        check(dict_find(&extra, "curriculum_difficulty") == NULL,
              "curriculum=off omits curriculum_difficulty");
        dict_clear(&extra);

        for (int i = 0; i < 6; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini);
    }

    std::printf("[2] difficulties=all and disabled curriculum/single-difficulty bit-exact parity\n");
    {
        Ini ini_all = {0};
        char a1[] = "--env.difficulties=all";
        char* argv_all[] = { a1 };
        puf_ini_load_env_with_config(&ini_all, "brotato", NULL, 1, argv_all);
        Dict* ek_all = puf_ini_section(&ini_all, "env", 0);
        for (int i = 0; i < BT_NDIFFICULTIES; i++) {
            bind_and_init(i, ek_all, (unsigned int)i);
            check(g_envs[i].state.difficulty == (unsigned char)i, "difficulties=all maps env i -> i");
            puf_close(&g_envs[i]);
        }
        puf_ini_free(&ini_all);

        /* Off mode (default config/brotato_d6_endless.ini: difficulty=6, difficulties="", curriculum=off)
         * must be bit-for-bit identical to direct bt_core_step over 400 steps. */
        Ini ini_off = {0};
        puf_ini_load_env_with_config(&ini_off, "brotato", "config/brotato_d6_endless.ini", 0, NULL);
        Dict* ek_off = puf_ini_section(&ini_off, "env", 0);
        bind_and_init(0, ek_off, 13u);
        bind_and_init(1, ek_off, 13u);
        puf_reset(&g_envs[0]);
        bt_core_reset(&g_envs[1].state);
        bt_core_observe(&g_envs[1].state, g_obs[1]);
        check(g_envs[0].curr_active == 0 && g_envs[0].state.difficulty == 6 &&
              g_envs[0].state.pending_difficulty == 0,
              "curriculum=off keeps single difficulty=6 and pending_difficulty=0");

        void* saved_blob = NULL;
        check(puf_env_state_save(&g_envs[0], 1, &saved_blob) == 0 && saved_blob == NULL,
              "curriculum=off saves 0 env-state bytes");

        int same_obs = 1, same_rew = 1, same_term = 1;
        for (int t = 0; t < 400; t++) {
            int act = t % BT_ACTIONS;
            if (t % 64 == 0) puf_on_step(&g_envs[0], 1, (long)t);
            step_one(0, act);
            bt_core_step(&g_envs[1].state, act, g_obs[1], &g_rew[1][0], &g_term[1][0]);
            if (std::memcmp(g_obs[0], g_obs[1], sizeof(g_obs[0])) != 0) same_obs = 0;
            if (std::memcmp(&g_rew[0][0], &g_rew[1][0], sizeof(float)) != 0) same_rew = 0;
            if (std::memcmp(&g_term[0][0], &g_term[1][0], sizeof(float)) != 0) same_term = 0;
        }
        check(same_obs && same_rew && same_term,
              "curriculum=off obs/reward/terminal are bit-exact with bare bt_core_step");
        std::string diff = compare_state_fields(g_envs[0].state, g_envs[1].state);
        check(diff.empty(), "curriculum=off full BtState is bit-exact with bare bt_core_step");
        if (!diff.empty()) std::printf("    first diff field: %s\n", diff.c_str());

        puf_close(&g_envs[0]);
        puf_close(&g_envs[1]);
        puf_ini_free(&ini_off);
    }

    std::printf("[3] auto curriculum: start/keep_top, wave-1 gating, thresholds, deferred reset, progression to D6\n");
    {
        Ini ini = {0};
        char a1[] = "--env.curriculum=auto";
        char a2[] = "--env.curriculum_start=0";
        char a3[] = "--env.curriculum_promote_wave=8";
        char a4[] = "--env.curriculum_keep_top=0.2";
        char a5[] = "--env.curriculum_promote_frac=0.5";
        char a6[] = "--env.curriculum_window=4";
        char* argv[] = { a1, a2, a3, a4, a5, a6 };
        puf_ini_load_env_with_config(&ini, "brotato", "config/brotato_d6_endless.ini", 6, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        const int N = 10; /* n_top = 2 (envs 8, 9 pinned at D6), n_trainable = 8 (envs 0..7 at D0) */
        for (int i = 0; i < N; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        /* First step-hook initializes keep_top tail immediately on fresh envs. */
        puf_on_step(g_envs, N, 0);
        check(count_at_diff(g_envs, N, 0) == 8 && count_at_diff(g_envs, N, 6) == 2,
              "initial auto layout: 8 envs at D0, 2 tail envs (20%) pinned at D6");
        check(g_envs[8].state.difficulty == 6 && g_envs[9].state.difficulty == 6 &&
              std::fabs(g_envs[8].state.danger_hp - 1.6f) < 1e-6f &&
              std::fabs(g_envs[0].state.danger_hp - 1.0f) < 1e-6f,
              "tail pinned envs immediately reset to D6 factors while trainable envs keep D0");

        /* Snapshot starts and start_wave > 1 must NOT trigger promotion even with wave=20. */
        for (int i = 0; i < 6; i++) {
            g_envs[i].state.ep_start_wave = 5;
            g_envs[i].state.ep_from_snapshot = 1;
            g_envs[i].state.wave = 20;
            bt_core_add_log(&g_envs[i].state);
        }
        puf_on_step(g_envs, N, 100);
        check(count_target_diff(g_envs, N, 0) == 8,
              "snapshot episodes never trigger curriculum promotion");

        /* Below window (3 wave-1 episodes < window=4) must NOT trigger promotion. */
        for (int i = 0; i < 3; i++) {
            g_envs[i].state.ep_start_wave = 1;
            g_envs[i].state.ep_from_snapshot = 0;
            g_envs[i].state.wave = 8;
            bt_core_add_log(&g_envs[i].state);
        }
        puf_on_step(g_envs, N, 200);
        check(count_target_diff(g_envs, N, 0) == 8,
              "fewer than curriculum_window wave-1 episodes do not promote");

        /* Mean == 8.0 (not strictly > promote_wave=8.0) must NOT promote. */
        g_envs[3].state.ep_start_wave = 1;
        g_envs[3].state.ep_from_snapshot = 0;
        g_envs[3].state.wave = 8;
        bt_core_add_log(&g_envs[3].state); /* now 4 episodes, exact mean == 8.0 <= 8.0 */
        puf_on_step(g_envs, N, 300);
        check(count_target_diff(g_envs, N, 0) == 8,
              "wave-1 mean <= promote_wave does not promote");

        /* Feed 4 wave-1 episodes at wave=10 -> recent mean > 8.0 -> promote 50% of 8 = 4 envs (0..3) from D0 -> D1. */
        for (int i = 0; i < 4; i++) {
            g_envs[i].state.ep_start_wave = 1;
            g_envs[i].state.ep_from_snapshot = 0;
            g_envs[i].state.wave = 10;
            bt_core_add_log(&g_envs[i].state);
        }
        puf_on_step(g_envs, N, 400);
        /* Current episodes keep D0 until reset; pending_difficulty holds D1+1 on envs 0..3. */
        check(count_at_diff(g_envs, N, 0) == 8 && count_target_diff(g_envs, N, 1) == 4 &&
              count_target_diff(g_envs, N, 0) == 4 && count_target_diff(g_envs, N, 6) == 2,
              "first promotion marks 4 trainable envs (0..3) pending D1 while keeping current episode D0");
        check(g_envs[0].state.pending_difficulty == 2 && g_envs[3].state.pending_difficulty == 2 &&
              g_envs[4].state.pending_difficulty == 0,
              "pending_difficulty == target + 1 on promoted slice only");

        /* Resetting applies pending_difficulty cleanly and updates game factors. */
        for (int i = 0; i < N; i++) puf_reset(&g_envs[i]);
        check(count_at_diff(g_envs, N, 1) == 4 && count_at_diff(g_envs, N, 0) == 4 &&
              count_at_diff(g_envs, N, 6) == 2,
              "puf_reset applies pending D1 to envs 0..3; envs 8..9 stay D6");

        /* Simultaneous trigger at BOTH D0 and D1 must promote descending (no env jumps D0 -> D2 in one step). */
        for (int i = 0; i < 4; i++) {
            g_envs[i].state.ep_start_wave = 1; g_envs[i].state.ep_from_snapshot = 0; g_envs[i].state.wave = 11;
            bt_core_add_log(&g_envs[i].state); /* D1 envs */
            g_envs[4 + i].state.ep_start_wave = 1; g_envs[4 + i].state.ep_from_snapshot = 0; g_envs[4 + i].state.wave = 11;
            bt_core_add_log(&g_envs[4 + i].state); /* D0 envs */
        }
        puf_on_step(g_envs, N, 500);
        for (int i = 0; i < N; i++) puf_reset(&g_envs[i]);
        check(count_at_diff(g_envs, N, 2) == 4 && count_at_diff(g_envs, N, 1) == 4 &&
              count_at_diff(g_envs, N, 0) == 0 && count_at_diff(g_envs, N, 6) == 2,
              "descending evaluation promotes D1->D2 and D0->D1 without any env double-jumping");

        /* Drive remaining levels all the way to D6 and verify ceiling at 6. */
        for (int round = 0; round < 20; round++) {
            for (int i = 0; i < N; i++) {
                g_envs[i].state.ep_start_wave = 1;
                g_envs[i].state.ep_from_snapshot = 0;
                g_envs[i].state.wave = 12;
                bt_core_add_log(&g_envs[i].state);
            }
            puf_on_step(g_envs, N, 600 + round * 100);
            for (int i = 0; i < N; i++) puf_reset(&g_envs[i]);
        }
        check(count_at_diff(g_envs, N, 6) == N, "all environments eventually reach Danger 6 and stop at 6");
        for (int i = 0; i < N; i++) {
            check(g_envs[i].state.difficulty == 6 && g_envs[i].state.pending_difficulty == 0,
                  "no environment exceeds Danger 6");
        }

        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini);
    }

    std::printf("[4] real puf_step + periodic vec_log clear preserves every wave-1 episode for curriculum\n");
    {
        Ini ini = {0};
        char a1[] = "--env.curriculum=auto";
        char a2[] = "--env.curriculum_start=0";
        char a3[] = "--env.curriculum_promote_wave=0.5";
        char a4[] = "--env.curriculum_keep_top=0.25";
        char a5[] = "--env.curriculum_promote_frac=0.5";
        char a6[] = "--env.curriculum_window=2";
        char* argv[] = { a1, a2, a3, a4, a5, a6 };
        puf_ini_load_env_with_config(&ini, "brotato", "config/brotato_d6_endless.ini", 6, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        const int N = 4; /* 3 trainable at D0, 1 pinned at D6 */
        for (int i = 0; i < N; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        puf_on_step(g_envs, N, 0);
        check(count_at_diff(g_envs, N, 0) == 3 && count_at_diff(g_envs, N, 6) == 1,
              "live step test starts with 3 envs at D0 and 1 at D6");

        /* Force 2 real wave-1 episode deaths through puf_step, clearing envs[i].log
         * (simulating vec_log(..., clear=1)) BEFORE puf_on_step runs. */
        int finished = 0;
        for (int i = 0; i < 2; i++) {
            g_envs[i].state.hp = 0.0f;
            for (int t = 0; t < 200; t++) {
                if (step_one(i, BT_ACT_HOLD)) {
                    finished++;
                    break;
                }
            }
        }
        check(finished == 2, "2 real episodes completed via puf_step");
        /* Simulate vec_log clearing all Log structs before next rollout's puf_on_step. */
        Dict log_out = {0};
        puf_vec_log_extra(g_envs, N, &log_out);
        check(dict_find(&log_out, "perf_d0") != NULL &&
              dict_find(&log_out, "curriculum_difficulty") != NULL,
              "vec_log_extra emits perf_d0 and curriculum_difficulty before clear");
        dict_clear(&log_out);
        for (int i = 0; i < N; i++) std::memset(&g_envs[i].log, 0, sizeof(Log));

        /* puf_on_step must STILL see the 2 wave-1 episodes via curr_inbox and promote 2 envs (ceil(0.5*3)=2). */
        puf_on_step(g_envs, N, 128);
        check(count_target_diff(g_envs, N, 1) == 2 && count_target_diff(g_envs, N, 0) == 1 &&
              count_target_diff(g_envs, N, 6) == 1,
              "episodes survived vec_log clear and promoted 2 envs from D0 -> D1");

        /* Step env 0 until auto-reset completes -> difficulty must switch to D1 automatically. */
        g_envs[0].state.hp = 0.0f;
        int switched = 0;
        for (int t = 0; t < 200; t++) {
            if (step_one(0, BT_ACT_HOLD)) {
                switched = (g_envs[0].state.difficulty == 1 && g_envs[0].state.pending_difficulty == 0);
                break;
            }
        }
        check(switched == 1, "auto-reset inside puf_step applied pending_difficulty to D1");

        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);
        puf_ini_free(&ini);
    }

    std::printf("[5] F8 curriculum state serialize/deserialize (same count and cross-agent-count)\n");
    {
        Ini ini = {0};
        char a1[] = "--env.curriculum=auto";
        char a2[] = "--env.curriculum_start=0";
        char a3[] = "--env.curriculum_promote_wave=8";
        char a4[] = "--env.curriculum_keep_top=0.2";
        char a5[] = "--env.curriculum_promote_frac=0.5";
        char a6[] = "--env.curriculum_window=4";
        char* argv[] = { a1, a2, a3, a4, a5, a6 };
        puf_ini_load_env_with_config(&ini, "brotato", "config/brotato_d6_endless.ini", 6, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        const int N1 = 10;
        for (int i = 0; i < N1; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        puf_on_step(g_envs, N1, 0);
        /* Trigger one promotion (envs 0..3 -> D1) and accumulate 2 partial episodes on D0. */
        for (int i = 0; i < 4; i++) {
            g_envs[i].state.ep_start_wave = 1; g_envs[i].state.ep_from_snapshot = 0; g_envs[i].state.wave = 10;
            bt_core_add_log(&g_envs[i].state);
        }
        puf_on_step(g_envs, N1, 100);
        for (int i = 0; i < N1; i++) puf_reset(&g_envs[i]);
        for (int i = 4; i < 6; i++) {
            g_envs[i].state.ep_start_wave = 1; g_envs[i].state.ep_from_snapshot = 0; g_envs[i].state.wave = 9;
            bt_core_add_log(&g_envs[i].state);
        }
        puf_on_step(g_envs, N1, 200);

        void* blob = NULL;
        size_t blob_bytes = puf_env_state_save(g_envs, N1, &blob);
        check(blob != NULL && blob_bytes == sizeof(BtEnvStateBlobHeader) + sizeof(BtCurriculumBlobHeader) + (size_t)N1,
              "puf_env_state_save produces exact compound curriculum blob size");
        void* legacy_blob = NULL;
        size_t legacy_bytes = bt_curriculum_serialize(&g_cpu_curr.state, &legacy_blob);
        unsigned int legacy_magic = 0u;
        if (legacy_blob != NULL && legacy_bytes >= sizeof(unsigned int)) {
            std::memcpy(&legacy_magic, legacy_blob, sizeof(legacy_magic));
        }
        check(legacy_blob != NULL && legacy_magic == BT_CURRICULUM_BLOB_MAGIC,
              "bt_curriculum_serialize produces legacy BT_CURRICULUM_BLOB_MAGIC payload");
        unsigned long long saved_promos = g_cpu_curr.state.total_promotions;
        unsigned long long saved_ep_d0 = g_cpu_curr.state.ep_since_promote[0];
        double saved_eff_perf_d0 = g_cpu_curr.state.eff_perf[0];
        for (int i = 0; i < N1; i++) puf_close(&g_envs[i]);

        /* Restore into fresh N1=10 batch: exact per-env difficulty and rolling counters must match. */
        for (int i = 0; i < N1; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        puf_env_state_load(g_envs, N1, blob, blob_bytes);
        check(count_at_diff(g_envs, N1, 1) == 4 && count_at_diff(g_envs, N1, 0) == 4 &&
              count_at_diff(g_envs, N1, 6) == 2,
              "same-count resume restores exact per-env difficulties (4 D1, 4 D0, 2 D6)");
        check(g_envs[0].state.difficulty == 1 && g_envs[4].state.difficulty == 0 &&
              g_envs[9].state.difficulty == 6,
              "same-count resume restores exact env index difficulty assignment");
        check(g_cpu_curr.state.total_promotions == saved_promos &&
              g_cpu_curr.state.ep_since_promote[0] == saved_ep_d0 &&
              std::fabs(g_cpu_curr.state.eff_perf[0] - saved_eff_perf_d0) < 1e-9,
              "same-count resume restores rolling window counters and total_promotions");
        /* Only 2 more wave-1 episodes on D0 (2 + 2 == window 4) should immediately promote the remaining D0 slice! */
        for (int i = 4; i < 6; i++) {
            g_envs[i].state.ep_start_wave = 1; g_envs[i].state.ep_from_snapshot = 0; g_envs[i].state.wave = 11;
            bt_core_add_log(&g_envs[i].state);
        }
        puf_on_step(g_envs, N1, 300);
        check(count_target_diff(g_envs, N1, 1) == 8 && count_target_diff(g_envs, N1, 0) == 0,
              "resumed rolling counter continues seamlessly across resume boundary");
        for (int i = 0; i < N1; i++) puf_close(&g_envs[i]);

        /* Cross-agent-count resume: N1=10 (4 D1, 4 D0, 2 D6) -> N2=20 (8 D1, 8 D0, 4 D6). */
        const int N2 = 20;
        for (int i = 0; i < N2; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        puf_env_state_load(g_envs, N2, blob, blob_bytes);
        check(count_at_diff(g_envs, N2, 1) == 8 && count_at_diff(g_envs, N2, 0) == 8 &&
              count_at_diff(g_envs, N2, 6) == 4,
              "cross-agent-count resume (10->20) preserves exact proportional difficulty distribution");
        for (int i = 0; i < N2; i++) puf_close(&g_envs[i]);

        /* Legacy bare BT_CURRICULUM_BLOB_MAGIC payload backward compatibility. */
        for (int i = 0; i < N1; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        puf_env_state_load(g_envs, N1, legacy_blob, legacy_bytes);
        check(count_at_diff(g_envs, N1, 1) == 4 && count_at_diff(g_envs, N1, 0) == 4 &&
              count_at_diff(g_envs, N1, 6) == 2,
              "legacy BT_CURRICULUM_BLOB_MAGIC blob restores exact per-env difficulties");
        for (int i = 0; i < N1; i++) puf_close(&g_envs[i]);

        std::free(legacy_blob);
        std::free(blob);
        puf_ini_free(&ini);
    }

    std::printf("[6] multi-difficulty snapshot pool isolation (D0 snapshot never loaded into D6 env)\n");
    {
        Ini ini = {0};
        char a1[] = "--env.difficulties=0,6";
        char a2[] = "--env.snapshot_pool_size=4";
        char a3[] = "--env.snapshot_min_wave=2";
        char a4[] = "--env.snapshot_start_prob=1.0";
        char a5[] = "--env.snapshot_every_waves=1";
        char a6[] = "--env.invulnerable=1";
        char* argv[] = { a1, a2, a3, a4, a5, a6 };
        puf_ini_load_env_with_config(&ini, "brotato", NULL, 6, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);
        bind_and_init(0, ek, 0u); /* D0 */
        bind_and_init(1, ek, 1u); /* D6 */
        g_envs[0].state.wave_ovr = 0.2f;
        g_envs[1].state.wave_ovr = 0.2f;
        puf_reset(&g_envs[0]);
        puf_reset(&g_envs[1]);

        /* Advance D0 env 0 to wave 2 shop so pool holds a D0 Demon snapshot. */
        int reached = 0;
        for (int t = 0; t < 1000; t++) {
            BtState* s = &g_envs[0].state;
            if (s->phase == 1 && s->wave == 2 && !s->shop_go_pending) { reached = 1; break; }
            int act = BT_ACT_HOLD;
            if (s->phase == 2) act = (s->crate_kind != BT_SHOP_NONE) ? BT_ACT_CRATE_TAKE : 0;
            else if (s->phase == 1) act = BT_ACT_SKIP;
            step_one(0, act);
        }
        check(reached == 1 && g_envs[0].snap_pool->count == 1, "D0 env saved 1 snapshot");
        puf_reset(&g_envs[1]);
        check(g_envs[1].state.difficulty == 6 && g_envs[1].state.ep_from_snapshot == 0 &&
              g_envs[1].state.wave == 1,
              "D6 env skips D0-only snapshot pool and starts fresh at wave 1");

        puf_close(&g_envs[0]);
        puf_close(&g_envs[1]);
        puf_ini_free(&ini);
    }

    std::printf("[7] CPU all-74 adaptive roster state serialize/deserialize and compatibility guards\n");
    {
        Ini ini = {0};
        char a1[] = "--env.characters=all";
        char a2[] = "--env.starting_weapons=auto";
        char a3[] = "--env.roster_weighting=adaptive";
        char a4[] = "--env.roster_interval=2";
        char a5[] = "--env.roster_window=4";
        char* argv[] = { a1, a2, a3, a4, a5 };
        puf_ini_load_env_with_config(&ini, "brotato", "config/brotato_d6_endless.ini", 5, argv);
        Dict* ek = puf_ini_section(&ini, "env", 0);

        const int N = 4;
        for (int i = 0; i < N; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        g_envs[0].roster.inbox[0].wave1_n = 10.0;
        g_envs[0].roster.inbox[0].waves = 180.0;
        g_envs[1].roster.inbox[1].wave1_n = 10.0;
        g_envs[1].roster.inbox[1].waves = 10.0;
        puf_on_step(g_envs, N, 128);
        puf_on_step(g_envs, N, 256); /* triggers bt_roster_update */
        g_envs[0].roster.inbox[2].wave1_n = 3.0;
        g_envs[0].roster.inbox[2].waves = 15.0;
        puf_on_step(g_envs, N, 384); /* epochs -> 1, inbox still unflushed */

        bt_u64 saved_cdf[BT_NCHARACTERS];
        std::memcpy(saved_cdf, g_envs[0].roster.config.cdf, sizeof(saved_cdf));
        void* rblob = NULL;
        size_t rbytes = puf_env_state_save(g_envs, N, &rblob);
        check(rblob != NULL && rbytes > sizeof(BtEnvStateBlobHeader),
              "CPU all74 adaptive puf_env_state_save emits non-empty compound blob");
        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);

        for (int i = 0; i < N; i++) {
            bind_and_init(i, ek, (unsigned int)i);
            puf_reset(&g_envs[i]);
        }
        puf_env_state_load(g_envs, N, rblob, rbytes);
        check(std::memcmp(g_envs[0].roster.config.cdf, saved_cdf, sizeof(saved_cdf)) == 0,
              "CPU all74 adaptive resume restores exact non-uniform cdf");
        check(g_envs[0].roster_window.epochs == 1 && g_envs[0].roster_window.next == 1 &&
              g_envs[0].roster_window.history != NULL,
              "CPU all74 adaptive resume restores window epochs/next/history");
        check_near((float)g_envs[0].roster.inbox[2].waves, 15.0f, 1e-6f,
                   "CPU all74 adaptive resume restores unflushed inbox");

        /* Incompatible character roster must be rejected without modifying cdf. */
        BtEnvRoster mismatch_cfg = g_envs[0].roster.config;
        mismatch_cfg.count = 2;
        BtRosterWindow mismatch_win = {0, 0, NULL};
        BtCharStats mismatch_inbox[BT_NCHARACTERS] = {};
        BtRosterDraw mismatch_draws[N];
        BtEnvStateView view = {};
        check(bt_env_state_unpack(rblob, rbytes, &view) == 1 && view.has_roster == 1,
              "bt_env_state_unpack locates roster section");
        check(bt_roster_deserialize(&mismatch_cfg, &mismatch_win, mismatch_inbox,
                                    mismatch_draws, N, view.roster_buf, view.roster_bytes) == 0,
              "bt_roster_deserialize rejects mismatched roster count");

        for (int i = 0; i < N; i++) puf_close(&g_envs[i]);
        std::free(rblob);
        puf_ini_free(&ini);
    }

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
