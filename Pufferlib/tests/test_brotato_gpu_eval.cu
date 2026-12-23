// Integration test for GPU batched evaluation (ocean/brotato/brotato_gpu_eval.cuh).
//
// Verifies:
//   1. GPU batch evaluation (argmax and deterministic fixed-seed sample) produces
//      episode-by-episode identical outcomes to the CPU core + FP32 encoder/MinGRU
//      reference on the same checkpoint, characters, weapons, and seeds.
//   2. Chunked execution (batch_size < num_tasks) produces identical results to
//      single-batch execution and repeated runs are bit-exact.
//   3. Invalid checkpoint sizes and invalid danger/zone configs are rejected.
//
// Compile (Colab or GPU host; set --arch=sm_80 A100 / sm_89 L4 / sm_90 H100 / sm_120):
//
//   nvcc -O2 -std=c++17 -arch=sm_120 --fmad=false -Xcompiler=-ffp-contract=off \
//     -Xcompiler=-Wno-narrowing -Xcompiler=-Wno-unreachable-code \
//     -Xcompiler=-DPLATFORM_DESKTOP -Xcompiler=-fopenmp \
//     --diag-suppress=2361 --diag-suppress=111 --diag-suppress=128 \
//     -I. -Isrc -Iocean/brotato -Ivendor -Iraylib-5.5_linux_amd64/include \
//     -DENV_HEADER=\"ocean/brotato/brotato.cu\" -DENV_NAME=brotato \
//     -DPUFFER_ENV_NAME=\"brotato\" -DPUFFER_BROTATO \
//     tests/test_brotato_gpu_eval.cu raylib-5.5_linux_amd64/lib/libraylib.a \
//     -lcudart -lnccl -lnvidia-ml -lcublas -lcusolver -lcurand \
//     -lm -Xlinker=-lpthread -lgomp -lGL -o /tmp/test_brotato_gpu_eval
//   /tmp/test_brotato_gpu_eval

#ifndef ENV_HEADER
#define ENV_HEADER "ocean/brotato/brotato.cu"
#endif
#ifndef PUFFER_ENV_NAME
#define PUFFER_ENV_NAME "brotato"
#endif
#ifndef PUFFER_BROTATO
#define PUFFER_BROTATO 1
#endif

#include "src/pufferl.cu"
#include "ocean/brotato/policy/brotato_enc_cpu.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static int g_checks = 0;
static int g_failures = 0;

static void check_cond(int ok, const char* label) {
    g_checks++;
    if (!ok) {
        g_failures++;
        fprintf(stderr, "FAIL: %s\n", label);
    } else {
        printf("PASS: %s\n", label);
    }
}

