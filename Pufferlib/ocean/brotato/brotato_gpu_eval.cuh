/* Batched GPU policy evaluation engine for Brotato checkpoints.
 *
 * Uses dedicated bt_eval_init_kernel and bt_eval_step_kernel so training
 * kernels (bt_gpu_init_kernel / bt_gpu_step_kernel) stay untouched. Runs an
 * FP32 forward pass matching ocean/brotato/policy/brotato_enc_cpu.h +
 * src/puffercpu.c regardless of trainer precision.
 */
#pragma once

#include <cuda_runtime.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define BT_EVAL_MAX_ACTIONS 64
#define BT_EVAL_MASKED_LOGIT (-1.0e4f)
#define BT_EVAL_CHECK_STRIDE 64

typedef struct BtEvalEpisodeOut {
    int done;
    int truncated;
    int wave_end;
    int endless_wave;
    int waves_reached;
    int won;
    int kills;
    int ticks;
    int steps;
    int core_steps;
    int snap_wave;
    int snap_level;
    float snap_hp;
    float snap_materials;
    float episode_return;
} BtEvalEpisodeOut;

typedef struct BtGpuEvalTask {
    int task_index;
    unsigned short character_index;
    unsigned short weapon_index;
    bt_u64 seed;
} BtGpuEvalTask;

typedef struct BtGpuEvalConfig {
    const char* ckpt_path;
    int hidden_size;
    int num_layers;
    int actions;
    int action_mode;   /* 0 = argmax, 1 = sample */
    int danger;        /* 0..6 */
    int endless;       /* 0 or 1 */
    int zone;          /* 0..2 */
    int shop_steps;
    int shop_action_budget;
    unsigned char shop_lock_toggle_cap;
    int action_repeat;
    int audio_rng;
    int particles_rng;
    int unlock_all;
    int max_steps;
    int batch_size;
    float masked_logit;
} BtGpuEvalConfig;

static inline long bt_gpu_eval_expected_floats(int hidden, int layers, int actions) {
    long emb_floats = ((long)BT_ENC_CHAR_ROWS + (long)BT_ENC_WPN_ROWS +
                       (long)BT_ENC_ITEM_ROWS + (long)BT_ENC_ENEMY_ROWS) *
                      (long)BT_ENC_EMB_D;
    return (long)hidden * (long)BT_ENC_PACKED_D
         + emb_floats
         + (long)(actions + 1) * (long)hidden
         + (long)layers * 3L * (long)hidden * (long)hidden;
}

__global__ void bt_eval_pack_obs_f32_kernel(
        float* __restrict__ packed,
        const float* __restrict__ obs,
        const float* __restrict__ char_emb,
        const float* __restrict__ wpn_emb,
        const float* __restrict__ item_emb,
        const float* __restrict__ enemy_emb,
        const unsigned char* __restrict__ done,
        int B) {
    int b = blockIdx.x;
    if (b >= B || (done != NULL && done[b] != 0)) return;
    const float* row = obs + (long)b * BT_OBS_SIZE;
    float* dst = packed + (long)b * BT_ENC_PACKED_D;

    for (int i = threadIdx.x; i < BT_ENC_CONT_D; i += blockDim.x) {
        dst[i] = row[BT_ENC_CONT_MAP[i]];
    }

    for (int i = threadIdx.x; i < BT_ENC_EMB_TOTAL; i += blockDim.x) {
        int slot = i / BT_ENC_EMB_D;
        int d = i - slot * BT_ENC_EMB_D;
        float val = 0.0f;
        if (slot == 0) {
            int code = bt_enc_decode_single(row[BT_ENC_CHAR_IDX], BT_NCHARACTERS);
            if (code > 0) val = char_emb[code * BT_ENC_EMB_D + d];
        } else if (slot < 1 + BT_WEAPON_SLOTS) {
            int w = slot - 1;
            int code = bt_enc_decode_split(
                row[BT_ENC_WPN_BASE + w * BT_ENC_WPN_STRIDE],
                row[BT_ENC_HI_WPN_BASE + w],
                BT_NWEAPONS);
            if (code > 0) val = wpn_emb[code * BT_ENC_EMB_D + d];
        } else if (slot < 1 + BT_WEAPON_SLOTS + 4) {
            int s = slot - (1 + BT_WEAPON_SLOTS);
            int kind = (int)floorf(row[BT_ENC_SHOP_BASE + s * BT_ENC_SHOP_STRIDE] + 0.5f);
            float vlo = row[BT_ENC_SHOP_BASE + s * BT_ENC_SHOP_STRIDE + 1];
            float vhi = row[BT_ENC_HI_SHOP_BASE + s];
            if (kind == BT_SHOP_ITEM) {
                int code = bt_enc_decode_split(vlo, vhi, BT_NITEMS);
                if (code > 0) val = item_emb[code * BT_ENC_EMB_D + d];
            } else if (kind == BT_SHOP_WEAPON) {
                int code = bt_enc_decode_split(vlo, vhi, BT_NWEAPONS);
                if (code > 0) val = wpn_emb[code * BT_ENC_EMB_D + d];
            }
        } else if (slot == 1 + BT_WEAPON_SLOTS + 4) {
            int kind = (int)floorf(row[BT_ENC_CRATE_KIND] + 0.5f);
            float vlo = row[BT_ENC_CRATE_ID];
            float vhi = row[BT_ENC_HI_CRATE_IDX];
            if (kind == BT_SHOP_ITEM) {
                int code = bt_enc_decode_split(vlo, vhi, BT_NITEMS);
                if (code > 0) val = item_emb[code * BT_ENC_EMB_D + d];
            } else if (kind == BT_SHOP_WEAPON) {
                int code = bt_enc_decode_split(vlo, vhi, BT_NWEAPONS);
                if (code > 0) val = wpn_emb[code * BT_ENC_EMB_D + d];
            }
        } else {
            int e = slot - (1 + BT_WEAPON_SLOTS + 4 + 1);
            int code = bt_enc_decode_single(row[BT_ENC_ENKIND_BASE + e], BT_NKINDS);
            if (code > 0) val = enemy_emb[code * BT_ENC_EMB_D + d];
        }
        dst[BT_ENC_CONT_D + i] = val;
    }

    for (int i = BT_ENC_PACKED_RAW + threadIdx.x; i < BT_ENC_PACKED_D; i += blockDim.x) {
        dst[i] = 0.0f;
    }
}

/* Sequential accumulation with --fmad=false reproduces src/puffercpu.c _linear
 * compiled with -ffp-contract=off bit-for-bit. */
