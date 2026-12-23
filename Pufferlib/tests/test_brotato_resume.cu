// End-to-end CUDA checkpoint save/resume byte-exactness and first-step loss parity test.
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
//     tests/test_brotato_resume.cu raylib-5.5_linux_amd64/lib/libraylib.a \
//     -lcudart -lnccl -lnvidia-ml -lcublas -lcusolver -lcurand \
//     -lm -Xlinker=-lpthread -lgomp -lGL -o /tmp/test_brotato_resume
//   /tmp/test_brotato_resume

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

static void check_bytes_equal(const void* a, const void* b, size_t nbytes, const char* label) {
    g_checks++;
    if (memcmp(a, b, nbytes) != 0) {
        g_failures++;
        const unsigned char* pa = (const unsigned char*)a;
        const unsigned char* pb = (const unsigned char*)b;
        size_t first_diff = 0;
        for (size_t i = 0; i < nbytes; i++) {
            if (pa[i] != pb[i]) {
                first_diff = i;
                break;
            }
        }
        fprintf(stderr, "FAIL: %s (first byte diff at %zu/%zu: 0x%02x vs 0x%02x)\n",
            label, first_diff, nbytes, pa[first_diff], pb[first_diff]);
    } else {
        printf("PASS: %s (%zu bytes exact)\n", label, nbytes);
    }
}

static void dump_packed_params(PuffeRL* p, std::vector<unsigned char>& out) {
    Allocator* alloc = &p->policies[0].params_alloc;
    size_t elem_sz = sizeof(precision_t);
    size_t total = (size_t)alloc->total_elems * elem_sz;
    out.resize(total);
    size_t off = 0;
    for (int i = 0; i < alloc->num_regs; i++) {
        size_t n = (size_t)numel(alloc->regs[i].shape);
        if (n > 0) {
            assert(cudaMemcpy(out.data() + off, *alloc->regs[i].data_ptr,
                n * elem_sz, cudaMemcpyDeviceToHost) == cudaSuccess);
            off += n * elem_sz;
        }
    }
}

