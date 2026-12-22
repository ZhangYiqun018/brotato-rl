/* Per-environment difficulty roster and automatic danger-level curriculum.
 * Shared between CPU (brotato.h) and CUDA (brotato.cu) so env i gets identical
 * initial difficulty assignment, promotion decisions, and F8 resume state. */
#pragma once

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brotato_state.h"

#define BT_MAX_DIFF_ROSTER          64
#define BT_CURRICULUM_OFF           0
#define BT_CURRICULUM_AUTO          1
#define BT_CURRICULUM_TOP_DIFF      (BT_NDIFFICULTIES - 1)
#define BT_CURRICULUM_BLOB_MAGIC    0x42544355u /* "BTCU" */
#define BT_CURRICULUM_BLOB_VERSION  1u

#define BT_CURR_DEFAULT_START        0
#define BT_CURR_DEFAULT_PROMOTE_WAVE 8.0f
#define BT_CURR_DEFAULT_KEEP_TOP     0.1
#define BT_CURR_DEFAULT_PROMOTE_FRAC 0.25
#define BT_CURR_DEFAULT_WINDOW       64

typedef struct BtDiffRoster {
    int count;
    unsigned char diffs[BT_MAX_DIFF_ROSTER];
} BtDiffRoster;

typedef struct BtCurriculumConfig {
    int mode;
    int start_difficulty;
    float promote_wave;
    double keep_top;
    double promote_frac;
    int window;
} BtCurriculumConfig;

typedef struct BtCurriculumState {
    BtCurriculumConfig cfg;
    int num_envs;
    int n_top;
    unsigned char* env_diff;
    double eff_perf[BT_NDIFFICULTIES];
    double eff_n[BT_NDIFFICULTIES];
    unsigned long long ep_since_promote[BT_NDIFFICULTIES];
    unsigned long long total_promotions;
} BtCurriculumState;

typedef struct BtCurriculumBlobHeader {
    unsigned int magic;
    unsigned int version;
    int num_envs;
    int n_top;
    int start_difficulty;
    int window;
    float promote_wave;
    unsigned int reserved;
    double keep_top;
    double promote_frac;
    double eff_perf[BT_NDIFFICULTIES];
    double eff_n[BT_NDIFFICULTIES];
    unsigned long long ep_since_promote[BT_NDIFFICULTIES];
    unsigned long long total_promotions;
} BtCurriculumBlobHeader;

#if !defined(__CUDA_ARCH__)

static inline int bt_parse_difficulty_token(const char* tok) {
    if (tok == NULL || tok[0] == '\0') return -1;
    char* end = NULL;
    long v = strtol(tok, &end, 10);
    if (end == tok || *end != '\0') return -1;
    if (v < 0 || v >= BT_NDIFFICULTIES) return -1;
    return (int)v;
}

static inline void bt_diff_roster_resolve(Dict* kwargs, BtDiffRoster* out) {
    memset(out, 0, sizeof(*out));
    int single_diff = BT_RUN_DIFFICULTY;
    if (kwargs != NULL) {
        DictItem* it_diff = dict_find(kwargs, "difficulty");
        if (it_diff != NULL) single_diff = (int)it_diff->value;
    }
    if (single_diff < 0 || single_diff >= BT_NDIFFICULTIES) {
        fprintf(stderr, "brotato: [env] difficulty %d outside 0..%d\n",
                single_diff, BT_NDIFFICULTIES - 1);
        exit(1);
    }

    DictItem* it_diffs = (kwargs != NULL) ? dict_find(kwargs, "difficulties") : NULL;
    if (it_diffs == NULL) {
        out->count = 1;
        out->diffs[0] = (unsigned char)single_diff;
        return;
    }

    if (it_diffs->str != NULL) {
        const char* raw = it_diffs->str;
        while (*raw == ' ' || *raw == '\t') raw++;
        if (raw[0] == '\0') {
            out->count = 1;
            out->diffs[0] = (unsigned char)single_diff;
            return;
        }
        if (strcmp(raw, "all") == 0) {
            out->count = BT_NDIFFICULTIES;
            for (int d = 0; d < BT_NDIFFICULTIES; d++) out->diffs[d] = (unsigned char)d;
            return;
        }
        int count = 0;
        const char* p = raw;
        while (*p != '\0') {
            while (*p == ' ' || *p == '\t' || *p == ',') p++;
            if (*p == '\0') break;
            const char* start = p;
            while (*p != '\0' && *p != ',') p++;
            const char* end = p;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
            size_t len = (size_t)(end - start);
            if (len == 0) continue;
            if (count >= BT_MAX_DIFF_ROSTER) {
                fprintf(stderr, "brotato: [env] difficulties exceeds maximum %d entries\n",
                        BT_MAX_DIFF_ROSTER);
                exit(1);
            }
            char tok[32];
            if (len >= sizeof(tok)) {
                fprintf(stderr, "brotato: invalid token in [env] difficulties\n");
                exit(1);
            }
            memcpy(tok, start, len);
            tok[len] = '\0';
            int d = bt_parse_difficulty_token(tok);
            if (d < 0) {
                fprintf(stderr, "brotato: invalid difficulty '%s' in [env] difficulties (expected 0..%d or 'all')\n",
                        tok, BT_NDIFFICULTIES - 1);
                exit(1);
            }
            out->diffs[count++] = (unsigned char)d;
        }
        if (count == 0) {
            out->count = 1;
            out->diffs[0] = (unsigned char)single_diff;
        } else {
            out->count = count;
        }
        return;
    }

    int n = it_diffs->len > 0 ? it_diffs->len : 1;
    if (n > BT_MAX_DIFF_ROSTER) {
        fprintf(stderr, "brotato: [env] difficulties exceeds maximum %d entries\n",
                BT_MAX_DIFF_ROSTER);
        exit(1);
    }
    for (int i = 0; i < n; i++) {
        double raw_v = it_diffs->len > 0 ? it_diffs->values[i] : it_diffs->value;
        int d = (int)raw_v;
        if ((double)d != raw_v || d < 0 || d >= BT_NDIFFICULTIES) {
            fprintf(stderr, "brotato: invalid difficulty %.6g in [env] difficulties (expected 0..%d)\n",
                    raw_v, BT_NDIFFICULTIES - 1);
            exit(1);
        }
        out->diffs[i] = (unsigned char)d;
    }
    out->count = n;
}

