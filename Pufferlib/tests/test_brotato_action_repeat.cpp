/*
 * c++ -O2 -std=c++17 -ffp-contract=off -Wno-narrowing -I. -Isrc -Iocean/brotato -Itests/headless_raylib tests/test_brotato_action_repeat.cpp -lm
 */
#include <cassert>
#include <cstdio>
#include <cstring>
#include "ini.h"
#include "brotato.h"

struct Fixture {
    Env env;
    float obs[OBS_SIZE], action, reward, terminal;
    unsigned char mask[BT_ACTIONS];

    void start(int repeat) {
        memset(this, 0, sizeof(*this));
        env.rng = 17;
        Agent& agent = env.agents[0];
        agent.observations = obs;
        agent.actions = &action;
        agent.rewards = &reward;
        agent.terminals = &terminal;
        Ini ini = {};
        puf_ini_load_env_with_config(&ini, "brotato", "config/brotato_d6_endless_v2.ini", 0, nullptr);
        Dict* kwargs = puf_ini_section(&ini, "env", 0);
        assert(dict_get(kwargs, "action_repeat") == 1);
        dict_set(kwargs, "action_repeat", repeat);
        puf_init(&env, kwargs);
        puf_ini_free(&ini);
        env.state.wave_ovr = 2.0f;
        env.state.invulnerable = 1;
        agent.action_mask = mask;
        puf_reset(&env);
    }
};

static Fixture single, repeated;

static void compare_step(int action, int count) {
    single.action = repeated.action = (float)action;
    puf_step(&repeated.env);
    float sum = 0;
    for (int i = 0; i < count; i++) {
        puf_step(&single.env);
        sum += single.reward;
        if (single.terminal || single.env.state.phase != 0 || single.env.state.shop_go_pending) break;
    }
    assert(!memcmp(&single.env.state, &repeated.env.state, sizeof(BtState)));
    assert(!memcmp(single.obs, repeated.obs, sizeof(single.obs)));
    assert(!memcmp(single.mask, repeated.mask, sizeof(single.mask)));
    assert(!memcmp(&sum, &repeated.reward, sizeof(float)));
    assert(single.terminal == repeated.terminal);
}

int main() {
    for (int k = 1; k <= 3; k++) {
        single.start(1);
        repeated.start(k);
        int menus = 0, swaps = 0;
        for (int t = 0; t < 420; t++) {
            const BtState& s = single.env.state;
            int action = (t / 10) % 8 + 1;
            if (s.phase == 2) action = s.crate_kind == BT_SHOP_NONE ? 0 : BT_ACT_CRATE_TAKE;
            if (s.phase == 1) action = BT_ACT_SKIP;
            bool combat = !s.phase && !s.shop_go_pending;
            menus += !combat;
            swaps += s.shop_go_pending;
            compare_step(action, combat ? k : 1);
        }
        assert(menus && swaps);
        assert(repeated.env.steps.decisions == 420);
        assert(repeated.env.steps.frames == repeated.env.state.ticks);
        puf_clear_chars(&repeated.env, 1);
        single.env.state.hp = repeated.env.state.hp = 0;
        single.env.state.invulnerable = repeated.env.state.invulnerable = 0;
        compare_step(BT_ACT_HOLD, k);
        assert(repeated.terminal && repeated.env.state.ticks == 0);
        assert(repeated.env.steps.frames == 1);
        Dict out = {};
        puf_vec_log_extra(&repeated.env, 1, &out);
        assert(dict_get(&out, "episode_length_decisions") == 421);
        assert(dict_get(&out, "frames_per_decision") == 1);
        dict_clear(&out);
        puf_close(&single.env);
        puf_close(&repeated.env);
        printf("K=%d state, reward, terminal, mask, observation and counters PASS\n", k);
    }
}
