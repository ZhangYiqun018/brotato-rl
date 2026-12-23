// brotato_gpu_observe.cuh -- lane-parallel (warp-per-env) writer of the
// BT_OBS_SIZE-float Brotato observation, bit-exact against the CPU core's
// bt_core_observe (brotato_core.h). OWNER: GpuObserve.
//
// ---------------------------------------------------------------------------
// WHAT THIS IS
// ---------------------------------------------------------------------------
// bt_core_observe is the definition. This header re-SCHEDULES it across the 32
// lanes of one warp per env; it never changes a single FP operation, comparison
// order, tie-break or output index. Output bytes are therefore identical to the
// CPU core by construction, and tests/test_brotato_gpu_observe.cpp /
// tests/bench_brotato_gpu_observe.cu prove it on many random states (including
// exact-distance ties) by memcmp against bt_core_observe.
//
// The observe vector has a FIXED block layout (BT_OBS_SIZE, no padding), so
// every block's base offset is a compile-time constant:
//
//   0..10    player (BT_OBS_PLAYER)
//   11..26   item offers, 4 x 4           (BT_OBS_ITEMS)
//   27..34   level-up offers, 4 x 2       (BT_OBS_UPGRADES)
//   35..64   6 nearest enemies x 5        (BT_OBS_ENEMIES)
//   65..67   wave / time / enemy count    (BT_OBS_WAVE)
//   68..76   3 nearest enemy projectiles x 3 (BT_OBS_PROJ)
//   77..78   nearest consumable x 2       (BT_OBS_CONS)
//   79..160  weapon/shop/profile/shop-action (BT_OBS_WEAPON_SIZE = 82)
//   161..202 Demon/endless target block   (BT_OBS_TARGET = 42)
//
// Lane mapping: a "group" of `bp` lanes (bp == 32 device, bp == 1 host) owns one
// env; `mem` is the group member id. Every block is a strided loop over items
// (BTGO_FOR), so the very same function is the CPU reference at bp == 1.
// The three nearest-k blocks (enemies, enemy projectiles, consumables) run as
// warp reductions with the deterministic (distance, position) key that
// reproduces the serial selection exactly.
//
// ---------------------------------------------------------------------------
// THE SELECTION TIE-BREAK (why (dist, index) is not enough by itself)
// ---------------------------------------------------------------------------
// bt_core_observe's enemy block is a SELECTION SORT with swaps:
//
//     for sl in 0..out-1: best = sl
//         for j in sl+1..n-1: if cd[j] < cd[best] best = j   // strict '<'
//         swap cd[sl],cd[best]; swap ci[sl],ci[best]
//
// Selection-with-swaps is NOT stable for equal keys, so the reported ORDER of
// equal-distance enemies is not "ascending original slot". Reproducing it needs
// the swap permutation, which is exactly what BtgoScratch carries: the alive
// enemy slots compacted in ascending slot order into ci[] with their squared
// distances in cd[] (the identical arrays the serial code builds), then the same
// swap-based selection run step by step with a warp argmin over positions
// [sl..n). Each step's argmin is the first position attaining the minimum, i.e.
// the lexicographic minimum of the (distance, position) key -- so `cd[j] <
// cd[best]` on a left-to-right scan equals `key_less(dist_j, j, dist_best,
// best)`. The keys are (distance, position); the reduce is deterministic.
//
// The projectile and consumable blocks are a plain nearest scan (strict '<',
// first occurrence wins), so they are a single (distance, index) warp argmin per
// slot; the projectile loop carries the serial code's pralive==2 consumption
// side effect (restored to 1 after the loop), so slots 0,1,2 are sequential.
//
// ---------------------------------------------------------------------------
// WEAPON / SHOP / STAT BLOCKS
// ---------------------------------------------------------------------------
// Those blocks are per-record independent (weapon slot i, shop offer i, ...),
// so they are transcribed field-for-field from bt_weapon_observe_append
// (brotato_weapon_observe.h) and driven through the SAME owner helpers
// (bt_weapon_stats, bt_shop_price, bt_wshop_can_buy, bt_wshop_currency,
// bt_wshop_price_units, bt_reroll_cost, bt_character_hp_shop), one record per
// lane. The expressions are copied verbatim, so no helper ever re-derives a
// float. CONTRACT: when bt_core_observe / bt_weapon_observe_append change,
// this file must change in lockstep; the parity test enforces it.
//
// The action mask (bt_action_mask) is emitted by btgo_action_mask_warp with the
// identical per-id predicate.
#ifndef PUFFER_BROTATO_GPU_OBSERVE_CUH
#define PUFFER_BROTATO_GPU_OBSERVE_CUH

#include <cstdint>
#include <cstring>
#include <math.h>

#if defined(__CUDACC__) || defined(__CUDA_ARCH__)
#include <cuda_runtime.h>
#endif

// brotato_core.h pulls the whole core (state, tables, bt_core_observe,
// bt_action_mask, bt_shop_price, bt_core_stat_read) and itself includes
// brotato_weapon_observe.h, so every helper used below is already declared.
#include "brotato_core.h"

#define BTGO_OBS_SIZE BT_OBS_SIZE
#define BTGO_ACTIONS  BT_ACTIONS

#if defined(__CUDA_ARCH__)
#define BTGO_LANE32 ((int)(threadIdx.x & 31u))
#define BTGO_WARPNO ((int)(threadIdx.x >> 5))
#endif

#if defined(__CUDA_ARCH__)
#define BTGO_FULL_MASK 0xffffffffu
#define btgo_sync(bp) do { if ((bp) > 1) __syncwarp(); } while (0)
#else
#define btgo_sync(bp) do { } while (0)
#endif

// Strided parallel loop header over `n` items on group member `mem` of `bp`.
#define BTGO_FOR(i, n, mem, bp) for (int i = (mem); (i) < (n); (i) += (bp))

// ---------------------------------------------------------------------------
// (distance, position) key comparison.
//
// Reproduces the serial `cd[j] < cd[best]` scan over ascending positions,
// including the NaN behaviour (< and == both false, so a NaN never displaces an
// earlier candidate and the first element is always taken as the seed):
//   key_less(d1,p1, d2,p2) == 1  <=>  p1 should win over p2.
// Ordered pairs compare by distance then position; an unordered pair falls back
// to the smaller position, which is what a left-to-right strict-< scan yields.
// ---------------------------------------------------------------------------
BT_HD static inline int btgo_key_less(float d1, int p1, float d2, int p2) {
    if (d1 < d2) return 1;
    if (d1 > d2) return 0;
    return p1 < p2;   /* d1 == d2, or unordered (NaN) */
}

BT_HD static inline int btgo_boss_key_less(int pr1, float d1, int p1, int pr2, float d2, int p2) {
    if (pr1 != pr2) return pr1 < pr2;
    return btgo_key_less(d1, p1, d2, p2);
}

BT_HD static inline void btgo_warp_argmin_boss(int* pr, float* d, int* p, int lane, int bp) {
#if defined(__CUDA_ARCH__)
    (void)lane;
    if (bp > 1) {
#pragma unroll
        for (int off = 16; off > 0; off >>= 1) {
            int   opr = __shfl_down_sync(BTGO_FULL_MASK, *pr, off);
            float od  = __shfl_down_sync(BTGO_FULL_MASK, *d, off);
            int   op  = __shfl_down_sync(BTGO_FULL_MASK, *p, off);
            if (btgo_boss_key_less(opr, od, op, *pr, *d, *p)) { *pr = opr; *d = od; *p = op; }
        }
    }
#else
    (void)pr; (void)d; (void)p; (void)lane; (void)bp;
#endif
}

