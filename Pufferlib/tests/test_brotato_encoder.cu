// Integration test and numerical gradient check for ocean/brotato/brotato_net.cu.
//
// Compile and run:
//   nvcc -O2 -std=c++17 -arch=sm_120 -DPRECISION_FLOAT -DPUFFER_BROTATO \
//     -I. -Isrc -Iocean/brotato -Ivendor tests/test_brotato_encoder.cu \
//     -lcublas -lcurand -lm -o /tmp/test_brotato_encoder
//   /tmp/test_brotato_encoder

#include <cuda_runtime.h>
#include <cuda_bf16.h>
#include <cublas_v2.h>
#include <curand.h>

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

typedef float precision_t;
constexpr cudaDataType_t CUBLAS_PRECISION = CUDA_R_32F;
constexpr cublasComputeType_t CUBLAS_COMPUTE = CUBLAS_COMPUTE_32F;
#define to_float(x) (x)
#define from_float(x) (x)

#define PUF_MAX_DIMS 8
#define BLOCK_SIZE 256
static inline int grid_size(int N) { return (N + BLOCK_SIZE - 1) / BLOCK_SIZE; }

typedef struct { float* data; int64_t shape[PUF_MAX_DIMS]; } Float;
typedef struct { precision_t* data; int64_t shape[PUF_MAX_DIMS]; } Prec;
typedef unsigned long ulong;

__host__ __device__ static inline int ndim(const int64_t* shape) {
    int n = 0;
    while (n < PUF_MAX_DIMS && shape[n] != 0) n++;
    return n;
}
__host__ __device__ static inline int64_t numel(const int64_t* shape) {
    int64_t n = 1;
    for (int i = 0; i < PUF_MAX_DIMS && shape[i] != 0; i++) n *= shape[i];
    return n;
}
__host__ __device__ static inline int batch_size(const int64_t* shape) {
    int d = ndim(shape);
    int b = 1;
    for (int i = 0; i < d - 2; i++) b *= (int)shape[i];
    return b;
}

typedef struct {
    void** ptr;
    int64_t shape[PUF_MAX_DIMS];
    size_t elem_size;
} TestAllocEntry;

typedef struct {
    TestAllocEntry regs[64];
    int num_regs;
    void* base;
    size_t total_bytes;
} Allocator;

static void alloc_register(Allocator* a, Prec* p) {
    assert(a->num_regs < 64);
    TestAllocEntry* e = &a->regs[a->num_regs++];
    e->ptr = (void**)&p->data;
    memcpy(e->shape, p->shape, sizeof(e->shape));
    e->elem_size = sizeof(precision_t);
}

static void alloc_commit(Allocator* a) {
    size_t off = 0;
    for (int i = 0; i < a->num_regs; i++) {
        size_t sz = (size_t)numel(a->regs[i].shape) * a->regs[i].elem_size;
        off = (off + 15) & ~(size_t)15;
        off += sz;
    }
    a->total_bytes = off;
    assert(cudaMalloc(&a->base, a->total_bytes) == cudaSuccess);
    assert(cudaMemset(a->base, 0, a->total_bytes) == cudaSuccess);
    off = 0;
    for (int i = 0; i < a->num_regs; i++) {
        size_t sz = (size_t)numel(a->regs[i].shape) * a->regs[i].elem_size;
        off = (off + 15) & ~(size_t)15;
        *a->regs[i].ptr = (char*)a->base + off;
        off += sz;
    }
}

static cublasHandle_t g_cublas = NULL;
static cublasHandle_t cublas_handle(cudaStream_t stream) {
    cublasSetStream(g_cublas, stream);
    return g_cublas;
}

static void cublasGemmExDense(cublasOperation_t op_a, cublasOperation_t op_b,
        int M, int N, int K, void* A, void* B, void* C,
        cudaStream_t stream, float alpha = 1.0f, float beta = 0.0f) {
    int lda = (op_a == CUBLAS_OP_N) ? K : M;
    int ldb = (op_b == CUBLAS_OP_N) ? N : K;
    cublasStatus_t st = cublasGemmEx(cublas_handle(stream), op_b, op_a, N, M, K, &alpha,
        B, CUBLAS_PRECISION, ldb, A, CUBLAS_PRECISION, lda, &beta,
        C, CUBLAS_PRECISION, N, CUBLAS_COMPUTE, CUBLAS_GEMM_DEFAULT);
    assert(st == CUBLAS_STATUS_SUCCESS);
}