__global__ void bt_eval_linear_f32_kernel(
        const float* __restrict__ x,
        const float* __restrict__ w,
        float* __restrict__ y,
        const unsigned char* __restrict__ done,
        int B, int in_dim, int out_dim) {
    long tid = (long)blockIdx.x * (long)blockDim.x + (long)threadIdx.x;
    long total = (long)B * (long)out_dim;
    if (tid >= total) return;
    int b = (int)(tid / out_dim);
    if (done != NULL && done[b] != 0) return;
    int o = (int)(tid - (long)b * out_dim);
    const float* rx = x + (long)b * in_dim;
    const float* rw = w + (long)o * in_dim;
    float sum = 0.0f;
    for (int i = 0; i < in_dim; i++) {
        sum += rx[i] * rw[i];
    }
    y[tid] = sum;
}

static __device__ __forceinline__ float bt_eval_sigmoid_f32(float x) {
    return 1.0f / (1.0f + expf(-x));
}

/* Matches src/puffercpu.c:499-510 mingru gate and highway update. */
__global__ void bt_eval_mingru_gate_f32_kernel(
        const float* __restrict__ combined,
        const float* __restrict__ x_in,
        float* __restrict__ state_l,
        float* __restrict__ out,
        const unsigned char* __restrict__ done,
        int B, int H) {
    long tid = (long)blockIdx.x * (long)blockDim.x + (long)threadIdx.x;
    long total = (long)B * (long)H;
    if (tid >= total) return;
    int b = (int)(tid / H);
    if (done != NULL && done[b] != 0) return;
    int h = (int)(tid - (long)b * H);
    const float* cb = combined + (long)b * (3 * H);
    float hidden_v = cb[h];
    float gate = cb[H + h];
    float hw = cb[2 * H + h];
    float s = state_l[tid];
    float gate_s = bt_eval_sigmoid_f32(gate);
    float h_tilde = (hidden_v >= 0.0f) ? (hidden_v + 0.5f) : bt_eval_sigmoid_f32(hidden_v);
    float mingru_out = s + gate_s * (h_tilde - s);
    float hw_s = bt_eval_sigmoid_f32(hw);
    out[tid] = hw_s * mingru_out + (1.0f - hw_s) * x_in[tid];
    state_l[tid] = mingru_out;
}

static __device__ __forceinline__ unsigned int bt_eval_xorshift32(unsigned int* state) {
    unsigned int x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

__global__ void bt_eval_seed_samplers_kernel(
        unsigned int* __restrict__ rng_states,
        const bt_u64* __restrict__ seeds,
        int B) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= B) return;
    unsigned int s = (unsigned int)((seeds[i] + 0x9E3779B9ull) & 0xFFFFFFFFull);
    if (s == 0u) s = 1u;
    bt_eval_xorshift32(&s);
    bt_eval_xorshift32(&s);
    rng_states[i] = s;
}

/* Matches ocean/brotato/bridge/eval_game.py bt_policy_act / bt_policy_sample. */
__global__ void bt_eval_select_action_f32_kernel(
        const float* __restrict__ dec_out,
        const unsigned char* __restrict__ masks,
        const unsigned char* __restrict__ done,
        unsigned int* __restrict__ rng_states,
        float* __restrict__ actions_out,
        int B, int A, int action_mode, float masked_logit) {
    int b = blockIdx.x * blockDim.x + threadIdx.x;
    if (b >= B || (done != NULL && done[b] != 0)) return;
    const float* row = dec_out + (long)b * (A + 1);
    const unsigned char* mask = masks ? (masks + (long)b * A) : NULL;

    if (action_mode == 0) {
        int best = 0;
        float best_logit = 0.0f;
        for (int a = 0; a < A; a++) {
            float logit = (mask && !mask[a]) ? masked_logit : row[a];
            if (a == 0 || logit > best_logit) {
                best = a;
                best_logit = logit;
            }
        }
        actions_out[b] = (float)best;
        return;
    }

    double probs[BT_EVAL_MAX_ACTIONS];
    double best = (mask && !mask[0]) ? (double)masked_logit : (double)row[0];
    for (int a = 1; a < A; a++) {
        double logit = (mask && !mask[a]) ? (double)masked_logit : (double)row[a];
        if (logit > best) best = logit;
    }
    double total = 0.0;
    for (int a = 0; a < A; a++) {
        double logit = (mask && !mask[a]) ? (double)masked_logit : (double)row[a];
        double p = exp(logit - best);
        probs[a] = p;
        total += p;
    }
    unsigned int rng = rng_states[b];
    double u = ((double)bt_eval_xorshift32(&rng) / 4294967296.0) * total;
    rng_states[b] = rng;
    double acc = 0.0;
    int chosen = A - 1;
    for (int a = 0; a < A; a++) {
        acc += probs[a];
        if (u < acc) {
            chosen = a;
            break;
        }
    }
    actions_out[b] = (float)chosen;
}

__global__ void bt_eval_count_active_kernel(
        const unsigned char* __restrict__ done,
        int B,
        int* __restrict__ active_count) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= B) return;
    if (done[i] == 0) atomicAdd(active_count, 1);
}

__global__ void bt_eval_init_kernel(
        Env* __restrict__ envs, int num_envs,
        int zone, int shop_steps, int shop_action_budget, unsigned char shop_lock_toggle_cap,
        int audio_rng, int particles_rng,
        struct BtReward rew_cfg, obs_t* __restrict__ observations,
        float* __restrict__ rewards, float* __restrict__ terminals,
        int endless, int unlock_all,
        const unsigned char* __restrict__ diffs,
        const unsigned short* __restrict__ chars,
        const unsigned short* __restrict__ weapons,
        const bt_u64* __restrict__ seeds,
        unsigned char* __restrict__ masks, int mask_size) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= num_envs) return;
    unsigned short character = chars[i];
    unsigned short starting_weapon = weapons[i];
    unsigned char difficulty = diffs[i];
    Env* e = &envs[i];
    e->rng = (unsigned int)i;
    e->tag = 0;
    e->boundary_reached = 0;
    e->num_agents = 1;
    e->curr_seen_fn = 0.0f;
    e->curr_seen_fp = 0.0f;
    e->agents[0].observations = NULL;
    e->agents[0].actions = NULL;
    e->agents[0].rewards = NULL;
    e->agents[0].terminals = NULL;
    e->agents[0].action_mask = NULL;
    e->agents[0].policy = 0;
    if (e->rng == 0) e->rng = 1u + (unsigned int)e->tag;
    bt_core_init_rng(&e->state, seeds[i], zone, shop_steps, character, starting_weapon,
                     (unsigned char)(audio_rng ? 1 : 0));
    e->state.particles_rng = (unsigned char)(particles_rng ? 1 : 0);
    e->state.shop_action_budget = shop_action_budget;
    e->state.shop_lock_toggle_cap = shop_lock_toggle_cap;
    e->state.invulnerable = 0;
    e->state.rew = rew_cfg;
    e->state.start_wave = (unsigned short)1;
    e->state.endless = (unsigned char)(endless ? 1 : 0);
    e->state.pending_difficulty = 0;
    e->state.lock_default_items = (unsigned char)(unlock_all ? 0 : 1);
    if (difficulty != e->state.difficulty) {
        e->state.difficulty = difficulty;
        e->state.rng_ready = 0;
        bt_core_reset(&e->state);
    } else {
        bt_reward_anchor_reset(&e->state);
    }
    if (observations) bt_core_observe(&e->state, observations + (long)i * OBS_SIZE);
    if (rewards) rewards[i] = 0.0f;
    if (terminals) terminals[i] = 0.0f;
    if (masks) bt_gpu_write_mask(&e->state, masks + (long)i * mask_size, mask_size);
    bt_gpu_cap_latch(&e->state, i);
}