// Warp-wide (bp==32) reduction of the (distance, position) key; leaves the
// group minimum in *d/*p on every lane. No-op at bp==1 (the group is one lane).
// bp must be 1 or 32: this is a single-warp reduction by construction.
BT_HD static inline void btgo_warp_argmin(float* d, int* p, int lane, int bp) {
#if defined(__CUDA_ARCH__)
    (void)lane;
    if (bp > 1) {
#pragma unroll
        for (int off = 16; off > 0; off >>= 1) {
            float od = __shfl_down_sync(BTGO_FULL_MASK, *d, off);
            int   op = __shfl_down_sync(BTGO_FULL_MASK, *p, off);
            if (btgo_key_less(od, op, *d, *p)) { *d = od; *p = op; }
        }
    }
#else
    (void)d; (void)p; (void)lane; (void)bp;
#endif
}

// Exclusive prefix of `v` over the group's members, in member order; leaves the
// group total in *total (written once, by member 0; the caller syncs before
// reading it). bp==32 uses a warp scan, bp==1 is trivial (the serial path: one
// member owns every item).
BT_HD static inline int btgo_excl_scan(int v, int mem, int bp, int* total) {
#if defined(__CUDA_ARCH__)
    if (bp > 1) {
        int incl = v;
#pragma unroll
        for (int off = 1; off < 32; off <<= 1) {
            int t = __shfl_up_sync(BTGO_FULL_MASK, incl, off);
            if (mem >= off) incl += t;
        }
        int tot = __shfl_sync(BTGO_FULL_MASK, incl, 31);
        if (mem == 0) *total = tot;
        return incl - v;
    }
#else
    (void)mem; (void)bp;
#endif
    *total = v;
    return 0;
}

// Per-warp scratch for the nearest-enemy selection: the serial code's own ci[]
// (slot indices) and cd[] (squared distances), plus the candidate count n
// (alive OR dying). Held in shared memory on device, on the caller's stack on
// host. Sized by BT_MAX, so it tracks the pool bound automatically.
typedef struct BtgoScratch {
    float cd[BT_MAX];
    int   ci[BT_MAX];
    int   n;
    int   pad;
} BtgoScratch;

// ---------------------------------------------------------------------------
// Nearest-k enemy block (35..64), including the serial selection-sort swaps.
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_enemies(BT_DEVICE BtState* s, BT_DEVICE float* o,
        BtgoScratch* scr, int mem, int lane, int bp) {
    // Compact nearest-enemy candidates into ci[] (ascending) with cd[] (same
    // order). A slot is a candidate while it is alive OR its death animation is
    // still playing (edying > 0): rl_obs.gd:417-425 `_collect` walks the SCENE
    // TREE, so a still-parented dying node is reported exactly like a live one
    // (ehp/emax reads 0, its stats are unchanged, and the count feature below
    // counts it). Contiguous chunks per member in member order -> ascending
    // output.
    int chunk = (BT_MAX + bp - 1) / bp;
    int lo = mem * chunk, hi = lo + chunk;
    if (hi > BT_MAX) hi = BT_MAX;
    int mine = 0;
    for (int i = lo; i < hi; i++)
        mine += bt_obs_enemy(s, i);
    int base = btgo_excl_scan(mine, mem, bp, &scr->n);
    int pos = base;
    for (int i = lo; i < hi; i++) {
        if (!bt_obs_enemy(s, i)) continue;
        float dx = s->ex[i] - s->px, dy = s->ey[i] - s->py;
        scr->ci[pos] = i;
        scr->cd[pos] = dx * dx + dy * dy;
        pos++;
    }
    btgo_sync(bp);

    int n = scr->n;
    int out = n < BT_SLOTS ? n : BT_SLOTS;
    for (int sl = 0; sl < out; sl++) {
        // argmin over positions [sl, n) by (distance, position): the serial
        // inner loop's first-occurrence-of-the-minimum, in one warp reduce.
        int have = 0;
        float bd = 0.0f;
        int bpos = 0;
        for (int j = sl + mem; j < n; j += bp) {
            float d = scr->cd[j];
            if (!have) { bd = d; bpos = j; have = 1; }
            else if (btgo_key_less(d, j, bd, bpos)) { bd = d; bpos = j; }
        }
        if (!have) { bd = (float)INFINITY; bpos = 0x7fffffff; }
        btgo_warp_argmin(&bd, &bpos, lane, bp);
        if (mem == 0 && bpos != sl) {
            float td = scr->cd[sl]; scr->cd[sl] = scr->cd[bpos]; scr->cd[bpos] = td;
            int   ti = scr->ci[sl]; scr->ci[sl] = scr->ci[bpos]; scr->ci[bpos] = ti;
        }
        btgo_sync(bp);
    }
    // Emit the 5 fields of every reported slot (unreported slots stay 0 from
    // the caller's zero-fill), plus the 7 v7 extended fields for the same slots.
    for (int k = mem; k < out * 5; k += bp) {
        int sl = k / 5, f = k % 5;
        int e = scr->ci[sl];
        float v;
        if (f == 0)      v = (s->ex[e] - s->px) / BT_ARENA_W;
        else if (f == 1) v = (s->ey[e] - s->py) / BT_ARENA_H;
        else if (f == 2) v = s->ehp[e] / s->emax[e];
        else if (f == 3) v = s->edmg[e] / 10.0f;
        else             v = (float)(s->eelite[e] == 1 ? 1 : 0);
        o[BT_OBS_PLAYER + BT_OBS_ITEMS + BT_OBS_UPGRADES + 5 * sl + f] = v;
    }
    for (int k = mem; k < out * 7; k += bp) {
        int sl = k / 7, f = k % 7;
        o[BT_OBS_V7_ENEXT_BASE + 7 * sl + f] = bt_obs_v7_enemy_ext(s, scr->ci[sl], f);
    }
    for (int sl = mem; sl < out; sl += bp) {
        int e = scr->ci[sl];
        o[BT_OBS_V7_ENKIND_BASE + sl] = bt_obs_v7_enemy_kind(s, e);
        o[BT_OBS_V8_ENEXT_BASE + 2 * sl + 0] = bt_obs_v8_enemy_vuln(s, e);
        o[BT_OBS_V8_ENEXT_BASE + 2 * sl + 1] = bt_obs_v8_enemy_hp_squash(s, e);
    }
}

// ---------------------------------------------------------------------------
// Nearest 4 enemy birth red-cross warnings (v7 H11: BT_OBS_V7_BIRTH_BASE..+15).
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_v7_births(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int lane, int bp) {
    int nb = s->n_births;
    if (nb < 0) nb = 0;
    if (nb > BT_MAX_BIRTHS) nb = BT_MAX_BIRTHS;
    int chosen[4] = { -1, -1, -1, -1 };
    for (int slot = 0; slot < 4; slot++) {
        float bd = (float)INFINITY;
        int bpos = 0x7fffffff;
        for (int i = mem; i < nb; i += bp) {
            if (i == chosen[0] || i == chosen[1] || i == chosen[2] || i == chosen[3]) continue;
            if (!bt_obs_v7_birth_is_enemy(&s->births[i])) continue;
            float dx = s->births[i].x - s->px, dy = s->births[i].y - s->py;
            float d = dx * dx + dy * dy;
            if (bpos == 0x7fffffff || btgo_key_less(d, i, bd, bpos)) { bd = d; bpos = i; }
        }
        btgo_warp_argmin(&bd, &bpos, lane, bp);
        if (mem == 0 && bpos != 0x7fffffff) {
            int bb = BT_OBS_V7_BIRTH_BASE + 4 * slot;
            float rem = s->births[bpos].timer;
            if (rem < 0.0f) rem = 0.0f;
            o[bb + 0] = 1.0f;
            o[bb + 1] = (s->births[bpos].x - s->px) / BT_ARENA_W;
            o[bb + 2] = (s->births[bpos].y - s->py) / BT_ARENA_H;
            o[bb + 3] = rem / 60.0f;
        }
#if defined(__CUDA_ARCH__)
        int picked = (bp > 1) ? __shfl_sync(BTGO_FULL_MASK, bpos, 0) : bpos;
#else
        int picked = bpos;
#endif
        if (picked == 0x7fffffff) break;
        chosen[slot] = picked;
    }
    btgo_sync(bp);
}

