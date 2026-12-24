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
    void* legacy_blob = NULL;
    size_t legacy_bytes = 0;
#if !defined(__CUDA_ARCH__)
    legacy_bytes = bt_curriculum_serialize(&g_gpu.curriculum, &legacy_blob);
#endif
    unsigned int legacy_magic = 0u;
    if (legacy_blob != NULL && legacy_bytes >= sizeof(unsigned int)) {
        memcpy(&legacy_magic, legacy_blob, sizeof(legacy_magic));
    }
    check_cond(legacy_blob != NULL && legacy_magic == BT_CURRICULUM_BLOB_MAGIC,
        "legacy curriculum blob carries BT_CURRICULUM_BLOB_MAGIC");
    close_pufferl(p_a);
    puf_ini_free(&ini_a);

    // Legacy bare BT_CURRICULUM_BLOB_MAGIC payload backward compatibility on CUDA.
    {
        Ini ini_leg = {0};
        configure_curr(&ini_leg, total_agents, 105);
        PuffeRL* p_leg = create_pufferl(&ini_leg, &ctx);
        puf_env_state_load(p_leg->vec->envs, total_agents, legacy_blob, legacy_bytes);
        cudaDeviceSynchronize();
        assert(cudaMemcpy(host_envs.data(), p_leg->vec->envs,
            (size_t)total_agents * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
        int l0 = 0, l1 = 0, l6 = 0;
        for (int i = 0; i < total_agents; i++) {
            if (host_envs[i].state.difficulty == 0) l0++;
            else if (host_envs[i].state.difficulty == 1) l1++;
            else if (host_envs[i].state.difficulty == 6) l6++;
        }
        check_cond(l1 == 6 && l0 == 6 && l6 == 4,
            "legacy BT_CURRICULUM_BLOB_MAGIC payload restores 6 D1, 6 D0, 4 D6 directly via puf_env_state_load");
        close_pufferl(p_leg);
        puf_ini_free(&ini_leg);
    }
    free(legacy_blob);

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

static void init_all74_adaptive_ini(Ini* ini, int total_agents, int horizon, int minibatch_size,
        int seed, const char* run_id, const char* layout_hash,
        int roster_interval, int roster_window, const char* characters_override) {
    memset(ini, 0, sizeof(*ini));
    puf_ini_load_env_with_config(ini, "brotato", "config/brotato_d6_endless_all74_v3.ini", 0, NULL);
    char buf[64];
    snprintf(buf, sizeof(buf), "%d", total_agents);
    puf_ini_put(ini, "vec.total_agents", buf);
    puf_ini_put(ini, "vec.num_buffers", "1");
    puf_ini_put(ini, "vec.num_threads", "1");
    snprintf(buf, sizeof(buf), "%d", horizon);
    puf_ini_put(ini, "train.horizon", buf);
    snprintf(buf, sizeof(buf), "%d", minibatch_size);
    puf_ini_put(ini, "train.minibatch_size", buf);
    puf_ini_put(ini, "train.total_timesteps", "8192");
    puf_ini_put(ini, "policy.hidden_size", "64");
    puf_ini_put(ini, "policy.num_layers", "2");
    puf_ini_put(ini, "base.async", "0");
    puf_ini_put(ini, "base.cudagraphs", "-1");
    puf_ini_put(ini, "base.reset_every_horizon", "1");
    puf_ini_put(ini, "base.run_id", run_id);
    puf_ini_put(ini, "base.layout_hash", layout_hash);
    puf_ini_put(ini, "base.git_commit", "test_f24_commit");
    snprintf(buf, sizeof(buf), "%d", seed);
    puf_ini_put(ini, "base.seed", buf);
    puf_ini_put(ini, "env.characters", characters_override ? characters_override : "all");
    puf_ini_put(ini, "env.starting_weapons", "auto");
    puf_ini_put(ini, "env.roster_weighting", "adaptive");
    snprintf(buf, sizeof(buf), "%d", roster_interval);
    puf_ini_put(ini, "env.roster_interval", buf);
    snprintf(buf, sizeof(buf), "%d", roster_window);
    puf_ini_put(ini, "env.roster_window", buf);
    puf_ini_put(ini, "env.curriculum", "off");
    puf_ini_put(ini, "env.snapshot_pool_size", "0");
}

struct RosterEnvSample {
    unsigned short character;
    unsigned short starting_weapon;
    bt_u64 seed;
    int zone;
};

static void capture_roster_samples(PuffeRL* p, std::vector<RosterEnvSample>& out) {
    cudaDeviceSynchronize();
    int n = p->hypers.total_agents;
    std::vector<Env> host_envs((size_t)n);
    assert(cudaMemcpy(host_envs.data(), p->vec->envs,
        (size_t)n * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
    out.resize((size_t)n);
    for (int i = 0; i < n; i++) {
        out[i].character = host_envs[i].state.character;
        out[i].starting_weapon = host_envs[i].state.starting_weapon;
        out[i].seed = host_envs[i].state.seed;
        out[i].zone = host_envs[i].state.zone;
    }
}

static RosterEnvSample predict_next_roster_draw(const BtEnvRoster* cfg, BtRosterDraw draw, int lock_default_items) {
    bt_u64 lo = bt_rng_next(&draw.rng);
    bt_u64 seed = ((bt_u64)bt_rng_next(&draw.rng) << 32) | lo;
    int slot = bt_roster_slot(cfg, &draw);
    unsigned short ch = cfg->chars[slot];
    unsigned short wpn = (cfg->weapons[slot] == BT_ROSTER_AUTO)
        ? bt_roster_weapon(&draw.rng, ch, lock_default_items)
        : cfg->weapons[slot];
    RosterEnvSample s = {ch, wpn, seed, 0};
    return s;
}

static void inject_nonuniform_roster_inbox(BtCharStats* host_inbox) {
    memset(host_inbox, 0, BT_NCHARACTERS * sizeof(BtCharStats));
    for (int c = 0; c < BT_NCHARACTERS; c++) {
        host_inbox[c].wave1_n = 10.0;
        if (c == 0) host_inbox[c].waves = 180.0;
        else if (c < 37) host_inbox[c].waves = 80.0;
        else host_inbox[c].waves = 10.0;
    }
}

static int verify_chars_csv_weights(const char* path, const bt_u64 expected_cdf[BT_NCHARACTERS]) {
    FILE* fp = fopen(path, "r");
    if (!fp) return 0;
    char line[512];
    if (!fgets(line, sizeof(line), fp)) {
        fclose(fp);
        return 0;
    }
    int rows = 0;
    double min_w = 1.0, max_w = 0.0;
    int all_match = 1;
    while (fgets(line, sizeof(line), fp)) {
        char* cols[8] = {0};
        int nc = 0;
        char* p = line;
        while (nc < 8) {
            cols[nc++] = p;
            char* comma = strchr(p, ',');
            if (!comma) break;
            *comma = '\0';
            p = comma + 1;
        }
        if (nc < 8) {
            all_match = 0;
            break;
        }
        int cid = -1;
#if !defined(__CUDA_ARCH__)
        cid = bt_roster_find_char_strict(cols[2]);
#endif
        if (cid < 0 || cid >= BT_NCHARACTERS) {
            all_match = 0;
            break;
        }
        double got_w = strtod(cols[7], NULL);
        bt_u64 mass = expected_cdf[cid] - (cid ? expected_cdf[cid - 1] : 0ull);
        double want_w = (double)mass / 4294967296.0;
        if (fabs(got_w - want_w) > 1e-8) all_match = 0;
        if (got_w < min_w) min_w = got_w;
        if (got_w > max_w) max_w = got_w;
        rows++;
    }
    fclose(fp);
    double uniform = 1.0 / (double)BT_NCHARACTERS;
    return all_match && rows == BT_NCHARACTERS && max_w > uniform * 1.4 && min_w < uniform * 0.5;
}

static void run_all74_adaptive_resume_test(const char* self_exe, const char* tmp_dir) {
    const int total_agents = 32;
    const int horizon = 16;
    const int minibatch_size = 512;
    const int interval = 2;
    const int window = 4;
    const char* test_hash = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8";

    char ckpt_path[1024];
    snprintf(ckpt_path, sizeof(ckpt_path), "%s/0000000000001536_all74.bin", tmp_dir);
    TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    // Capture step-0 baseline (character, starting_weapon, seed) sequence after one reset.
    std::vector<RosterEnvSample> step0_samples;
    {
        Ini ini_ref = {0};
        init_all74_adaptive_ini(&ini_ref, total_agents, horizon, minibatch_size, 11,
            "resume_all74_ref", test_hash, interval, window, "all");
        PuffeRL* p_ref = create_pufferl(&ini_ref, &ctx);
        puf_reset(p_ref->vec->envs);
        capture_roster_samples(p_ref, step0_samples);
        close_pufferl(p_ref);
        puf_ini_free(&ini_ref);
    }

    // Train 3 epochs on all-74 adaptive, inject non-uniform wave-1 stats before epoch 2's
    // roster update so cdf strongly deviates from 1/74, then keep non-zero unflushed inbox
    // and epochs == 1 at the save point.
    Ini ini_a = {0};
    init_all74_adaptive_ini(&ini_a, total_agents, horizon, minibatch_size, 11,
        "resume_all74_test", test_hash, interval, window, "all");
    PuffeRL* p_a = create_pufferl(&ini_a, &ctx);

    rollouts(p_a);
    train_impl(p_a, NULL);
    rollouts(p_a);
    train_impl(p_a, NULL);

    BtCharStats seeded_inbox[BT_NCHARACTERS];
    inject_nonuniform_roster_inbox(seeded_inbox);
    assert(cudaMemcpy(g_gpu.roster_d->inbox, seeded_inbox, sizeof(seeded_inbox),
        cudaMemcpyHostToDevice) == cudaSuccess);

    // Epoch 2 rollout starts with global_step > 0 and triggers bt_roster_update (interval=2).
    rollouts(p_a);
    train_impl(p_a, NULL);

    // Epoch 3 rollout advances roster_window.epochs from 0 -> 1 without flushing inbox yet.
    rollouts(p_a);
    train_impl(p_a, NULL);

    BtCharStats unflushed_inbox[BT_NCHARACTERS];
    memset(unflushed_inbox, 0, sizeof(unflushed_inbox));
    unflushed_inbox[5].wave1_n = 7.0;
    unflushed_inbox[5].waves = 42.0;
    unflushed_inbox[61].wave1_n = 4.0;
    unflushed_inbox[61].waves = 8.0;
    assert(cudaMemcpy(g_gpu.roster_d->inbox, unflushed_inbox, sizeof(unflushed_inbox),
        cudaMemcpyHostToDevice) == cudaSuccess);
    cudaDeviceSynchronize();

    bt_u64 saved_cdf[BT_NCHARACTERS];
    memcpy(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf));
    bt_u64 saved_cdf_dev[BT_NCHARACTERS];
    assert(cudaMemcpy(saved_cdf_dev, g_gpu.roster_d->config.cdf, sizeof(saved_cdf_dev),
        cudaMemcpyDeviceToHost) == cudaSuccess);
    check_bytes_equal(saved_cdf, saved_cdf_dev, sizeof(saved_cdf),
        "all74 host and device cdf equal before save");

    double w_strong = (double)saved_cdf[0] / 4294967296.0;
    double w_weak = (double)(saved_cdf[73] - saved_cdf[72]) / 4294967296.0;
    double uniform = 1.0 / (double)BT_NCHARACTERS;
    check_cond(w_weak > uniform * 1.4 && w_strong < uniform * 0.5,
        "all74 adaptive cdf strongly deviates from uniform 1/74 before save");
    check_cond(g_gpu.roster_window.epochs == 1 && g_gpu.roster_window.next == 1 &&
        g_gpu.roster_window.history != NULL,
        "all74 roster_window has epochs=1, next=1, allocated history before save");

    int saved_epochs = g_gpu.roster_window.epochs;
    int saved_next = g_gpu.roster_window.next;
    size_t hist_bytes = (size_t)window * BT_NCHARACTERS * sizeof(BtCharStats);
    std::vector<unsigned char> saved_history(hist_bytes);
    memcpy(saved_history.data(), g_gpu.roster_window.history, hist_bytes);

    std::vector<BtRosterDraw> saved_draws((size_t)total_agents);
    assert(cudaMemcpy(saved_draws.data(), g_gpu.draws_d,
        (size_t)total_agents * sizeof(BtRosterDraw), cudaMemcpyDeviceToHost) == cudaSuccess);
    std::vector<RosterEnvSample> expected_resumed_samples((size_t)total_agents);
    for (int i = 0; i < total_agents; i++) {
        expected_resumed_samples[i] = predict_next_roster_draw(&g_gpu.roster.config, saved_draws[i], 0);
    }

    puf_save_weights(p_a, ckpt_path);
    puf_save_train_state(&ini_a, p_a, ckpt_path);
    close_pufferl(p_a);
    puf_ini_free(&ini_a);

    // Same-count resume (32 -> 32) on a fresh PuffeRL instance.
    Ini ini_b = {0};
    init_all74_adaptive_ini(&ini_b, total_agents, horizon, minibatch_size, 99,
        "resume_all74_test", test_hash, interval, window, "all");
    PuffeRL* p_b = create_pufferl(&ini_b, &ctx);
    check_cond(puf_resume_train_checkpoint(&ini_b, p_b, ckpt_path) == 1,
        "all74 same-count (32->32) resume succeeded");

    bt_u64 res_cdf_dev[BT_NCHARACTERS];
    BtCharStats res_inbox_dev[BT_NCHARACTERS];
    assert(cudaMemcpy(res_cdf_dev, g_gpu.roster_d->config.cdf, sizeof(res_cdf_dev),
        cudaMemcpyDeviceToHost) == cudaSuccess);
    assert(cudaMemcpy(res_inbox_dev, g_gpu.roster_d->inbox, sizeof(res_inbox_dev),
        cudaMemcpyDeviceToHost) == cudaSuccess);

    check_bytes_equal(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf),
        "all74 same-count host cdf byte-exact after resume");
    check_bytes_equal(saved_cdf, res_cdf_dev, sizeof(saved_cdf),
        "all74 same-count device cdf byte-exact after resume");
    check_cond(g_gpu.roster_window.epochs == saved_epochs &&
        g_gpu.roster_window.next == saved_next &&
        g_gpu.roster_window.history != NULL,
        "all74 same-count roster_window epochs/next/history pointer restored");
    check_bytes_equal(saved_history.data(), g_gpu.roster_window.history, hist_bytes,
        "all74 same-count roster_window history byte-exact");
    check_bytes_equal(unflushed_inbox, res_inbox_dev, sizeof(unflushed_inbox),
        "all74 same-count device inbox byte-exact");

    std::vector<RosterEnvSample> resumed_samples;
    capture_roster_samples(p_b, resumed_samples);
    int matches_predicted = 1;
    int differs_from_step0 = 0;
    for (int i = 0; i < total_agents; i++) {
        if (resumed_samples[i].character != expected_resumed_samples[i].character ||
            resumed_samples[i].starting_weapon != expected_resumed_samples[i].starting_weapon ||
            resumed_samples[i].seed != expected_resumed_samples[i].seed) {
            matches_predicted = 0;
        }
        if (resumed_samples[i].character != step0_samples[i].character ||
            resumed_samples[i].starting_weapon != step0_samples[i].starting_weapon ||
            resumed_samples[i].seed != step0_samples[i].seed) {
            differs_from_step0 = 1;
        }
    }
    check_cond(matches_predicted == 1,
        "all74 post-resume puf_reset matches saved draws + restored cdf exactly");
    check_cond(differs_from_step0 == 1,
        "all74 post-resume (character, starting_weapon, seed) did not reset to step-0 sequence");

    char chars_csv[1024];
    snprintf(chars_csv, sizeof(chars_csv), "%s/resume_all74_test_chars.csv", tmp_dir);
    remove(chars_csv);
    puf_write_chars(p_b->vec->envs, chars_csv, p_b->epoch, p_b->global_step);
    check_cond(verify_chars_csv_weights(chars_csv, saved_cdf) == 1,
        "all74 resumed <run_id>_chars.csv retains exact non-uniform adaptive weights");

    close_pufferl(p_b);
    puf_ini_free(&ini_b);

    // Resuming with a resized roster_window (4 -> 8) keeps cdf and safely rebuilds window.
    {
        Ini ini_rw = {0};
        init_all74_adaptive_ini(&ini_rw, total_agents, horizon, minibatch_size, 107,
            "resume_all74_win", test_hash, interval, 8, "all");
        PuffeRL* p_rw = create_pufferl(&ini_rw, &ctx);
        check_cond(puf_resume_train_checkpoint(&ini_rw, p_rw, ckpt_path) == 1,
            "all74 resized roster_window (4->8) resume succeeded");
        check_bytes_equal(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf),
            "all74 resized roster_window preserved adaptive cdf");
        check_cond(g_gpu.roster_window.history == NULL &&
            g_gpu.roster_window.epochs == 0 && g_gpu.roster_window.next == 0,
            "all74 resized roster_window safely rebuilt empty window");
        rollouts(p_rw);
        rollouts(p_rw);
        check_cond(g_gpu.roster_window.history != NULL,
            "all74 resized roster_window updates cleanly on subsequent rollouts");
        close_pufferl(p_rw);
        puf_ini_free(&ini_rw);
    }

    // Mismatched character roster must fail closed in subprocess.
    {
        char cmd[2048];
        snprintf(cmd, sizeof(cmd), "'%s' --try-resume-roster '%s' '%s' 'demon,bull' >/dev/null 2>&1",
            self_exe, ckpt_path, test_hash);
        int rc = system(cmd);
        check_cond(rc != 0, "all74 resume rejects incompatible character roster");
    }

    // Cross-agent-count resume (16 -> 32) on all-74 adaptive.
    {
        char ckpt_16[1024];
        snprintf(ckpt_16, sizeof(ckpt_16), "%s/0000000000001024_all74_16.bin", tmp_dir);

        Ini ini_16 = {0};
        init_all74_adaptive_ini(&ini_16, 16, horizon, 256, 21,
            "resume_all74_16", test_hash, interval, window, "all");
        PuffeRL* p_16 = create_pufferl(&ini_16, &ctx);
        rollouts(p_16);
        train_impl(p_16, NULL);
        rollouts(p_16);
        train_impl(p_16, NULL);
        assert(cudaMemcpy(g_gpu.roster_d->inbox, seeded_inbox, sizeof(seeded_inbox),
            cudaMemcpyHostToDevice) == cudaSuccess);
        rollouts(p_16);
        train_impl(p_16, NULL);
        rollouts(p_16);
        train_impl(p_16, NULL);
        assert(cudaMemcpy(g_gpu.roster_d->inbox, unflushed_inbox, sizeof(unflushed_inbox),
            cudaMemcpyHostToDevice) == cudaSuccess);
        cudaDeviceSynchronize();

        bt_u64 cdf16[BT_NCHARACTERS];
        memcpy(cdf16, g_gpu.roster.config.cdf, sizeof(cdf16));
        std::vector<unsigned char> hist16(hist_bytes);
        memcpy(hist16.data(), g_gpu.roster_window.history, hist_bytes);
        int ep16 = g_gpu.roster_window.epochs;
        int next16 = g_gpu.roster_window.next;
        std::vector<BtRosterDraw> draws16(16);
        assert(cudaMemcpy(draws16.data(), g_gpu.draws_d,
            16 * sizeof(BtRosterDraw), cudaMemcpyDeviceToHost) == cudaSuccess);

        std::vector<RosterEnvSample> want_wide(32);
        for (int i = 0; i < 16; i++) {
            want_wide[i] = predict_next_roster_draw(&g_gpu.roster.config, draws16[i], 0);
        }
        for (int i = 16; i < 32; i++) {
            BtRosterDraw fresh_d;
            bt_roster_seed(&fresh_d, (unsigned int)i);
            want_wide[i] = predict_next_roster_draw(&g_gpu.roster.config, fresh_d, 0);
        }

        puf_save_weights(p_16, ckpt_16);
        puf_save_train_state(&ini_16, p_16, ckpt_16);
        close_pufferl(p_16);
        puf_ini_free(&ini_16);

        Ini ini_32 = {0};
        init_all74_adaptive_ini(&ini_32, 32, horizon, 256, 22,
            "resume_all74_16", test_hash, interval, window, "all");
        PuffeRL* p_32 = create_pufferl(&ini_32, &ctx);
        check_cond(puf_resume_train_checkpoint(&ini_32, p_32, ckpt_16) == 1,
            "all74 cross-agent-count (16->32) resume succeeded");

        bt_u64 cdf32_dev[BT_NCHARACTERS];
        assert(cudaMemcpy(cdf32_dev, g_gpu.roster_d->config.cdf, sizeof(cdf32_dev),
            cudaMemcpyDeviceToHost) == cudaSuccess);
        check_bytes_equal(cdf16, g_gpu.roster.config.cdf, sizeof(cdf16),
            "all74 cross-agent-count (16->32) host cdf byte-exact");
        check_bytes_equal(cdf16, cdf32_dev, sizeof(cdf16),
            "all74 cross-agent-count (16->32) device cdf byte-exact");
        check_cond(g_gpu.roster_window.epochs == ep16 && g_gpu.roster_window.next == next16 &&
            g_gpu.roster_window.history != NULL &&
            memcmp(hist16.data(), g_gpu.roster_window.history, hist_bytes) == 0,
            "all74 cross-agent-count (16->32) roster_window preserved");

        std::vector<BtRosterDraw> draws32(32);
        assert(cudaMemcpy(draws32.data(), g_gpu.draws_d,
            32 * sizeof(BtRosterDraw), cudaMemcpyDeviceToHost) == cudaSuccess);
        std::vector<RosterEnvSample> got_wide;
        capture_roster_samples(p_32, got_wide);
        int wide_ok = 1;
        for (int i = 0; i < 32; i++) {
            if (draws32[i].index != (unsigned int)i ||
                got_wide[i].character >= (unsigned short)BT_NCHARACTERS ||
                got_wide[i].character != want_wide[i].character ||
                got_wide[i].starting_weapon != want_wide[i].starting_weapon ||
                got_wide[i].seed != want_wide[i].seed) {
                wide_ok = 0;
            }
        }
        check_cond(wide_ok == 1,
            "all74 cross-agent-count (16->32) draws[0..15] restored and draws[16..31] deterministically seeded");
        rollouts(p_32);
        train_impl(p_32, NULL);
        close_pufferl(p_32);
        puf_ini_free(&ini_32);
    }
}

static void run_curriculum_and_roster_joint_resume_test(const char* tmp_dir) {
    const int total_agents = 16;
    const int horizon = 16;
    const int minibatch_size = 256;
    const int interval = 2;
    const int window = 4;
    const char* test_hash = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8";

    char ckpt_path[1024];
    snprintf(ckpt_path, sizeof(ckpt_path), "%s/0000000000001024_joint.bin", tmp_dir);
    TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    auto configure_joint = [&](Ini* ini, int seed) {
        init_all74_adaptive_ini(ini, total_agents, horizon, minibatch_size, seed,
            "resume_joint_test", test_hash, interval, window, "all");
        puf_ini_put(ini, "env.curriculum", "auto");
        puf_ini_put(ini, "env.curriculum_start", "0");
        puf_ini_put(ini, "env.curriculum_promote_wave", "8.0");
        puf_ini_put(ini, "env.curriculum_keep_top", "0.25");
        puf_ini_put(ini, "env.curriculum_promote_frac", "0.5");
        puf_ini_put(ini, "env.curriculum_window", "4");
    };

    Ini ini_a = {0};
    configure_joint(&ini_a, 31);
    PuffeRL* p_a = create_pufferl(&ini_a, &ctx);

    rollouts(p_a);
    train_impl(p_a, NULL);
    rollouts(p_a);
    train_impl(p_a, NULL);

    // Inject non-uniform roster stats AND 4 wave-1 D0 episodes at wave=10 to promote 6 envs D0->D1.
    BtCharStats seeded_inbox[BT_NCHARACTERS];
    inject_nonuniform_roster_inbox(seeded_inbox);
    assert(cudaMemcpy(g_gpu.roster_d->inbox, seeded_inbox, sizeof(seeded_inbox),
        cudaMemcpyHostToDevice) == cudaSuccess);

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

    rollouts(p_a);
    train_impl(p_a, NULL);
    puf_reset(p_a->vec->envs);
    cudaDeviceSynchronize();

    bt_u64 saved_cdf[BT_NCHARACTERS];
    memcpy(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf));
    double w_strong = (double)saved_cdf[0] / 4294967296.0;
    double w_weak = (double)(saved_cdf[73] - saved_cdf[72]) / 4294967296.0;
    double uniform = 1.0 / (double)BT_NCHARACTERS;
    check_cond(w_weak > uniform * 1.4 && w_strong < uniform * 0.5,
        "joint curriculum+all74 adaptive cdf non-uniform before save");

    puf_save_weights(p_a, ckpt_path);
    puf_save_train_state(&ini_a, p_a, ckpt_path);
    close_pufferl(p_a);
    puf_ini_free(&ini_a);

    Ini ini_b = {0};
    configure_joint(&ini_b, 32);
    PuffeRL* p_b = create_pufferl(&ini_b, &ctx);
    check_cond(puf_resume_train_checkpoint(&ini_b, p_b, ckpt_path) == 1,
        "joint curriculum+all74 resume succeeded");

    assert(cudaMemcpy(host_envs.data(), p_b->vec->envs,
        (size_t)total_agents * sizeof(Env), cudaMemcpyDeviceToHost) == cudaSuccess);
    int c0 = 0, c1 = 0, c6 = 0;
    for (int i = 0; i < total_agents; i++) {
        if (host_envs[i].state.difficulty == 0) c0++;
        else if (host_envs[i].state.difficulty == 1) c1++;
        else if (host_envs[i].state.difficulty == 6) c6++;
    }
    check_cond(c1 == 6 && c0 == 6 && c6 == 4,
        "joint curriculum+all74 resume restored 6 D1, 6 D0, 4 D6");

    bt_u64 res_cdf_dev[BT_NCHARACTERS];
    assert(cudaMemcpy(res_cdf_dev, g_gpu.roster_d->config.cdf, sizeof(res_cdf_dev),
        cudaMemcpyDeviceToHost) == cudaSuccess);
    check_bytes_equal(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf),
        "joint curriculum+all74 resume restored host cdf byte-exact");
    check_bytes_equal(saved_cdf, res_cdf_dev, sizeof(saved_cdf),
        "joint curriculum+all74 resume restored device cdf byte-exact");

    rollouts(p_b);
    train_impl(p_b, NULL);
    close_pufferl(p_b);
    puf_ini_free(&ini_b);
}