static void puf_mm(Prec* a, Prec* b, Prec* out, cudaStream_t stream,
        float alpha = 1.0f, float beta = 0.0f) {
    int M = batch_size(a->shape) * (int)a->shape[ndim(a->shape) - 2];
    int K = (int)a->shape[ndim(a->shape) - 1];
    int N = (int)b->shape[ndim(b->shape) - 2];
    cublasGemmExDense(CUBLAS_OP_N, CUBLAS_OP_T, M, N, K,
        a->data, b->data, out->data, stream, alpha, beta);
}

static void puf_mm_tn(Prec* a, Prec* b, Prec* out, cudaStream_t stream,
        float alpha = 1.0f, float beta = 0.0f) {
    int M = (int)a->shape[ndim(a->shape) - 1];
    int K = batch_size(a->shape) * (int)a->shape[ndim(a->shape) - 2];
    int N = (int)b->shape[ndim(b->shape) - 1];
    cublasGemmExDense(CUBLAS_OP_T, CUBLAS_OP_N, M, N, K,
        a->data, b->data, out->data, stream, alpha, beta);
}

static void puf_mm_nn(Prec* a, Prec* b, Prec* out, cudaStream_t stream,
        float alpha = 1.0f, float beta = 0.0f) {
    int M = batch_size(a->shape) * (int)a->shape[ndim(a->shape) - 2];
    int K = (int)a->shape[ndim(a->shape) - 1];
    int N = (int)b->shape[ndim(b->shape) - 1];
    cublasGemmExDense(CUBLAS_OP_N, CUBLAS_OP_N, M, N, K,
        a->data, b->data, out->data, stream, alpha, beta);
}

static void puf_copy(Prec* dst, Prec* src, cudaStream_t stream) {
    assert(cudaMemcpyAsync(dst->data, src->data,
        (size_t)numel(src->shape) * sizeof(precision_t),
        cudaMemcpyDeviceToDevice, stream) == cudaSuccess);
}

__global__ static void cast(precision_t* dst, const float* src, long n) {
    long i = (long)blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) dst[i] = from_float(src[i]);
}

static void puf_normal_init(Prec* dst, float std, ulong seed, cudaStream_t stream) {
    long n = (long)numel(dst->shape);
    long rand_count = (n % 2 == 0) ? n : n + 1;
    float* buf;
    assert(cudaMalloc(&buf, (size_t)rand_count * sizeof(float)) == cudaSuccess);
    curandGenerator_t gen;
    curandCreateGenerator(&gen, CURAND_RNG_PSEUDO_DEFAULT);
    curandSetPseudoRandomGeneratorSeed(gen, seed);
    curandGenerateNormal(gen, buf, (size_t)rand_count, 0.0f, std);
    curandDestroyGenerator(gen);
    cast<<<grid_size((int)n), BLOCK_SIZE, 0, stream>>>(dst->data, buf, n);
    cudaFree(buf);
}

static void puf_kaiming_init(Prec* dst, float gain, ulong seed, cudaStream_t stream) {
    int fan_in = (int)dst->shape[ndim(dst->shape) - 1];
    float std = gain / sqrtf((float)fan_in);
    puf_normal_init(dst, std, seed, stream);
}

typedef void (*init_weights_fn)(void*, ulong*, cudaStream_t);
typedef void (*reg_params_fn)(void*, Allocator*);
typedef void (*reg_train_fn)(void*, void*, Allocator*, Allocator*, int);
typedef void (*reg_rollout_fn)(void*, void*, Allocator*, int);
typedef void* (*create_weights_fn)(void*);
typedef Prec (*forward_fn)(void*, void*, Prec, cudaStream_t);
typedef void (*encoder_backward_fn)(void*, void*, Prec, cudaStream_t);

struct Encoder {
    forward_fn forward;
    encoder_backward_fn backward;
    init_weights_fn init_weights;
    reg_params_fn reg_params;
    reg_train_fn reg_train;
    reg_rollout_fn reg_rollout;
    create_weights_fn create_weights;
    int in_dim, out_dim;
    size_t activation_size;
};

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_net.cu"

static int g_checks = 0;
static int g_failures = 0;
static void check(int cond, const char* msg) {
    g_checks++;
    if (!cond) { g_failures++; printf("  FAIL: %s\n", msg); }
}