// ---------------------------------------------------------------------------
// Nearest 4 terrain hazards: holes / acid / petrol (v7 H13: BT_OBS_V7_HAZARD_BASE..+15).
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_v7_hazards(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int lane, int bp) {
    int chosen[4] = { -1, -1, -1, -1 };
    for (int slot = 0; slot < 4; slot++) {
        float bd = (float)INFINITY;
        int bpos = 0x7fffffff;
        for (int idx = mem; idx < BT_OBS_V7_HAZARD_TOTAL; idx += bp) {
            if (idx == chosen[0] || idx == chosen[1] || idx == chosen[2] || idx == chosen[3]) continue;
            float ht, hx, hy, hr;
            if (!bt_obs_v7_hazard_at(s, idx, &ht, &hx, &hy, &hr)) continue;
            float dx = hx - s->px, dy = hy - s->py;
            float d = dx * dx + dy * dy;
            if (bpos == 0x7fffffff || btgo_key_less(d, idx, bd, bpos)) { bd = d; bpos = idx; }
        }
        btgo_warp_argmin(&bd, &bpos, lane, bp);
        if (mem == 0 && bpos != 0x7fffffff) {
            float ht = 0.0f, hx = 0.0f, hy = 0.0f, hr = 0.0f;
            (void)bt_obs_v7_hazard_at(s, bpos, &ht, &hx, &hy, &hr);
            int hb = BT_OBS_V7_HAZARD_BASE + 4 * slot;
            o[hb + 0] = ht;
            o[hb + 1] = (hx - s->px) / BT_ARENA_W;
            o[hb + 2] = (hy - s->py) / BT_ARENA_H;
            o[hb + 3] = hr / 200.0f;
        }
#if defined(__CUDA_ARCH__)
        int picked = (bp > 1) ? __shfl_sync(BTGO_FULL_MASK, bpos, 0) : bpos;
#else
        int picked = bpos;
#endif
        if (picked == 0x7fffffff) break;
        chosen[slot] = picked;
    }
    btgo_sync(bp);
}