static inline void bt_curriculum_cfg_resolve(Dict* kwargs, BtCurriculumConfig* out) {
    out->mode = BT_CURRICULUM_OFF;
    out->start_difficulty = BT_CURR_DEFAULT_START;
    out->promote_wave = BT_CURR_DEFAULT_PROMOTE_WAVE;
    out->keep_top = BT_CURR_DEFAULT_KEEP_TOP;
    out->promote_frac = BT_CURR_DEFAULT_PROMOTE_FRAC;
    out->window = BT_CURR_DEFAULT_WINDOW;
    if (kwargs == NULL) return;

    DictItem* it_mode = dict_find(kwargs, "curriculum");
    if (it_mode != NULL && it_mode->str != NULL) {
        const char* s = it_mode->str;
        while (*s == ' ' || *s == '\t') s++;
        if (s[0] == '\0' || strcmp(s, "off") == 0) {
            out->mode = BT_CURRICULUM_OFF;
        } else if (strcmp(s, "auto") == 0) {
            out->mode = BT_CURRICULUM_AUTO;
        } else {
            fprintf(stderr, "brotato: invalid [env] curriculum '%s' (expected off|auto)\n", s);
            exit(1);
        }
    }

    DictItem* it_start = dict_find(kwargs, "curriculum_start");
    if (it_start != NULL) {
        int s = (int)it_start->value;
        if (s < 0 || s >= BT_NDIFFICULTIES) {
            fprintf(stderr, "brotato: [env] curriculum_start %d outside 0..%d\n",
                    s, BT_NDIFFICULTIES - 1);
            exit(1);
        }
        out->start_difficulty = s;
    }

    DictItem* it_pw = dict_find(kwargs, "curriculum_promote_wave");
    if (it_pw != NULL) {
        out->promote_wave = (float)it_pw->value;
        if (!(out->promote_wave > 0.0f)) out->promote_wave = 1.0f;
    }

    DictItem* it_kt = dict_find(kwargs, "curriculum_keep_top");
    if (it_kt != NULL) {
        out->keep_top = it_kt->value;
        if (out->keep_top < 0.0) out->keep_top = 0.0;
        if (out->keep_top > 1.0) out->keep_top = 1.0;
    }

    DictItem* it_pf = dict_find(kwargs, "curriculum_promote_frac");
    if (it_pf != NULL) {
        out->promote_frac = it_pf->value;
        if (out->promote_frac <= 0.0) out->promote_frac = BT_CURR_DEFAULT_PROMOTE_FRAC;
        if (out->promote_frac > 1.0) out->promote_frac = 1.0;
    }

    DictItem* it_w = dict_find(kwargs, "curriculum_window");
    if (it_w != NULL) {
        out->window = (int)it_w->value;
        if (out->window < 1) out->window = 1;
    }
}