__global__ void bt_eval_step_kernel(
        Env* __restrict__ envs,
        const float* __restrict__ actions,
        obs_t* __restrict__ observations,
        float* __restrict__ rewards,
        float* __restrict__ terminals,
        unsigned char* __restrict__ masks,
        int mask_size, int count,
        unsigned char* __restrict__ eval_done,
        BtEvalEpisodeOut* __restrict__ eval_out, int repeat, int max_steps) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= count) return;
    if (eval_done[i] != 0) return;
    float action = actions[(long)i * NUM_ATNS];
    rewards[i] = 0.0f;
    terminals[i] = 0.0f;
    int snap_w = (int)envs[i].state.wave;
    int snap_lvl = (int)envs[i].state.level;
    float snap_hp = envs[i].state.hp;
    float snap_mat = envs[i].state.materials;
    int snap_endless = envs[i].state.endless ? 1 : 0;
    if (snap_w > eval_out[i].waves_reached) {
        eval_out[i].waves_reached = snap_w;
    }
    // Pass global pointers rather than &local to avoid ptxas uniform-register clobbering.
    int remaining = max_steps - eval_out[i].core_steps;
    int frames = bt_step_repeat(&envs[i].state, (int)action,
        observations + (long)i * OBS_SIZE, rewards + i, terminals + i,
        repeat < remaining ? repeat : remaining);
    eval_out[i].core_steps += frames > 0 ? frames : 1;
    eval_out[i].steps += 1;
    if (terminals[i] != 0.0f) {
        int wave_end = (int)(envs[i].state.log.perf + 0.5f);
        int wave_max = (int)(envs[i].state.log.endless_wave + 0.5f);
        int wr = eval_out[i].waves_reached;
        if (wave_end > wr) wr = wave_end;
        if (wave_max > wr) wr = wave_max;
        int won = snap_endless ? (wave_end > BT_WAVES)
                               : (wave_end >= BT_WAVES && snap_hp > 0.0f);
        eval_out[i].done = 1;
        eval_out[i].truncated = 0;
        eval_out[i].wave_end = wave_end;
        eval_out[i].endless_wave = wave_max;
        eval_out[i].waves_reached = wr;
        eval_out[i].won = won;
        eval_out[i].kills = (int)(envs[i].state.log.score + 0.5f);
        eval_out[i].ticks = (int)(envs[i].state.log.episode_length + 0.5f);
        eval_out[i].snap_wave = snap_w;
        eval_out[i].snap_level = snap_lvl;
        eval_out[i].snap_hp = snap_hp;
        eval_out[i].snap_materials = snap_mat;
        eval_out[i].episode_return = envs[i].state.log.episode_return;
        eval_done[i] = 1;
    } else {
        if (eval_out[i].core_steps == max_steps) eval_done[i] = 2;
        int cur_w = (int)envs[i].state.wave;
        if (cur_w > eval_out[i].waves_reached) {
            eval_out[i].waves_reached = cur_w;
        }
    }
    if (masks) bt_gpu_write_mask(&envs[i].state, masks + (long)i * mask_size, mask_size);
    bt_gpu_cap_latch(&envs[i].state, i);
}

static int bt_eval_step_block(int n) {
    int device = 0, sms = 0, blocks = 0;
    bt_gpu_check(cudaGetDevice(&device), "eval step device");
    bt_gpu_check(cudaDeviceGetAttribute(&sms, cudaDevAttrMultiProcessorCount, device), "eval step SM count");
    bt_gpu_check(cudaOccupancyMaxActiveBlocksPerMultiprocessor(&blocks, bt_eval_step_kernel, 32, 0),
                 "eval step occupancy");
    int capacity = sms * blocks;
    if (n <= 3 * capacity) return 3;
    if (n <= 4 * capacity) return 4;
    if (n <= 8 * capacity) return 8;
    if (n <= 16 * capacity) return 16;
    return 32;
}

__global__ void bt_eval_finalize_truncated_kernel(
        const Env* __restrict__ envs,
        const unsigned char* __restrict__ done,
        BtEvalEpisodeOut* __restrict__ out,
        int B) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= B) return;
    if (done[i] == 1) return;
    const BtState* s = &envs[i].state;
    int w = (int)s->wave;
    int ew = (int)s->endless_max_wave;
    int wr = out[i].waves_reached;
    if (w > wr) wr = w;
    if (ew > wr) wr = ew;
    out[i].done = 1;
    out[i].truncated = 1;
    out[i].wave_end = w;
    out[i].endless_wave = ew;
    out[i].waves_reached = wr;
    out[i].won = 0;
    out[i].kills = (int)s->kills;
    out[i].ticks = (int)s->ticks;
    out[i].snap_wave = w;
    out[i].snap_level = (int)s->level;
    out[i].snap_hp = s->hp;
    out[i].snap_materials = s->materials;
    out[i].episode_return = s->episode_return;
}

typedef struct BtGpuEvalWeights {
    float* all_d;
    float* proj_w;
    float* char_emb;
    float* wpn_emb;
    float* item_emb;
    float* enemy_emb;
    float* dec_w;
    float** mingru_w;
    int hidden;
    int layers;
    int actions;
} BtGpuEvalWeights;

static void bt_gpu_eval_weights_free(BtGpuEvalWeights* w) {
    if (!w) return;
    if (w->all_d) cudaFree(w->all_d);
    free(w->mingru_w);
    memset(w, 0, sizeof(*w));
}