// ---------------------------------------------------------------------------
// 8-sector live enemy threat density (v7 P1 E10) + nearest tree & count (T01).
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_v7_sectors_trees(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int lane, int bp) {
    int sec[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    int tcnt = 0;
    float tbd = (float)INFINITY;
    int tbpos = 0x7fffffff;
    int ccnt = 0;
    float cbd = (float)INFINITY;
    int cbpos = 0x7fffffff;
    for (int i = mem; i < BT_MAX; i += bp) {
        if (!s->ealive[i]) continue;
        float dx = s->ex[i] - s->px, dy = s->ey[i] - s->py;
        if (s->eneutral[i]) {
            tcnt++;
            float d = dx * dx + dy * dy;
            if (tbpos == 0x7fffffff || btgo_key_less(d, i, tbd, tbpos)) { tbd = d; tbpos = i; }
        } else if (!s->e_charmed[i]) {
            sec[bt_obs_v7_sector(dx, dy)]++;
        } else {
            ccnt++;
            float d = dx * dx + dy * dy;
            if (cbpos == 0x7fffffff || btgo_key_less(d, i, cbd, cbpos)) { cbd = d; cbpos = i; }
        }
    }
    btgo_warp_argmin(&tbd, &tbpos, lane, bp);
    btgo_warp_argmin(&cbd, &cbpos, lane, bp);
#if defined(__CUDA_ARCH__)
    if (bp > 1) {
#pragma unroll
        for (int off = 16; off > 0; off >>= 1) {
            tcnt += __shfl_down_sync(BTGO_FULL_MASK, tcnt, off);
            ccnt += __shfl_down_sync(BTGO_FULL_MASK, ccnt, off);
#pragma unroll
            for (int k = 0; k < 8; k++)
                sec[k] += __shfl_down_sync(BTGO_FULL_MASK, sec[k], off);
        }
    }
#endif
    if (mem == 0) {
        for (int k = 0; k < 8; k++)
            o[BT_OBS_V7_ENSECTOR_BASE + k] = (float)sec[k] / 20.0f;
        if (tbpos != 0x7fffffff) {
            o[BT_OBS_V7_TREES_BASE + 0] = (s->ex[tbpos] - s->px) / BT_ARENA_W;
            o[BT_OBS_V7_TREES_BASE + 1] = (s->ey[tbpos] - s->py) / BT_ARENA_H;
        }
        o[BT_OBS_V7_TREES_BASE + 2] = (float)tcnt / 20.0f;
        if (ccnt > 0 && cbpos != 0x7fffffff) {
            o[BT_OBS_V8_ENEXT_BASE + 12] = 1.0f;
            o[BT_OBS_V8_ENEXT_BASE + 13] = (float)ccnt / 10.0f;
            o[BT_OBS_V8_ENEXT_BASE + 14] = (s->ex[cbpos] - s->px) / BT_ARENA_W;
            o[BT_OBS_V8_ENEXT_BASE + 15] = (s->ey[cbpos] - s->py) / BT_ARENA_H;
        }
    }
    btgo_sync(bp);
}

// ---------------------------------------------------------------------------
// Global top-2 live boss/elite targets (v7 H6: BT_OBS_V7_BOSS_BASE..+9).
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_bosses(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int lane, int bp) {
    int chosen0 = -1;
    for (int slot = 0; slot < 2; slot++) {
        int bpr = 2, bpos = 0x7fffffff;
        float bd = 1e18f;
        for (int i = mem; i < BT_MAX; i += bp) {
            if (i == chosen0 || !s->ealive[i] || s->eneutral[i] || s->e_charmed[i]) continue;
            unsigned char el = s->eelite[i];
            if (el != 1u && el != 2u) continue;
            int pr = el == 2u ? 0 : 1;
            float dx = s->ex[i] - s->px, dy = s->ey[i] - s->py;
            float d = dx * dx + dy * dy;
            if (btgo_boss_key_less(pr, d, i, bpr, bd, bpos)) {
                bpr = pr; bd = d; bpos = i;
            }
        }
        btgo_warp_argmin_boss(&bpr, &bd, &bpos, lane, bp);
        if (mem == 0 && bpos != 0x7fffffff) {
            int bb = BT_OBS_V7_BOSS_BASE + 5 * slot;
            o[bb + 0] = 1.0f;
            o[bb + 1] = s->eelite[bpos] == 2u ? 1.0f : 0.0f;
            o[bb + 2] = (s->ex[bpos] - s->px) / BT_ARENA_W;
            o[bb + 3] = (s->ey[bpos] - s->py) / BT_ARENA_H;
            o[bb + 4] = s->ehp[bpos] / s->emax[bpos];
        }
#if defined(__CUDA_ARCH__)
        chosen0 = (bp > 1) ? __shfl_sync(BTGO_FULL_MASK, bpos, 0) : bpos;
#else
        chosen0 = bpos;
#endif
        if (chosen0 == 0x7fffffff) break;
    }
    btgo_sync(bp);
}

// ---------------------------------------------------------------------------
// 12 nearest enemy projectiles (v7 0..2 + v8 3..11 + bh state) + consumable.
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_projectiles(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int lane, int bp) {
    int pr_n = (int)s->pr_used;
    if (pr_n < 0) pr_n = 0;
    if (pr_n > BT_MAX_PROJ) pr_n = BT_MAX_PROJ;
    int top_i[12];
    float top_d[12];
    int top_n = 0;
    int enemy_proj_cnt = 0, bh_proj_cnt = 0;
    for (int slot = 0; slot < 12; slot++) {
        float bd = (float)INFINITY;
        int bpos = 0x7fffffff;
        for (int i = mem; i < pr_n; i += bp) {
            if (s->pralive[i] != 1) continue;
            if (s->prfriendly[i] && s->prsrc[i] == 0xFFFFu) continue;
            if (slot == 0) {
                enemy_proj_cnt++;
                if (s->pr_bhgen[i] != BT_BH_NOT_HELL) bh_proj_cnt++;
            }
            float dx = s->prx[i] - s->px, dy = s->pry[i] - s->py;
            float d = dx * dx + dy * dy;
            if (bpos == 0x7fffffff || btgo_key_less(d, i, bd, bpos)) { bd = d; bpos = i; }
        }
        btgo_warp_argmin(&bd, &bpos, lane, bp);
#if defined(__CUDA_ARCH__)
        int picked = (bp > 1) ? __shfl_sync(BTGO_FULL_MASK, bpos, 0) : bpos;
        float picked_d = (bp > 1) ? __shfl_sync(BTGO_FULL_MASK, bd, 0) : bd;
#else
        int picked = bpos;
        float picked_d = bd;
#endif
        if (picked == 0x7fffffff) break;
        top_i[top_n] = picked;
        top_d[top_n] = picked_d;
        top_n++;
        if (mem == 0) s->pralive[picked] = 2;
        btgo_sync(bp);
    }
#if defined(__CUDA_ARCH__)
    if (bp > 1) {
#pragma unroll
        for (int off = 16; off > 0; off >>= 1) {
            enemy_proj_cnt += __shfl_down_sync(BTGO_FULL_MASK, enemy_proj_cnt, off);
            bh_proj_cnt += __shfl_down_sync(BTGO_FULL_MASK, bh_proj_cnt, off);
        }
    }
#endif
    if (mem == 0) {
        for (int k = 0; k < top_n; k++) s->pralive[top_i[k]] = 1;
        int proj_base = BT_OBS_PLAYER + BT_OBS_ITEMS + BT_OBS_UPGRADES +
                        BT_OBS_ENEMIES + BT_OBS_WAVE;
        int k_near = 0;
        for (int sl = 0; sl < top_n && sl < 3; sl++) {
            if (!(top_d[sl] < BT_OBS_PROJ_MAX_D2)) break;
            int idx = top_i[sl];
            o[proj_base + 3 * sl + 0] = (s->prx[idx] - s->px) / BT_ARENA_W;
            o[proj_base + 3 * sl + 1] = (s->pry[idx] - s->py) / BT_ARENA_H;
            o[proj_base + 3 * sl + 2] = s->prdmg[idx] / 10.0f;
            o[BT_OBS_V7_PVEL_BASE + 2 * sl + 0] = s->prvx[idx] / 500.0f;
            o[BT_OBS_V7_PVEL_BASE + 2 * sl + 1] = s->prvy[idx] / 500.0f;
            k_near++;
        }
        int ex_n = top_n - k_near;
        if (ex_n > 9) ex_n = 9;
        for (int sl = 0; sl < ex_n; sl++) {
            int idx = top_i[k_near + sl];
            int pb = BT_OBS_V8_PROJ_BASE + 5 * sl;
            o[pb + 0] = (s->prx[idx] - s->px) / BT_ARENA_W;
            o[pb + 1] = (s->pry[idx] - s->py) / BT_ARENA_H;
            o[pb + 2] = s->prvx[idx] / 500.0f;
            o[pb + 3] = s->prvy[idx] / 500.0f;
            o[pb + 4] = s->prdmg[idx] / 10.0f;
        }
        o[BT_OBS_V8_PROJ_BASE + 45] = (s->phase != 1 && s->bh_active) ? 1.0f : 0.0f;
        o[BT_OBS_V8_PROJ_BASE + 46] = (float)enemy_proj_cnt / 50.0f;
        o[BT_OBS_V8_PROJ_BASE + 47] = (float)bh_proj_cnt / 50.0f;
        o[BT_OBS_V8_PROJ_BASE + 48] = bt_obs_v8_bh_intensity(s);
    }
    btgo_sync(bp);

    // nearest consumable + v7 kind & nearest crate
    float bd = 1e18f;
    int bpos = 0x7fffffff;
    float cbd = 1e18f;
    int cbpos = 0x7fffffff;
    for (int i = mem; i < BT_MAX_CONS; i += bp) {
        if (!s->conalive[i]) continue;
        float dx = s->conx[i] - s->px, dy = s->cony[i] - s->py;
        float d = dx * dx + dy * dy;
        if (btgo_key_less(d, i, bd, bpos)) { bd = d; bpos = i; }
        if ((s->conkind[i] == 1u || s->conkind[i] == 2u) &&
            btgo_key_less(d, i, cbd, cbpos)) {
            cbd = d; cbpos = i;
        }
    }
    btgo_warp_argmin(&bd, &bpos, lane, bp);
    btgo_warp_argmin(&cbd, &cbpos, lane, bp);
    if (mem == 0) {
        int base = BT_OBS_PLAYER + BT_OBS_ITEMS + BT_OBS_UPGRADES +
                   BT_OBS_ENEMIES + BT_OBS_WAVE + BT_OBS_PROJ;
        if (bpos != 0x7fffffff) {
            o[base + 0] = (s->conx[bpos] - s->px) / BT_ARENA_W;
            o[base + 1] = (s->cony[bpos] - s->py) / BT_ARENA_H;
            o[BT_OBS_V7_CONS_BASE + 0] = bt_obs_v7_cons_kind_code(s->conkind[bpos]);
        } else {
            o[base + 0] = 0.0f; o[base + 1] = 0.0f;
        }
        if (cbpos != 0x7fffffff) {
            o[BT_OBS_V7_CONS_BASE + 1] = 1.0f;
            o[BT_OBS_V7_CONS_BASE + 2] = (s->conx[cbpos] - s->px) / BT_ARENA_W;
            o[BT_OBS_V7_CONS_BASE + 3] = (s->cony[cbpos] - s->py) / BT_ARENA_H;
            o[BT_OBS_V7_CONS_BASE + 4] = s->conkind[cbpos] == 2u ? 1.0f : 0.0f;
        }
    }
    btgo_sync(bp);

    // v7 H8: nearest floor material + floor count & total value
    float mbd = 1e18f;
    int mbpos = 0x7fffffff;
    int mcnt = 0, mval = 0;
    for (int i = mem; i < BT_MAX_MAT; i += bp) {
        if (!s->matalive[i]) continue;
        mcnt++;
        mval += (int)s->matval[i];
        float dx = s->matx[i] - s->px, dy = s->maty[i] - s->py;
        float d = dx * dx + dy * dy;
        if (btgo_key_less(d, i, mbd, mbpos)) { mbd = d; mbpos = i; }
    }
    btgo_warp_argmin(&mbd, &mbpos, lane, bp);
#if defined(__CUDA_ARCH__)
    if (bp > 1) {
#pragma unroll
        for (int off = 16; off > 0; off >>= 1) {
            mcnt += __shfl_down_sync(BTGO_FULL_MASK, mcnt, off);
            mval += __shfl_down_sync(BTGO_FULL_MASK, mval, off);
        }
    }
#endif
    if (mem == 0) {
        if (mbpos != 0x7fffffff) {
            o[BT_OBS_V7_MAT_BASE + 0] = (s->matx[mbpos] - s->px) / BT_ARENA_W;
            o[BT_OBS_V7_MAT_BASE + 1] = (s->maty[mbpos] - s->py) / BT_ARENA_H;
        }
        o[BT_OBS_V7_MAT_BASE + 2] = (float)mcnt / 50.0f;
        o[BT_OBS_V7_MAT_BASE + 3] = (float)mval / 100.0f;
    }
    btgo_sync(bp);
}

// ---------------------------------------------------------------------------
// Weapon / shop / profile / shop-action block (79..160), one record per lane;
// transcribed field-for-field from bt_weapon_observe_append.
// ---------------------------------------------------------------------------
#define BTGO_WEAPON_BASE (BT_OBS_PLAYER + BT_OBS_ITEMS + BT_OBS_UPGRADES + \
        BT_OBS_ENEMIES + BT_OBS_WAVE + BT_OBS_PROJ + BT_OBS_CONS)   /* = 79 */

