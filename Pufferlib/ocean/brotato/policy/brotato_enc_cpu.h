#ifndef BT_ENC_CPU_H
#define BT_ENC_CPU_H

/* Shared CPU implementation of ocean/brotato/brotato_net.cu observation packing
 * (continuous gather, 7-bit split ID decoding, learned embedding lookup with
 * zero row-0 sentinel, and zero padding to BT_ENC_PACKED_D).
 * Valid C99 and C++17 so C probes, sim driver glue, C++ sidecars, and GDNative
 * share one implementation. */

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int obs_size;
    int emb_dim;
    int char_rows;
    int wpn_rows;
    int item_rows;
    int enemy_rows;
    int wpn_base;
    int wpn_stride;
    int weapon_slots;
    int shop_base;
    int shop_stride;
    int shop_slots;
    int char_idx;
    int crate_kind;
    int crate_id;
    int hi_base;
    int hi_count;
    int hi_wpn_base;
    int hi_shop_base;
    int hi_crate_idx;
    int enkind_base;
    int enkind_count;
    int id_hi_shift;
    int shop_item_kind;
    int shop_weapon_kind;
    int ncat_slots;
    int nraw_id_cols;
    int cont_dim;
    int emb_total;
    int packed_raw;
    int packed_dim;
} BtEncSpec;

static inline int bt_enc_spec_valid(const BtEncSpec* s) {
    if (!s) return 0;
    if (s->obs_size <= 0 || s->emb_dim <= 0) return 0;
    if (s->char_rows <= 1 || s->wpn_rows <= 1 || s->item_rows <= 1 || s->enemy_rows <= 1) return 0;
    if (s->weapon_slots < 0 || s->shop_slots < 0 || s->enkind_count < 0) return 0;
    if (s->ncat_slots != 1 + s->weapon_slots + s->shop_slots + 1 + s->enkind_count) return 0;
    if (s->emb_total != s->ncat_slots * s->emb_dim) return 0;
    if (s->cont_dim != s->obs_size - s->nraw_id_cols) return 0;
    if (s->packed_raw != s->cont_dim + s->emb_total) return 0;
    if (s->packed_dim < s->packed_raw) return 0;
    return 1;
}

static inline int bt_enc_parse_spec(const char* text, BtEncSpec* out) {
    if (!text || !out) return 0;
    memset(out, 0, sizeof(*out));
    int n = sscanf(
        text,
        "v1:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
        &out->obs_size, &out->emb_dim,
        &out->char_rows, &out->wpn_rows, &out->item_rows, &out->enemy_rows,
        &out->wpn_base, &out->wpn_stride, &out->weapon_slots,
        &out->shop_base, &out->shop_stride, &out->shop_slots,
        &out->char_idx, &out->crate_kind, &out->crate_id,
        &out->hi_base, &out->hi_count, &out->hi_wpn_base, &out->hi_shop_base, &out->hi_crate_idx,
        &out->enkind_base, &out->enkind_count,
        &out->id_hi_shift, &out->shop_item_kind, &out->shop_weapon_kind,
        &out->ncat_slots, &out->nraw_id_cols, &out->cont_dim,
        &out->emb_total, &out->packed_raw, &out->packed_dim);
    return (n == 31 && bt_enc_spec_valid(out)) ? 1 : 0;
}

static inline long bt_enc_emb_floats(const BtEncSpec* s) {
    return ((long)s->char_rows + (long)s->wpn_rows + (long)s->item_rows + (long)s->enemy_rows)
           * (long)s->emb_dim;
}

static inline long bt_enc_total_floats(const BtEncSpec* s, int hidden, int layers, int actions) {
    return (long)hidden * s->packed_dim
         + bt_enc_emb_floats(s)
         + (long)(actions + 1) * hidden
         + (long)layers * 3 * hidden * hidden;
}

static inline int bt_enc_is_raw_id_col_cpu(const BtEncSpec* s, int col) {
    if (col >= s->hi_base && col < s->hi_base + s->hi_count) return 1;
    if (col >= s->enkind_base && col < s->enkind_base + s->enkind_count) return 1;
    if (col == s->char_idx || col == s->crate_id) return 1;
    if (col >= s->wpn_base && col < s->wpn_base + s->weapon_slots * s->wpn_stride) {
        if ((col - s->wpn_base) % s->wpn_stride == 0) return 1;
    }
    if (col >= s->shop_base && col < s->shop_base + s->shop_slots * s->shop_stride) {
        if ((col - s->shop_base) % s->shop_stride == 1) return 1;
    }
    return 0;
}