static int bt_gpu_eval_weights_load(
        const char* ckpt_path, int hidden, int layers, int actions,
        BtGpuEvalWeights* out) {
    memset(out, 0, sizeof(*out));
    if (!ckpt_path || !ckpt_path[0]) {
        fprintf(stderr, "brotato_gpu_eval: checkpoint path is empty\n");
        return 0;
    }
    if (hidden <= 0 || layers <= 0 || actions != BT_ACTIONS || actions > BT_EVAL_MAX_ACTIONS) {
        fprintf(stderr, "brotato_gpu_eval: invalid layout hidden=%d layers=%d actions=%d (expected actions=%d)\n",
                hidden, layers, actions, (int)BT_ACTIONS);
        return 0;
    }
    long expected = bt_gpu_eval_expected_floats(hidden, layers, actions);
    long expected_bytes = expected * (long)sizeof(float);

    struct stat st;
    if (stat(ckpt_path, &st) != 0) {
        fprintf(stderr, "brotato_gpu_eval: cannot stat checkpoint %s\n", ckpt_path);
        return 0;
    }
    if ((long)st.st_size != expected_bytes) {
        fprintf(stderr,
                "brotato_gpu_eval: checkpoint size mismatch for %s: expected %ld bytes (%ld float32 for obs=%d hidden=%d layers=%d actions=%d), got %ld bytes\n",
                ckpt_path, expected_bytes, expected, (int)BT_OBS_SIZE, hidden, layers, actions, (long)st.st_size);
        return 0;
    }

    FILE* fp = fopen(ckpt_path, "rb");
    if (!fp) {
        fprintf(stderr, "brotato_gpu_eval: cannot open checkpoint %s\n", ckpt_path);
        return 0;
    }
    float* host_buf = (float*)malloc((size_t)expected_bytes);
    if (!host_buf) {
        fclose(fp);
        fprintf(stderr, "brotato_gpu_eval: out of host memory for %ld bytes\n", expected_bytes);
        return 0;
    }
    size_t nread = fread(host_buf, sizeof(float), (size_t)expected, fp);
    fclose(fp);
    if ((long)nread != expected) {
        free(host_buf);
        fprintf(stderr, "brotato_gpu_eval: short read from %s (%zu / %ld floats)\n", ckpt_path, nread, expected);
        return 0;
    }

    bt_gpu_check(cudaMalloc((void**)&out->all_d, (size_t)expected_bytes), "eval weights alloc");
    bt_gpu_check(cudaMemcpy(out->all_d, host_buf, (size_t)expected_bytes, cudaMemcpyHostToDevice),
                 "eval weights H2D");
    free(host_buf);

    out->mingru_w = (float**)calloc((size_t)layers, sizeof(float*));
    if (!out->mingru_w) {
        bt_gpu_eval_weights_free(out);
        fprintf(stderr, "brotato_gpu_eval: out of memory for mingru_w pointers\n");
        return 0;
    }

    /* Registration order matches weights_create: encoder -> decoder -> mingru. */
    float* p = out->all_d;
    out->proj_w = p;    p += (long)hidden * (long)BT_ENC_PACKED_D;
    out->char_emb = p;  p += (long)BT_ENC_CHAR_ROWS * (long)BT_ENC_EMB_D;
    out->wpn_emb = p;   p += (long)BT_ENC_WPN_ROWS * (long)BT_ENC_EMB_D;
    out->item_emb = p;  p += (long)BT_ENC_ITEM_ROWS * (long)BT_ENC_EMB_D;
    out->enemy_emb = p; p += (long)BT_ENC_ENEMY_ROWS * (long)BT_ENC_EMB_D;
    out->dec_w = p;     p += (long)(actions + 1) * (long)hidden;
    for (int l = 0; l < layers; l++) {
        out->mingru_w[l] = p;
        p += 3L * (long)hidden * (long)hidden;
    }
    if ((long)(p - out->all_d) != expected) {
        bt_gpu_eval_weights_free(out);
        fprintf(stderr, "brotato_gpu_eval: internal weight slice offset mismatch\n");
        return 0;
    }
    out->hidden = hidden;
    out->layers = layers;
    out->actions = actions;
    return 1;
}

static inline double bt_gpu_eval_wall_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static struct BtReward bt_gpu_eval_default_reward(void) {
    struct BtReward rew;
    memset(&rew, 0, sizeof(rew));
    rew.gamma = 0.99f;
    rew.wave = R_WAVE;
    rew.scale = 1.0f;
    rew.decay_mult = 1.0f;
    rew.kill = R_KILL;
    rew.herd = R_HERD;
    rew.dmg = R_DMG;
    rew.regen = R_REGEN;
    rew.win = R_WIN;
    rew.death = R_DEATH;
    rew.buy = R_BUY;
    rew.upgrade = R_UPGRADE;
    rew.dodge = R_DODGE;
    rew.decay_steps = (bt_u64)0;
    for (int k = 0; k < BT_RW_NPIVOT; k++) rew.pivot_family[k] = 0xFFFFu;
    rew.guide_char = (unsigned short)BT_RW_GUIDE_ALL;
    rew.late_wave = BT_WAVES;
    rew.on = 0;
    return rew;
}