BT_HD static void btgo_observe_weapons(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int bp) {
    // 17 independent records: 6 weapon slots, 4 typed shop offers, profile,
    // currency flag, 4 offer economies, reroll.
    for (int rec = mem; rec < 17; rec += bp) {
        if (rec < 6) {                                   /* weapon slot */
            int slot = rec;
            int base = BTGO_WEAPON_BASE + 8 * slot;
            unsigned short id = s->wpn_id[slot];
            if (id == BT_WEAPON_NONE) continue;          /* zeros (zero-fill) */
            BT_CONST_PTR(BtWeaponDef) def = &BT_WEAPONS[id];
            BtPlayerWeaponStats st;
            (void)bt_weapon_stats(s, slot, &st);

            float cd = st.cooldown > 0 ? st.cooldown_left / (float)st.cooldown : 0.0f;
            if (cd < 0.0f) cd = 0.0f;
            else if (cd > 1.0f) cd = 1.0f;
            if (s->phase == 1) cd = 0.0f;

            o[base + 0] = (float)((id & BT_OBS_ID_LO_MASK) + 1u);
            o[base + 1] = (float)s->wpn_tier[slot] * 0.25f;
            o[base + 2] = (float)def->kind;
            o[base + 3] = cd;
            o[base + 4] = (float)st.damage / 10.0f;
            o[base + 5] = (float)st.max_range / BT_ARENA_W;
            o[base + 6] = st.crit_chance;
            o[base + 7] = s->wpn_cursed[slot] ? 1.0f : 0.0f;
        } else if (rec < 10) {                           /* typed shop offer */
            int i = rec - 6;
            int base = BTGO_WEAPON_BASE + BT_OBS_WEAPONS + 3 * i;
            unsigned char kind = s->shop_kind[i];
            o[base + 0] = (float)kind;
            if (kind == BT_SHOP_ITEM || kind == BT_SHOP_WEAPON) {
                o[base + 1] = (float)((s->shop_id[i] & BT_OBS_ID_LO_MASK) + 1u);
            } else {
                o[base + 1] = 0.0f;
            }
            o[base + 2] = s->shop_cursed[i] ? 1.0f : 0.0f;
        } else if (rec == 10) {                          /* profile */
            int base = BTGO_WEAPON_BASE + BT_OBS_WEAPONS + BT_OBS_SHOP_EXT;
            o[base + 0] = (float)(s->character + 1u);
            o[base + 1] = (float)bt_weapon_slot_cap(s) / (float)BT_CHARACTER_SLOT_DEFAULT;
        } else if (rec == 11) {                          /* currency flag */
            int base = BTGO_WEAPON_BASE + BT_OBS_WEAPONS + BT_OBS_SHOP_EXT + BT_OBS_PROFILE;
            o[base] = s->phase == 1 && bt_character_hp_shop(s->character) ? 1.0f : 0.0f;
        } else if (rec < 16) {                           /* offer economy */
            int i = rec - 12;
            int base = BTGO_WEAPON_BASE + BT_OBS_WEAPONS + BT_OBS_SHOP_EXT +
                       BT_OBS_PROFILE + 1 + 4 * i;
            double currency = s->phase == 1 ? bt_wshop_currency(s) : 0.0f;
            unsigned char kind = s->phase == 1 ? s->shop_kind[i] : BT_SHOP_NONE;
            unsigned short id = s->shop_id[i];
            int present = 0, eligible = 0;
            double price = 0.0f;
            if (kind == BT_SHOP_ITEM && (int)id < BT_NITEMS) {
                present = 1; eligible = 1;
                price = bt_shop_slot_price(s, i);
            } else if (kind == BT_SHOP_WEAPON && bt_weapon_valid(id)) {
                present = 1;
                eligible = bt_wshop_can_buy(s, id);
                price = bt_shop_slot_price(s, i);
            }
            int affordable = present && currency >= price;
            int buyable = present && eligible && affordable && s->shop_timer <= 0;
            o[base + 0] = present ? price : 0.0f;
            o[base + 1] = eligible ? 1.0f : 0.0f;
            o[base + 2] = affordable ? 1.0f : 0.0f;
            o[base + 3] = buyable ? 1.0f : 0.0f;
        } else {                                         /* reroll */
            int base = BTGO_WEAPON_BASE + BT_OBS_WEAPONS + BT_OBS_SHOP_EXT +
                       BT_OBS_PROFILE + BT_OBS_SHOP_ACTION - 3;
            double rr_price = 0.0f;
            int rr_free = 0, rr_avail = 0;
            if (s->phase == 1) {
                rr_free = (s->free_rerolls_remaining > 0 || s->has_bonus_free_reroll) ? 1 : 0;
                /* the button's STORED price (base_shop.gd:479-481/132) and no
                 * buy-delay term: both mirror the CPU writer exactly. */
                rr_price = rr_free ? 0.0 : s->shop_reroll_price;
                rr_avail = (rr_free || s->materials >= rr_price) ? 1 : 0;
            }
            o[base + 0] = rr_price;
            o[base + 1] = rr_free ? 1.0f : 0.0f;
            o[base + 2] = rr_avail ? 1.0f : 0.0f;
        }
    }
}

// ---------------------------------------------------------------------------
// Demon/endless target block (161..BT_OBS_SIZE-1).
// ---------------------------------------------------------------------------
#define BTGO_TARGET_BASE (BT_OBS_SIZE - BT_OBS_TARGET)   /* = 161 */