static BtState g_state;

static double compute_loss(Encoder* enc, void* w, void* acts, Prec obs_d,
        const std::vector<float>& d_out_h, int B, int H) {
    Prec out = enc->forward(w, acts, obs_d, 0);
    cudaDeviceSynchronize();
    std::vector<float> out_h((size_t)B * H);
    cudaMemcpy(out_h.data(), out.data, out_h.size() * sizeof(float), cudaMemcpyDeviceToHost);
    double loss = 0.0;
    for (size_t i = 0; i < out_h.size(); i++) loss += (double)out_h[i] * (double)d_out_h[i];
    return loss;
}

static void check_param_grad(Encoder* enc, void* w, void* acts, Prec obs_d,
        const std::vector<float>& d_out_h, int B, int H,
        float* param_d, const float* grad_d, const std::vector<int>& indices,
        const char* label) {
    std::vector<float> grad_h(indices.size());
    int ok = 1;
    double max_err = 0.0;
    const float eps = 1e-3f;
    for (size_t k = 0; k < indices.size(); k++) {
        int idx = indices[k];
        float orig = 0.0f, analytic = 0.0f;
        cudaMemcpy(&orig, param_d + idx, sizeof(float), cudaMemcpyDeviceToHost);
        cudaMemcpy(&analytic, grad_d + idx, sizeof(float), cudaMemcpyDeviceToHost);

        float plus = orig + eps, minus = orig - eps;
        cudaMemcpy(param_d + idx, &plus, sizeof(float), cudaMemcpyHostToDevice);
        double lp = compute_loss(enc, w, acts, obs_d, d_out_h, B, H);
        cudaMemcpy(param_d + idx, &minus, sizeof(float), cudaMemcpyHostToDevice);
        double lm = compute_loss(enc, w, acts, obs_d, d_out_h, B, H);
        cudaMemcpy(param_d + idx, &orig, sizeof(float), cudaMemcpyHostToDevice);

        double numeric = (lp - lm) / (2.0 * eps);
        double err = fabs(numeric - (double)analytic);
        double tol = 2e-3 * (1.0 + fabs(numeric) + fabs((double)analytic));
        if (err > max_err) max_err = err;
        if (err > tol) {
            printf("  FAIL %s[%d]: analytic=%.6f numeric=%.6f err=%.6f\n",
                   label, idx, analytic, numeric, err);
            ok = 0;
        }
    }
    check(ok, label);
    printf("  %s: max_err=%.6g (%zu probes)\n", label, max_err, indices.size());
}

