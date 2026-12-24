// Custom Brotato v6 observation encoder (included by src/ocean.cu under -DPUFFER_BROTATO).
// Looks up learned embeddings for categorical IDs (character, 6 equipped weapons,
// 4 shop offers, 1 crate offer) decoded from 7-bit split integer buckets so IDs
// up to 320 survive bf16 rollout casts without collision, concatenates them with
// the 461 continuous/multi-hot features, and projects to [B, hidden].

#include <stddef.h>
#include <math.h>
#ifdef PUFFER_BROTATO_SPLIT_TU
#include "puffer_net_api.h"
#endif
#include "brotato_enc_layout.h"

struct BrotatoEncoderWeights {
    Prec proj_w;
    Prec char_emb;
    Prec wpn_emb;
    Prec item_emb;
    Prec enemy_emb;
    int in_dim;
    int out_dim;
};

struct BrotatoEncoderActivations {
    Prec out;
    Prec packed;
    Prec saved_obs;
    Prec d_packed;
    Prec proj_wgrad;
    Prec char_emb_grad;
    Prec wpn_emb_grad;
    Prec item_emb_grad;
    Prec enemy_emb_grad;
    float* char_grad_f;
    float* wpn_grad_f;
    float* item_grad_f;
    float* enemy_grad_f;
};

__global__ void bt_enc_zero_row0_kernel(precision_t* emb, int D) {
    int d = threadIdx.x;
    if (d < D) emb[d] = from_float(0.0f);
}

__global__ void bt_enc_pack_fwd_kernel(
        precision_t* __restrict__ packed,
        const precision_t* __restrict__ obs,
        const precision_t* __restrict__ char_emb,
        const precision_t* __restrict__ wpn_emb,
        const precision_t* __restrict__ item_emb,
        const precision_t* __restrict__ enemy_emb,
        int B) {
    int b = blockIdx.x;
    if (b >= B) return;
    const precision_t* row = obs + (long)b * BT_ENC_OBS_SIZE;
    precision_t* dst = packed + (long)b * BT_ENC_PACKED_D;

    for (int i = threadIdx.x; i < BT_ENC_CONT_D; i += blockDim.x) {
        dst[i] = row[BT_ENC_CONT_MAP[i]];
    }

    for (int i = threadIdx.x; i < BT_ENC_EMB_TOTAL; i += blockDim.x) {
        int slot = i / BT_ENC_EMB_D;
        int d = i - slot * BT_ENC_EMB_D;
        float val = 0.0f;
        if (slot == 0) {
            int code = bt_enc_decode_single(to_float(row[BT_ENC_CHAR_IDX]), BT_ENC_NCHARACTERS);
            if (code > 0) val = to_float(char_emb[code * BT_ENC_EMB_D + d]);
        } else if (slot < 1 + BT_ENC_WEAPON_SLOTS) {
            int w = slot - 1;
            int code = bt_enc_decode_split(
                to_float(row[BT_ENC_WPN_BASE + w * BT_ENC_WPN_STRIDE]),
                to_float(row[BT_ENC_HI_WPN_BASE + w]),
                BT_ENC_NWEAPONS);
            if (code > 0) val = to_float(wpn_emb[code * BT_ENC_EMB_D + d]);
        } else if (slot < 1 + BT_ENC_WEAPON_SLOTS + 4) {
            int s = slot - (1 + BT_ENC_WEAPON_SLOTS);
            int kind = (int)floorf(to_float(row[BT_ENC_SHOP_BASE + s * BT_ENC_SHOP_STRIDE]) + 0.5f);
            float vlo = to_float(row[BT_ENC_SHOP_BASE + s * BT_ENC_SHOP_STRIDE + 1]);
            float vhi = to_float(row[BT_ENC_HI_SHOP_BASE + s]);
            if (kind == BT_ENC_SHOP_ITEM) {
                int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NITEMS);
                if (code > 0) val = to_float(item_emb[code * BT_ENC_EMB_D + d]);
            } else if (kind == BT_ENC_SHOP_WEAPON) {
                int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NWEAPONS);
                if (code > 0) val = to_float(wpn_emb[code * BT_ENC_EMB_D + d]);
            }
        } else if (slot == 1 + BT_ENC_WEAPON_SLOTS + 4) {
            int kind = (int)floorf(to_float(row[BT_ENC_CRATE_KIND]) + 0.5f);
            float vlo = to_float(row[BT_ENC_CRATE_ID]);
            float vhi = to_float(row[BT_ENC_HI_CRATE_IDX]);
            if (kind == BT_ENC_SHOP_ITEM) {
                int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NITEMS);
                if (code > 0) val = to_float(item_emb[code * BT_ENC_EMB_D + d]);
            } else if (kind == BT_ENC_SHOP_WEAPON) {
                int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NWEAPONS);
                if (code > 0) val = to_float(wpn_emb[code * BT_ENC_EMB_D + d]);
            }
        } else {
            int e = slot - (1 + BT_ENC_WEAPON_SLOTS + 4 + 1);
            int code = bt_enc_decode_single(to_float(row[BT_ENC_ENKIND_BASE + e]), BT_ENC_NKINDS);
            if (code > 0) val = to_float(enemy_emb[code * BT_ENC_EMB_D + d]);
        }
        dst[BT_ENC_CONT_D + i] = from_float(val);
    }

    for (int i = BT_ENC_PACKED_RAW + threadIdx.x; i < BT_ENC_PACKED_D; i += blockDim.x) {
        dst[i] = from_float(0.0f);
    }
}

