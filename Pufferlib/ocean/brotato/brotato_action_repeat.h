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

BT_HD static inline int bt_step_repeat(BtState* s, int action, float* obs,
        float* reward, float* terminal, int repeat) {
    int combat = s->phase == 0 && !s->shop_go_pending;
    int frames = 0;
    float sum = 0.0f;
    do {
        bt_core_step(s, action, obs, reward, terminal);
        if (!combat) return 0;
        frames++;
        sum = frames == 1 ? *reward : sum + *reward;
    } while (frames < repeat && !*terminal && s->phase == 0 && !s->shop_go_pending);
    if (frames > 1) *reward = sum;
    return frames;
}
