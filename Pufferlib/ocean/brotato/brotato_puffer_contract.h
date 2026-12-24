#pragma once

#define BT_CONTRACT_OBS_SIZE  875
#define BT_CONTRACT_NUM_ATNS  1
#define BT_CONTRACT_ACTIONS   56
#define BT_CONTRACT_RW_NTERMS 8

#define BT_CONTRACT_LOG_FIELDS \
    float perf; \
    float score; \
    float episode_return; \
    float episode_length; \
    float n; \
    float endless_wave; \
    float rw_total; \
    float rw[BT_CONTRACT_RW_NTERMS]; \
    float start_wave; \
    float snapshot_starts; \
    float perf_snapshot; \
    float episode_return_snapshot; \
    float entity_truncations, elite_slot_warnings; \
    float projectile_truncations, enemy_queue_wraps, summon_queue_wraps; \
    float shop_actions; \
    float shop_visits; \
    float shop_budget_hits; \
    float rew_kill; \
    float rew_wave; \
    float rew_death; \
    float rew_buy; \
    float rew_upgrade; \
    float rew_shaping; \
    float rew_gold;

#ifdef PUFFER_BROTATO_CONTRACT_VERIFY

#include <stddef.h>

struct BtContractLog {
    BT_CONTRACT_LOG_FIELDS
};

#define BT_ASSERT_LOG_FIELD(field) \
    static_assert(offsetof(struct Log, field) == offsetof(struct BtContractLog, field), \
                  "brotato_puffer_contract Log offset mismatch: " #field)

static_assert(sizeof(struct Log) == sizeof(struct BtContractLog),
              "brotato_puffer_contract sizeof(Log) mismatch");
static_assert(BT_OBS_SIZE == BT_CONTRACT_OBS_SIZE, "OBS_SIZE contract mismatch");
static_assert(BT_ACTIONS == BT_CONTRACT_ACTIONS, "ACT_SIZES contract mismatch");
static_assert(NUM_ATNS == BT_CONTRACT_NUM_ATNS, "NUM_ATNS contract mismatch");
static_assert(BT_RW_NTERMS == BT_CONTRACT_RW_NTERMS, "BT_RW_NTERMS contract mismatch");
BT_ASSERT_LOG_FIELD(perf);
BT_ASSERT_LOG_FIELD(score);
BT_ASSERT_LOG_FIELD(episode_return);
BT_ASSERT_LOG_FIELD(episode_length);
BT_ASSERT_LOG_FIELD(n);
BT_ASSERT_LOG_FIELD(endless_wave);
BT_ASSERT_LOG_FIELD(rw_total);
BT_ASSERT_LOG_FIELD(rw);
BT_ASSERT_LOG_FIELD(start_wave);
BT_ASSERT_LOG_FIELD(snapshot_starts);
BT_ASSERT_LOG_FIELD(perf_snapshot);
BT_ASSERT_LOG_FIELD(episode_return_snapshot);
BT_ASSERT_LOG_FIELD(entity_truncations);
BT_ASSERT_LOG_FIELD(elite_slot_warnings);
BT_ASSERT_LOG_FIELD(projectile_truncations);
BT_ASSERT_LOG_FIELD(enemy_queue_wraps);
BT_ASSERT_LOG_FIELD(summon_queue_wraps);
BT_ASSERT_LOG_FIELD(shop_actions);
BT_ASSERT_LOG_FIELD(shop_visits);
BT_ASSERT_LOG_FIELD(shop_budget_hits);
BT_ASSERT_LOG_FIELD(rew_kill);
BT_ASSERT_LOG_FIELD(rew_wave);
BT_ASSERT_LOG_FIELD(rew_death);
BT_ASSERT_LOG_FIELD(rew_buy);
BT_ASSERT_LOG_FIELD(rew_upgrade);
BT_ASSERT_LOG_FIELD(rew_shaping);
BT_ASSERT_LOG_FIELD(rew_gold);
#undef BT_ASSERT_LOG_FIELD

#else

#define PUF_BACKEND PUF_GPU
#define PUF_HAS_ACTION_MASK_BIND 1
#define PUF_HAS_VEC_LOG_EXTRA 1
#define PUF_HAS_CHAR_LOG 1
#define PUF_HAS_STEP_HOOK 1
#define PUF_HAS_ENV_STATE_HOOK 1
#define PUF_HAS_VEC_LOG_SUM 1

#include <cuda_runtime.h>
#include <stddef.h>

typedef float obs_t;

#include "pufferenv.h"

struct Log {
    BT_CONTRACT_LOG_FIELDS
};

#define NUM_ATNS  BT_CONTRACT_NUM_ATNS
#define ACT_SIZES {BT_CONTRACT_ACTIONS}
#define OBS_SIZE  BT_CONTRACT_OBS_SIZE

Env* puf_vec_create(int n, Dict* env_kwargs,
    obs_t* observations, float* actions, float* rewards, float* terminals);
void puf_bind_stream(cudaStream_t stream);
void puf_vec_log_sum(Env* envs, float* scratch_d, Log* out_h, int total_agents, int clear);
void puf_vec_log_extra(Env* envs, int count, Dict* out);
void puf_clear_chars(Env* envs, int count);
void puf_write_chars(Env* envs, const char* path, long epoch, long steps);
void puf_on_step(Env* envs, int count, long global_step);
size_t puf_env_state_save(Env* envs, int count, void** out_buf);
void puf_env_state_load(Env* envs, int count, const void* buf, size_t nbytes);
unsigned char bt_env_shop_lock_toggle_cap(Dict* env_sec);
int bt_gpu_eval_cli(int argc, char** argv);

#endif
