#pragma once

typedef struct BtStepStats {
    int episode_decisions;
    int completed_decisions;
    int decisions;
    int frames;
    float episode_clamp_sum;
    int episode_clamp_cnt;
    float completed_clamp_loss;
    float completed_clamp_frac;
} BtStepStats;

BT_HD static inline void bt_reset_step_episode(BtStepStats* stats) {
    stats->episode_decisions = 0;
    stats->episode_clamp_sum = 0.0f;
    stats->episode_clamp_cnt = 0;
}

BT_HD static inline void bt_record_step(BtStepStats* stats, int frames, float reward, float terminal) {
    stats->decisions++;
    stats->frames += frames;
    stats->episode_decisions++;
    float ar = bt_fabsf(reward);
    if (ar > 1.0f) {
        stats->episode_clamp_sum += (ar - 1.0f);
        stats->episode_clamp_cnt++;
    }
    if (terminal) {
        stats->completed_decisions += stats->episode_decisions;
        stats->completed_clamp_loss += stats->episode_clamp_sum;
        stats->completed_clamp_frac += stats->episode_decisions > 0
            ? (float)stats->episode_clamp_cnt / (float)stats->episode_decisions : 0.0f;
        bt_reset_step_episode(stats);
    }
}

#if defined(__CUDACC__)
__attribute__((noinline))
#endif
BT_HD static void bt_step_repeat_finish(BtState* s, float* obs, float* reward,
        float sum, const float* rw_p0, unsigned char outer_defer_reset,
        float base_pos0, float base_death0) {
    s->defer_step_shaping = 0;
    s->defer_reset = outer_defer_reset;
    if (s->rew.dmg_norm && s->rew.dmg < 0.0f) {
        float pos_delta = (s->ep_rew_kill + s->ep_rew_gold + s->ep_rew_wave) - base_pos0;
        if (s->won && s->rew.wave_drip_max <= 0.0f) pos_delta += s->rew.win;
        float death_delta = s->ep_rew_death - base_death0;
        float raw_dmg_r = sum - pos_delta - death_delta;
        if (raw_dmg_r < s->rew.dmg) {
            float excess = s->rew.dmg - raw_dmg_r;
            sum += excess;
            s->episode_return += excess;
        }
    }
    float step_extra = 0.0f;
    if (!s->done || !bt_player_dead(s)) {
        float drip = bt_reward_drip_wave(s);
        if (drip != 0.0f) step_extra += drip;
    }
    step_extra += bt_reward_shaping(s, rw_p0, s->done);
    sum += step_extra;
    s->episode_return += step_extra;
    *reward = sum;
    if (s->done) {
        bt_core_add_log(s);
        if (!outer_defer_reset) {
            bt_core_reset(s);
            bt_core_observe(s, obs);
        }
    }
}

BT_HD static inline int bt_step_repeat(BtState* s, int action, float* obs,
        float* reward, float* terminal, int repeat) {
    int combat = s->phase == 0 && !s->shop_go_pending;
    int defer = combat && repeat > 1;
    /* 保持 bt_core_step 单一调用点，避免 nvcc 重复内联放大 step kernel 局部栈。 */
    float rw_p0[BT_RW_NTERMS];
    unsigned char outer_defer_reset = 0;
    float base_pos0 = 0.0f;
    float base_death0 = 0.0f;
    if (defer) {
        BT_SERIAL({
            (void)bt_reward_phi(s, rw_p0);
            outer_defer_reset = s->defer_reset;
            s->defer_step_shaping = 1;
            s->defer_reset = 1;
            base_pos0 = s->ep_rew_kill + s->ep_rew_gold + s->ep_rew_wave;
            base_death0 = s->ep_rew_death;
        });
    }
    int frames = 0;
    float sum = 0.0f;
    do {
        bt_core_step(s, action, obs, reward, terminal);
        if (!combat) return 0;
        frames++;
        sum = frames == 1 ? *reward : sum + *reward;
    } while (frames < repeat && !*terminal && s->phase == 0 && !s->shop_go_pending);
    if (!defer) {
        if (frames > 1) *reward = sum;
        return frames;
    }
    BT_SERIAL(bt_step_repeat_finish(s, obs, reward, sum, rw_p0, outer_defer_reset, base_pos0, base_death0););
    return frames;
}