static inline int bt_curriculum_compute_n_top(int num_envs, double keep_top) {
    if (num_envs <= 0 || keep_top <= 0.0) return 0;
    if (keep_top >= 1.0) return num_envs;
    int n_top = (int)ceil(keep_top * (double)num_envs - 1e-9);
    if (n_top >= num_envs) n_top = num_envs - 1;
    return n_top < 0 ? 0 : n_top;
}

static inline void bt_curriculum_free(BtCurriculumState* st) {
    if (st == NULL) return;
    free(st->env_diff);
    memset(st, 0, sizeof(*st));
}

static inline void bt_curriculum_init(BtCurriculumState* st, int num_envs,
        const BtCurriculumConfig* cfg) {
    memset(st, 0, sizeof(*st));
    st->cfg = *cfg;
    st->num_envs = num_envs;
    if (num_envs <= 0) return;
    st->n_top = bt_curriculum_compute_n_top(num_envs, cfg->keep_top);
    st->env_diff = (unsigned char*)calloc((size_t)num_envs, sizeof(unsigned char));
    if (st->env_diff == NULL) {
        fprintf(stderr, "brotato: failed to allocate curriculum env_diff (%d)\n", num_envs);
        exit(1);
    }
    int n_trainable = num_envs - st->n_top;
    for (int i = 0; i < n_trainable; i++) {
        st->env_diff[i] = (unsigned char)cfg->start_difficulty;
    }
    for (int i = n_trainable; i < num_envs; i++) {
        st->env_diff[i] = (unsigned char)BT_CURRICULUM_TOP_DIFF;
    }
}

/* Update rolling wave-1 perf per difficulty and promote a slice of trainable
 * envs from d to d+1 whenever d has at least `window` wave-1 episodes since
 * init/last promotion and recent mean strictly exceeds `promote_wave`.
 * Iterates d descending (5 -> 0) so no env jumps two levels in one hook call. */
static inline int bt_curriculum_update(BtCurriculumState* st,
        const double batch_perf[BT_NDIFFICULTIES],
        const double batch_n[BT_NDIFFICULTIES]) {
    if (st == NULL || st->env_diff == NULL || st->num_envs <= 0) return 0;
    const int W = st->cfg.window > 0 ? st->cfg.window : 1;
    const double gamma = (W > 1) ? (1.0 - 1.0 / (double)W) : 0.0;
    for (int d = 0; d < BT_NDIFFICULTIES; d++) {
        if (batch_n[d] <= 0.0) continue;
        double dec = (gamma > 0.0) ? pow(gamma, batch_n[d]) : 0.0;
        st->eff_perf[d] = st->eff_perf[d] * dec + batch_perf[d];
        st->eff_n[d] = st->eff_n[d] * dec + batch_n[d];
        long long add_n = llround(batch_n[d]);
        if (add_n > 0) st->ep_since_promote[d] += (unsigned long long)add_n;
    }

    int n_trainable = st->num_envs - st->n_top;
    if (n_trainable <= 0) return 0;
    int step_count = (int)ceil((double)st->cfg.promote_frac * (double)n_trainable - 1e-9);
    if (step_count < 1) step_count = 1;

    int total_moved = 0;
    for (int d = BT_CURRICULUM_TOP_DIFF - 1; d >= 0; d--) {
        if (st->ep_since_promote[d] < (unsigned long long)W) continue;
        if (st->eff_n[d] <= 0.0) continue;
        double mean = st->eff_perf[d] / st->eff_n[d];
        if (!(mean > (double)st->cfg.promote_wave)) continue;

        int moved = 0;
        for (int i = 0; i < n_trainable && moved < step_count; i++) {
            if (st->env_diff[i] == (unsigned char)d) {
                st->env_diff[i] = (unsigned char)(d + 1);
                moved++;
            }
        }
        if (moved > 0) {
            st->total_promotions++;
            st->eff_perf[d] = 0.0;
            st->eff_n[d] = 0.0;
            st->ep_since_promote[d] = 0;
            total_moved += moved;
        }
    }
    return total_moved;
}

static inline float bt_curriculum_mean_difficulty(const BtCurriculumState* st) {
    if (st == NULL || st->env_diff == NULL || st->num_envs <= 0) return 0.0f;
    double sum = 0.0;
    for (int i = 0; i < st->num_envs; i++) sum += (double)st->env_diff[i];
    return (float)(sum / (double)st->num_envs);
}