__global__ void bt_enc_emb_bwd_kernel(
        float* __restrict__ char_grad_f,
        float* __restrict__ wpn_grad_f,
        float* __restrict__ item_grad_f,
        float* __restrict__ enemy_grad_f,
        const precision_t* __restrict__ d_packed,
        const precision_t* __restrict__ obs,
        int B) {
    int tid = blockIdx.x * blockDim.x + threadIdx.x;
    int total = B * BT_ENC_EMB_TOTAL;
    if (tid >= total) return;

    int b = tid / BT_ENC_EMB_TOTAL;
    int rem = tid - b * BT_ENC_EMB_TOTAL;
    int slot = rem / BT_ENC_EMB_D;
    int d = rem - slot * BT_ENC_EMB_D;

    float g = to_float(d_packed[(long)b * BT_ENC_PACKED_D + BT_ENC_CONT_D + rem]);
    if (g == 0.0f) return;

    const precision_t* row = obs + (long)b * BT_ENC_OBS_SIZE;
    if (slot == 0) {
        int code = bt_enc_decode_single(to_float(row[BT_ENC_CHAR_IDX]), BT_ENC_NCHARACTERS);
        if (code > 0) atomicAdd(&char_grad_f[code * BT_ENC_EMB_D + d], g);
    } else if (slot < 1 + BT_ENC_WEAPON_SLOTS) {
        int w = slot - 1;
        int code = bt_enc_decode_split(
            to_float(row[BT_ENC_WPN_BASE + w * BT_ENC_WPN_STRIDE]),
            to_float(row[BT_ENC_HI_WPN_BASE + w]),
            BT_ENC_NWEAPONS);
        if (code > 0) atomicAdd(&wpn_grad_f[code * BT_ENC_EMB_D + d], g);
    } else if (slot < 1 + BT_ENC_WEAPON_SLOTS + 4) {
        int s = slot - (1 + BT_ENC_WEAPON_SLOTS);
        int kind = (int)floorf(to_float(row[BT_ENC_SHOP_BASE + s * BT_ENC_SHOP_STRIDE]) + 0.5f);
        float vlo = to_float(row[BT_ENC_SHOP_BASE + s * BT_ENC_SHOP_STRIDE + 1]);
        float vhi = to_float(row[BT_ENC_HI_SHOP_BASE + s]);
        if (kind == BT_ENC_SHOP_ITEM) {
            int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NITEMS);
            if (code > 0) atomicAdd(&item_grad_f[code * BT_ENC_EMB_D + d], g);
        } else if (kind == BT_ENC_SHOP_WEAPON) {
            int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NWEAPONS);
            if (code > 0) atomicAdd(&wpn_grad_f[code * BT_ENC_EMB_D + d], g);
        }
    } else if (slot == 1 + BT_ENC_WEAPON_SLOTS + 4) {
        int kind = (int)floorf(to_float(row[BT_ENC_CRATE_KIND]) + 0.5f);
        float vlo = to_float(row[BT_ENC_CRATE_ID]);
        float vhi = to_float(row[BT_ENC_HI_CRATE_IDX]);
        if (kind == BT_ENC_SHOP_ITEM) {
            int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NITEMS);
            if (code > 0) atomicAdd(&item_grad_f[code * BT_ENC_EMB_D + d], g);
        } else if (kind == BT_ENC_SHOP_WEAPON) {
            int code = bt_enc_decode_split(vlo, vhi, BT_ENC_NWEAPONS);
            if (code > 0) atomicAdd(&wpn_grad_f[code * BT_ENC_EMB_D + d], g);
        }
    } else {
        int e = slot - (1 + BT_ENC_WEAPON_SLOTS + 4 + 1);
        int code = bt_enc_decode_single(to_float(row[BT_ENC_ENKIND_BASE + e]), BT_ENC_NKINDS);
        if (code > 0) atomicAdd(&enemy_grad_f[code * BT_ENC_EMB_D + d], g);
    }
}