BT_HD static void btgo_observe_target(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int bp) {
    // stats: harvesting/100, luck/100, squashed endless factor, wave/50
    for (int k = mem; k < BT_OBS_T_STATS; k += bp) {
        float v;
        if (k == 0)      v = s->harvest / 100.0f;
        else if (k == 1) v = s->luck / 100.0f;
        else if (k == 2) {
            double ef = bt_loot_endless_factor(s->wave);
            if (ef < 0.0f) ef = 0.0f;
            v = ef / (1.0f + ef);
        } else           v = (float)s->wave / 50.0f;
        o[BTGO_TARGET_BASE + k] = v;
    }
    // shop-owned state (AuditShop): offer lock flags, the held crate offer and
    // the level-up reroll price -- one item per lane, per the owner's encoding.
    for (int sc = mem; sc < BT_OBS_T_LOCKS + BT_OBS_T_CRATE + BT_OBS_T_LVLRR; sc += bp) {
        float v;
        if (sc < BT_OBS_T_LOCKS) {
            v = s->shop_locked[sc] ? 1.0f : 0.0f;
        } else if (sc < BT_OBS_T_LOCKS + BT_OBS_T_CRATE) {
            int c = sc - BT_OBS_T_LOCKS;
            if (c == 0)      v = (float)s->crate_kind;
            else if (c == 1) v = (s->crate_kind == BT_SHOP_ITEM || s->crate_kind == BT_SHOP_WEAPON)
                                 ? (float)((s->crate_id & BT_OBS_ID_LO_MASK) + 1u)
                                 : 0.0f;
            else if (c == 2) v = s->crate_kind != BT_SHOP_NONE ? (float)s->crate_cursed : 0.0f;
            else             v = s->crate_kind != BT_SHOP_NONE ? 1.0f : 0.0f;
        } else {
            v = (float)s->lvl_reroll_price;
        }
        o[BTGO_TARGET_BASE + BT_OBS_T_STATS + sc] = v;
    }
    int mut_total = 0, mutatable_copies = 0;
    for (int gi = mem; gi < BT_OBS_T_ITEMS; gi += bp) {
        int owned = s->item_owned[gi];
        if (owned) {
            o[BTGO_TARGET_BASE + BT_OBS_T_STATS + BT_OBS_T_LOCKS + BT_OBS_T_CRATE +
              BT_OBS_T_LVLRR + gi] = (float)owned / (float)(owned + 4u);
            mutatable_copies += bt_mut_item_copies(s, gi);
        }
        int mut = s->item_mutant_owned[gi];
        if (mut > 0) mut_total += mut;
    }
#if defined(__CUDA_ARCH__)
    if (bp > 1) {
#pragma unroll
        for (int off = 16; off > 0; off >>= 1) {
            mut_total += __shfl_down_sync(BTGO_FULL_MASK, mut_total, off);
            mutatable_copies += __shfl_down_sync(BTGO_FULL_MASK, mutatable_copies, off);
        }
    }
#endif
    if (mem == 0) {
        o[BT_OBS_V8_MUT_BASE + 0] = (float)s->tumor_mutations / 20.0f;
        o[BT_OBS_V8_MUT_BASE + 1] = (float)mut_total / 20.0f;
        o[BT_OBS_V8_MUT_BASE + 2] = (float)mutatable_copies / 20.0f;
        o[BT_OBS_V8_MUT_BASE + 3] = bt_obs_v8_evo_camp_lock(s);
    }
    for (int kb = mem; kb < BT_OBS_T_BAN; kb += bp) {
        o[BTGO_TARGET_BASE + BT_OBS_T_STATS + BT_OBS_T_LOCKS + BT_OBS_T_CRATE +
          BT_OBS_T_LVLRR + BT_OBS_T_ITEMS + kb] =
            s->ban_mode ? (float)s->ban_tokens / (float)BT_BAN_MAX_TOKEN : 0.0f;
    }
    for (int kp = mem; kp < BT_OBS_T_LVLOFF; kp += bp) {
        o[BTGO_TARGET_BASE + BT_OBS_T_STATS + BT_OBS_T_LOCKS + BT_OBS_T_CRATE +
          BT_OBS_T_LVLRR + BT_OBS_T_ITEMS + BT_OBS_T_BAN + kp] =
            bt_lvl_offer_present(s, kp) ? 1.0f : 0.0f;
    }
    int hi_base = BTGO_TARGET_BASE + BT_OBS_T_STATS + BT_OBS_T_LOCKS + BT_OBS_T_CRATE +
                  BT_OBS_T_LVLRR + BT_OBS_T_ITEMS + BT_OBS_T_BAN + BT_OBS_T_LVLOFF;
    for (int kh = mem; kh < BT_OBS_T_ID_HI; kh += bp) {
        float hv = 0.0f;
        if (kh < BT_WEAPON_SLOTS) {
            hv = s->wpn_id[kh] != BT_WEAPON_NONE ? (float)(s->wpn_id[kh] >> BT_OBS_ID_HI_SHIFT) : 0.0f;
        } else if (kh < BT_WEAPON_SLOTS + 4) {
            int si = kh - BT_WEAPON_SLOTS;
            hv = (s->shop_kind[si] == BT_SHOP_ITEM || s->shop_kind[si] == BT_SHOP_WEAPON)
                ? (float)(s->shop_id[si] >> BT_OBS_ID_HI_SHIFT) : 0.0f;
        } else {
            hv = (s->crate_kind == BT_SHOP_ITEM || s->crate_kind == BT_SHOP_WEAPON)
                ? (float)(s->crate_id >> BT_OBS_ID_HI_SHIFT) : 0.0f;
        }
        o[hi_base + kh] = hv;
    }
    int st_base = hi_base + BT_OBS_T_ID_HI;
    for (int ks = mem; ks < BT_OBS_T_STEAL; ks += bp) {
        float sv = 0.0f;
        if (ks == 0) {
            sv = (s->phase == 1 && s->shop_item_steals > 0) ? (float)s->shop_item_steals : 0.0f;
        } else {
            int si = ks - 1;
            sv = (s->phase == 1 && bt_action_legal(s, BT_ACT_STEAL0 + si))
                ? bt_shop_steal_caught_chance(s, si) : 0.0f;
        }
        o[st_base + ks] = sv;
    }
    for (int k = mem; k < BT_OBS_T_V7_STATS; k += bp)
        o[BT_OBS_V7_STATS_BASE + k] = bt_obs_v7_stat(s, k);
    for (int k = mem; k < BT_OBS_T_V7_CAPS; k += bp)
        o[BT_OBS_V7_CAPS_BASE + k] = bt_obs_v7_cap(s, k);
    if (mem == 0)
        o[BT_OBS_V7_HIT_BASE] = bt_obs_v7_hitprot(s);
    for (int k = mem; k < BT_OBS_T_V7_LVLEXT; k += bp)
        o[BT_OBS_V7_LVL_BASE + k] = bt_obs_v7_lvlext(s, k / 2, k % 2);
    for (int k = mem; k < BT_OBS_T_V7_WAVEEXT; k += bp)
        o[BT_OBS_V7_WAVE_BASE + k] = bt_obs_v7_wave_ext(s, k);
    for (int k = mem; k < BT_OBS_T_V7_WPNCANCOMB; k += bp)
        o[BT_OBS_V7_CANCOMB_BASE + k] = bt_weapon_can_combine(s, k) ? 1.0f : 0.0f;
    if (mem == 0) {
        o[BT_OBS_V7_PENDING_BASE + 0] = (s->pending_upgrades > 0 ? (float)s->pending_upgrades : 0.0f) / 5.0f;
        o[BT_OBS_V7_PENDING_BASE + 1] = (s->pending_items > 0 ? (float)s->pending_items : 0.0f) / 5.0f;
        o[BT_OBS_V7_CRATEREC_BASE] = (float)bt_obs_v7_crate_recycle_value(s) / 100.0f;
        o[BT_OBS_V7_MECARES_BASE + 0] = (float)s->meca_parts / 10.0f;
        o[BT_OBS_V7_MECARES_BASE + 1] = (float)s->pending_mutations / 5.0f;
    }
    for (int k = mem; k < BT_OBS_T_V7_SECSTATS; k += bp)
        o[BT_OBS_V7_SECSTATS_BASE + k] = bt_obs_v7_secstat(s, k);
    for (int k = mem; k < BT_OBS_T_V7_SHOP_MECA; k += bp)
        o[BT_OBS_V7_SHOPMECA_BASE + k] = bt_obs_v7_shop_meca(s, k / 7, k % 7);
    for (int k = mem; k < BT_OBS_T_V7_WPN_MECA; k += bp)
        o[BT_OBS_V7_WPNMECA_BASE + k] = bt_obs_v7_wpn_meca(s, k / 8, k % 8);
    for (int k = mem; k < BT_OBS_T_V7_CRATE_MECA; k += bp)
        o[BT_OBS_V7_CRATEMECA_BASE + k] = bt_obs_v7_crate_meca(s, k);
    for (int k = mem; k < BT_OBS_T_V8_ECON; k += bp)
        o[BT_OBS_V8_ECON_BASE + k] = bt_obs_v8_econ(s, k);
    for (int k = mem; k < BT_OBS_T_V8_STANCE; k += bp)
        o[BT_OBS_V8_STANCE_BASE + k] = bt_obs_v8_stance(s, k);
    for (int k = mem; k < BT_OBS_T_V8_SPEC; k += bp)
        o[BT_OBS_V8_SPEC_BASE + k] = bt_obs_v8_spec(s, k);
    if (mem == 0) {
        o[BT_OBS_V8_ENEXT_BASE + 16] = s->enemy_time_factor;
        o[BT_OBS_V8_ENEXT_BASE + 17] = (float)s->enemy_slow_frames / 300.0f;
        bt_obs_v8_weapon_summary(s, o + BT_OBS_V8_WPNSUM_BASE);
        if (s->dig_site_n > 0) {
            int nd = (int)s->dig_site_n;
            if (nd > BT_MAX_DIG_SITES) nd = BT_MAX_DIG_SITES;
            int rem = 0, best = -1;
            float bd = 0.0f;
            for (int i = 0; i < nd; i++) {
                if (!s->dig_sites[i].active || s->dig_sites[i].dug_up) continue;
                rem++;
                float dx = s->dig_sites[i].x - s->px, dy = s->dig_sites[i].y - s->py;
                float d = dx * dx + dy * dy;
                if (best < 0 || btgo_key_less(d, i, bd, best)) { best = i; bd = d; }
            }
            if (rem > 0) {
                o[BT_OBS_V8_DIG_BASE + 0] = (float)rem / 4.0f;
                o[BT_OBS_V8_DIG_BASE + 1] = (s->dig_sites[best].x - s->px) / BT_ARENA_W;
                o[BT_OBS_V8_DIG_BASE + 2] = (s->dig_sites[best].y - s->py) / BT_ARENA_H;
                float dt = s->dig_sites[best].dig_time;
                o[BT_OBS_V8_DIG_BASE + 3] = dt > 0.0f
                    ? bt_clampf(s->dig_sites[best].progress / dt, 0.0f, 1.0f) : 0.0f;
            }
        }
        if (s->poacher_zone_n > 0) {
            int np = (int)s->poacher_zone_n;
            if (np > BT_MAX_POACHER_ZONES) np = BT_MAX_POACHER_ZONES;
            int best = -1, in_zone = 0;
            float bd = 0.0f;
            for (int i = 0; i < np; i++) {
                if (!s->poacher_zones[i].active) continue;
                float dx = s->poacher_zones[i].x - s->px, dy = s->poacher_zones[i].y - s->py;
                float d = dx * dx + dy * dy;
                if (d <= 350.0f * 350.0f) in_zone = 1;
                if (best < 0 || btgo_key_less(d, i, bd, best)) { best = i; bd = d; }
            }
            if (best >= 0) {
                o[BT_OBS_V8_POACHER_BASE + 0] = in_zone ? 1.0f : 0.5f;
                o[BT_OBS_V8_POACHER_BASE + 1] = (s->poacher_zones[best].x - s->px) / BT_ARENA_W;
                o[BT_OBS_V8_POACHER_BASE + 2] = (s->poacher_zones[best].y - s->py) / BT_ARENA_H;
            }
        }
        o[BT_OBS_V8_POACHER_BASE + 3] = bt_obs_v8_poacher_kill_progress(s);
    }
}