static void run_allzones_resume_test(const char* tmp_dir) {
    const int total_agents = 32;
    const int horizon = 16;
    const int minibatch_size = 512;
    const int interval = 2;
    const int window = 4;
    const char* test_hash = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8";
    TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    // Part 1: Hot-start compatibility: zone=0 single-zone all74 .state -> zones=all all74 config.
    char ckpt_z0[1024];
    snprintf(ckpt_z0, sizeof(ckpt_z0), "%s/0000000000001024_z0_to_allzones.bin", tmp_dir);
    bt_u64 saved_z0_cdf[BT_NCHARACTERS];
    {
        Ini ini_z0 = {0};
        init_all74_adaptive_ini(&ini_z0, total_agents, horizon, minibatch_size, 41,
            "resume_z0_hotstart", test_hash, interval, window, "all");
        puf_ini_put(&ini_z0, "env.zone", "0");
        puf_ini_put(&ini_z0, "env.zones", "");
        PuffeRL* p_z0 = create_pufferl(&ini_z0, &ctx);
        rollouts(p_z0);
        train_impl(p_z0, NULL);
        BtCharStats seeded_inbox[BT_NCHARACTERS];
        inject_nonuniform_roster_inbox(seeded_inbox);
        assert(cudaMemcpy(g_gpu.roster_d->inbox, seeded_inbox, sizeof(seeded_inbox),
            cudaMemcpyHostToDevice) == cudaSuccess);
        rollouts(p_z0);
        train_impl(p_z0, NULL);
        cudaDeviceSynchronize();
        memcpy(saved_z0_cdf, g_gpu.roster.config.cdf, sizeof(saved_z0_cdf));
        puf_save_weights(p_z0, ckpt_z0);
        puf_save_train_state(&ini_z0, p_z0, ckpt_z0);
        close_pufferl(p_z0);
        puf_ini_free(&ini_z0);
    }
    {
        Ini ini_hot = {0};
        init_all74_adaptive_ini(&ini_hot, total_agents, horizon, minibatch_size, 42,
            "resume_z0_hotstart", test_hash, interval, window, "all");
        puf_ini_put(&ini_hot, "env.zone", "0");
        puf_ini_put(&ini_hot, "env.zones", "all");
        PuffeRL* p_hot = create_pufferl(&ini_hot, &ctx);
        check_cond(puf_resume_train_checkpoint(&ini_hot, p_hot, ckpt_z0) == 1,
            "zone=0 legacy v1 .state hot-start into all74 + zones=all succeeded");
        check_bytes_equal(saved_z0_cdf, g_gpu.roster.config.cdf, sizeof(saved_z0_cdf),
            "zone=0 hot-start into zones=all preserved adaptive cdf");

        std::vector<RosterEnvSample> samples;
        capture_roster_samples(p_hot, samples);
        int zc[BT_ZONES] = {0, 0, 0};
        for (int i = 0; i < total_agents; i++) {
            assert(samples[i].zone >= 0 && samples[i].zone < BT_ZONES);
            zc[samples[i].zone]++;
        }
        check_cond(zc[0] > 0 && zc[1] > 0 && zc[2] > 0,
            "zone=0 hot-start into zones=all populated all 3 zones on post-resume reset");
        rollouts(p_hot);
        train_impl(p_hot, NULL);
        close_pufferl(p_hot);
        puf_ini_free(&ini_hot);
    }

    // Part 2: Exact cross-session resume for all74 + zones=all (same-count 32->32 & cross-count 16->32).
    char ckpt_az[1024];
    snprintf(ckpt_az, sizeof(ckpt_az), "%s/0000000000001024_allzones.bin", tmp_dir);
    std::vector<BtZoneDraw> saved_zdraws((size_t)total_agents);
    std::vector<RosterEnvSample> want_az((size_t)total_agents);
    bt_u64 saved_az_cdf[BT_NCHARACTERS];
    {
        Ini ini_az = {0};
        init_all74_adaptive_ini(&ini_az, total_agents, horizon, minibatch_size, 51,
            "resume_allzones_exact", test_hash, interval, window, "all");
        puf_ini_put(&ini_az, "env.zone", "0");
        puf_ini_put(&ini_az, "env.zones", "all");
        PuffeRL* p_az = create_pufferl(&ini_az, &ctx);
        rollouts(p_az);
        train_impl(p_az, NULL);
        BtCharStats seeded_inbox[BT_NCHARACTERS];
        inject_nonuniform_roster_inbox(seeded_inbox);
        assert(cudaMemcpy(g_gpu.roster_d->inbox, seeded_inbox, sizeof(seeded_inbox),
            cudaMemcpyHostToDevice) == cudaSuccess);
        rollouts(p_az);
        train_impl(p_az, NULL);
        puf_reset(p_az->vec->envs);
        cudaDeviceSynchronize();

        memcpy(saved_az_cdf, g_gpu.roster.config.cdf, sizeof(saved_az_cdf));
        std::vector<BtRosterDraw> rdraws((size_t)total_agents);
        assert(cudaMemcpy(rdraws.data(), g_gpu.draws_d,
            (size_t)total_agents * sizeof(BtRosterDraw), cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(saved_zdraws.data(), g_gpu.zone_draws_d,
            (size_t)total_agents * sizeof(BtZoneDraw), cudaMemcpyDeviceToHost) == cudaSuccess);
        for (int i = 0; i < total_agents; i++) {
            want_az[i] = predict_next_roster_draw(&g_gpu.roster.config, rdraws[i], 0);
            BtZoneDraw zp = saved_zdraws[i];
            want_az[i].zone = bt_zone_pick(&g_gpu.zones, &zp);
        }

        puf_save_weights(p_az, ckpt_az);
        puf_save_train_state(&ini_az, p_az, ckpt_az);
        close_pufferl(p_az);
        puf_ini_free(&ini_az);
    }
    {
        Ini ini_az2 = {0};
        init_all74_adaptive_ini(&ini_az2, total_agents, horizon, minibatch_size, 52,
            "resume_allzones_exact", test_hash, interval, window, "all");
        puf_ini_put(&ini_az2, "env.zone", "0");
        puf_ini_put(&ini_az2, "env.zones", "all");
        PuffeRL* p_az2 = create_pufferl(&ini_az2, &ctx);
        check_cond(puf_resume_train_checkpoint(&ini_az2, p_az2, ckpt_az) == 1,
            "all74 + zones=all same-count (32->32) resume succeeded");
        check_bytes_equal(saved_az_cdf, g_gpu.roster.config.cdf, sizeof(saved_az_cdf),
            "all74 + zones=all resume preserved cdf byte-exact");

        std::vector<RosterEnvSample> got_az;
        capture_roster_samples(p_az2, got_az);
        int exact_ok = 1;
        for (int i = 0; i < total_agents; i++) {
            if (got_az[i].character != want_az[i].character ||
                got_az[i].starting_weapon != want_az[i].starting_weapon ||
                got_az[i].seed != want_az[i].seed ||
                got_az[i].zone != want_az[i].zone) {
                exact_ok = 0;
            }
        }
        check_cond(exact_ok == 1,
            "all74 + zones=all post-resume (character, starting_weapon, seed, zone) exact match");
        rollouts(p_az2);
        train_impl(p_az2, NULL);
        close_pufferl(p_az2);
        puf_ini_free(&ini_az2);
    }
}

static void run_dp_rank_seed_isolation_and_resume_test(const char* tmp_dir) {
    const int total_agents = 32;
    const int horizon = 16;
    const int minibatch_size = 512;
    const int interval = 2;
    const int window = 4;
    const char* test_hash = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8";

    TrainContext ctx_r0 = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};
    TrainContext ctx_r1 = {.rank = 1, .world_size = 1, .gpu_id = 0, .artifact_owner = 0, .nccl_id = NULL};

    auto configure_multi = [&](Ini* ini, const char* run_id, int seed, const char* seed_offset_str) {
        init_all74_adaptive_ini(ini, total_agents, horizon, minibatch_size, seed,
            run_id, test_hash, interval, window, "all");
        puf_ini_put(ini, "env.zone", "0");
        puf_ini_put(ini, "env.zones", "all");
        puf_ini_put(ini, "env.seed_offset", seed_offset_str);
        puf_ini_put(ini, "env.snapshot_pool_size", "8");
        puf_ini_put(ini, "env.snapshot_min_wave", "1");
        puf_ini_put(ini, "env.snapshot_start_prob", "0.25");
    };

    char ckpt_r0[1024];
    snprintf(ckpt_r0, sizeof(ckpt_r0), "%s/0000000000001024_dp_r0.bin", tmp_dir);

    /* Rank 0 (seed_offset=0): capture initial samples, snapshot pool RNG, train, save .state. */
    std::vector<RosterEnvSample> r0_init_samples;
    BtRng r0_snap_pool_rng = {0, 0};
    std::vector<BtRng> r0_snap_env_rng((size_t)total_agents);
    bt_u64 saved_cdf[BT_NCHARACTERS];
    size_t hist_bytes = (size_t)window * BT_NCHARACTERS * sizeof(BtCharStats);
    std::vector<unsigned char> saved_hist(hist_bytes);
    size_t rng_bytes = (size_t)total_agents * sizeof(curandStatePhilox4_32_10_t);
    std::vector<unsigned char> r0_post_curand(rng_bytes);
    std::vector<RosterEnvSample> r0_post_samples;

    {
        Ini ini_r0 = {0};
        configure_multi(&ini_r0, "dp_r0_base", 73, "0");
        PuffeRL* p_r0 = create_pufferl(&ini_r0, &ctx_r0);

        check_cond(dict_find(puf_ini_section(&ini_r0, "env", 0), "_dp_rank") == NULL,
            "rank 0 env ini is not polluted with _dp_rank");
        check_cond(g_gpu.dp_rank == 0 && g_gpu.base_off == 0ull,
            "rank 0 seed_offset=0 keeps base_off == 0");

        capture_roster_samples(p_r0, r0_init_samples);
        assert(cudaMemcpy(&r0_snap_pool_rng, g_gpu.snap_pool_rng_d, sizeof(BtRng),
            cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(r0_snap_env_rng.data(), g_gpu.snap_env_rng_d,
            (size_t)total_agents * sizeof(BtRng), cudaMemcpyDeviceToHost) == cudaSuccess);

        /* Verify rank 0, seed_offset=0 matches legacy unshifted init + env_start(puf_reset) bit-for-bit. */
        int legacy_ok = 1;
        for (int i = 0; i < total_agents; i++) {
            BtRosterDraw rd;
            bt_roster_seed(&rd, (unsigned int)i);
            /* Draw #1 in bt_gpu_init_kernel: bt_roster_select */
            int slot1 = bt_roster_slot(&g_gpu.roster.config, &rd);
            unsigned short ch1 = g_gpu.roster.config.chars[slot1];
            if (g_gpu.roster.config.weapons[slot1] == BT_ROSTER_AUTO) {
                (void)bt_roster_weapon(&rd.rng, ch1, 0);
            }
            /* Draw #2 in env_start -> puf_reset -> bt_roster_configure */
            RosterEnvSample want = predict_next_roster_draw(&g_gpu.roster.config, rd, 0);
            BtZoneDraw zd;
            bt_zone_seed(&zd, (unsigned int)i);
            (void)bt_zone_pick(&g_gpu.zones, &zd);
            want.zone = bt_zone_pick(&g_gpu.zones, &zd);
            if (r0_init_samples[i].character != want.character ||
                r0_init_samples[i].starting_weapon != want.starting_weapon ||
                r0_init_samples[i].zone != want.zone ||
                r0_init_samples[i].seed != want.seed) {
                legacy_ok = 0;
            }
        }
        check_cond(legacy_ok == 1,
            "GPU dp_rank=0, seed_offset=0 matches legacy baseline bit-for-bit");

        /* Epoch 0 (step=0 -> skipped), Epoch 1 (epochs=1), then inject stats and run Epoch 2 (triggers update). */
        rollouts(p_r0);
        train_impl(p_r0, NULL);
        rollouts(p_r0);
        train_impl(p_r0, NULL);
        BtCharStats seeded_inbox[BT_NCHARACTERS];
        inject_nonuniform_roster_inbox(seeded_inbox);
        assert(cudaMemcpy(g_gpu.roster_d->inbox, seeded_inbox, sizeof(seeded_inbox),
            cudaMemcpyHostToDevice) == cudaSuccess);
        rollouts(p_r0);
        train_impl(p_r0, NULL);
        cudaDeviceSynchronize();

        check_cond(g_gpu.roster_window.history != NULL,
            "GPU rank 0 roster_window.history allocated before save");
        memcpy(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf));
        memcpy(saved_hist.data(), g_gpu.roster_window.history, hist_bytes);
        puf_save_weights(p_r0, ckpt_r0);
        puf_save_train_state(&ini_r0, p_r0, ckpt_r0);
        close_pufferl(p_r0);
        puf_ini_free(&ini_r0);
    }

    /* Rank 0 reloads ckpt_r0: exact baseline for post-resume comparison. */
    {
        Ini ini_r0_res = {0};
        configure_multi(&ini_r0_res, "dp_r0_base", 73, "0");
        PuffeRL* p_r0_res = create_pufferl(&ini_r0_res, &ctx_r0);
        check_cond(puf_resume_train_checkpoint(&ini_r0_res, p_r0_res, ckpt_r0) == 1,
            "GPU rank 0 resume from ckpt_r0 succeeded");
        capture_roster_samples(p_r0_res, r0_post_samples);
        assert(cudaMemcpy(r0_post_curand.data(), p_r0_res->rng_states[0], rng_bytes,
            cudaMemcpyDeviceToHost) == cudaSuccess);
        close_pufferl(p_r0_res);
        puf_ini_free(&ini_r0_res);
    }

    /* Rank 1 (ctx.rank=1): verify initial isolation AND post-resume cdf parity + draw divergence. */
    {
        Ini ini_r1 = {0};
        configure_multi(&ini_r1, "dp_r0_base", 73, "0");
        PuffeRL* p_r1 = create_pufferl(&ini_r1, &ctx_r1);

        check_cond(dict_find(puf_ini_section(&ini_r1, "env", 0), "_dp_rank") == NULL,
            "rank 1 env ini stays clean (local dict copy used in env_setup)");
        check_cond(g_gpu.dp_rank == 1 && g_gpu.base_off == (bt_u64)total_agents,
            "GPU rank 1 sets base_off == dp_rank * total_agents");

        std::vector<RosterEnvSample> r1_init_samples;
        capture_roster_samples(p_r1, r1_init_samples);
        BtRng r1_snap_pool_rng = {0, 0};
        std::vector<BtRng> r1_snap_env_rng((size_t)total_agents);
        assert(cudaMemcpy(&r1_snap_pool_rng, g_gpu.snap_pool_rng_d, sizeof(BtRng),
            cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(r1_snap_env_rng.data(), g_gpu.snap_env_rng_d,
            (size_t)total_agents * sizeof(BtRng), cudaMemcpyDeviceToHost) == cudaSuccess);

        int init_seed_collisions = 0;
        int init_char_diff = 0;
        int init_zone_diff = 0;
        int snap_env_diff = 0;
        for (int i = 0; i < total_agents; i++) {
            for (int j = 0; j < total_agents; j++) {
                if (r1_init_samples[i].seed == r0_init_samples[j].seed) init_seed_collisions++;
            }
            if (r1_init_samples[i].character != r0_init_samples[i].character) init_char_diff++;
            if (r1_init_samples[i].zone != r0_init_samples[i].zone) init_zone_diff++;
            if (r1_snap_env_rng[i].state != r0_snap_env_rng[i].state) snap_env_diff++;
        }
        check_cond(init_seed_collisions == 0,
            "GPU dp_rank=1 has zero initial env seed overlap with dp_rank=0");
        check_cond(init_char_diff > total_agents / 2 && init_zone_diff > 0,
            "GPU dp_rank=1 initial character and zone sequences diverge from dp_rank=0");
        check_cond(r1_snap_pool_rng.state != r0_snap_pool_rng.state && snap_env_diff == total_agents,
            "GPU dp_rank=1 snapshot_pool pool_rng and all env_rng differ from dp_rank=0");

        /* Resume rank 1 from rank 0's checkpoint (.bin + .bin.state). */
        check_cond(puf_resume_train_checkpoint(&ini_r1, p_r1, ckpt_r0) == 1,
            "GPU rank 1 resume from rank 0 checkpoint succeeded");
        bt_u64 r1_cdf_dev[BT_NCHARACTERS];
        assert(cudaMemcpy(r1_cdf_dev, g_gpu.roster_d->config.cdf, sizeof(r1_cdf_dev),
            cudaMemcpyDeviceToHost) == cudaSuccess);
        check_bytes_equal(saved_cdf, g_gpu.roster.config.cdf, sizeof(saved_cdf),
            "GPU rank 1 resume inherited exact host adaptive cdf from rank 0");
        check_bytes_equal(saved_cdf, r1_cdf_dev, sizeof(saved_cdf),
            "GPU rank 1 resume inherited exact device adaptive cdf from rank 0");
        check_bytes_equal(saved_hist.data(), g_gpu.roster_window.history, hist_bytes,
            "GPU rank 1 resume inherited exact roster_window history from rank 0");

        std::vector<unsigned char> r1_post_curand(rng_bytes);
        assert(cudaMemcpy(r1_post_curand.data(), p_r1->rng_states[0], rng_bytes,
            cudaMemcpyDeviceToHost) == cudaSuccess);
        check_cond(memcmp(r0_post_curand.data(), r1_post_curand.data(), rng_bytes) != 0,
            "GPU rank 1 resume reseeded curand policy RNG distinctly from rank 0");

        std::vector<RosterEnvSample> r1_post_samples;
        capture_roster_samples(p_r1, r1_post_samples);
        int post_seed_collisions = 0;
        int post_char_diff = 0;
        int post_zone_diff = 0;
        for (int i = 0; i < total_agents; i++) {
            for (int j = 0; j < total_agents; j++) {
                if (r1_post_samples[i].seed == r0_post_samples[j].seed) post_seed_collisions++;
            }
            if (r1_post_samples[i].character != r0_post_samples[i].character) post_char_diff++;
            if (r1_post_samples[i].zone != r0_post_samples[i].zone) post_zone_diff++;
        }
        check_cond(post_seed_collisions == 0,
            "GPU rank 1 post-resume env seeds have zero collision with rank 0");
        check_cond(post_char_diff > total_agents / 2 && post_zone_diff > 0,
            "GPU rank 1 post-resume character and zone streams diverge from rank 0");

        rollouts(p_r1);
        train_impl(p_r1, NULL);
        close_pufferl(p_r1);
        puf_ini_free(&ini_r1);
    }

    /* Single-GPU explicit seed_offset=10000: isolates all env/roster/zone/snapshot streams. */
    {
        Ini ini_so = {0};
        configure_multi(&ini_so, "dp_r0_offset", 73, "10000");
        PuffeRL* p_so = create_pufferl(&ini_so, &ctx_r0);
        check_cond(g_gpu.dp_rank == 0 && g_gpu.seed_offset == 10000ull && g_gpu.base_off == 10000ull,
            "GPU seed_offset=10000 sets base_off == 10000");
        std::vector<RosterEnvSample> so_samples;
        capture_roster_samples(p_so, so_samples);
        int so_collisions = 0;
        int so_char_diff = 0;
        for (int i = 0; i < total_agents; i++) {
            for (int j = 0; j < total_agents; j++) {
                if (so_samples[i].seed == r0_init_samples[j].seed) so_collisions++;
            }
            if (so_samples[i].character != r0_init_samples[i].character) so_char_diff++;
        }
        check_cond(so_collisions == 0 && so_char_diff > total_agents / 2,
            "GPU seed_offset=10000 produces zero seed collision and diverges character sampling from baseline");
        close_pufferl(p_so);
        puf_ini_free(&ini_so);
    }

    /* Static single-char config with seed_offset=10000: raw env.state.seed == 10000 + i. */
    {
        Ini ini_static = {0};
        init_minimal_ini(&ini_static, total_agents, horizon, minibatch_size, 73, "dp_static_offset", test_hash);
        puf_ini_put(&ini_static, "env.seed_offset", "10000");
        PuffeRL* p_static = create_pufferl(&ini_static, &ctx_r0);
        std::vector<RosterEnvSample> static_samples;
        capture_roster_samples(p_static, static_samples);
        int exact_seeds = 1;
        for (int i = 0; i < total_agents; i++) {
            if (static_samples[i].seed != (bt_u64)(10000 + i)) exact_seeds = 0;
        }
        check_cond(exact_seeds == 1,
            "GPU static single-char seed_offset=10000 sets raw env.state.seed == 10000 + i");
        close_pufferl(p_static);
        puf_ini_free(&ini_static);
    }
}

static int read_file_contains(const char* path, const char* needle) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz <= 0) {
        fclose(fp);
        return 0;
    }
    fseek(fp, 0, SEEK_SET);
    std::vector<char> buf((size_t)sz + 1, 0);
    size_t nread = fread(buf.data(), 1, (size_t)sz, fp);
    fclose(fp);
    buf[nread] = '\0';
    return strstr(buf.data(), needle) != NULL ? 1 : 0;
}

