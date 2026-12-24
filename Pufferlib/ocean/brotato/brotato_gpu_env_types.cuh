#pragma once

#ifndef PUF_BACKEND
#define PUF_BACKEND PUF_GPU
#endif

#include <cuda_runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BT_GPU_OBS_T_DEFINED
#define BT_GPU_OBS_T_DEFINED
typedef float obs_t;
#endif

#include "pufferenv.h"

#ifndef BT_CUDA
#define BT_CUDA 1
#endif
#include "brotato_rng.h"

#if defined(BTFW_EXPERIMENTAL_LANE_SCHED)
#define BTF_NO_NAME_STUBS 1
#define BTFW_NO_COMBAT 1
#include "brotato_gpu_warp.cuh"
#else
#include "brotato_core.h"
#endif

#if defined(__CUDA_ARCH__)
static inline unsigned short bt_character_id_from_name(const char* name) { (void)name; return 0xFFFFu; }
static inline unsigned short bt_weapon_id_from_name(const char* name) { (void)name; return 0xFFFFu; }
static inline const char* bt_stat_display_name(int stat) { (void)stat; return "?"; }
static inline const char* bt_character_token(unsigned short id) { (void)id; return "?"; }
#endif

#ifndef NUM_ATNS
#define NUM_ATNS 1
#endif
#ifndef ACT_SIZES
#define ACT_SIZES {BT_ACTIONS}
#endif
#ifndef OBS_SIZE
#define OBS_SIZE BT_OBS_SIZE
#endif

#define BT_GPU_BLOCK 128
static inline int bt_gpu_grid(int n) {
    return (n + BT_GPU_BLOCK - 1) / BT_GPU_BLOCK;
}

#include "brotato_roster_training.h"

typedef struct Env {
    union {
        BtState state;
        struct Log log;
    };
    Agent agents[1];
    int tag;
    int boundary_reached;
    int num_agents;
    unsigned int rng;
    float curr_seen_fn;
    float curr_seen_fp;
    BtStepStats steps;
} Env;

static inline void bt_gpu_check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) {
        fprintf(stderr, "Brotato CUDA error (%s): %s\n", what, cudaGetErrorString(err));
        exit(1);
    }
}

#include "brotato_cuda_layout.cuh"
#include "brotato_curriculum.h"

static_assert(sizeof(BtState) % sizeof(bt_u64) == 0, "BtState size must be 8-byte aligned");

static __device__ void bt_gpu_write_mask(BtState* s, unsigned char* row, int mask_size) {
    if (row == 0 || mask_size <= 0) return;
    bt_action_mask(s, row);
    for (int a = BT_ACTIONS; a < mask_size; a++) row[a] = 0;
}

/* TU-local device latch so brotato_env.o and brotato_eval.o link without symbol collision. */
static __device__ unsigned long long btf_cap_fault_mask = 0ull;
static __device__ unsigned int btf_cap_fault_env = 0xFFFFFFFFu;

static __device__ void bt_gpu_cap_latch(BtState* s, int env) {
    unsigned long long m = bt_capacity_mask(s);
    if (m == 0ull) return;
    atomicOr(&btf_cap_fault_mask, m);
    atomicCAS(&btf_cap_fault_env, 0xFFFFFFFFu, (unsigned int)env);
    printf("brotato: capacity loss env=%d wave=%d mask=0x%016llx\n",
           env, (int)s->wave, m);
    __trap();
}

static inline int bt_gpu_cap_faulted(const char* where) {
    unsigned long long mask = 0ull;
    unsigned int env = 0xFFFFFFFFu;
    bt_gpu_check(cudaMemcpyFromSymbol(&mask, btf_cap_fault_mask, sizeof(mask)),
                 "cap fault mask read");
    bt_gpu_check(cudaMemcpyFromSymbol(&env, btf_cap_fault_env, sizeof(env)),
                 "cap fault env read");
    if (mask == 0ull) return 0;
    int first = __builtin_ctzll(mask);
    fprintf(stderr,
        "Brotato CUDA capacity loss (fidelity bound reached): %s\n"
        "  first faulting env %u, loss mask 0x%016llx, first class bit %d\n"
        "  a fixed table rejected work the source accepts -> the env is truncated;\n"
        "  refusing to continue rather than train on a truncated simulation.\n",
        where, env, mask, first);
    return 1;
}

static inline void bt_gpu_cap_reset(void) {
    unsigned long long z = 0ull;
    unsigned int e = 0xFFFFFFFFu;
    bt_gpu_check(cudaMemcpyToSymbol(btf_cap_fault_mask, &z, sizeof(z)), "cap fault mask reset");
    bt_gpu_check(cudaMemcpyToSymbol(btf_cap_fault_env, &e, sizeof(e)), "cap fault env reset");
}