int main(void) {
    setbuf(stdout, NULL);
    assert(cublasCreate(&g_cublas) == CUBLAS_STATUS_SUCCESS);

    printf("[1] bf16 lossless round-trip for every character/item/weapon ID\n");
    {
        int bad = 0;
        for (int c = 0; c < BT_NCHARACTERS; c++) {
            float vf = __bfloat162float(__float2bfloat16((float)(c + 1)));
            int dec = (int)floorf(vf + 0.5f);
            if (dec != c + 1) bad++;
        }
        for (int w = 0; w < BT_NWEAPONS; w++) {
            float lo = __bfloat162float(__float2bfloat16((float)((w & 127) + 1)));
            float hi = __bfloat162float(__float2bfloat16((float)(w >> 7)));
            int dec = (int)floorf(lo + 0.5f) + ((int)floorf(hi + 0.5f) << 7);
            if (dec != w + 1) bad++;
        }
        for (int it = 0; it < BT_NITEMS; it++) {
            float lo = __bfloat162float(__float2bfloat16((float)((it & 127) + 1)));
            float hi = __bfloat162float(__float2bfloat16((float)(it >> 7)));
            int dec = (int)floorf(lo + 0.5f) + ((int)floorf(hi + 0.5f) << 7);
            if (dec != it + 1) bad++;
        }
        for (int ek = 0; ek < BT_NKINDS; ek++) {
            float vf = __bfloat162float(__float2bfloat16((float)(ek + 1)));
            int dec = (int)floorf(vf + 0.5f);
            if (dec != ek + 1) bad++;
        }
        check(bad == 0, "all 74 characters, 320 weapons, 294 items, 128 enemies survive bf16 round-trip with 0 collisions");
    }

    printf("[2] numerical gradient check on real BtState v6 observations\n");
    const int B_seg = 2, TT = 2;
    const int B = B_seg * TT;
    const int H = 32;

    Encoder enc = {};
    enc.in_dim = BT_OBS_SIZE;
    enc.out_dim = H;
    create_brotato_encoder(&enc);

    BrotatoEncoderWeights* w = (BrotatoEncoderWeights*)enc.create_weights(&enc);
    Allocator params = {}, acts_alloc = {}, grads_alloc = {};
    enc.reg_params(w, &params);
    alloc_commit(&params);

    BrotatoEncoderActivations* acts = (BrotatoEncoderActivations*)calloc(1, enc.activation_size);
    enc.reg_train(w, acts, &acts_alloc, &grads_alloc, B);
    alloc_commit(&acts_alloc);
    alloc_commit(&grads_alloc);

    ulong seed = 42;
    enc.init_weights(w, &seed, 0);
    cudaDeviceSynchronize();

    /* Build 4 real v6 observations via bt_core_observe covering low & high (>256) IDs. */
    std::vector<float> obs_h((size_t)B * BT_OBS_SIZE, 0.0f);
    unsigned short chars[4] = { BT_CHARACTER_DEMON, BT_CHARACTER_KNIGHT, BT_CHARACTER_BULL, (unsigned short)(BT_NCHARACTERS - 1) };
    unsigned short wpns[4]  = { 0, 128, 257, (unsigned short)(BT_NWEAPONS - 1) };
    unsigned short items[4] = { 0, 127, 256, (unsigned short)(BT_NITEMS - 1) };
    unsigned char ekinds[4] = { 0, 34, 101, (unsigned char)(BT_NKINDS - 1) };

    for (int b = 0; b < B; b++) {
        bt_core_init(&g_state, (bt_u64)(100 + b), 0, 1, chars[b], BT_WEAPON_NONE);
        if (b != 2) {
            g_state.wpn_id[0] = wpns[b];
            g_state.wpn_id[1] = wpns[(b + 1) % 4];
            g_state.wpn_count = 2;
        }
        g_state.e_used = 2;
        bt_enemy_set_alive(&g_state, 0, 1);
        g_state.ekind[0] = ekinds[b];
        g_state.ex[0] = g_state.px + 40.0f; g_state.ey[0] = g_state.py;
        g_state.ehp[0] = 50.0f; g_state.emax[0] = 100.0f;
        bt_enemy_set_alive(&g_state, 1, 1);
        g_state.ekind[1] = ekinds[(b + 1) % 4];
        g_state.ex[1] = g_state.px + 90.0f; g_state.ey[1] = g_state.py;
        g_state.ehp[1] = 50.0f; g_state.emax[1] = 100.0f;
        g_state.phase = 1;
        g_state.shop_kind[0] = BT_SHOP_ITEM;
        g_state.shop_id[0] = items[b];
        g_state.shop_kind[1] = BT_SHOP_WEAPON;
        g_state.shop_id[1] = wpns[(b + 2) % 4];
        g_state.crate_kind = (b & 1) ? BT_SHOP_WEAPON : BT_SHOP_ITEM;
        g_state.crate_id = (b & 1) ? wpns[b] : items[b];
        g_state.item_owned[items[b]] = (unsigned short)(b + 1);
        bt_core_observe(&g_state, &obs_h[(size_t)b * BT_OBS_SIZE]);
    }

    float* obs_dev = NULL;
    assert(cudaMalloc(&obs_dev, obs_h.size() * sizeof(float)) == cudaSuccess);
    assert(cudaMemcpy(obs_dev, obs_h.data(), obs_h.size() * sizeof(float), cudaMemcpyHostToDevice) == cudaSuccess);
    Prec obs_p = {.data = obs_dev, .shape = {B, BT_OBS_SIZE}};

    /* Deterministic upstream gradient d_out [B_seg, TT, H] (3D, matching network.backward). */
    std::vector<float> d_out_h((size_t)B * H);
    for (size_t i = 0; i < d_out_h.size(); i++) {
        d_out_h[i] = sinf((float)(i * 13 + 7) * 0.17f);
    }
    float* d_out_dev = NULL;
    assert(cudaMalloc(&d_out_dev, d_out_h.size() * sizeof(float)) == cudaSuccess);
    assert(cudaMemcpy(d_out_dev, d_out_h.data(), d_out_h.size() * sizeof(float), cudaMemcpyHostToDevice) == cudaSuccess);
    Prec d_out_3d = {.data = d_out_dev, .shape = {B_seg, TT, H}};

    enc.forward(w, acts, obs_p, 0);
    enc.backward(w, acts, d_out_3d, 0);
    cudaDeviceSynchronize();

    /* Probe gradients across all 5 parameter tensors, including row 0 (empty slot) and >256 IDs. */
    std::vector<int> proj_idx = { 0, 7, 150, 461, 595, 750, H * BT_ENC_PACKED_D - 5 };
    std::vector<int> char_idx = { 0, 5, (BT_CHARACTER_DEMON + 1) * BT_ENC_EMB_D + 3,
                                  (BT_CHARACTER_KNIGHT + 1) * BT_ENC_EMB_D + 11,
                                  BT_NCHARACTERS * BT_ENC_EMB_D + 15 };
    std::vector<int> wpn_idx  = { 0, 4, 1 * BT_ENC_EMB_D + 2, 129 * BT_ENC_EMB_D + 7,
                                  258 * BT_ENC_EMB_D + 9, BT_NWEAPONS * BT_ENC_EMB_D + 14 };
    std::vector<int> item_idx = { 0, 6, 1 * BT_ENC_EMB_D + 1, 128 * BT_ENC_EMB_D + 8,
                                  257 * BT_ENC_EMB_D + 12, BT_NITEMS * BT_ENC_EMB_D + 15 };
    std::vector<int> enemy_idx = { 0, 3, 1 * BT_ENC_EMB_D + 2, 35 * BT_ENC_EMB_D + 6,
                                   102 * BT_ENC_EMB_D + 9, BT_NKINDS * BT_ENC_EMB_D + 15 };

    check_param_grad(&enc, w, acts, obs_p, d_out_h, B, H, w->proj_w.data, acts->proj_wgrad.data, proj_idx, "proj_w");
    check_param_grad(&enc, w, acts, obs_p, d_out_h, B, H, w->char_emb.data, acts->char_emb_grad.data, char_idx, "char_emb");
    check_param_grad(&enc, w, acts, obs_p, d_out_h, B, H, w->wpn_emb.data, acts->wpn_emb_grad.data, wpn_idx, "wpn_emb");
    check_param_grad(&enc, w, acts, obs_p, d_out_h, B, H, w->item_emb.data, acts->item_emb_grad.data, item_idx, "item_emb");
    check_param_grad(&enc, w, acts, obs_p, d_out_h, B, H, w->enemy_emb.data, acts->enemy_emb_grad.data, enemy_idx, "enemy_emb");

    /* Verify empty slot row 0 stays strictly zero gradient in all four embedding tables. */
    std::vector<float> row0(BT_ENC_EMB_D);
    int row0_zero = 1;
    cudaMemcpy(row0.data(), acts->char_emb_grad.data, row0.size() * sizeof(float), cudaMemcpyDeviceToHost);
    for (float v : row0) if (v != 0.0f) row0_zero = 0;
    cudaMemcpy(row0.data(), acts->wpn_emb_grad.data, row0.size() * sizeof(float), cudaMemcpyDeviceToHost);
    for (float v : row0) if (v != 0.0f) row0_zero = 0;
    cudaMemcpy(row0.data(), acts->item_emb_grad.data, row0.size() * sizeof(float), cudaMemcpyDeviceToHost);
    for (float v : row0) if (v != 0.0f) row0_zero = 0;
    cudaMemcpy(row0.data(), acts->enemy_emb_grad.data, row0.size() * sizeof(float), cudaMemcpyDeviceToHost);
    for (float v : row0) if (v != 0.0f) row0_zero = 0;
    check(row0_zero, "embedding row 0 (empty sentinel) receives strictly zero gradient");

    cudaFree(obs_dev);
    cudaFree(d_out_dev);
    cudaFree(acts->char_grad_f);
    cudaFree(acts->wpn_grad_f);
    cudaFree(acts->item_grad_f);
    cudaFree(acts->enemy_grad_f);
    cudaFree(params.base);
    cudaFree(acts_alloc.base);
    cudaFree(grads_alloc.base);
    free(acts);
    free(w);
    cublasDestroy(g_cublas);

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