static int bt_gpu_eval_run_tasks(
        const BtGpuEvalConfig* cfg,
        const BtGpuEvalTask* tasks,
        int num_tasks,
        BtEvalEpisodeOut* out_results,
        long* out_total_steps,
        double* out_wall_s) {
    if (!cfg || !tasks || !out_results || num_tasks <= 0) {
        fprintf(stderr, "brotato_gpu_eval: invalid arguments (num_tasks=%d)\n", num_tasks);
        return 0;
    }
    if (cfg->danger < 0 || cfg->danger >= BT_NDIFFICULTIES) {
        fprintf(stderr, "brotato_gpu_eval: danger %d outside 0..%d\n", cfg->danger, BT_NDIFFICULTIES - 1);
        return 0;
    }
    if (cfg->zone < 0 || cfg->zone >= BT_ZONES) {
        fprintf(stderr, "brotato_gpu_eval: zone %d outside 0..%d\n", cfg->zone, BT_ZONES - 1);
        return 0;
    }
    if (cfg->action_mode != 0 && cfg->action_mode != 1) {
        fprintf(stderr, "brotato_gpu_eval: invalid action_mode %d (expected 0=argmax or 1=sample)\n", cfg->action_mode);
        return 0;
    }
    if (cfg->max_steps <= 0 || cfg->batch_size <= 0) {
        fprintf(stderr, "brotato_gpu_eval: max_steps (%d) and batch_size (%d) must be positive\n",
                cfg->max_steps, cfg->batch_size);
        return 0;
    }

    double t0 = bt_gpu_eval_wall_sec();
    bt_enc_init_cont_map();

    BtGpuEvalWeights w;
    if (!bt_gpu_eval_weights_load(cfg->ckpt_path, cfg->hidden_size, cfg->num_layers, cfg->actions, &w)) {
        return 0;
    }

    const int chunk_cap = num_tasks < cfg->batch_size ? num_tasks : cfg->batch_size;
    const int H = cfg->hidden_size;
    const int L = cfg->num_layers;
    const int A = cfg->actions;
    const int shop_steps = cfg->shop_steps > 0 ? cfg->shop_steps : 1;

    cudaStream_t stream = 0;
    bt_gpu_check(cudaStreamCreate(&stream), "eval stream create");

    Env* envs_d = NULL;
    obs_t* obs_d = NULL;
    float* actions_d = NULL;
    float* rewards_d = NULL;
    float* terminals_d = NULL;
    unsigned char* masks_d = NULL;
    unsigned char* done_d = NULL;
    BtEvalEpisodeOut* out_d = NULL;
    unsigned short* chars_d = NULL;
    unsigned short* weapons_d = NULL;
    unsigned char* diffs_d = NULL;
    bt_u64* seeds_d = NULL;
    unsigned int* sampler_rng_d = NULL;
    int* active_count_d = NULL;

    float* packed_d = NULL;
    float* enc_out_d = NULL;
    float* gru_state_d = NULL;
    float* gru_combined_d = NULL;
    float* gru_out_d = NULL;
    float* dec_out_d = NULL;

    bt_gpu_check(cudaMalloc((void**)&envs_d, (size_t)chunk_cap * sizeof(Env)), "eval envs");
    bt_gpu_check(cudaMalloc((void**)&obs_d, (size_t)chunk_cap * BT_OBS_SIZE * sizeof(obs_t)), "eval obs");
    bt_gpu_check(cudaMalloc((void**)&actions_d, (size_t)chunk_cap * sizeof(float)), "eval actions");
    bt_gpu_check(cudaMalloc((void**)&rewards_d, (size_t)chunk_cap * sizeof(float)), "eval rewards");
    bt_gpu_check(cudaMalloc((void**)&terminals_d, (size_t)chunk_cap * sizeof(float)), "eval terminals");
    bt_gpu_check(cudaMalloc((void**)&masks_d, (size_t)chunk_cap * A * sizeof(unsigned char)), "eval masks");
    bt_gpu_check(cudaMalloc((void**)&done_d, (size_t)chunk_cap * sizeof(unsigned char)), "eval done");
    bt_gpu_check(cudaMalloc((void**)&out_d, (size_t)chunk_cap * sizeof(BtEvalEpisodeOut)), "eval out");
    bt_gpu_check(cudaMalloc((void**)&chars_d, (size_t)chunk_cap * sizeof(unsigned short)), "eval chars");
    bt_gpu_check(cudaMalloc((void**)&weapons_d, (size_t)chunk_cap * sizeof(unsigned short)), "eval weapons");
    bt_gpu_check(cudaMalloc((void**)&diffs_d, (size_t)chunk_cap * sizeof(unsigned char)), "eval diffs");
    bt_gpu_check(cudaMalloc((void**)&seeds_d, (size_t)chunk_cap * sizeof(bt_u64)), "eval seeds");
    bt_gpu_check(cudaMalloc((void**)&sampler_rng_d, (size_t)chunk_cap * sizeof(unsigned int)), "eval sampler_rng");
    bt_gpu_check(cudaMalloc((void**)&active_count_d, sizeof(int)), "eval active_count");

    bt_gpu_check(cudaMalloc((void**)&packed_d, (size_t)chunk_cap * BT_ENC_PACKED_D * sizeof(float)), "eval packed");
    bt_gpu_check(cudaMalloc((void**)&enc_out_d, (size_t)chunk_cap * H * sizeof(float)), "eval enc_out");
    bt_gpu_check(cudaMalloc((void**)&gru_state_d, (size_t)L * chunk_cap * H * sizeof(float)), "eval gru_state");
    bt_gpu_check(cudaMalloc((void**)&gru_combined_d, (size_t)chunk_cap * 3 * H * sizeof(float)), "eval gru_combined");
    bt_gpu_check(cudaMalloc((void**)&gru_out_d, (size_t)chunk_cap * H * sizeof(float)), "eval gru_out");
    bt_gpu_check(cudaMalloc((void**)&dec_out_d, (size_t)chunk_cap * (A + 1) * sizeof(float)), "eval dec_out");

    unsigned short* chars_h = (unsigned short*)malloc((size_t)chunk_cap * sizeof(unsigned short));
    unsigned short* weapons_h = (unsigned short*)malloc((size_t)chunk_cap * sizeof(unsigned short));
    unsigned char* diffs_h = (unsigned char*)malloc((size_t)chunk_cap * sizeof(unsigned char));
    bt_u64* seeds_h = (bt_u64*)malloc((size_t)chunk_cap * sizeof(bt_u64));
    if (!chars_h || !weapons_h || !diffs_h || !seeds_h) {
        fprintf(stderr, "brotato_gpu_eval: host scratch allocation failed\n");
        exit(1);
    }

    bt_gpu_layout_create(envs_d, chunk_cap);
    struct BtReward rew_cfg = bt_gpu_eval_default_reward();

    long total_steps = 0;

    for (int offset = 0; offset < num_tasks; offset += chunk_cap) {
        int B = num_tasks - offset;
        if (B > chunk_cap) B = chunk_cap;
        int step_block = bt_eval_step_block(B);

        for (int i = 0; i < B; i++) {
            const BtGpuEvalTask* t = &tasks[offset + i];
            chars_h[i] = t->character_index;
            weapons_h[i] = t->weapon_index;
            diffs_h[i] = (unsigned char)cfg->danger;
            seeds_h[i] = t->seed;
        }

        bt_gpu_check(cudaMemsetAsync(envs_d, 0, (size_t)B * sizeof(Env), stream), "eval zero envs");
        bt_gpu_check(cudaMemsetAsync(done_d, 0, (size_t)B * sizeof(unsigned char), stream), "eval zero done");
        bt_gpu_check(cudaMemsetAsync(out_d, 0, (size_t)B * sizeof(BtEvalEpisodeOut), stream), "eval zero out");
        bt_gpu_check(cudaMemsetAsync(gru_state_d, 0, (size_t)L * B * H * sizeof(float), stream), "eval zero gru_state");
        bt_gpu_check(cudaMemcpyAsync(chars_d, chars_h, (size_t)B * sizeof(unsigned short), cudaMemcpyHostToDevice, stream), "eval chars H2D");
        bt_gpu_check(cudaMemcpyAsync(weapons_d, weapons_h, (size_t)B * sizeof(unsigned short), cudaMemcpyHostToDevice, stream), "eval weapons H2D");
        bt_gpu_check(cudaMemcpyAsync(diffs_d, diffs_h, (size_t)B * sizeof(unsigned char), cudaMemcpyHostToDevice, stream), "eval diffs H2D");
        bt_gpu_check(cudaMemcpyAsync(seeds_d, seeds_h, (size_t)B * sizeof(bt_u64), cudaMemcpyHostToDevice, stream), "eval seeds H2D");
        bt_gpu_check(cudaStreamSynchronize(stream), "eval pre-init sync");

        bt_gpu_cap_reset();
        bt_eval_init_kernel<<<bt_gpu_grid(B), BT_GPU_BLOCK, 0, stream>>>(
            envs_d, B, cfg->zone, shop_steps, cfg->shop_action_budget, cfg->shop_lock_toggle_cap,
            cfg->audio_rng, cfg->particles_rng,
            rew_cfg, obs_d, rewards_d, terminals_d,
            cfg->endless, cfg->unlock_all,
            diffs_d, chars_d, weapons_d, seeds_d, masks_d, A);
        bt_gpu_check(cudaGetLastError(), "eval init kernel");
        bt_eval_seed_samplers_kernel<<<bt_gpu_grid(B), BT_GPU_BLOCK, 0, stream>>>(
            sampler_rng_d, seeds_d, B);
        bt_gpu_check(cudaGetLastError(), "eval seed samplers");
        bt_gpu_check(cudaStreamSynchronize(stream), "eval init sync");
        if (bt_gpu_cap_faulted("brotato_gpu_eval/init")) {
            exit(1);
        }

        const int linear_block = 256;
        const int enc_grid = (int)(((long)B * H + linear_block - 1) / linear_block);
        const int gru_proj_grid = (int)(((long)B * 3 * H + linear_block - 1) / linear_block);
        const int gru_gate_grid = (int)(((long)B * H + linear_block - 1) / linear_block);
        const int dec_grid = (int)(((long)B * (A + 1) + linear_block - 1) / linear_block);

        for (int step = 0; step < cfg->max_steps; step++) {
            bt_eval_pack_obs_f32_kernel<<<B, 256, 0, stream>>>(
                packed_d, obs_d, w.char_emb, w.wpn_emb, w.item_emb, w.enemy_emb, done_d, B);
            bt_eval_linear_f32_kernel<<<enc_grid, linear_block, 0, stream>>>(
                packed_d, w.proj_w, enc_out_d, done_d, B, BT_ENC_PACKED_D, H);

            float* x_cur = enc_out_d;
            for (int l = 0; l < L; l++) {
                float* state_l = gru_state_d + (long)l * B * H;
                bt_eval_linear_f32_kernel<<<gru_proj_grid, linear_block, 0, stream>>>(
                    x_cur, w.mingru_w[l], gru_combined_d, done_d, B, H, 3 * H);
                bt_eval_mingru_gate_f32_kernel<<<gru_gate_grid, linear_block, 0, stream>>>(
                    gru_combined_d, x_cur, state_l, gru_out_d, done_d, B, H);
                x_cur = gru_out_d;
            }

            bt_eval_linear_f32_kernel<<<dec_grid, linear_block, 0, stream>>>(
                x_cur, w.dec_w, dec_out_d, done_d, B, H, A + 1);
            bt_eval_select_action_f32_kernel<<<bt_gpu_grid(B), BT_GPU_BLOCK, 0, stream>>>(
                dec_out_d, masks_d, done_d, sampler_rng_d, actions_d,
                B, A, cfg->action_mode, cfg->masked_logit);

            bt_eval_step_kernel<<<(B + step_block - 1) / step_block, step_block, 0, stream>>>(
                envs_d, actions_d, obs_d, rewards_d, terminals_d, masks_d, A,
                B, done_d, out_d, cfg->action_repeat, cfg->max_steps);

            if (((step + 1) % BT_EVAL_CHECK_STRIDE) == 0 || (step + 1) == cfg->max_steps) {
                bt_gpu_check(cudaMemsetAsync(active_count_d, 0, sizeof(int), stream), "eval active zero");
                bt_eval_count_active_kernel<<<bt_gpu_grid(B), BT_GPU_BLOCK, 0, stream>>>(
                    done_d, B, active_count_d);
                int active_h = 0;
                bt_gpu_check(cudaMemcpyAsync(&active_h, active_count_d, sizeof(int),
                                             cudaMemcpyDeviceToHost, stream), "eval active D2H");
                bt_gpu_check(cudaStreamSynchronize(stream), "eval active sync");
                if (active_h == 0) break;
            }
        }

        bt_eval_finalize_truncated_kernel<<<bt_gpu_grid(B), BT_GPU_BLOCK, 0, stream>>>(
            envs_d, done_d, out_d, B);
        bt_gpu_check(cudaGetLastError(), "eval finalize truncated");
        bt_gpu_check(cudaMemcpyAsync(out_results + offset, out_d,
                                     (size_t)B * sizeof(BtEvalEpisodeOut),
                                     cudaMemcpyDeviceToHost, stream), "eval out D2H");
        bt_gpu_check(cudaStreamSynchronize(stream), "eval chunk sync");
        if (bt_gpu_cap_faulted("brotato_gpu_eval/step")) {
            exit(1);
        }
        for (int i = 0; i < B; i++) {
            total_steps += (long)out_results[offset + i].steps;
        }
    }

    bt_gpu_layout_close();
    free(chars_h);
    free(weapons_h);
    free(diffs_h);
    free(seeds_h);

    cudaFree(envs_d);
    cudaFree(obs_d);
    cudaFree(actions_d);
    cudaFree(rewards_d);
    cudaFree(terminals_d);
    cudaFree(masks_d);
    cudaFree(done_d);
    cudaFree(out_d);
    cudaFree(chars_d);
    cudaFree(weapons_d);
    cudaFree(diffs_d);
    cudaFree(seeds_d);
    cudaFree(sampler_rng_d);
    cudaFree(active_count_d);
    cudaFree(packed_d);
    cudaFree(enc_out_d);
    cudaFree(gru_state_d);
    cudaFree(gru_combined_d);
    cudaFree(gru_out_d);
    cudaFree(dec_out_d);
    cudaStreamDestroy(stream);
    bt_gpu_eval_weights_free(&w);

    if (out_total_steps) *out_total_steps = total_steps;
    if (out_wall_s) *out_wall_s = bt_gpu_eval_wall_sec() - t0;
    return 1;
}