__global__ void bt_enc_f32_to_prec_kernel(
        precision_t* __restrict__ dst,
        const float* __restrict__ src,
        int n) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) dst[i] = from_float(src[i]);
}

static Prec bt_encoder_forward(void* w, void* activations, Prec input, cudaStream_t stream) {
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)w;
    BrotatoEncoderActivations* a = (BrotatoEncoderActivations*)activations;
    bt_enc_init_cont_map();
    int B = (int)(numel(input.shape) / BT_ENC_OBS_SIZE);
    Prec in_view = {.data = input.data, .shape = {B, BT_ENC_OBS_SIZE}};
    if (a->saved_obs.data) {
        puf_copy(&a->saved_obs, &in_view, stream);
    }
    bt_enc_pack_fwd_kernel<<<B, 256, 0, stream>>>(
        a->packed.data, input.data,
        ew->char_emb.data, ew->wpn_emb.data, ew->item_emb.data, ew->enemy_emb.data, B);
    Prec packed_view = {.data = a->packed.data, .shape = {B, BT_ENC_PACKED_D}};
    Prec out_view = {.data = a->out.data, .shape = {B, ew->out_dim}};
    puf_mm(&packed_view, &ew->proj_w, &out_view, stream);
    return out_view;
}

static void bt_encoder_backward(void* w, void* activations, Prec grad, cudaStream_t stream) {
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)w;
    BrotatoEncoderActivations* a = (BrotatoEncoderActivations*)activations;
    /* network.backward returns 3D {B_seg, TT, H}, so flatten leading dims. */
    int B = (int)(numel(grad.shape) / ew->out_dim);
    Prec grad_view = {.data = grad.data, .shape = {B, ew->out_dim}};
    Prec packed_view = {.data = a->packed.data, .shape = {B, BT_ENC_PACKED_D}};
    Prec d_packed_view = {.data = a->d_packed.data, .shape = {B, BT_ENC_PACKED_D}};
    puf_mm_tn(&grad_view, &packed_view, &a->proj_wgrad, stream);
    puf_mm_nn(&grad_view, &ew->proj_w, &d_packed_view, stream);

    const int n_char = BT_ENC_CHAR_ROWS * BT_ENC_EMB_D;
    const int n_wpn = BT_ENC_WPN_ROWS * BT_ENC_EMB_D;
    const int n_item = BT_ENC_ITEM_ROWS * BT_ENC_EMB_D;
    const int n_enemy = BT_ENC_ENEMY_ROWS * BT_ENC_EMB_D;
    cudaMemsetAsync(a->char_grad_f, 0, (size_t)n_char * sizeof(float), stream);
    cudaMemsetAsync(a->wpn_grad_f, 0, (size_t)n_wpn * sizeof(float), stream);
    cudaMemsetAsync(a->item_grad_f, 0, (size_t)n_item * sizeof(float), stream);
    cudaMemsetAsync(a->enemy_grad_f, 0, (size_t)n_enemy * sizeof(float), stream);

    int total = B * BT_ENC_EMB_TOTAL;
    bt_enc_emb_bwd_kernel<<<grid_size(total), BLOCK_SIZE, 0, stream>>>(
        a->char_grad_f, a->wpn_grad_f, a->item_grad_f, a->enemy_grad_f,
        a->d_packed.data, a->saved_obs.data, B);

    bt_enc_f32_to_prec_kernel<<<grid_size(n_char), BLOCK_SIZE, 0, stream>>>(
        a->char_emb_grad.data, a->char_grad_f, n_char);
    bt_enc_f32_to_prec_kernel<<<grid_size(n_wpn), BLOCK_SIZE, 0, stream>>>(
        a->wpn_emb_grad.data, a->wpn_grad_f, n_wpn);
    bt_enc_f32_to_prec_kernel<<<grid_size(n_item), BLOCK_SIZE, 0, stream>>>(
        a->item_emb_grad.data, a->item_grad_f, n_item);
    bt_enc_f32_to_prec_kernel<<<grid_size(n_enemy), BLOCK_SIZE, 0, stream>>>(
        a->enemy_emb_grad.data, a->enemy_grad_f, n_enemy);
}