static unsigned int host_xorshift32(unsigned int* state) {
    unsigned int x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void host_sampler_seed(unsigned int* state, bt_u64 seed) {
    *state = (unsigned int)((seed + 0x9E3779B9ull) & 0xFFFFFFFFull);
    if (*state == 0u) *state = 1u;
    host_xorshift32(state);
    host_xorshift32(state);
}

static BtEncSpec host_build_enc_spec(void) {
    BtEncSpec s;
    memset(&s, 0, sizeof(s));
    s.obs_size = BT_OBS_SIZE;
    s.emb_dim = BT_ENC_EMB_D;
    s.char_rows = BT_ENC_CHAR_ROWS;
    s.wpn_rows = BT_ENC_WPN_ROWS;
    s.item_rows = BT_ENC_ITEM_ROWS;
    s.enemy_rows = BT_ENC_ENEMY_ROWS;
    s.wpn_base = BT_ENC_WPN_BASE;
    s.wpn_stride = BT_ENC_WPN_STRIDE;
    s.weapon_slots = BT_WEAPON_SLOTS;
    s.shop_base = BT_ENC_SHOP_BASE;
    s.shop_stride = BT_ENC_SHOP_STRIDE;
    s.shop_slots = 4;
    s.char_idx = BT_ENC_CHAR_IDX;
    s.crate_kind = BT_ENC_CRATE_KIND;
    s.crate_id = BT_ENC_CRATE_ID;
    s.hi_base = BT_ENC_HI_BASE;
    s.hi_count = BT_OBS_T_ID_HI;
    s.hi_wpn_base = BT_ENC_HI_WPN_BASE;
    s.hi_shop_base = BT_ENC_HI_SHOP_BASE;
    s.hi_crate_idx = BT_ENC_HI_CRATE_IDX;
    s.enkind_base = BT_ENC_ENKIND_BASE;
    s.enkind_count = BT_OBS_T_V7_ENKIND;
    s.id_hi_shift = BT_OBS_ID_HI_SHIFT;
    s.shop_item_kind = BT_SHOP_ITEM;
    s.shop_weapon_kind = BT_SHOP_WEAPON;
    s.ncat_slots = BT_ENC_NCAT_SLOTS;
    s.nraw_id_cols = BT_ENC_NRAW_ID_COLS;
    s.cont_dim = BT_ENC_CONT_D;
    s.emb_total = BT_ENC_EMB_TOTAL;
    s.packed_raw = BT_ENC_PACKED_RAW;
    s.packed_dim = BT_ENC_PACKED_D;
    return s;
}

static void host_linear(const float* x, const float* w, float* y, int in_dim, int out_dim) {
    for (int o = 0; o < out_dim; o++) {
        const float* rw = w + (long)o * in_dim;
        float sum = 0.0f;
        for (int i = 0; i < in_dim; i++) {
            sum += x[i] * rw[i];
        }
        y[o] = sum;
    }
}

static BtState g_cpu_state;

static BtEvalEpisodeOut run_cpu_reference_episode(
        const std::vector<float>& weights, int hidden, int layers, int actions,
        const BtGpuEvalTask& task, int action_mode, int danger, int endless,
        int zone, int max_steps, int repeat) {
    BtEncSpec spec = host_build_enc_spec();
    std::vector<int> cont_map((size_t)spec.cont_dim);
    assert(bt_enc_build_cont_map(&spec, cont_map.data()));

    const float* p = weights.data();
    const float* proj_w = p;    p += (long)hidden * spec.packed_dim;
    const float* char_emb = p;  p += (long)spec.char_rows * spec.emb_dim;
    const float* wpn_emb = p;   p += (long)spec.wpn_rows * spec.emb_dim;
    const float* item_emb = p;  p += (long)spec.item_rows * spec.emb_dim;
    const float* enemy_emb = p; p += (long)spec.enemy_rows * spec.emb_dim;
    const float* dec_w = p;     p += (long)(actions + 1) * hidden;
    std::vector<const float*> mingru_w((size_t)layers);
    for (int l = 0; l < layers; l++) {
        mingru_w[l] = p;
        p += 3L * hidden * hidden;
    }

    memset(&g_cpu_state, 0, sizeof(g_cpu_state));
    bt_core_init_rng(&g_cpu_state, task.seed, zone, 1, task.character_index, task.weapon_index, 0);
    g_cpu_state.particles_rng = 0;
    g_cpu_state.invulnerable = 0;
    g_cpu_state.start_wave = 1;
    g_cpu_state.endless = (unsigned char)(endless ? 1 : 0);
    g_cpu_state.lock_default_items = 0;
    if (danger != g_cpu_state.difficulty) {
        g_cpu_state.difficulty = (unsigned char)danger;
        g_cpu_state.rng_ready = 0;
        bt_core_reset(&g_cpu_state);
    }

    unsigned int sampler_rng = 1u;
    host_sampler_seed(&sampler_rng, task.seed);

    float obs[BT_OBS_SIZE];
    unsigned char mask[BT_ACTIONS];
    std::vector<float> packed((size_t)spec.packed_dim, 0.0f);
    std::vector<float> enc_out((size_t)hidden, 0.0f);
    std::vector<float> gru_state((size_t)layers * hidden, 0.0f);
    std::vector<float> gru_comb((size_t)(3 * hidden), 0.0f);
    std::vector<float> gru_out((size_t)hidden, 0.0f);
    std::vector<float> dec_out((size_t)(actions + 1), 0.0f);

    bt_core_observe(&g_cpu_state, obs);
    BtEvalEpisodeOut out;
    memset(&out, 0, sizeof(out));

    for (int step = 0; step < max_steps;) {
        bt_action_mask(&g_cpu_state, mask);
        bt_enc_pack_obs(&spec, cont_map.data(), obs, char_emb, wpn_emb, item_emb, enemy_emb, packed.data());
        host_linear(packed.data(), proj_w, enc_out.data(), spec.packed_dim, hidden);
        const float* x = enc_out.data();
        for (int l = 0; l < layers; l++) {
            float* st = gru_state.data() + (long)l * hidden;
            host_linear(x, mingru_w[l], gru_comb.data(), hidden, 3 * hidden);
            for (int h = 0; h < hidden; h++) {
                float hv = gru_comb[h];
                float gv = gru_comb[hidden + h];
                float hw = gru_comb[2 * hidden + h];
                float gs = 1.0f / (1.0f + expf(-gv));
                float ht = (hv >= 0.0f) ? (hv + 0.5f) : (1.0f / (1.0f + expf(-hv)));
                float mo = st[h] + gs * (ht - st[h]);
                float hs = 1.0f / (1.0f + expf(-hw));
                gru_out[h] = hs * mo + (1.0f - hs) * x[h];
                st[h] = mo;
            }
            x = gru_out.data();
        }
        host_linear(x, dec_w, dec_out.data(), hidden, actions + 1);

        int action = 0;
        if (action_mode == 0) {
            float best_logit = 0.0f;
            for (int a = 0; a < actions; a++) {
                float logit = mask[a] ? dec_out[a] : BT_EVAL_MASKED_LOGIT;
                if (a == 0 || logit > best_logit) {
                    action = a;
                    best_logit = logit;
                }
            }
        } else {
            double probs[BT_EVAL_MAX_ACTIONS];
            double best = mask[0] ? (double)dec_out[0] : (double)BT_EVAL_MASKED_LOGIT;
            for (int a = 1; a < actions; a++) {
                double logit = mask[a] ? (double)dec_out[a] : (double)BT_EVAL_MASKED_LOGIT;
                if (logit > best) best = logit;
            }
            double total = 0.0;
            for (int a = 0; a < actions; a++) {
                double logit = mask[a] ? (double)dec_out[a] : (double)BT_EVAL_MASKED_LOGIT;
                probs[a] = exp(logit - best);
                total += probs[a];
            }
            double u = ((double)host_xorshift32(&sampler_rng) / 4294967296.0) * total;
            double acc = 0.0;
            action = actions - 1;
            for (int a = 0; a < actions; a++) {
                acc += probs[a];
                if (u < acc) {
                    action = a;
                    break;
                }
            }
        }

        int snap_w = (int)g_cpu_state.wave;
        int snap_lvl = (int)g_cpu_state.level;
        float snap_hp = g_cpu_state.hp;
        float snap_mat = g_cpu_state.materials;
        if (snap_w > out.waves_reached) out.waves_reached = snap_w;

        float reward = 0.0f, terminal = 0.0f;
        int limit = g_cpu_state.phase == 0 && !g_cpu_state.shop_go_pending ? repeat : 1;
        for (int i = 0; i < limit && step < max_steps; i++) {
            bt_core_step(&g_cpu_state, action, obs, &reward, &terminal);
            step++;
            if (terminal || g_cpu_state.phase || g_cpu_state.shop_go_pending) break;
        }
        out.steps += 1;
        if (terminal != 0.0f) {
            int wave_end = (int)(g_cpu_state.log.perf + 0.5f);
            int wave_max = (int)(g_cpu_state.log.endless_wave + 0.5f);
            if (wave_end > out.waves_reached) out.waves_reached = wave_end;
            if (wave_max > out.waves_reached) out.waves_reached = wave_max;
            out.done = 1;
            out.truncated = 0;
            out.wave_end = wave_end;
            out.endless_wave = wave_max;
            out.won = endless ? (wave_end > BT_WAVES) : (wave_end >= BT_WAVES && snap_hp > 0.0f);
            out.kills = (int)(g_cpu_state.log.score + 0.5f);
            out.ticks = (int)(g_cpu_state.log.episode_length + 0.5f);
            out.snap_wave = snap_w;
            out.snap_level = snap_lvl;
            out.snap_hp = snap_hp;
            out.snap_materials = snap_mat;
            out.episode_return = g_cpu_state.log.episode_return;
            return out;
        }
        if ((int)g_cpu_state.wave > out.waves_reached) out.waves_reached = (int)g_cpu_state.wave;
    }

    out.done = 1;
    out.truncated = 1;
    out.wave_end = (int)g_cpu_state.wave;
    out.endless_wave = (int)g_cpu_state.endless_max_wave;
    if (out.wave_end > out.waves_reached) out.waves_reached = out.wave_end;
    if (out.endless_wave > out.waves_reached) out.waves_reached = out.endless_wave;
    out.won = 0;
    out.kills = (int)g_cpu_state.kills;
    out.ticks = (int)g_cpu_state.ticks;
    out.snap_wave = (int)g_cpu_state.wave;
    out.snap_level = (int)g_cpu_state.level;
    out.snap_hp = g_cpu_state.hp;
    out.snap_materials = g_cpu_state.materials;
    out.episode_return = g_cpu_state.episode_return;
    return out;
}

int main(void) {
    setbuf(stdout, NULL);
    int dev_count = 0;
    if (cudaGetDeviceCount(&dev_count) != cudaSuccess || dev_count < 1) {
        fprintf(stderr, "No CUDA device available\n");
        return 1;
    }

    const int hidden = 16;
    const int layers = 2;
    const int actions = BT_ACTIONS;
    const long total_floats = bt_gpu_eval_expected_floats(hidden, layers, actions);

    std::vector<float> weights((size_t)total_floats);
    unsigned int wrng = 20261222u;
    for (long i = 0; i < total_floats; i++) {
        float u = (float)(host_xorshift32(&wrng) & 0xFFFFu) / 65535.0f;
        weights[(size_t)i] = (u - 0.5f) * 0.35f;
    }

    char ckpt_path[256];
    snprintf(ckpt_path, sizeof(ckpt_path), "/tmp/test_bt_gpu_eval_%d.bin", (int)getpid());
    FILE* fp = fopen(ckpt_path, "wb");
    assert(fp != NULL);
    assert(fwrite(weights.data(), sizeof(float), (size_t)total_floats, fp) == (size_t)total_floats);
    fclose(fp);

    unsigned short c_demon = bt_character_id_from_name("demon");
    unsigned short c_bull = bt_character_id_from_name("bull");
    unsigned short c_knight = bt_character_id_from_name("knight");
    unsigned short w_scepter = (unsigned short)bt_weapon_id_from_name("weapon_ghost_scepter_1");
    unsigned short w_sword = (unsigned short)bt_weapon_id_from_name("weapon_sword_1");

    std::vector<BtGpuEvalTask> tasks = {
        {0, c_demon,  w_scepter, 1},
        {1, c_demon,  w_scepter, 2},
        {2, c_bull,   (unsigned short)BT_WEAPON_NONE, 1},
        {3, c_bull,   (unsigned short)BT_WEAPON_NONE, 2},
        {4, c_knight, w_sword,   1},
        {5, c_knight, w_sword,   2},
    };
    const int n_tasks = (int)tasks.size();
    const int max_steps = 45 * 60;

    for (int repeat : {1, 2, 3}) for (int mode = 0; mode <= 1; mode++) {
        BtGpuEvalConfig cfg = {};
        cfg.ckpt_path = ckpt_path;
        cfg.hidden_size = hidden;
        cfg.num_layers = layers;
        cfg.actions = actions;
        cfg.action_mode = mode;
        cfg.danger = 6;
        cfg.endless = 1;
        cfg.zone = 0;
        cfg.shop_steps = 1;
        cfg.action_repeat = repeat;
        cfg.audio_rng = 0;
        cfg.particles_rng = 0;
        cfg.unlock_all = 1;
        cfg.max_steps = max_steps;
        cfg.batch_size = 4; /* exercise multi-chunk execution over 6 tasks */
        cfg.masked_logit = BT_EVAL_MASKED_LOGIT;

        std::vector<BtEvalEpisodeOut> gpu_out((size_t)n_tasks);
        long total_steps = 0;
        double wall_s = 0.0;
        int ok = bt_gpu_eval_run_tasks(&cfg, tasks.data(), n_tasks, gpu_out.data(), &total_steps, &wall_s);
        char lbl[128];
        snprintf(lbl, sizeof(lbl), "gpu eval run succeeds (mode=%s, wall=%.3fs, steps=%ld)",
                 mode ? "sample" : "argmax", wall_s, total_steps);
        check_cond(ok == 1 && total_steps > 0, lbl);

        /* Compare every task against CPU reference episode. */
        for (int i = 0; i < n_tasks; i++) {
            BtEvalEpisodeOut cpu_ep = run_cpu_reference_episode(
                weights, hidden, layers, actions, tasks[(size_t)i], mode, 6, 1, 0, max_steps, repeat);
            const BtEvalEpisodeOut& g = gpu_out[(size_t)i];
            int match = (g.done == cpu_ep.done &&
                         g.truncated == cpu_ep.truncated &&
                         g.waves_reached == cpu_ep.waves_reached &&
                         g.wave_end == cpu_ep.wave_end &&
                         g.endless_wave == cpu_ep.endless_wave &&
                         g.won == cpu_ep.won &&
                         g.kills == cpu_ep.kills &&
                         g.ticks == cpu_ep.ticks &&
                         g.steps == cpu_ep.steps);
            if (!match) {
                fprintf(stderr,
                    "MISMATCH mode=%d task=%d (char=%u seed=%llu): "
                    "gpu(we=%d,wr=%d,ticks=%d,kills=%d,steps=%d,trunc=%d) vs "
                    "cpu(we=%d,wr=%d,ticks=%d,kills=%d,steps=%d,trunc=%d)\n",
                    mode, i, (unsigned)tasks[(size_t)i].character_index,
                    (unsigned long long)tasks[(size_t)i].seed,
                    g.wave_end, g.waves_reached, g.ticks, g.kills, g.steps, g.truncated,
                    cpu_ep.wave_end, cpu_ep.waves_reached, cpu_ep.ticks, cpu_ep.kills,
                    cpu_ep.steps, cpu_ep.truncated);
            }
            snprintf(lbl, sizeof(lbl), "GPU==CPU episode parity mode=%s task=%d",
                     mode ? "sample" : "argmax", i);
            check_cond(match, lbl);
        }

        /* Single-chunk run must match multi-chunk run byte-for-byte. */
        cfg.batch_size = n_tasks;
        std::vector<BtEvalEpisodeOut> gpu_single((size_t)n_tasks);
        ok = bt_gpu_eval_run_tasks(&cfg, tasks.data(), n_tasks, gpu_single.data(), NULL, NULL);
        int chunk_match = (ok == 1 &&
            memcmp(gpu_out.data(), gpu_single.data(), (size_t)n_tasks * sizeof(BtEvalEpisodeOut)) == 0);
        snprintf(lbl, sizeof(lbl), "chunked batch_size=4 matches batch_size=%d (mode=%s)",
                 n_tasks, mode ? "sample" : "argmax");
        check_cond(chunk_match, lbl);
    }

    /* Reject bad danger and wrong checkpoint size. */
    BtGpuEvalConfig bad_cfg = {};
    bad_cfg.ckpt_path = ckpt_path;
    bad_cfg.hidden_size = hidden;
    bad_cfg.num_layers = layers;
    bad_cfg.actions = actions;
    bad_cfg.action_mode = 0;
    bad_cfg.danger = 9;
    bad_cfg.endless = 1;
    bad_cfg.zone = 0;
    bad_cfg.max_steps = 60;
    bad_cfg.batch_size = 2;
    bad_cfg.masked_logit = BT_EVAL_MASKED_LOGIT;
    BtEvalEpisodeOut dummy_out[1];
    check_cond(bt_gpu_eval_run_tasks(&bad_cfg, tasks.data(), 1, dummy_out, NULL, NULL) == 0,
               "reject out-of-range danger");

    bad_cfg.danger = 6;
    bad_cfg.hidden_size = hidden + 8;
    check_cond(bt_gpu_eval_run_tasks(&bad_cfg, tasks.data(), 1, dummy_out, NULL, NULL) == 0,
               "reject mismatched hidden_size/checkpoint byte size");

    remove(ckpt_path);
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
