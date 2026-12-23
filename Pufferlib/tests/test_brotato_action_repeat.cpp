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
static BtState s_copy, r_copy;

static void neutralise_shaping_fields(BtState* st) {
    st->episode_return = 0.0f;
    st->ep_rew_shaping = 0.0f;
    st->log.episode_return = 0.0f;
    st->log.episode_return_snapshot = 0.0f;
    st->log.rew_shaping = 0.0f;
    st->log.rw_total = 0.0f;
    for (int i = 0; i < BT_RW_NTERMS; i++) st->log.rw[i] = 0.0f;
}

static void compare_step(int action, int count, int k, bool shaping_on) {
    single.action = repeated.action = (float)action;
    float p0[BT_RW_NTERMS], p1[BT_RW_NTERMS];
    bool combat = !repeated.env.state.phase && !repeated.env.state.shop_go_pending;
    float phi0 = shaping_on ? bt_reward_phi(&repeated.env.state, p0) : 0.0f;
    float base_sum = 0.0f;
    puf_step(&repeated.env);
    float sum = 0.0f;
    for (int i = 0; i < count; i++) {
        float sh_before = single.env.state.ep_rew_shaping;
        float sh_log_before = single.env.state.log.rew_shaping;
        puf_step(&single.env);
        float sh_delta = single.terminal
            ? (single.env.state.log.rew_shaping - sh_log_before) - sh_before
            : (single.env.state.ep_rew_shaping - sh_before);
        sum += single.reward;
        base_sum += (single.reward - sh_delta);
        if (single.terminal || single.env.state.phase != 0 || single.env.state.shop_go_pending) break;
    }
    if (!shaping_on || k <= 1) {
        assert(!memcmp(&single.env.state, &repeated.env.state, sizeof(BtState)));
        assert(!memcmp(&sum, &repeated.reward, sizeof(float)));
    } else {
        s_copy = single.env.state;
        r_copy = repeated.env.state;
        neutralise_shaping_fields(&s_copy);
        neutralise_shaping_fields(&r_copy);
        assert(!memcmp(&s_copy, &r_copy, sizeof(BtState)));
        if (!combat) {
            assert(!memcmp(&sum, &repeated.reward, sizeof(float)));
        } else {
            float phi1 = repeated.terminal ? 0.0f : bt_reward_phi(&repeated.env.state, p1);
            float want_r = base_sum + (repeated.env.state.rew.gamma * phi1 - phi0);
            assert(bt_fabsf(repeated.reward - want_r) <= 1e-4f * (1.0f + bt_fabsf(want_r)));
        }
    }
    assert(!memcmp(single.obs, repeated.obs, sizeof(single.obs)));
    assert(!memcmp(single.mask, repeated.mask, sizeof(single.mask)));
    assert(single.terminal == repeated.terminal);
}

static void run_case(int k, bool shaping_on) {
    single.start(1);
    repeated.start(k);
    if (!shaping_on) {
        single.env.state.rew.on = 0;
        repeated.env.state.rew.on = 0;
    }
    int menus = 0, swaps = 0;
    for (int t = 0; t < 420; t++) {
        const BtState& s = single.env.state;
        int action = (t / 10) % 8 + 1;
        if (s.phase == 2) action = s.crate_kind == BT_SHOP_NONE ? 0 : BT_ACT_CRATE_TAKE;
        if (s.phase == 1) action = BT_ACT_SKIP;
        bool combat = !s.phase && !s.shop_go_pending;
        menus += !combat;
        swaps += s.shop_go_pending;
        compare_step(action, combat ? k : 1, k, shaping_on);
    }
    assert(menus && swaps);
    assert(repeated.env.steps.decisions == 420);
    assert(repeated.env.steps.frames == repeated.env.state.ticks);
    puf_clear_chars(&repeated.env, 1);
    single.env.state.hp = repeated.env.state.hp = 0;
    single.env.state.invulnerable = repeated.env.state.invulnerable = 0;
    compare_step(BT_ACT_HOLD, k, k, shaping_on);
    assert(repeated.terminal && repeated.env.state.ticks == 0);
    assert(repeated.env.steps.frames == 1);
    Dict out = {};
    puf_vec_log_extra(&repeated.env, 1, &out);
    assert(dict_get(&out, "episode_length_decisions") == 421);
    assert(dict_get(&out, "frames_per_decision") == 1);
    dict_clear(&out);
    puf_close(&single.env);
    puf_close(&repeated.env);
}

int main() {
    for (int k = 1; k <= 3; k++) {
        run_case(k, false);
        run_case(k, true);
        printf("K=%d state, reward, terminal, mask, observation and counters PASS\n", k);
    }
}