static inline size_t bt_curriculum_serialize(const BtCurriculumState* st, void** out_buf) {
    *out_buf = NULL;
    if (st == NULL || st->cfg.mode != BT_CURRICULUM_AUTO ||
        st->env_diff == NULL || st->num_envs <= 0) {
        return 0;
    }
    BtCurriculumBlobHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BT_CURRICULUM_BLOB_MAGIC;
    hdr.version = BT_CURRICULUM_BLOB_VERSION;
    hdr.num_envs = st->num_envs;
    hdr.n_top = st->n_top;
    hdr.start_difficulty = st->cfg.start_difficulty;
    hdr.window = st->cfg.window;
    hdr.promote_wave = st->cfg.promote_wave;
    hdr.keep_top = st->cfg.keep_top;
    hdr.promote_frac = st->cfg.promote_frac;
    memcpy(hdr.eff_perf, st->eff_perf, sizeof(hdr.eff_perf));
    memcpy(hdr.eff_n, st->eff_n, sizeof(hdr.eff_n));
    memcpy(hdr.ep_since_promote, st->ep_since_promote, sizeof(hdr.ep_since_promote));
    hdr.total_promotions = st->total_promotions;

    size_t total = sizeof(hdr) + (size_t)st->num_envs;
    unsigned char* buf = (unsigned char*)malloc(total);
    if (buf == NULL) {
        fprintf(stderr, "brotato: failed to allocate curriculum serialize buffer\n");
        exit(1);
    }
    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + sizeof(hdr), st->env_diff, (size_t)st->num_envs);
    *out_buf = buf;
    return total;
}

static inline int bt_curriculum_deserialize(BtCurriculumState* st,
        const void* buf, size_t nbytes) {
    if (st == NULL || buf == NULL || nbytes < sizeof(BtCurriculumBlobHeader)) return 0;
    BtCurriculumBlobHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != BT_CURRICULUM_BLOB_MAGIC ||
        hdr.version != BT_CURRICULUM_BLOB_VERSION ||
        hdr.num_envs <= 0 ||
        nbytes != sizeof(hdr) + (size_t)hdr.num_envs) {
        return 0;
    }
    const unsigned char* saved_diff = (const unsigned char*)buf + sizeof(hdr);
    for (int i = 0; i < hdr.num_envs; i++) {
        if (saved_diff[i] >= BT_NDIFFICULTIES) return 0;
    }
    if (st->env_diff == NULL || st->num_envs <= 0) return 0;

    memcpy(st->eff_perf, hdr.eff_perf, sizeof(st->eff_perf));
    memcpy(st->eff_n, hdr.eff_n, sizeof(st->eff_n));
    memcpy(st->ep_since_promote, hdr.ep_since_promote, sizeof(st->ep_since_promote));
    st->total_promotions = hdr.total_promotions;

    if (hdr.num_envs == st->num_envs) {
        memcpy(st->env_diff, saved_diff, (size_t)st->num_envs);
        return 1;
    }

    /* Cross-agent-count resume: preserve the trainable difficulty distribution
     * proportionally via largest-remainder rounding, keeping tail n_top at D6. */
    int saved_top = hdr.n_top;
    if (saved_top < 0) saved_top = 0;
    if (saved_top > hdr.num_envs) saved_top = hdr.num_envs;
    int saved_train = hdr.num_envs - saved_top;
    int new_train = st->num_envs - st->n_top;

    int target[BT_NDIFFICULTIES] = {0};
    if (new_train > 0 && saved_train > 0) {
        int saved_hist[BT_NDIFFICULTIES] = {0};
        for (int i = 0; i < saved_train; i++) saved_hist[saved_diff[i]]++;
        double rem[BT_NDIFFICULTIES] = {0.0};
        int assigned = 0;
        for (int d = 0; d < BT_NDIFFICULTIES; d++) {
            double exact = (double)saved_hist[d] * (double)new_train / (double)saved_train;
            target[d] = (int)floor(exact);
            rem[d] = exact - (double)target[d];
            assigned += target[d];
        }
        while (assigned < new_train) {
            int best_d = 0;
            for (int d = 1; d < BT_NDIFFICULTIES; d++) {
                if (rem[d] > rem[best_d]) best_d = d;
            }
            target[best_d]++;
            rem[best_d] = -1.0;
            assigned++;
        }
        int idx = 0;
        for (int d = BT_NDIFFICULTIES - 1; d >= 0; d--) {
            for (int k = 0; k < target[d] && idx < new_train; k++) {
                st->env_diff[idx++] = (unsigned char)d;
            }
        }
    } else {
        for (int i = 0; i < new_train; i++) {
            st->env_diff[i] = (unsigned char)st->cfg.start_difficulty;
        }
    }
    for (int i = new_train; i < st->num_envs; i++) {
        st->env_diff[i] = (unsigned char)BT_CURRICULUM_TOP_DIFF;
    }
    return 1;
}

#endif /* !defined(__CUDA_ARCH__) */