static inline int bt_enc_build_cont_map(const BtEncSpec* s, int* cont_map) {
    int k = 0;
    for (int c = 0; c < s->obs_size; c++) {
        if (!bt_enc_is_raw_id_col_cpu(s, c)) {
            if (k < s->cont_dim) cont_map[k] = c;
            k++;
        }
    }
    return k == s->cont_dim ? 1 : 0;
}

static inline int bt_enc_decode_single_cpu(float v, int max_code) {
    int c = (int)floorf(v + 0.5f);
    if (c <= 0 || c > max_code) return 0;
    return c;
}

static inline int bt_enc_decode_split_cpu(float vlo, float vhi, int shift, int max_code) {
    int lo = (int)floorf(vlo + 0.5f);
    if (lo <= 0) return 0;
    int hi = (int)floorf(vhi + 0.5f);
    if (hi < 0) return 0;
    int c = lo + (hi << shift);
    if (c <= 0 || c > max_code) return 0;
    return c;
}

static inline void bt_enc_write_slot(float* dst, const float* table, int code, int emb_dim) {
    if (code > 0 && table) {
        memcpy(dst, table + (size_t)code * (size_t)emb_dim, (size_t)emb_dim * sizeof(float));
    } else {
        memset(dst, 0, (size_t)emb_dim * sizeof(float));
    }
}

static inline void bt_enc_pack_obs(
        const BtEncSpec* s,
        const int* cont_map,
        const float* obs,
        const float* char_emb,
        const float* wpn_emb,
        const float* item_emb,
        const float* enemy_emb,
        float* packed) {
    for (int i = 0; i < s->cont_dim; i++) {
        packed[i] = obs[cont_map[i]];
    }

    const int D = s->emb_dim;
    float* emb_dst = packed + s->cont_dim;
    int slot = 0;

    {
        int code = bt_enc_decode_single_cpu(obs[s->char_idx], s->char_rows - 1);
        bt_enc_write_slot(emb_dst + (size_t)slot * (size_t)D, char_emb, code, D);
        slot++;
    }
    for (int w = 0; w < s->weapon_slots; w++) {
        int code = bt_enc_decode_split_cpu(
            obs[s->wpn_base + w * s->wpn_stride],
            obs[s->hi_wpn_base + w],
            s->id_hi_shift,
            s->wpn_rows - 1);
        bt_enc_write_slot(emb_dst + (size_t)slot * (size_t)D, wpn_emb, code, D);
        slot++;
    }
    for (int sh = 0; sh < s->shop_slots; sh++) {
        int kind = (int)floorf(obs[s->shop_base + sh * s->shop_stride] + 0.5f);
        float vlo = obs[s->shop_base + sh * s->shop_stride + 1];
        float vhi = obs[s->hi_shop_base + sh];
        const float* tbl = NULL;
        int code = 0;
        if (kind == s->shop_item_kind) {
            code = bt_enc_decode_split_cpu(vlo, vhi, s->id_hi_shift, s->item_rows - 1);
            tbl = item_emb;
        } else if (kind == s->shop_weapon_kind) {
            code = bt_enc_decode_split_cpu(vlo, vhi, s->id_hi_shift, s->wpn_rows - 1);
            tbl = wpn_emb;
        }
        bt_enc_write_slot(emb_dst + (size_t)slot * (size_t)D, tbl, code, D);
        slot++;
    }
    {
        int kind = (int)floorf(obs[s->crate_kind] + 0.5f);
        float vlo = obs[s->crate_id];
        float vhi = obs[s->hi_crate_idx];
        const float* tbl = NULL;
        int code = 0;
        if (kind == s->shop_item_kind) {
            code = bt_enc_decode_split_cpu(vlo, vhi, s->id_hi_shift, s->item_rows - 1);
            tbl = item_emb;
        } else if (kind == s->shop_weapon_kind) {
            code = bt_enc_decode_split_cpu(vlo, vhi, s->id_hi_shift, s->wpn_rows - 1);
            tbl = wpn_emb;
        }
        bt_enc_write_slot(emb_dst + (size_t)slot * (size_t)D, tbl, code, D);
        slot++;
    }
    for (int e = 0; e < s->enkind_count; e++) {
        int code = bt_enc_decode_single_cpu(obs[s->enkind_base + e], s->enemy_rows - 1);
        bt_enc_write_slot(emb_dst + (size_t)slot * (size_t)D, enemy_emb, code, D);
        slot++;
    }

    for (int i = s->packed_raw; i < s->packed_dim; i++) {
        packed[i] = 0.0f;
    }
}

#endif /* BT_ENC_CPU_H */
