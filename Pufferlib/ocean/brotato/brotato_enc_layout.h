#pragma once

#include <assert.h>
#include <math.h>
#include <stddef.h>

#define BT_ENC_OBS_SIZE        875
#define BT_ENC_NCHARACTERS     74
#define BT_ENC_NWEAPONS        320
#define BT_ENC_NITEMS          294
#define BT_ENC_NKINDS          128
#define BT_ENC_WEAPON_SLOTS    6
#define BT_ENC_SHOP_ITEM       1
#define BT_ENC_SHOP_WEAPON     2
#define BT_ENC_OBS_ID_HI_SHIFT 7
#define BT_ENC_OBS_T_ID_HI     11
#define BT_ENC_OBS_T_V7_ENKIND 6

#define BT_ENC_EMB_D       16
#define BT_ENC_CHAR_ROWS   (BT_ENC_NCHARACTERS + 1)
#define BT_ENC_WPN_ROWS    (BT_ENC_NWEAPONS + 1)
#define BT_ENC_ITEM_ROWS   (BT_ENC_NITEMS + 1)
#define BT_ENC_ENEMY_ROWS  (BT_ENC_NKINDS + 1)

#define BT_ENC_WPN_BASE     79
#define BT_ENC_WPN_STRIDE   8
#define BT_ENC_SHOP_BASE    127
#define BT_ENC_SHOP_STRIDE  3
#define BT_ENC_CHAR_IDX     139
#define BT_ENC_CRATE_KIND   169
#define BT_ENC_CRATE_ID     170
#define BT_ENC_HI_BASE      473
#define BT_ENC_HI_WPN_BASE  BT_ENC_HI_BASE
#define BT_ENC_HI_SHOP_BASE (BT_ENC_HI_BASE + BT_ENC_WEAPON_SLOTS)
#define BT_ENC_HI_CRATE_IDX (BT_ENC_HI_BASE + BT_ENC_WEAPON_SLOTS + 4)
#define BT_ENC_ENKIND_BASE  603

#define BT_ENC_NCAT_SLOTS   18
#define BT_ENC_NRAW_ID_COLS 29
#define BT_ENC_CONT_D       (BT_ENC_OBS_SIZE - BT_ENC_NRAW_ID_COLS)
#define BT_ENC_EMB_TOTAL    (BT_ENC_NCAT_SLOTS * BT_ENC_EMB_D)
#define BT_ENC_PACKED_RAW   (BT_ENC_CONT_D + BT_ENC_EMB_TOTAL)
#define BT_ENC_PACKED_D     (((BT_ENC_PACKED_RAW + 7) / 8) * 8)

static_assert(BT_ENC_OBS_SIZE == 875, "brotato_enc_layout expects v8 BT_OBS_SIZE == 875");
static_assert(BT_ENC_HI_BASE == 473, "brotato_enc_layout expects BT_OBS_T_ID_HI at offset 473");
static_assert(BT_ENC_ENKIND_BASE == 603, "brotato_enc_layout expects BT_OBS_T_V7_ENKIND at offset 603");
static_assert((BT_ENC_CHAR_ROWS * BT_ENC_EMB_D) % 8 == 0, "char_emb must be 8-aligned");
static_assert((BT_ENC_WPN_ROWS * BT_ENC_EMB_D) % 8 == 0, "wpn_emb must be 8-aligned");
static_assert((BT_ENC_ITEM_ROWS * BT_ENC_EMB_D) % 8 == 0, "item_emb must be 8-aligned");
static_assert((BT_ENC_ENEMY_ROWS * BT_ENC_EMB_D) % 8 == 0, "enemy_emb must be 8-aligned");
static_assert(BT_ENC_PACKED_D % 8 == 0, "packed dim must be 8-aligned");