static void bt_encoder_init_weights(void* w, ulong* seed, cudaStream_t stream) {
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)w;
    bt_enc_init_cont_map();
    Prec proj = {.data = ew->proj_w.data, .shape = {ew->out_dim, BT_ENC_PACKED_D}};
    puf_kaiming_init(&proj, sqrtf(2.0f), (*seed)++, stream);
    puf_normal_init(&ew->char_emb, 0.1f, (*seed)++, stream);
    puf_normal_init(&ew->wpn_emb, 0.1f, (*seed)++, stream);
    puf_normal_init(&ew->item_emb, 0.1f, (*seed)++, stream);
    puf_normal_init(&ew->enemy_emb, 0.1f, (*seed)++, stream);
    bt_enc_zero_row0_kernel<<<1, BT_ENC_EMB_D, 0, stream>>>(ew->char_emb.data, BT_ENC_EMB_D);
    bt_enc_zero_row0_kernel<<<1, BT_ENC_EMB_D, 0, stream>>>(ew->wpn_emb.data, BT_ENC_EMB_D);
    bt_enc_zero_row0_kernel<<<1, BT_ENC_EMB_D, 0, stream>>>(ew->item_emb.data, BT_ENC_EMB_D);
    bt_enc_zero_row0_kernel<<<1, BT_ENC_EMB_D, 0, stream>>>(ew->enemy_emb.data, BT_ENC_EMB_D);
}

static void bt_encoder_reg_params(void* w, Allocator* alloc) {
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)w;
    ew->proj_w = {.shape = {ew->out_dim, BT_ENC_PACKED_D}};
    /* 1D shapes keep embedding tables on Nesterov SGD instead of Muon's
     * Newton-Schulz orthogonalization, which would smear sparse row grads. */
    ew->char_emb  = {.shape = {BT_ENC_CHAR_ROWS * BT_ENC_EMB_D}};
    ew->wpn_emb   = {.shape = {BT_ENC_WPN_ROWS * BT_ENC_EMB_D}};
    ew->item_emb  = {.shape = {BT_ENC_ITEM_ROWS * BT_ENC_EMB_D}};
    ew->enemy_emb = {.shape = {BT_ENC_ENEMY_ROWS * BT_ENC_EMB_D}};
    alloc_register(alloc, &ew->proj_w);
    alloc_register(alloc, &ew->char_emb);
    alloc_register(alloc, &ew->wpn_emb);
    alloc_register(alloc, &ew->item_emb);
    alloc_register(alloc, &ew->enemy_emb);
}