static void run_cross_world_size_resume_test(const char* tmp_dir) {
    const int total_agents = 16;
    const int horizon = 16;
    const int minibatch_size = 256;
    const char* test_hash = "05fff4189455f74010c5de87b8c59f6581c9f51d5478cdf43d8f5fdcb3f532b8";

    TrainContext ctx_ws1 = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};
    TrainContext ctx_ws4 = {.rank = 0, .world_size = 4, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};

    auto init_ws_ini = [&](Ini* ini, int seed, const char* run_id) {
        init_minimal_ini(ini, total_agents, horizon, minibatch_size, seed, run_id, test_hash);
        puf_ini_put(ini, "train.total_timesteps", "8192");
        puf_ini_put(ini, "env.rw_decay_steps", "8192");
    };

    // Case 1: world_size 1 -> 4 (4 epochs at ws=1 => 1024 cluster steps => 256 local steps, epoch=1 at ws=4).
    char ckpt_1to4[1024];
    snprintf(ckpt_1to4, sizeof(ckpt_1to4), "%s/0000000000001024_ws1.bin", tmp_dir);
    float lr_ws1 = 0.0f, ent_ws1 = 0.0f;
    std::vector<float> decay_ws1;
    {
        Ini ini_1 = {0};
        init_ws_ini(&ini_1, 81, "resume_ws1_to_ws4");
        PuffeRL* p1 = create_pufferl(&ini_1, &ctx_ws1);
        check_cond(p1->dp_stop_d == NULL, "world_size=1 leaves dp_stop_d NULL");
        for (int ep = 0; ep < 4; ep++) {
            rollouts(p1);
            train_impl(p1, NULL);
        }
        puf_sync_schedules(p1, p1->default_stream);
        puf_sync_env_step(p1);
        cudaDeviceSynchronize();
        check_cond(p1->global_step == 1024 && p1->epoch == 4,
            "ws=1 saved at global_step=1024, epoch=4");
        assert(cudaMemcpy(&lr_ws1, p1->muon.lr, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(&ent_ws1, p1->ppo_bufs.ent_coef, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        dump_env_decay_mult(p1, decay_ws1);

        puf_save_weights(p1, ckpt_1to4);
        puf_save_train_state(&ini_1, p1, ckpt_1to4);
        close_pufferl(p1);
        puf_ini_free(&ini_1);
    }

    char meta_1to4[1056];
    snprintf(meta_1to4, sizeof(meta_1to4), "%s.meta.json", ckpt_1to4);
    check_cond(read_file_contains(meta_1to4, "\"world_size\": 1")
            && read_file_contains(meta_1to4, "\"global_step\": 1024")
            && read_file_contains(meta_1to4, "\"agent_steps\": 1024"),
        "ws=1 .meta.json records world_size=1, global_step=1024, agent_steps=1024");

    {
        Ini ini_4 = {0};
        init_ws_ini(&ini_4, 82, "resume_ws1_to_ws4");
        PuffeRL* p4 = create_pufferl(&ini_4, &ctx_ws4);
        check_cond(p4->dp_stop_d != NULL, "world_size=4 allocates device dp_stop_d");
        check_cond(puf_resume_train_checkpoint(&ini_4, p4, ckpt_1to4) == 1,
            "cross-world-size (1->4) resume succeeded");
        check_cond(p4->global_step == 256
                && p4->global_step * p4->hypers.world_size == 1024
                && p4->last_log_step == 256
                && p4->epoch == 1,
            "cross-world-size (1->4) preserves exact cluster agent_steps=1024 (local=256, epoch=1)");

        float lr_res = 0.0f, ent_res = 0.0f;
        assert(cudaMemcpy(&lr_res, p4->muon.lr, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(&ent_res, p4->ppo_bufs.ent_coef, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        check_cond(fabsf(lr_res - lr_ws1) < 1e-7f && fabsf(ent_res - ent_ws1) < 1e-7f,
            "cross-world-size (1->4) LR and ent_coef annealing continuity exact");

        std::vector<float> decay_res;
        dump_env_decay_mult(p4, decay_res);
        check_cond(decay_res.size() == decay_ws1.size() && fabsf(decay_res[0] - decay_ws1[0]) < 1e-6f,
            "cross-world-size (1->4) rw_decay_mult continuity exact");

        close_pufferl(p4);
        puf_ini_free(&ini_4);
    }

    // Case 2: world_size 4 -> 1 (2 epochs at ws=4 => 512 local steps, 2048 cluster steps => 2048 local steps, epoch=8 at ws=1).
    char ckpt_4to1[1024];
    snprintf(ckpt_4to1, sizeof(ckpt_4to1), "%s/0000000000000512_ws4.bin", tmp_dir);
    float lr_ws4 = 0.0f, ent_ws4 = 0.0f;
    std::vector<float> decay_ws4;
    {
        Ini ini_4 = {0};
        init_ws_ini(&ini_4, 91, "resume_ws4_to_ws1");
        PuffeRL* p4 = create_pufferl(&ini_4, &ctx_ws4);
        for (int ep = 0; ep < 2; ep++) {
            rollouts(p4);
            train_impl(p4, NULL);
        }
        puf_sync_schedules(p4, p4->default_stream);
        puf_sync_env_step(p4);
        cudaDeviceSynchronize();
        check_cond(p4->global_step == 512 && p4->epoch == 2,
            "ws=4 saved at global_step=512, epoch=2 (agent_steps=2048)");
        assert(cudaMemcpy(&lr_ws4, p4->muon.lr, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(&ent_ws4, p4->ppo_bufs.ent_coef, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        dump_env_decay_mult(p4, decay_ws4);

        puf_save_weights(p4, ckpt_4to1);
        puf_save_train_state(&ini_4, p4, ckpt_4to1);
        close_pufferl(p4);
        puf_ini_free(&ini_4);
    }

    char meta_4to1[1056];
    snprintf(meta_4to1, sizeof(meta_4to1), "%s.meta.json", ckpt_4to1);
    check_cond(read_file_contains(meta_4to1, "\"world_size\": 4")
            && read_file_contains(meta_4to1, "\"global_step\": 512")
            && read_file_contains(meta_4to1, "\"agent_steps\": 2048"),
        "ws=4 .meta.json records world_size=4, global_step=512, agent_steps=2048");

    {
        Ini ini_1 = {0};
        init_ws_ini(&ini_1, 92, "resume_ws4_to_ws1");
        PuffeRL* p1 = create_pufferl(&ini_1, &ctx_ws1);
        check_cond(puf_resume_train_checkpoint(&ini_1, p1, ckpt_4to1) == 1,
            "cross-world-size (4->1) resume succeeded");
        check_cond(p1->global_step == 2048
                && p1->global_step * p1->hypers.world_size == 2048
                && p1->last_log_step == 2048
                && p1->epoch == 8,
            "cross-world-size (4->1) preserves exact cluster agent_steps=2048 (local=2048, epoch=8)");

        float lr_res = 0.0f, ent_res = 0.0f;
        assert(cudaMemcpy(&lr_res, p1->muon.lr, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        assert(cudaMemcpy(&ent_res, p1->ppo_bufs.ent_coef, sizeof(float), cudaMemcpyDeviceToHost) == cudaSuccess);
        check_cond(fabsf(lr_res - lr_ws4) < 1e-7f && fabsf(ent_res - ent_ws4) < 1e-7f,
            "cross-world-size (4->1) LR and ent_coef annealing continuity exact");

        std::vector<float> decay_res;
        dump_env_decay_mult(p1, decay_res);
        check_cond(decay_res.size() == decay_ws4.size() && fabsf(decay_res[0] - decay_ws4[0]) < 1e-6f,
            "cross-world-size (4->1) rw_decay_mult continuity exact");

        close_pufferl(p1);
        puf_ini_free(&ini_1);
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
    if (argc == 5 && strcmp(argv[1], "--try-resume-roster") == 0) {
        TrainContext ctx = {.rank = 0, .world_size = 1, .gpu_id = 0, .artifact_owner = 1, .nccl_id = NULL};
        Ini ini = {0};
        init_all74_adaptive_ini(&ini, 32, 16, 512, 78, "resume_try_roster", argv[3], 2, 4, argv[4]);
        PuffeRL* p = create_pufferl(&ini, &ctx);
        puf_resume_train_checkpoint(&ini, p, argv[2]);
        close_pufferl(p);
        puf_ini_free(&ini);
        return 0;
    }

    const char* tmp_base = getenv("TMPDIR");
    if (tmp_base == NULL || tmp_base[0] == '\0') tmp_base = "/tmp";
    char tmpl[1024];
    snprintf(tmpl, sizeof(tmpl), "%s/brotato_resume_test_XXXXXX", tmp_base);
    char* tmp_dir = mkdtemp(tmpl);
    assert(tmp_dir && "mkdtemp failed");
    printf("Running test_brotato_resume in %s\n", tmp_dir);

    run_exact_resume_test(tmp_dir);
    run_curriculum_resume_test(tmp_dir);
    run_legacy_hash_resume_test(argv[0], tmp_dir);
    run_all74_adaptive_resume_test(argv[0], tmp_dir);
    run_curriculum_and_roster_joint_resume_test(tmp_dir);
    run_allzones_resume_test(tmp_dir);
    run_dp_rank_seed_isolation_and_resume_test(tmp_dir);
    run_cross_world_size_resume_test(tmp_dir);

    printf("test_brotato_resume: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