static int bt_gpu_eval_load_tasks_tsv(const char* path, BtGpuEvalTask** out_tasks, int* out_count) {
    FILE* fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "brotato_gpu_eval: cannot open tasks file %s\n", path);
        return 0;
    }
    int cap = 128;
    int count = 0;
    BtGpuEvalTask* arr = (BtGpuEvalTask*)malloc((size_t)cap * sizeof(BtGpuEvalTask));
    if (!arr) {
        fclose(fp);
        return 0;
    }
    char line[256];
    int line_no = 0;
    while (fgets(line, sizeof(line), fp) != NULL) {
        line_no++;
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#') continue;
        unsigned int c_idx = 0, w_idx = 0;
        unsigned long long seed = 0;
        if (sscanf(p, "%u %u %llu", &c_idx, &w_idx, &seed) != 3) {
            fprintf(stderr, "brotato_gpu_eval: invalid task line %d in %s: %s\n", line_no, path, line);
            free(arr);
            fclose(fp);
            return 0;
        }
        if (c_idx >= (unsigned int)BT_NCHARACTERS) {
            fprintf(stderr, "brotato_gpu_eval: character index %u out of range (0..%d) at line %d\n",
                    c_idx, (int)BT_NCHARACTERS - 1, line_no);
            free(arr);
            fclose(fp);
            return 0;
        }
        if (w_idx != (unsigned int)BT_WEAPON_NONE && w_idx >= (unsigned int)BT_NWEAPONS) {
            fprintf(stderr, "brotato_gpu_eval: weapon index %u out of range at line %d\n", w_idx, line_no);
            free(arr);
            fclose(fp);
            return 0;
        }
        if (count >= cap) {
            cap *= 2;
            BtGpuEvalTask* grown = (BtGpuEvalTask*)realloc(arr, (size_t)cap * sizeof(BtGpuEvalTask));
            if (!grown) {
                free(arr);
                fclose(fp);
                return 0;
            }
            arr = grown;
        }
        arr[count].task_index = count;
        arr[count].character_index = (unsigned short)c_idx;
        arr[count].weapon_index = (unsigned short)w_idx;
        arr[count].seed = (bt_u64)seed;
        count++;
    }
    fclose(fp);
    if (count <= 0) {
        free(arr);
        fprintf(stderr, "brotato_gpu_eval: tasks file %s contains no tasks\n", path);
        return 0;
    }
    *out_tasks = arr;
    *out_count = count;
    return 1;
}