#define BT_ENC_ASSERT_STATE_LAYOUT() \
    static_assert(BT_OBS_SIZE == BT_ENC_OBS_SIZE, "BT_OBS_SIZE drift"); \
    static_assert(BT_NCHARACTERS == BT_ENC_NCHARACTERS, "BT_NCHARACTERS drift"); \
    static_assert(BT_NWEAPONS == BT_ENC_NWEAPONS, "BT_NWEAPONS drift"); \
    static_assert(BT_NITEMS == BT_ENC_NITEMS, "BT_NITEMS drift"); \
    static_assert(BT_NKINDS == BT_ENC_NKINDS, "BT_NKINDS drift"); \
    static_assert(BT_WEAPON_SLOTS == BT_ENC_WEAPON_SLOTS, "BT_WEAPON_SLOTS drift"); \
    static_assert(BT_SHOP_ITEM == BT_ENC_SHOP_ITEM, "BT_SHOP_ITEM drift"); \
    static_assert(BT_SHOP_WEAPON == BT_ENC_SHOP_WEAPON, "BT_SHOP_WEAPON drift"); \
    static_assert(BT_OBS_ID_HI_SHIFT == BT_ENC_OBS_ID_HI_SHIFT, "BT_OBS_ID_HI_SHIFT drift"); \
    static_assert(BT_OBS_T_ID_HI == BT_ENC_OBS_T_ID_HI, "BT_OBS_T_ID_HI drift"); \
    static_assert(BT_OBS_T_V7_ENKIND == BT_ENC_OBS_T_V7_ENKIND, "BT_OBS_T_V7_ENKIND drift"); \
    static_assert((BT_OBS_SIZE - BT_OBS_T_ID_HI - BT_OBS_T_STEAL - BT_OBS_T_V7 - BT_OBS_T_V8) == BT_ENC_HI_BASE, "BT_ENC_HI_BASE drift"); \
    static_assert((BT_OBS_SIZE - BT_OBS_T_V7 - BT_OBS_T_V8 + BT_OBS_T_V7_STATS + BT_OBS_T_V7_CAPS + \
                   BT_OBS_T_V7_HITPROT + BT_OBS_T_V7_LVLEXT + BT_OBS_T_V7_ENEXT + \
                   BT_OBS_T_V7_BOSS + BT_OBS_T_V7_PROJVEL + BT_OBS_T_V7_MAT + \
                   BT_OBS_T_V7_CONSEXT + BT_OBS_T_V7_WAVEEXT + BT_OBS_T_V7_BIRTH) == BT_ENC_ENKIND_BASE, "BT_ENC_ENKIND_BASE drift")

__device__ __host__ static inline int bt_enc_is_raw_id_col(int col) {
    if (col >= BT_ENC_HI_BASE && col < BT_ENC_HI_BASE + BT_ENC_OBS_T_ID_HI) return 1;
    if (col >= BT_ENC_ENKIND_BASE && col < BT_ENC_ENKIND_BASE + BT_ENC_OBS_T_V7_ENKIND) return 1;
    if (col == BT_ENC_CHAR_IDX || col == BT_ENC_CRATE_ID) return 1;
    if (col >= BT_ENC_WPN_BASE && col < BT_ENC_WPN_BASE + BT_ENC_WEAPON_SLOTS * BT_ENC_WPN_STRIDE) {
        if ((col - BT_ENC_WPN_BASE) % BT_ENC_WPN_STRIDE == 0) return 1;
    }
    if (col >= BT_ENC_SHOP_BASE && col < BT_ENC_SHOP_BASE + 4 * BT_ENC_SHOP_STRIDE) {
        if ((col - BT_ENC_SHOP_BASE) % BT_ENC_SHOP_STRIDE == 1) return 1;
    }
    return 0;
}

#if defined(__CUDACC__)
__device__ __forceinline__ int bt_enc_decode_single(float v, int max_code) {
    int c = (int)floorf(v + 0.5f);
    if (c <= 0 || c > max_code) return 0;
    return c;
}

__device__ __forceinline__ int bt_enc_decode_split(float vlo, float vhi, int max_code) {
    int lo = (int)floorf(vlo + 0.5f);
    if (lo <= 0) return 0;
    int hi = (int)floorf(vhi + 0.5f);
    if (hi < 0) return 0;
    int c = lo + (hi << BT_ENC_OBS_ID_HI_SHIFT);
    if (c <= 0 || c > max_code) return 0;
    return c;
}

/* Each CUDA TU that packs Brotato observations owns a local __constant__ table
 * so separate compilation works without -rdc. */
__device__ static __constant__ short BT_ENC_CONT_MAP[BT_ENC_CONT_D];
static int g_bt_enc_cont_map_ready = 0;

static inline void bt_enc_init_cont_map(void) {
    if (g_bt_enc_cont_map_ready) return;
    short host_map[BT_ENC_CONT_D];
    int k = 0;
    for (int c = 0; c < BT_ENC_OBS_SIZE; c++) {
        if (!bt_enc_is_raw_id_col(c)) {
            host_map[k++] = (short)c;
        }
    }
    assert(k == BT_ENC_CONT_D);
    cudaError_t err = cudaMemcpyToSymbol(BT_ENC_CONT_MAP, host_map, sizeof(host_map));
    assert(err == cudaSuccess);
    g_bt_enc_cont_map_ready = 1;
}
#endif
