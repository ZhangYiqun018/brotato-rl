/* tests/test_brotato_d6_config.cpp
 *
 * Integration test verifying config/brotato_d6_endless.ini through the exact
 * ini + brotato.h puf_init / puf_reset path used by ./puffer_brotato train.
 *
 * Expected Danger 6 values come directly from the recovered .tres literals
 * (never read from generated tables):
 *   items/difficulties/6-Nightmare/difficulty_6.tres:24           value = 6
 *   items/difficulties/6-Nightmare/difficulty_6_effect_1.tres:16  key = "effect_elites"
 *   items/difficulties/6-Nightmare/difficulty_6_effect_2.tres:7,9 key = "danger_enemy_health", value = 60  -> factor 1.6f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_3.tres:16  key = "effect_more_elites" (3 elite/horde events)
 *   items/difficulties/6-Nightmare/difficulty_6_effect_4.tres:7,9 key = "double_boss", value = 1
 *   items/difficulties/6-Nightmare/difficulty_6_effect_5.tres:7,9 key = "danger_enemy_damage", value = 60  -> factor 1.6f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_6.tres:7,9 key = "danger_enemy_speed", value = 10   -> factor 1.1f
 *   items/difficulties/6-Nightmare/difficulty_6_effect_7.tres:7,9 key = "bullet_hell_event", value = 1
 *   items/difficulties/6-Nightmare/difficulty_6_effect_8.tres:7,9 key = "fog_of_war_event", value = 1
 *   items/difficulties/6-Nightmare/difficulty_6_effect_9.tres:7,9 key = "inflation_modifier", value = 10   -> base_inflation 0.11f
 *
 * Build and run:
 *     c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib -o build/test_brotato_d6_config tests/test_brotato_d6_config.cpp -lm
 *     ./build/test_brotato_d6_config
 */

#include <cmath>
#include <cstdio>
#include <cstring>

#include "ini.h"
#include "brotato.h"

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

static Env g_env;
static float g_obs[OBS_SIZE];
static float g_act[NUM_ATNS];
static float g_rew[1];
static float g_term[1];
static unsigned char g_mask[BT_ACTIONS];

static void init_and_reset_from_ini(const char* overlay_path, int argc, char** argv) {
    std::memset(&g_env, 0, sizeof(g_env));
    g_env.rng = 17u;
    g_env.agents[0].observations = g_obs;
    g_env.agents[0].actions = g_act;
    g_env.agents[0].rewards = g_rew;
    g_env.agents[0].terminals = g_term;
    g_env.agents[0].action_mask = g_mask;

    Ini ini = {0};
    puf_ini_load_env_with_config(&ini, "brotato", overlay_path, argc, argv);
    puf_init(&g_env, puf_ini_section(&ini, "env", 0));
    g_env.agents[0].action_mask = g_mask;
    puf_reset(&g_env);
    puf_ini_free(&ini);
}

static int count_scheduled_elites(const BtState* s) {
    int n = 0;
    for (int i = 0; i < 3; i++) {
        if (s->elite_wave[i] > 0) {
            n++;
        }
    }
    return n;
}

int main(void) {
    std::setbuf(stdout, NULL);

    init_and_reset_from_ini("config/brotato_d6_endless.ini", 0, NULL);
    const BtState* d6 = &g_env.state;
    check(d6->difficulty == 6, "d6 overlay sets state.difficulty == 6 (difficulty_6.tres:24)");
    check(d6->endless == 1, "d6 overlay sets state.endless == 1");
    check(d6->zone == 0, "d6 overlay defaults to zone 0");
    check_near(d6->danger_hp, 1.6f, 1e-6f, "d6 danger_enemy_health +60% -> danger_hp 1.6 (difficulty_6_effect_2.tres:9)");
    check_near(d6->danger_dmg, 1.6f, 1e-6f, "d6 danger_enemy_damage +60% -> danger_dmg 1.6 (difficulty_6_effect_5.tres:9)");
    check_near(d6->danger_speed, 1.1f, 1e-6f, "d6 danger_enemy_speed +10% -> danger_speed 1.1 (difficulty_6_effect_6.tres:9)");
    check_near(d6->base_inflation, 0.11f, 1e-6f, "d6 inflation_modifier +10% -> base_inflation 0.11 (difficulty_6_effect_9.tres:9)");
    check(count_scheduled_elites(d6) == 3, "d6 schedules 3 elite/horde events (difficulty_6_effect_1.tres:16 + effect_3.tres:16)");
    check(d6->boss_kind[0] != d6->boss_kind[1], "d6 double_boss schedules two distinct bosses (difficulty_6_effect_4.tres:9)");
    check(d6->nm_bh_mask != 0u, "d6 bullet_hell_event schedules bullet-hell waves (difficulty_6_effect_7.tres:9)");
    check(d6->nm_fog_mask != 0u, "d6 fog_of_war_event schedules fog-of-war waves (difficulty_6_effect_8.tres:9)");

    // Contrast against Danger 5 default config/brotato.ini.
    init_and_reset_from_ini(NULL, 0, NULL);
    const BtState* d5 = &g_env.state;
    check(d5->difficulty == 5, "default config/brotato.ini sets state.difficulty == 5");
    check_near(d5->danger_hp, 1.4f, 1e-6f, "d5 danger_hp == 1.4");
    check_near(d5->danger_dmg, 1.4f, 1e-6f, "d5 danger_dmg == 1.4");
    check_near(d5->danger_speed, 1.0f, 1e-6f, "d5 danger_speed == 1.0");
    check_near(d5->base_inflation, 0.1f, 1e-6f, "d5 base_inflation == 0.1");
    check(d5->nm_bh_mask == 0u, "d5 does not schedule bullet_hell_event");
    check(d5->nm_fog_mask == 0u, "d5 does not schedule fog_of_war_event");

    // Verify Danger 6 + Jungle (--env.zone=2) via CLI override path.
    char arg_zone[] = "--env.zone=2";
    char* argv_zone[] = { arg_zone };
    init_and_reset_from_ini("config/brotato_d6_endless.ini", 1, argv_zone);
    check(g_env.state.difficulty == 6 && g_env.state.zone == 2,
          "d6 overlay + --env.zone=2 initializes Danger 6 Jungle");
    check_near(g_env.state.danger_hp, 1.6f, 1e-6f, "d6 jungle keeps danger_hp 1.6");

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