// ---------------------------------------------------------------------------
// v8 M1 friendly structures (22) + M6 compact pets (4).
// ---------------------------------------------------------------------------
BT_HD static void btgo_observe_v8_structs_pets(BT_DEVICE BtState* s, BT_DEVICE float* o,
        int mem, int lane, int bp) {
    int pn = s->pet_n;
    if (pn < 0) pn = 0;
    if (pn > BT_MAX_PET) pn = BT_MAX_PET;
    if (pn > 0) {
        int st_total = 0, st_turrets = 0, st_gardens = 0, st_traps = 0;
        int pet_cnt = 0;
        float pet_bd = (float)INFINITY;
        int pet_bpos = 0x7fffffff;
        for (int p = mem; p < pn; p += bp) {
            if (!s->pet_alive[p]) continue;
            if (s->pet_isstruct[p]) {
                if (s->pet_pool_pending[p]) continue;
                st_total++;
                int ty = bt_obs_v8_struct_type(s, p);
                if (ty == 1 || ty == 2) st_turrets++;
                else if (ty == 3) st_gardens++;
                else st_traps++;
            } else {
                pet_cnt++;
                float dx = s->pet_x[p] - s->px, dy = s->pet_y[p] - s->py;
                float d = dx * dx + dy * dy;
                if (pet_bpos == 0x7fffffff || btgo_key_less(d, p, pet_bd, pet_bpos)) {
                    pet_bd = d;
                    pet_bpos = p;
                }
            }
        }
        btgo_warp_argmin(&pet_bd, &pet_bpos, lane, bp);
#if defined(__CUDA_ARCH__)
        if (bp > 1) {
#pragma unroll
            for (int off = 16; off > 0; off >>= 1) {
                st_total += __shfl_down_sync(BTGO_FULL_MASK, st_total, off);
                st_turrets += __shfl_down_sync(BTGO_FULL_MASK, st_turrets, off);
                st_gardens += __shfl_down_sync(BTGO_FULL_MASK, st_gardens, off);
                st_traps += __shfl_down_sync(BTGO_FULL_MASK, st_traps, off);
                pet_cnt += __shfl_down_sync(BTGO_FULL_MASK, pet_cnt, off);
            }
        }
#endif
        if (mem == 0) {
            o[BT_OBS_V8_STRUCT_BASE + 0] = (float)st_total / 20.0f;
            o[BT_OBS_V8_STRUCT_BASE + 1] = (float)st_turrets / 12.0f;
            o[BT_OBS_V8_STRUCT_BASE + 2] = (float)st_gardens / 8.0f;
            o[BT_OBS_V8_STRUCT_BASE + 3] = (float)st_traps / 12.0f;
            if (pet_cnt > 0 && pet_bpos != 0x7fffffff) {
                o[BT_OBS_V8_PET_BASE + 0] = (float)pet_cnt / 10.0f;
                o[BT_OBS_V8_PET_BASE + 1] = (s->pet_x[pet_bpos] - s->px) / BT_ARENA_W;
                o[BT_OBS_V8_PET_BASE + 2] = (s->pet_y[pet_bpos] - s->py) / BT_ARENA_H;
                o[BT_OBS_V8_PET_BASE + 3] = bt_obs_v8_pet_state(s, pet_bpos);
            }
        }
        int chosen[4] = { -1, -1, -1, -1 };
        for (int slot = 0; slot < 4; slot++) {
            float bd = (float)INFINITY;
            int bpos = 0x7fffffff;
            for (int p = mem; p < pn; p += bp) {
                if (p == chosen[0] || p == chosen[1] || p == chosen[2] || p == chosen[3]) continue;
                if (!s->pet_alive[p] || !s->pet_isstruct[p] || s->pet_pool_pending[p]) continue;
                float dx = s->pet_x[p] - s->px, dy = s->pet_y[p] - s->py;
                float d = dx * dx + dy * dy;
                if (bpos == 0x7fffffff || btgo_key_less(d, p, bd, bpos)) { bd = d; bpos = p; }
            }
            btgo_warp_argmin(&bd, &bpos, lane, bp);
            if (mem == 0 && bpos != 0x7fffffff) {
                int sb = BT_OBS_V8_STRUCT_BASE + 4 + 4 * slot;
                o[sb + 0] = (float)bt_obs_v8_struct_type(s, bpos);
                o[sb + 1] = (s->pet_x[bpos] - s->px) / BT_ARENA_W;
                o[sb + 2] = (s->pet_y[bpos] - s->py) / BT_ARENA_H;
                o[sb + 3] = bt_obs_v8_struct_cd(s, bpos);
            }
#if defined(__CUDA_ARCH__)
            int picked = (bp > 1) ? __shfl_sync(BTGO_FULL_MASK, bpos, 0) : bpos;
#else
            int picked = bpos;
#endif
            if (picked == 0x7fffffff) break;
            chosen[slot] = picked;
        }
    }
    if (mem == 0) {
        o[BT_OBS_V8_STRUCT_BASE + 20] = bt_get_structure_attack_speed(s) / 100.0f;
        o[BT_OBS_V8_STRUCT_BASE + 21] = bt_structure_range(s) / 200.0f;
    }
    btgo_sync(bp);
}

// ---------------------------------------------------------------------------
// Per-phase action mask (bt_action_mask), per-id predicate, strided per lane.
// ---------------------------------------------------------------------------
BT_HD void btgo_action_mask_warp(BT_DEVICE BtState* s, BT_DEVICE unsigned char* mask,
        int mem, int bp) {
    if (mask == 0) return;
    /* Delegate to the core's per-id predicate: bt_action_legal is the single
     * source of truth the CPU writer also uses, so this lane-parallel writer
     * cannot drift from it (it previously duplicated the phase rules). */
    for (int i = mem; i < BT_ACTIONS; i += bp) {
        mask[i] = (unsigned char)(bt_action_legal(s, i) ? 1 : 0);
    }
}