static void dump_master_weights(PuffeRL* p, std::vector<unsigned char>& out) {
    Policy* pol = &p->policies[0];
    Allocator* alloc = &pol->params_alloc;
    size_t total = (size_t)alloc->total_elems * sizeof(float);
    out.resize(total);
    if (USE_BF16) {
        assert(cudaMemcpy(out.data(), pol->master_weights.data, total,
            cudaMemcpyDeviceToHost) == cudaSuccess);
    } else {
        size_t off = 0;
        for (int i = 0; i < alloc->num_regs; i++) {
            size_t n = (size_t)numel(alloc->regs[i].shape);
            if (n > 0) {
                assert(cudaMemcpy(out.data() + off, *alloc->regs[i].data_ptr,
                    n * sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
                off += n * sizeof(float);
            }
        }
    }
}

static void dump_env_decay_mult(PuffeRL* p, std::vector<float>& out) {
    int n = p->hypers.total_agents;
    out.resize((size_t)n);
    std::vector<Env> host_envs((size_t)n);
    assert(cudaMemcpy(host_envs.data(), p->vec->envs, (size_t)n * sizeof(Env),
        cudaMemcpyDeviceToHost) == cudaSuccess);
    for (int i = 0; i < n; i++) {
        out[i] = host_envs[i].state.rew.decay_mult;
    }
}

static void init_minimal_ini(Ini* ini, int total_agents, int horizon, int minibatch_size,
        int seed, const char* run_id, const char* layout_hash) {
    memset(ini, 0, sizeof(*ini));
    puf_ini_load_env_with_config(ini, "brotato", "config/brotato_d6_endless.ini", 0, NULL);
    char buf[64];
    snprintf(buf, sizeof(buf), "%d", total_agents);
    puf_ini_put(ini, "vec.total_agents", buf);
    puf_ini_put(ini, "vec.num_buffers", "1");
    puf_ini_put(ini, "vec.num_threads", "1");
    snprintf(buf, sizeof(buf), "%d", horizon);
    puf_ini_put(ini, "train.horizon", buf);
    snprintf(buf, sizeof(buf), "%d", minibatch_size);
    puf_ini_put(ini, "train.minibatch_size", buf);
    puf_ini_put(ini, "train.total_timesteps", "4096");
    puf_ini_put(ini, "train.learning_rate", "0.002");
    puf_ini_put(ini, "train.anneal_lr", "1");
    puf_ini_put(ini, "train.min_lr_ratio", "0.1");
    puf_ini_put(ini, "train.ent_coef", "0.02");
    puf_ini_put(ini, "train.anneal_ent_coef", "1");
    puf_ini_put(ini, "train.min_ent_coef_ratio", "0.1");
    puf_ini_put(ini, "train.replay_ratio", "1.0");
    puf_ini_put(ini, "policy.hidden_size", "64");
    puf_ini_put(ini, "policy.num_layers", "2");
    puf_ini_put(ini, "base.async", "0");
    puf_ini_put(ini, "base.cudagraphs", "-1");
    puf_ini_put(ini, "base.reset_every_horizon", "1");
    puf_ini_put(ini, "base.run_id", run_id);
    puf_ini_put(ini, "base.layout_hash", layout_hash);
    puf_ini_put(ini, "base.git_commit", "test_resume_commit");
    snprintf(buf, sizeof(buf), "%d", seed);
    puf_ini_put(ini, "base.seed", buf);
    puf_ini_put(ini, "env.character", "demon");
    puf_ini_put(ini, "env.starting_weapon", "weapon_ghost_scepter");
    puf_ini_put(ini, "env.rw_decay_steps", "4096");
    puf_ini_put(ini, "env.rw_scale", "0.1");
    puf_ini_put(ini, "env.snapshot_pool_size", "0");
}

struct EnvSnapshot {
    std::vector<Env> envs;
    std::vector<obs_t> obs;
    std::vector<float> actions;
    std::vector<float> rewards;
    std::vector<float> terminals;
    std::vector<unsigned char> mask;
};

static void capture_env_snapshot(PuffeRL* p, EnvSnapshot& snap) {
    cudaDeviceSynchronize();
    int n = p->hypers.total_agents;
    int mask_size = p->vec->mask_size;
    snap.envs.resize((size_t)n);
    snap.obs.resize((size_t)n * OBS_SIZE);
    snap.actions.resize((size_t)n * NUM_ATNS);
    snap.rewards.resize((size_t)n);
    snap.terminals.resize((size_t)n);
    snap.mask.resize((size_t)n * mask_size);
    assert(cudaMemcpy(snap.envs.data(), p->vec->envs,
        snap.envs.size() * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(snap.obs.data(), p->env.obs.data,
        snap.obs.size() * sizeof(obs_t), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(snap.actions.data(), p->env.actions.data,
        snap.actions.size() * sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(snap.rewards.data(), p->env.rewards.data,
        snap.rewards.size() * sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(snap.terminals.data(), p->env.terminals.data,
        snap.terminals.size() * sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(snap.mask.data(), p->env.action_mask.data,
        snap.mask.size() * sizeof(unsigned char), cudaMemcpyDeviceToHost) == cudaSuccess);
}

static void restore_env_snapshot(PuffeRL* p, const EnvSnapshot& snap) {
    assert(cudaMemcpy(p->vec->envs, snap.envs.data(),
        snap.envs.size() * sizeof(Env), cudaMemcpyHostToDevice) == cudaSuccess);
    assert(cudaMemcpy(p->env.obs.data, snap.obs.data(),
        snap.obs.size() * sizeof(obs_t), cudaMemcpyHostToDevice) == cudaSuccess);
    assert(cudaMemcpy(p->env.actions.data, snap.actions.data(),
        snap.actions.size() * sizeof(float), cudaMemcpyHostToDevice) == cudaSuccess);
    assert(cudaMemcpy(p->env.rewards.data, snap.rewards.data(),
        snap.rewards.size() * sizeof(float), cudaMemcpyHostToDevice) == cudaSuccess);
    assert(cudaMemcpy(p->env.terminals.data, snap.terminals.data(),
        snap.terminals.size() * sizeof(float), cudaMemcpyHostToDevice) == cudaSuccess);
    assert(cudaMemcpy(p->env.action_mask.data, snap.mask.data(),
        snap.mask.size() * sizeof(unsigned char), cudaMemcpyHostToDevice) == cudaSuccess);
    cudaDeviceSynchronize();
}

static void run_exact_resume_test(const char* tmp_dir) {
    const int total_agents = 16;
    const int horizon = 16;
    const int minibatch_size = 256; // 1 minibatch/epoch so first-step PPO loss is bit-identical
    const char* test_hash = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    char ckpt_path[1024];
    snprintf(ckpt_path, sizeof(ckpt_path), "%s/0000000000000768.bin", tmp_dir);

    TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    Ini ini_a = {0};
    init_minimal_ini(&ini_a, total_agents, horizon, minibatch_size, 73, "resume_exact_test", test_hash);
    PuffeRL* p_cont = create_pufferl(&ini_a, &ctx);

    // Advance 3 full epochs so weights, Muon momentum, LR/ent schedules, RNG states,
    // and rw_decay_steps all move to nontrivial post-warmup values.
    for (int ep = 0; ep < 3; ep++) {
        rollouts(p_cont);
        train_impl(p_cont, NULL);
    }
    puf_sync_schedules(p_cont, p_cont->default_stream);
    puf_sync_env_step(p_cont);
    cudaDeviceSynchronize();

    puf_save_weights(p_cont, ckpt_path);
    puf_save_train_state(&ini_a, p_cont, ckpt_path);

    // Verify all 3 sidecar files exist and are non-empty.
    char state_path[1056], meta_path[1056];
    snprintf(state_path, sizeof(state_path), "%s.state", ckpt_path);
    snprintf(meta_path, sizeof(meta_path), "%s.meta.json", ckpt_path);
    struct stat st_bin = {0}, st_state = {0}, st_meta = {0};
    check_cond(stat(ckpt_path, &st_bin) == 0 && st_bin.st_size > 0, "checkpoint .bin exists and non-empty");
    check_cond(stat(state_path, &st_state) == 0 && st_state.st_size > 0, "checkpoint .bin.state exists and non-empty");
    check_cond(stat(meta_path, &st_meta) == 0 && st_meta.st_size > 0, "checkpoint .meta.json exists and non-empty");

    // Capture full trainer state snapshot at save boundary.
    std::vector<unsigned char> saved_master, saved_params;
    dump_master_weights(p_cont, saved_master);
    dump_packed_params(p_cont, saved_params);

    size_t mb_bytes = (size_t)p_cont->policies[0].params_alloc.total_elems * sizeof(float);
    std::vector<unsigned char> saved_mb(mb_bytes);
    assert(cudaMemcpy(saved_mb.data(), p_cont->muon.mb.data, mb_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);

    float saved_lr = 0.0f, saved_ent = 0.0f;
    assert(cudaMemcpy(&saved_lr, p_cont->muon.lr, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(&saved_ent, p_cont->ppo_bufs.ent_coef, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);

    size_t rng_bytes = (size_t)total_agents * sizeof(curandStatePhilox4_32_10_t);
    std::vector<unsigned char> saved_rng(rng_bytes);
    assert(cudaMemcpy(saved_rng.data(), p_cont->rng_states[0], rng_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);

    std::vector<float> saved_decay;
    dump_env_decay_mult(p_cont, saved_decay);
    long saved_step = p_cont->global_step;
    long saved_epoch = p_cont->epoch;

    // Sanity: verify optimizer momentum is non-zero and decay_mult decayed below 1.0.
    int nonzero_mb = 0;
    const float* mb_f = (const float*)saved_mb.data();
    for (size_t i = 0; i < mb_bytes / sizeof(float); i++) {
        if (mb_f[i] != 0.0f) {
            nonzero_mb = 1;
            break;
        }
    }
    check_cond(nonzero_mb == 1, "muon momentum is non-zero before save");
    check_cond(saved_step == 768 && saved_epoch == 3, "saved global_step=768 and epoch=3");
    float expected_decay = 1.0f - 768.0f / 4096.0f;
    check_cond(fabsf(saved_decay[0] - expected_decay) < 1e-6f, "rw_decay_mult matches step=768/4096");

    // Capture env state at save point so uninterrupted and resumed runs start the next step identically.
    EnvSnapshot env_snap;
    capture_env_snapshot(p_cont, env_snap);

    // Run uninterrupted next epoch (epoch=3) and record rollout + PPO losses.
    cudaMemset(p_cont->losses, 0, NUM_LOSSES * sizeof(float));
    rollouts(p_cont);
    train_impl(p_cont, NULL);
    cudaDeviceSynchronize();

    float losses_cont[NUM_LOSSES] = {0};
    assert(cudaMemcpy(losses_cont, p_cont->losses, sizeof(losses_cont), cudaMemcpyDeviceToHost) == cudaSuccess);
    size_t act_bytes = (size_t)numel(p_cont->rollouts.actions.shape) * sizeof(float);
    size_t rew_bytes = (size_t)numel(p_cont->rollouts.rewards.shape) * sizeof(precision_t);
    std::vector<unsigned char> cont_actions(act_bytes), cont_rewards(rew_bytes);
    assert(cudaMemcpy(cont_actions.data(), p_cont->rollouts.actions.data, act_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(cont_rewards.data(), p_cont->rollouts.rewards.data, rew_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);

    close_pufferl(p_cont);
    puf_ini_free(&ini_a);

    // Build a fresh trainer with a DIFFERENT initial seed, resume from checkpoint, and assert byte-exact equality.
    Ini ini_b = {0};
    init_minimal_ini(&ini_b, total_agents, horizon, minibatch_size, 999, "resume_exact_test", test_hash);
    PuffeRL* p_res = create_pufferl(&ini_b, &ctx);
    int resumed_full = puf_resume_train_checkpoint(&ini_b, p_res, ckpt_path);
    check_cond(resumed_full == 1, "puf_resume_train_checkpoint returned full state restore");

    std::vector<unsigned char> res_master, res_params;
    dump_master_weights(p_res, res_master);
    dump_packed_params(p_res, res_params);

    std::vector<unsigned char> res_mb(mb_bytes);
    assert(cudaMemcpy(res_mb.data(), p_res->muon.mb.data, mb_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);

    float res_lr = 0.0f, res_ent = 0.0f;
    assert(cudaMemcpy(&res_lr, p_res->muon.lr, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(&res_ent, p_res->ppo_bufs.ent_coef, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);

    std::vector<unsigned char> res_rng(rng_bytes);
    assert(cudaMemcpy(res_rng.data(), p_res->rng_states[0], rng_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);

    std::vector<float> res_decay;
    dump_env_decay_mult(p_res, res_decay);

    check_bytes_equal(saved_master.data(), res_master.data(), saved_master.size(), "master_weights byte-exact");
    check_bytes_equal(saved_params.data(), res_params.data(), saved_params.size(), "device params byte-exact");
    check_bytes_equal(saved_mb.data(), res_mb.data(), saved_mb.size(), "muon momentum buffer byte-exact");
    check_bytes_equal(&saved_lr, &res_lr, sizeof(float), "lr schedule scalar byte-exact");
    check_bytes_equal(&saved_ent, &res_ent, sizeof(float), "ent_coef schedule scalar byte-exact");
    check_cond(p_res->global_step == saved_step && p_res->epoch == saved_epoch, "global_step and epoch exact");
    check_bytes_equal(saved_rng.data(), res_rng.data(), saved_rng.size(), "trainer curand RNG states byte-exact");
    check_bytes_equal(saved_decay.data(), res_decay.data(), saved_decay.size() * sizeof(float), "rw_decay_mult across all envs byte-exact");

    // Restore save-point env state and run first resumed epoch; compare actions, rewards, and all 8 PPO losses.
    restore_env_snapshot(p_res, env_snap);
    puf_sync_env_step(p_res);
    cudaDeviceSynchronize();

    cudaMemset(p_res->losses, 0, NUM_LOSSES * sizeof(float));
    rollouts(p_res);
    train_impl(p_res, NULL);
    cudaDeviceSynchronize();

    float losses_res[NUM_LOSSES] = {0};
    assert(cudaMemcpy(losses_res, p_res->losses, sizeof(losses_res), cudaMemcpyDeviceToHost) == cudaSuccess);
    std::vector<unsigned char> res_actions(act_bytes), res_rewards(rew_bytes);
    assert(cudaMemcpy(res_actions.data(), p_res->rollouts.actions.data, act_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(res_rewards.data(), p_res->rollouts.rewards.data, rew_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);

    check_bytes_equal(cont_actions.data(), res_actions.data(), act_bytes, "first resumed rollout actions byte-exact");
    check_bytes_equal(cont_rewards.data(), res_rewards.data(), rew_bytes, "first resumed rollout rewards byte-exact");
    check_bytes_equal(losses_cont, losses_res, sizeof(losses_cont), "first resumed step all 8 PPO losses byte-exact");
    for (int i = 0; i < LOSS_N; i++) {
        printf("  loss[%d] %-14s cont=%.8f res=%.8f diff=%.3e\n",
            i, LOSS_NAMES[i], losses_cont[i], losses_res[i], fabsf(losses_cont[i] - losses_res[i]));
    }

    close_pufferl(p_res);
    puf_ini_free(&ini_b);

    // Cross-agent-count resume (16 -> 32): weights/momentum/step/schedules restore exactly and RNG deterministically reseeds.
    Ini ini_wide = {0};
    init_minimal_ini(&ini_wide, 32, horizon, 256, 73, "resume_exact_test", test_hash);
    PuffeRL* p_wide = create_pufferl(&ini_wide, &ctx);
    std::vector<unsigned char> wide_rng_step0((size_t)32 * sizeof(curandStatePhilox4_32_10_t));
    assert(cudaMemcpy(wide_rng_step0.data(), p_wide->rng_states[0],
        wide_rng_step0.size(), cudaMemcpyDeviceToHost) == cudaSuccess);

    int resumed_wide = puf_resume_train_checkpoint(&ini_wide, p_wide, ckpt_path);
    check_cond(resumed_wide == 1, "cross-agent-count (16->32) resume succeeded");

    std::vector<unsigned char> wide_master, wide_mb(mb_bytes);
    dump_master_weights(p_wide, wide_master);
    assert(cudaMemcpy(wide_mb.data(), p_wide->muon.mb.data, mb_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);
    check_bytes_equal(saved_master.data(), wide_master.data(), saved_master.size(), "cross-agent-count master_weights byte-exact");
    check_bytes_equal(saved_mb.data(), wide_mb.data(), saved_mb.size(), "cross-agent-count muon momentum byte-exact");

    std::vector<unsigned char> wide_rng_after(wide_rng_step0.size());
    assert(cudaMemcpy(wide_rng_after.data(), p_wide->rng_states[0],
        wide_rng_after.size(), cudaMemcpyDeviceToHost) == cudaSuccess);
    check_cond(memcmp(wide_rng_step0.data(), wide_rng_after.data(), wide_rng_step0.size()) != 0,
        "cross-agent-count RNG deterministically advanced past step-0 seed");

    std::vector<float> wide_decay;
    dump_env_decay_mult(p_wide, wide_decay);
    check_cond(wide_decay.size() == 32 && fabsf(wide_decay[31] - expected_decay) < 1e-6f,
        "cross-agent-count rw_decay_mult restored on all 32 envs");

    close_pufferl(p_wide);
    puf_ini_free(&ini_wide);
}

static void run_curriculum_resume_test(const char* tmp_dir) {
    const int total_agents = 16;
    const int horizon = 16;
    const int minibatch_size = 256;
    const char* test_hash = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

    char ckpt_path[1024];
    snprintf(ckpt_path, sizeof(ckpt_path), "%s/0000000000000256_curr.bin", tmp_dir);
    TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    auto configure_curr = [&](Ini* ini, int agents, int seed) {
        init_minimal_ini(ini, agents, horizon, minibatch_size, seed, "resume_curr_test", test_hash);
        puf_ini_put(ini, "env.curriculum", "auto");
        puf_ini_put(ini, "env.curriculum_start", "0");
        puf_ini_put(ini, "env.curriculum_promote_wave", "8.0");
        puf_ini_put(ini, "env.curriculum_keep_top", "0.25");
        puf_ini_put(ini, "env.curriculum_promote_frac", "0.5");
        puf_ini_put(ini, "env.curriculum_window", "4");
    };

    Ini ini_a = {0};
    configure_curr(&ini_a, total_agents, 41);
    PuffeRL* p_a = create_pufferl(&ini_a, &ctx);

    // 16 envs -> 12 trainable at D0 (0..11), 4 pinned at D6 (12..15).
    // Inject 4 wave-1 episodes at wave 10 on D0 envs -> promotes 6 envs (0..5) to D1.
    std::vector<Env> host_envs((size_t)total_agents);
    assert(cudaMemcpy(host_envs.data(), p_a->vec->envs,
        (size_t)total_agents * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
    for (int i = 0; i < 4; i++) {
        host_envs[i].state.ep_start_wave = 1;
        host_envs[i].state.ep_from_snapshot = 0;
        host_envs[i].state.wave = 10;
        bt_core_add_log(&host_envs[i].state);
    }
    assert(cudaMemcpy(p_a->vec->envs, host_envs.data(),
        (size_t)total_agents * sizeof(Env), cudaMemcpyHostToDevice) == cudaSuccess);
    puf_sync_env_step(p_a);
    puf_reset(p_a->vec->envs);
    cudaDeviceSynchronize();

    puf_save_weights(p_a, ckpt_path);
    puf_save_train_state(&ini_a, p_a, ckpt_path);
    close_pufferl(p_a);
    puf_ini_free(&ini_a);

    // Same-count resume (16 -> 16): 6 envs at D1 (0..5), 6 at D0 (6..11), 4 at D6 (12..15).
    Ini ini_b = {0};
    configure_curr(&ini_b, total_agents, 99);
    PuffeRL* p_b = create_pufferl(&ini_b, &ctx);
    check_cond(puf_resume_train_checkpoint(&ini_b, p_b, ckpt_path) == 1,
        "curriculum same-count resume returned full state");
    assert(cudaMemcpy(host_envs.data(), p_b->vec->envs,
        (size_t)total_agents * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
    int c0 = 0, c1 = 0, c6 = 0;
    for (int i = 0; i < total_agents; i++) {
        if (host_envs[i].state.difficulty == 0) c0++;
        else if (host_envs[i].state.difficulty == 1) c1++;
        else if (host_envs[i].state.difficulty == 6) c6++;
    }
    check_cond(c1 == 6 && c0 == 6 && c6 == 4,
        "curriculum same-count resume restored 6 D1, 6 D0, 4 D6 on device");
    close_pufferl(p_b);
    puf_ini_free(&ini_b);

    // Cross-agent-count resume (16 -> 32): 12 D1, 12 D0, 8 D6 on device.
    Ini ini_c = {0};
    configure_curr(&ini_c, 32, 101);
    PuffeRL* p_c = create_pufferl(&ini_c, &ctx);
    check_cond(puf_resume_train_checkpoint(&ini_c, p_c, ckpt_path) == 1,
        "curriculum cross-agent-count resume (16->32) succeeded");
    std::vector<Env> wide_envs(32);
    assert(cudaMemcpy(wide_envs.data(), p_c->vec->envs,
        32 * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
    int w0 = 0, w1 = 0, w6 = 0;
    for (int i = 0; i < 32; i++) {
        if (wide_envs[i].state.difficulty == 0) w0++;
        else if (wide_envs[i].state.difficulty == 1) w1++;
        else if (wide_envs[i].state.difficulty == 6) w6++;
    }
    check_cond(w1 == 12 && w0 == 12 && w6 == 8,
        "curriculum cross-agent-count resume (16->32) preserved 12 D1, 12 D0, 8 D6");
    close_pufferl(p_c);
    puf_ini_free(&ini_c);
}

static void run_legacy_hash_resume_test(const char* self_exe, const char* tmp_dir) {
    const char* v7_leg_a = "36e3ef764e26fb65e3daec660d6513ed9aba2d6e6bad2c76413e63a86f1616b7";
    const char* v7_leg_b = "a818a64207e6ae585b920b6ef74fd07fed9f80b02503313d66b5e6d553a62e61";
    const char* v7_struct = "1b1c35998b58375a4f5bae5089c25811f8ded1e9f2748283a3f9a69624c9db8f";
    const char* v8_leg = "88b4a430b9a2a6b23a5562134653e12476ad301f760036b2ea86ac5b264ef77f";
    const char* v8_struct = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8";
    const char* unknown_hash = "deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef";

    check_cond(puf_layout_hash_compatible(v8_leg, 875, 56, v8_struct, 875, 56) == 1,
        "puf_layout_hash_compatible accepts v8 legacy -> v8 structural");
    check_cond(puf_layout_hash_compatible(v7_leg_a, 737, 56, v7_struct, 737, 56) == 1,
        "puf_layout_hash_compatible accepts v7 36e3ef76 -> v7 structural");
    check_cond(puf_layout_hash_compatible(v7_leg_b, 737, 56, v7_struct, 737, 56) == 1,
        "puf_layout_hash_compatible accepts v7 a818a642 -> v7 structural");
    check_cond(puf_layout_hash_compatible(v7_leg_a, 737, 56, v7_leg_b, 737, 56) == 1,
        "puf_layout_hash_compatible accepts v7 legacy aliases at (737, 56)");
    check_cond(puf_layout_hash_compatible(v7_leg_a, 875, 56, v8_struct, 875, 56) == 0,
        "puf_layout_hash_compatible rejects v7 legacy hash spoofed at (875, 56)");
    check_cond(puf_layout_hash_compatible(v7_leg_b, 737, 56, v8_struct, 875, 56) == 0,
        "puf_layout_hash_compatible rejects v7 -> v8 dimension mismatch");
    check_cond(puf_layout_hash_compatible(unknown_hash, 875, 56, v8_struct, 875, 56) == 0,
        "puf_layout_hash_compatible rejects unknown legacy hash");

    const int total_agents = 16;
    const int horizon = 16;
    const int minibatch_size = 256;
    TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    // Save checkpoint stamped with legacy v8 hash, then resume under new v8 structural hash.
    char ckpt_v8[1024];
    snprintf(ckpt_v8, sizeof(ckpt_v8), "%s/0000000000000256_legv8.bin", tmp_dir);
    Ini ini_save = {0};
    init_minimal_ini(&ini_save, total_agents, horizon, minibatch_size, 51, "resume_legv8_test", v8_leg);
    PuffeRL* p_save = create_pufferl(&ini_save, &ctx);
    rollouts(p_save);
    train_impl(p_save, NULL);
    puf_save_weights(p_save, ckpt_v8);
    puf_save_train_state(&ini_save, p_save, ckpt_v8);
    close_pufferl(p_save);
    puf_ini_free(&ini_save);

    Ini ini_res = {0};
    init_minimal_ini(&ini_res, total_agents, horizon, minibatch_size, 52, "resume_legv8_test", v8_struct);
    PuffeRL* p_res = create_pufferl(&ini_res, &ctx);
    int ok = puf_resume_train_checkpoint(&ini_res, p_res, ckpt_v8);
    check_cond(ok == 1 && p_res->global_step == 256, "CUDA resume accepts v8 legacy hash under v8 structural hash");
    close_pufferl(p_res);
    puf_ini_free(&ini_res);

    // Save checkpoints stamped with unknown hash and spoofed v7 hash; subprocess resume must reject both.
    const char* bad_hashes[2] = {unknown_hash, v7_leg_a};
    const char* bad_names[2] = {"unknown", "v7_spoof"};
    for (int k = 0; k < 2; k++) {
        char bad_ckpt[1024];
        snprintf(bad_ckpt, sizeof(bad_ckpt), "%s/0000000000000256_bad_%s.bin", tmp_dir, bad_names[k]);
        Ini ini_bad = {0};
        init_minimal_ini(&ini_bad, total_agents, horizon, minibatch_size, 60 + k, "resume_bad_test", bad_hashes[k]);
        PuffeRL* p_bad = create_pufferl(&ini_bad, &ctx);
        puf_save_weights(p_bad, bad_ckpt);
        puf_save_train_state(&ini_bad, p_bad, bad_ckpt);
        close_pufferl(p_bad);
        puf_ini_free(&ini_bad);

        char cmd[2048];
        snprintf(cmd, sizeof(cmd), "'%s' --try-resume '%s' '%s' >/dev/null 2>&1",
            self_exe, bad_ckpt, v8_struct);
        int rc = system(cmd);
        char label[128];
        snprintf(label, sizeof(label), "CUDA resume rejects %s hash checkpoint", bad_names[k]);
        check_cond(rc != 0, label);
    }
}

int main(int argc, char** argv) {
    setbuf(stdout, NULL);
    if (argc == 4 && strcmp(argv[1], "--try-resume") == 0) {
        TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};
        Ini ini = {0};
        init_minimal_ini(&ini, 16, 16, 256, 77, "resume_try", argv[3]);
        PuffeRL* p = create_pufferl(&ini, &ctx);
        puf_resume_train_checkpoint(&ini, p, argv[2]);
        close_pufferl(p);
        puf_ini_free(&ini);
        return 0;
    }

    char tmpl[] = "/tmp/brotato_resume_test_XXXXXX";
    char* tmp_dir = mkdtemp(tmpl);
    assert(tmp_dir && "mkdtemp failed");
    printf("Running test_brotato_resume in %s\n", tmp_dir);

    run_exact_resume_test(tmp_dir);
    run_curriculum_resume_test(tmp_dir);
    run_legacy_hash_resume_test(argv[0], tmp_dir);

    printf("test_brotato_resume: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