#ifdef PUFFER_BROTATO_SPLIT_TU
int bt_gpu_eval_cli(int argc, char** argv) {
#else
static int bt_gpu_eval_cli(int argc, char** argv) {
#endif
    const char* model_path = NULL;
    const char* config_path = "config/brotato_d6_endless.ini";
    const char* tasks_path = NULL;
    const char* out_path = NULL;
    int hidden_override = 0;
    int layers_override = 0;
    int action_mode = 1; /* 1=sample, 0=argmax */
    int danger = 6;
    int endless = 1;
    int zone = 0;
    int shop_steps = 1;
    int shop_action_budget = -1;
    const char* cap_override = NULL;
    unsigned char shop_lock_toggle_cap = 0;
    const char* repeat_override = NULL;
    int audio_rng = 0;
    int particles_rng = 0;
    int unlock_all = 1;
    int max_steps = 1800 * 60;
    int batch_size = 1024;
    float masked_logit = BT_EVAL_MASKED_LOGIT;

    for (int i = 2; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] != '-' && strchr(a, '=') == NULL && model_path == NULL) {
            model_path = a;
        } else if (strncmp(a, "--checkpoint=", 13) == 0) {
            model_path = a + 13;
        } else if (strcmp(a, "--checkpoint") == 0 && i + 1 < argc) {
            model_path = argv[++i];
        } else if (strncmp(a, "--config=", 9) == 0) {
            config_path = a + 9;
        } else if (strcmp(a, "--config") == 0 && i + 1 < argc) {
            config_path = argv[++i];
        } else if (strncmp(a, "--tasks=", 8) == 0) {
            tasks_path = a + 8;
        } else if (strcmp(a, "--tasks") == 0 && i + 1 < argc) {
            tasks_path = argv[++i];
        } else if (strncmp(a, "--out=", 6) == 0) {
            out_path = a + 6;
        } else if (strcmp(a, "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strncmp(a, "--action-mode=", 14) == 0) {
            const char* v = a + 14;
            if (strcmp(v, "argmax") == 0) action_mode = 0;
            else if (strcmp(v, "sample") == 0) action_mode = 1;
            else { fprintf(stderr, "brotato_gpu_eval: bad --action-mode=%s\n", v); return 2; }
        } else if (strcmp(a, "--action-mode") == 0 && i + 1 < argc) {
            const char* v = argv[++i];
            if (strcmp(v, "argmax") == 0) action_mode = 0;
            else if (strcmp(v, "sample") == 0) action_mode = 1;
            else { fprintf(stderr, "brotato_gpu_eval: bad --action-mode %s\n", v); return 2; }
        } else if (strncmp(a, "--danger=", 9) == 0) {
            danger = atoi(a + 9);
        } else if (strcmp(a, "--danger") == 0 && i + 1 < argc) {
            danger = atoi(argv[++i]);
        } else if (strncmp(a, "--endless=", 10) == 0) {
            endless = atoi(a + 10) ? 1 : 0;
        } else if (strcmp(a, "--endless") == 0 && i + 1 < argc) {
            endless = atoi(argv[++i]) ? 1 : 0;
        } else if (strncmp(a, "--zone=", 7) == 0) {
            zone = atoi(a + 7);
        } else if (strcmp(a, "--zone") == 0 && i + 1 < argc) {
            zone = atoi(argv[++i]);
        } else if (strncmp(a, "--action-repeat=", 16) == 0) {
            repeat_override = a + 16;
        } else if (strcmp(a, "--action-repeat") == 0 && i + 1 < argc) {
            repeat_override = argv[++i];
        } else if (strncmp(a, "--shop-steps=", 13) == 0) {
            shop_steps = atoi(a + 13);
        } else if (strncmp(a, "--shop-action-budget=", 21) == 0) {
            shop_action_budget = atoi(a + 21);
        } else if (strncmp(a, "--shop-lock-toggle-cap=", 23) == 0) {
            cap_override = a + 23;
        } else if (strcmp(a, "--shop-lock-toggle-cap") == 0 && i + 1 < argc) {
            cap_override = argv[++i];
        } else if (strncmp(a, "--audio-rng=", 12) == 0) {
            audio_rng = atoi(a + 12) ? 1 : 0;
        } else if (strncmp(a, "--particles-rng=", 16) == 0) {
            particles_rng = atoi(a + 16) ? 1 : 0;
        } else if (strncmp(a, "--unlock-all=", 13) == 0) {
            unlock_all = atoi(a + 13) ? 1 : 0;
        } else if (strncmp(a, "--max-steps=", 12) == 0) {
            max_steps = atoi(a + 12);
        } else if (strcmp(a, "--max-steps") == 0 && i + 1 < argc) {
            max_steps = atoi(argv[++i]);
        } else if (strncmp(a, "--batch-size=", 13) == 0) {
            batch_size = atoi(a + 13);
        } else if (strcmp(a, "--batch-size") == 0 && i + 1 < argc) {
            batch_size = atoi(argv[++i]);
        } else if (strncmp(a, "--hidden=", 9) == 0) {
            hidden_override = atoi(a + 9);
        } else if (strncmp(a, "--policy.hidden_size=", 21) == 0) {
            hidden_override = atoi(a + 21);
        } else if (strncmp(a, "--layers=", 9) == 0) {
            layers_override = atoi(a + 9);
        } else if (strncmp(a, "--policy.num_layers=", 20) == 0) {
            layers_override = atoi(a + 20);
        } else if (strncmp(a, "--masked-logit=", 15) == 0) {
            masked_logit = (float)atof(a + 15);
        } else {
            fprintf(stderr, "brotato_gpu_eval: unknown argument '%s'\n", a);
            return 2;
        }
    }

    if (!model_path || !tasks_path) {
        fprintf(stderr,
                "usage: %s eval-table MODEL.bin --tasks=TASKS.tsv [--out=OUT.jsonl] "
                "[--config=PATH] [--action-mode=sample|argmax] [--danger=6] [--endless=1] "
                "[--zone=0] [--shop-lock-toggle-cap=0] [--action-repeat=1] [--max-steps=108000] [--batch-size=1024] [--hidden=H] [--layers=L]\n",
                argv[0]);
        return 2;
    }

    int hidden = hidden_override;
    int layers = layers_override;
    int repeat = 1;
    {
        Ini ini = {0};
        puf_ini_load_env_with_config(&ini, PUFFER_ENV_NAME, config_path, 0, NULL);
        Dict* env = puf_ini_section(&ini, "env", 1);
        if (repeat_override) puf_ini_set(env, "action_repeat", repeat_override);
        repeat = bt_action_repeat(env);
        if (cap_override) puf_ini_set(env, "shop_lock_toggle_cap", cap_override);
        shop_lock_toggle_cap = bt_shop_lock_toggle_cap(env);
        if (shop_action_budget < 0) {
            DictItem* budget = dict_find(env, "shop_action_budget");
            shop_action_budget = budget ? (int)budget->value : 64;
        }
        if (hidden <= 0) hidden = (int)puf_ini_get(&ini, "policy", "hidden_size");
        if (layers <= 0) layers = (int)puf_ini_get(&ini, "policy", "num_layers");
        puf_ini_free(&ini);
    }

    BtGpuEvalTask* tasks = NULL;
    int num_tasks = 0;
    if (!bt_gpu_eval_load_tasks_tsv(tasks_path, &tasks, &num_tasks)) {
        return 2;
    }

    BtEvalEpisodeOut* results = (BtEvalEpisodeOut*)calloc((size_t)num_tasks, sizeof(BtEvalEpisodeOut));
    if (!results) {
        free(tasks);
        fprintf(stderr, "brotato_gpu_eval: out of memory for results\n");
        return 1;
    }

    BtGpuEvalConfig cfg = {};
    cfg.ckpt_path = model_path;
    cfg.hidden_size = hidden;
    cfg.num_layers = layers;
    cfg.actions = BT_ACTIONS;
    cfg.action_mode = action_mode;
    cfg.danger = danger;
    cfg.endless = endless;
    cfg.zone = zone;
    cfg.shop_steps = shop_steps;
    cfg.shop_action_budget = shop_action_budget;
    cfg.shop_lock_toggle_cap = shop_lock_toggle_cap;
    cfg.action_repeat = repeat;
    cfg.audio_rng = audio_rng;
    cfg.particles_rng = particles_rng;
    cfg.unlock_all = unlock_all;
    cfg.max_steps = max_steps;
    cfg.batch_size = batch_size;
    cfg.masked_logit = masked_logit;

    long total_steps = 0;
    double wall_s = 0.0;
    int ok = bt_gpu_eval_run_tasks(&cfg, tasks, num_tasks, results, &total_steps, &wall_s);
    if (!ok) {
        free(results);
        free(tasks);
        return 1;
    }

    FILE* fp = stdout;
    if (out_path && out_path[0]) {
        fp = fopen(out_path, "w");
        if (!fp) {
            fprintf(stderr, "brotato_gpu_eval: cannot open output %s\n", out_path);
            free(results);
            free(tasks);
            return 1;
        }
    }

    for (int i = 0; i < num_tasks; i++) {
        const BtGpuEvalTask* t = &tasks[i];
        const BtEvalEpisodeOut* r = &results[i];
        double survival_s = (double)r->ticks / 60.0;
        fprintf(fp,
                "{\"task_index\":%d,\"character_index\":%u,\"weapon_index\":%u,\"seed\":%llu,"
                "\"waves_reached\":%d,\"wave_end\":%d,\"endless_wave\":%d,\"won\":%d,"
                "\"kills\":%d,\"ticks\":%d,\"steps\":%d,\"survival_s\":%.6f,"
                "\"episode_return\":%.9g,\"hp\":%.9g,\"materials\":%.9g,\"level\":%d,"
                "\"truncated\":%d,\"status\":\"ok\"}\n",
                t->task_index,
                (unsigned int)t->character_index,
                (unsigned int)t->weapon_index,
                (unsigned long long)t->seed,
                r->waves_reached,
                r->wave_end,
                r->endless_wave,
                r->won,
                r->kills,
                r->ticks,
                r->steps,
                survival_s,
                r->episode_return,
                r->snap_hp,
                r->snap_materials,
                r->snap_level,
                r->truncated);
    }

    if (fp != stdout) {
        fclose(fp);
    }
    double sps = wall_s > 1e-6 ? ((double)total_steps / wall_s) : 0.0;
    fprintf(stderr,
            "BROTATO_GPU_EVAL tasks=%d total_steps=%ld wall_s=%.4f steps_per_second=%.1f "
            "action_mode=%s danger=%d endless=%d start_wave=1 snapshot_pool=0 curriculum=off\n",
            num_tasks, total_steps, wall_s, sps,
            action_mode ? "sample" : "argmax", danger, endless);

    free(results);
    free(tasks);
    return 0;
}