// ---------------------------------------------------------------------------
// Full observation: exactly BT_OBS_SIZE floats into `o`, bit-identical to
// bt_core_observe. `mem` is the group member id [0,bp), `lane` its lane inside
// a warp (== mem for bp<=32), `bp` the group size (1 or 32). `scr` is per-group
// scratch (shared on device, caller stack on host).
// ---------------------------------------------------------------------------
BT_HD void btgo_observe_warp(BT_DEVICE BtState* s, BT_DEVICE float* o,
        BtgoScratch* scr, int mem, int lane, int bp) {
    if (o == 0) return;
    /* Single-warp groups only: the reductions are __shfl-scoped, so bp must be
     * 32 (a warp) or 1 (the host serial reference). Anything else would silently
     * combine lanes from a neighbouring group, so refuse it. */
    if (bp != 1 && bp != 32) return;

    for (int i = mem; i < BT_OBS_SIZE; i += bp) o[i] = 0.0f;
    btgo_sync(bp);

    // --- player block (0..10) -------------------------------------------------
    for (int k = mem; k < BT_OBS_PLAYER; k += bp) {
        float v;
        switch (k) {
        /* obs[0] = RunData.get_player_current_health / get_player_max_health:
         * the LiveStats current health while a wave runs, the stat-layer max in
         * the shop (run_data.gd:295-298), exactly like bt_core_observe. */
        case 0:  v = bt_obs_health(s); break;
        case 1:  v = s->max_hp * 0.015625f; break;
        case 2:  v = s->regen / 30.0f; break;
        case 3:  v = bt_core_stat_read(s, 2) / 20.0f; break;
        case 4:  v = s->px / BT_ARENA_W; break;
        case 5:  v = s->py / BT_ARENA_H; break;
        case 6:  v = s->iframe > 0.0f ? 1.0f : 0.0f; break;
        case 7:  v = (float)s->phase; break;
        case 8:  v = s->materials / 100.0f; break;
        case 9:  v = (float)s->level / 20.0f; break;
        default: v = s->xp / (s->xp_need > 0 ? s->xp_need : 1); break;
        }
        o[k] = v;
    }

    // --- item offers (11..26), 4 x 4 -----------------------------------------
    for (int i = mem; i < 4; i += bp) {
        unsigned short index = s->shop_kind[i] == BT_SHOP_ITEM &&
            !(s->phase == 1 && !(s->shop_available & (1u << i))) ? s->shop_id[i] : 0;
        BT_CONST_PTR(BtItem) it = &BT_ITEMS[index];
        double price = bt_observe_shop_price(s, i);
        int b = BT_OBS_PLAYER + 4 * i;
        o[b + 0] = (float)it->tier / 4.0f;
        o[b + 1] = s->materials >= price ? 1.0f : 0.0f;
        int dom = 0; float mag = 0.0f;
        for (int e = 0; e < it->count; e++) {
            BT_CONST_PTR(BtItemEffect) ef = &BT_ITEM_EFFECTS[it->first + e];
            if (bt_fabsf(ef->value) > bt_fabsf(mag)) { mag = ef->value; dom = ef->stat; }
        }
        o[b + 2] = (float)dom / 10.0f;
        o[b + 3] = bt_clampf(mag / 10.0f, -1.0f, 1.0f);
    }

    // --- level-up offers (27..34), 4 x 2 -------------------------------------
    for (int i = mem; i < 4; i += bp) {
        /* Same decode as bt_core_observe: lvl_offers[i] is (BT_UPGRADES row + 1),
         * 0 = absent (empty-slot encoding = BT_UPGRADES[0]), and the weapon-slot
         * sentinel carries BT_UPGRADE_SLOT_*.  A real offer shown in phase 2
         * carries the level_upgrades_modifications-scaled value. */
        unsigned short off = s->lvl_offers[i];
        int row = bt_lvl_offer_row(off);
        unsigned char st; float raw; int real_offer;
        if (off == (unsigned short)BT_UPGRADE_SLOT_OFFER) {
            st = (unsigned char)BT_UPGRADE_SLOT_STAT; raw = BT_UPGRADE_SLOT_VALUE; real_offer = 1;
        } else if (row < 0) {
            st = BT_UPGRADES[0].stat; raw = BT_UPGRADES[0].value; real_offer = 0;
        } else {
            st = BT_UPGRADES[row].stat; raw = BT_UPGRADES[row].value; real_offer = 1;
        }
        float v = (s->phase == 2 && real_offer) ? bt_upgrade_offer_value(s, raw) : raw;
        int b = BT_OBS_PLAYER + BT_OBS_ITEMS + 2 * i;
        o[b + 0] = (float)st / 12.0f;
        o[b + 1] = bt_clampf(v / 10.0f, -1.0f, 1.0f);
    }

    // --- enemies (35..64) + v7 enemy ext + global bosses --------------------
    btgo_observe_enemies(s, o, scr, mem, lane, bp);
    btgo_sync(bp);
    btgo_observe_bosses(s, o, mem, lane, bp);

    // --- wave (65..67) -------------------------------------------------------
    for (int k = mem; k < BT_OBS_WAVE; k += bp) {
        int b = BT_OBS_PLAYER + BT_OBS_ITEMS + BT_OBS_UPGRADES + BT_OBS_ENEMIES + k;
        if (k == 0)      o[b] = (float)s->wave / (float)BT_WAVES;
        else if (k == 1) {
            bt_clock_t observed_time = s->time_left;   /* mirrors the CPU writer */
            if (observed_time < (bt_clock_t)0.0f) observed_time = (bt_clock_t)0.0f;
            /* float32 quotient, matching the CPU writer and the engine (see the
             * raw-dump fit there: float32 100/100 ticks, double-then-narrow 61/100). */
            o[b] = s->wave_duration > 0.0f
                 ? ((float)observed_time / (float)s->wave_duration) : 0.0f;
        } else           o[b] = (float)scr->n / 100.0f;
    }

    // --- projectiles (68..76) + consumable (77..78) -------------------------
    btgo_observe_projectiles(s, o, mem, lane, bp);

    // --- weapons / shop / profile / shop-action (79..160) -------------------
    btgo_observe_weapons(s, o, mem, bp);

    // --- Demon/endless target block (161..BT_OBS_SIZE-1) --------------------
    btgo_observe_target(s, o, mem, bp);
    btgo_observe_v7_births(s, o, mem, lane, bp);
    btgo_observe_v7_hazards(s, o, mem, lane, bp);
    btgo_observe_v7_sectors_trees(s, o, mem, lane, bp);
    btgo_observe_v8_structs_pets(s, o, mem, lane, bp);
}

// ---------------------------------------------------------------------------
// Kernels. One warp per env: blockDim.x must be a multiple of 32; warp w of
// block b owns env (b*(blockDim.x/32) + w).
// ---------------------------------------------------------------------------
#ifndef BTGO_WARPS_PER_BLOCK
#define BTGO_WARPS_PER_BLOCK 4
#endif

#if defined(__CUDACC__)
#define BTGO_AT(base, stride, i) \
    ((BtState*)((char*)(base) + (size_t)(i) * (size_t)(stride)))

// Warp-per-env observe: each warp writes one env's BT_OBS_SIZE floats (and, if
// `masks` is non-null, that env's action mask).
__global__ void btgo_observe_warp_kernel(BtState* __restrict__ base, size_t stride,
        float* __restrict__ obs, unsigned char* __restrict__ masks, int n) {
    int warps = blockDim.x >> 5;
    int w = (int)(threadIdx.x >> 5);
    int lane = (int)(threadIdx.x & 31u);
    int env = blockIdx.x * warps + w;
    if (env >= n) return;
    __shared__ BtgoScratch scr[BTGO_WARPS_PER_BLOCK];
    BtState* s = BTGO_AT(base, stride, env);
    btgo_observe_warp(s, obs + (size_t)env * BT_OBS_SIZE, &scr[w], lane, lane, 32);
    if (masks) btgo_action_mask_warp(s, masks + (size_t)env * BT_ACTIONS, lane, 32);
}

// One-thread-per-env baseline (identical output, for measurement/comparison).
__global__ void btgo_observe_thread_kernel(BtState* __restrict__ base, size_t stride,
        float* __restrict__ obs, unsigned char* __restrict__ masks, int n) {
    int env = blockIdx.x * blockDim.x + threadIdx.x;
    if (env >= n) return;
    BtState* s = BTGO_AT(base, stride, env);
    bt_core_observe(s, obs + (size_t)env * BT_OBS_SIZE);
    if (masks) bt_action_mask(s, masks + (size_t)env * BT_ACTIONS);
}
#endif

#endif // PUFFER_BROTATO_GPU_OBSERVE_CUH