static void bt_encoder_reg_train(void* w, void* activations,
        Allocator* acts, Allocator* grads, int B_TT) {
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)w;
    BrotatoEncoderActivations* a = (BrotatoEncoderActivations*)activations;
    *a = {};
    a->out       = {.shape = {B_TT, ew->out_dim}};
    a->packed    = {.shape = {B_TT, BT_ENC_PACKED_D}};
    a->saved_obs = {.shape = {B_TT, ew->in_dim}};
    a->d_packed  = {.shape = {B_TT, BT_ENC_PACKED_D}};
    alloc_register(acts, &a->out);
    alloc_register(acts, &a->packed);
    alloc_register(acts, &a->saved_obs);
    alloc_register(acts, &a->d_packed);

    /* Registration order matches bt_encoder_reg_params verbatim. */
    a->proj_wgrad     = {.shape = {ew->out_dim, BT_ENC_PACKED_D}};
    a->char_emb_grad  = {.shape = {BT_ENC_CHAR_ROWS * BT_ENC_EMB_D}};
    a->wpn_emb_grad   = {.shape = {BT_ENC_WPN_ROWS * BT_ENC_EMB_D}};
    a->item_emb_grad  = {.shape = {BT_ENC_ITEM_ROWS * BT_ENC_EMB_D}};
    a->enemy_emb_grad = {.shape = {BT_ENC_ENEMY_ROWS * BT_ENC_EMB_D}};
    alloc_register(grads, &a->proj_wgrad);
    alloc_register(grads, &a->char_emb_grad);
    alloc_register(grads, &a->wpn_emb_grad);
    alloc_register(grads, &a->item_emb_grad);
    alloc_register(grads, &a->enemy_emb_grad);

    assert(cudaMalloc(&a->char_grad_f,  (size_t)BT_ENC_CHAR_ROWS  * BT_ENC_EMB_D * sizeof(float)) == cudaSuccess);
    assert(cudaMalloc(&a->wpn_grad_f,   (size_t)BT_ENC_WPN_ROWS   * BT_ENC_EMB_D * sizeof(float)) == cudaSuccess);
    assert(cudaMalloc(&a->item_grad_f,  (size_t)BT_ENC_ITEM_ROWS  * BT_ENC_EMB_D * sizeof(float)) == cudaSuccess);
    assert(cudaMalloc(&a->enemy_grad_f, (size_t)BT_ENC_ENEMY_ROWS * BT_ENC_EMB_D * sizeof(float)) == cudaSuccess);
}

static void bt_encoder_reg_rollout(void* w, void* activations, Allocator* alloc, int B) {
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)w;
    BrotatoEncoderActivations* a = (BrotatoEncoderActivations*)activations;
    *a = {};
    a->out    = {.shape = {B, ew->out_dim}};
    a->packed = {.shape = {B, BT_ENC_PACKED_D}};
    alloc_register(alloc, &a->out);
    alloc_register(alloc, &a->packed);
}

static void* bt_encoder_create_weights(void* self) {
    Encoder* e = (Encoder*)self;
    assert(e->in_dim == BT_ENC_OBS_SIZE && "brotato encoder expects BT_OBS_SIZE inputs");
    BrotatoEncoderWeights* ew = (BrotatoEncoderWeights*)calloc(1, sizeof(BrotatoEncoderWeights));
    ew->in_dim = e->in_dim;
    ew->out_dim = e->out_dim;
    return ew;
}

#ifdef PUFFER_BROTATO_SPLIT_TU
void create_brotato_encoder(Encoder* enc) {
#else
static void create_brotato_encoder(Encoder* enc) {
#endif
    *enc = Encoder{
        .forward = bt_encoder_forward,
        .backward = bt_encoder_backward,
        .init_weights = bt_encoder_init_weights,
        .reg_params = bt_encoder_reg_params,
        .reg_train = bt_encoder_reg_train,
        .reg_rollout = bt_encoder_reg_rollout,
        .create_weights = bt_encoder_create_weights,
        .in_dim = enc->in_dim,
        .out_dim = enc->out_dim,
        .activation_size = sizeof(BrotatoEncoderActivations),
    };
}
