#pragma once

#include "brotato_action_repeat.h"
#include "brotato_env_roster.h"
#include "brotato_snapshot_pool.h"

#define PUF_HAS_CHAR_LOG 1

typedef struct BtCharStats {
    double episodes, returns, wave1_n, waves;
} BtCharStats;

typedef struct BtRosterBatch {
    BtEnvRoster config;
    BtCharStats stats[BT_NCHARACTERS];
    BtCharStats inbox[BT_NCHARACTERS];
} BtRosterBatch;

typedef struct BtRosterWindow {
    int epochs, next;
    BtCharStats* history;
} BtRosterWindow;

typedef struct BtRosterDraw {
    BtRng rng;
    unsigned int index;
} BtRosterDraw;

BT_HD static inline void bt_roster_seed(BtRosterDraw* draw, unsigned int index) {
    draw->index = index;
    bt_rng_seed(&draw->rng, (bt_u64)index ^ 0x524f535445525f31ull);
}

BT_HD static inline unsigned short bt_roster_weapon(BtRng* rng, unsigned short cid, int locked) {
    const BtCharacterDef* def = &BT_CHARACTERS[cid];
    if (def->weapon_slots == 0 || !def->start_count) return BT_WEAPON_NONE;
    const unsigned short* ids = BT_CHARACTER_START_IDS + def->start_first;
    if (!locked) return ids[bt_rng_bounded(rng, def->start_count)];
    int n = 0;
    for (int i = 0; i < def->start_count; i++)
        if (BT_WEAPONS[ids[i]].flags & BT_WFLAG_UNLOCKED_BY_DEFAULT) n++;
    if (!n) return BT_WEAPON_NONE;
    int pick = (int)bt_rng_bounded(rng, n);
    for (int i = 0; i < def->start_count; i++)
        if ((BT_WEAPONS[ids[i]].flags & BT_WFLAG_UNLOCKED_BY_DEFAULT) && pick-- == 0)
            return ids[i];
    return BT_WEAPON_NONE;
}

BT_HD static inline int bt_roster_slot(const BtEnvRoster* cfg, BtRosterDraw* draw) {
    if (!cfg->adaptive) return (int)(draw->index % cfg->count);
    unsigned int u = bt_rng_next(&draw->rng);
    int i = 0;
    while (i + 1 < cfg->count && u >= cfg->cdf[i]) i++;
    return i;
}

BT_HD static inline void bt_roster_select(BtState* s, const BtEnvRoster* cfg, BtRosterDraw* draw) {
    int slot = bt_roster_slot(cfg, draw);
    s->character = cfg->chars[slot];
    s->starting_weapon = cfg->weapons[slot] == BT_ROSTER_AUTO
        ? bt_roster_weapon(&draw->rng, s->character, s->lock_default_items) : cfg->weapons[slot];
}

BT_HD static inline int bt_roster_redraw(const BtEnvRoster* cfg, const BtRosterDraw* draw) {
    return cfg->adaptive || (cfg->count && cfg->weapons[draw->index % cfg->count] == BT_ROSTER_AUTO);
}

BT_HD static inline void bt_roster_configure(BtState* s, const BtEnvRoster* cfg, BtRosterDraw* draw,
        BtSnapPreserve* run, unsigned char order_hurts) {
    bt_u64 lo = bt_rng_next(&draw->rng);
    run->seed = ((bt_u64)bt_rng_next(&draw->rng) << 32) | lo;
    bt_core_configure(s, run->seed, run->zone, run->shop_steps, 0, BT_WEAPON_NONE, run->audio_rng);
    bt_restore_run_config(s, run);
    s->order_hurts = order_hurts;
    bt_roster_select(s, cfg, draw);
}

static inline void bt_roster_reset(BtState* s, const BtEnvRoster* cfg, BtRosterDraw* draw) {
    if (bt_roster_redraw(cfg, draw)) {
        BtSnapPreserve run;
        bt_snap_capture_preserve(s, &run);
        unsigned char order_hurts = s->order_hurts;
        /* Inactive slots retain bytes across ordinary resets. */
        memset(s, 0, sizeof(*s));
        bt_roster_configure(s, cfg, draw, &run, order_hurts);
    }
    bt_core_reset(s);
}

BT_HD static inline void bt_char_add(double* dst, double x) {
#if defined(__CUDA_ARCH__)
    atomicAdd(dst, x);
#else
    *dst += x;
#endif
}

BT_HD static inline void bt_roster_record(const BtState* s, BtRosterBatch* batch) {
    if (batch->config.adaptive) {
        BtCharStats* row = &batch->stats[s->character];
        bt_char_add(&row->episodes, 1);
        bt_char_add(&row->returns, s->episode_return);
        if (s->ep_start_wave == 1 && !s->ep_from_snapshot) {
            BtCharStats* inbox = &batch->inbox[s->character];
            bt_char_add(&row->wave1_n, 1);
            bt_char_add(&row->waves, s->wave);
            bt_char_add(&inbox->wave1_n, 1);
            bt_char_add(&inbox->waves, s->wave);
        }
    }
}

static inline unsigned char bt_shop_lock_toggle_cap(Dict* kwargs) {
    DictItem* item = dict_find(kwargs, "shop_lock_toggle_cap");
    if (!item || !(item->value > 0)) return 0;
    return item->value >= 3 ? 3 : (unsigned char)item->value;
}

static inline int bt_action_repeat(Dict* kwargs) {
    DictItem* item = dict_find(kwargs, "action_repeat");
    if (!item) return 1;
    double value = item->value;
    if (!(value >= 1 && value <= 2147483647 && value == (int)value)) {
        fprintf(stderr, "brotato: action_repeat must be a positive integer\n");
        exit(1);
    }
    return (int)value;
}

static inline int bt_roster_step(BtState* s, int action, float* obs, float* reward,
        float* terminal, BtRosterBatch* batch, BtRosterDraw* draw, int repeat) {
    s->defer_reset = (unsigned char)batch->config.dynamic;
    int frames = bt_step_repeat(s, action, obs, reward, terminal, repeat);
    s->defer_reset = 0;
    if (*terminal == 0.0f || !batch->config.dynamic) return frames;
    bt_roster_record(s, batch);
    bt_roster_reset(s, &batch->config, draw);
    bt_core_observe(s, obs);
    return frames;
}

BT_HD static inline void bt_roster_reduce_static(const BtState* s, BtCharStats* stats) {
    BtCharStats* row = &stats[s->character];
    bt_char_add(&row->episodes, s->log.n);
    bt_char_add(&row->returns, s->log.episode_return);
    if (s->start_wave > 1) return;
    bt_char_add(&row->wave1_n, s->log.n - s->log.snapshot_starts);
    bt_char_add(&row->waves, s->log.perf - s->log.perf_snapshot);
}

#ifndef __CUDA_ARCH__
static inline int bt_roster_due(const BtEnvRoster* cfg, BtRosterWindow* w, long step) {
    if (!cfg->adaptive || step <= 0 || ++w->epochs < cfg->interval) return 0;
    w->epochs = 0;
    return 1;
}

static inline void bt_roster_update(BtEnvRoster* cfg, BtRosterWindow* w, const BtCharStats* inbox) {
    if (!w->history) {
        w->history = (BtCharStats*)calloc((size_t)cfg->window * BT_NCHARACTERS, sizeof(BtCharStats));
        if (!w->history) abort();
    }
    memcpy(w->history + (size_t)w->next * BT_NCHARACTERS, inbox, BT_NCHARACTERS * sizeof(*inbox));
    w->next = (w->next + 1) % cfg->window;
    double score[BT_NCHARACTERS], low = HUGE_VAL;
    for (int i = 0; i < cfg->count; i++) {
        double n = 0, waves = 0;
        for (int j = 0; j < cfg->window; j++) {
            const BtCharStats* a = &w->history[(size_t)j * BT_NCHARACTERS + cfg->chars[i]];
            n += a->wave1_n;
            waves += a->waves;
        }
        score[i] = n ? waves / n : 1.0;
        if (score[i] < low) low = score[i];
    }
    double sum = 0, cdf = 0;
    for (int i = 0; i < cfg->count; i++) {
        score[i] = exp((low - score[i]) / cfg->temperature);
        sum += score[i];
    }
    for (int i = 0; i < cfg->count; i++) {
        cdf += cfg->floor_frac / cfg->count + (1.0 - cfg->floor_frac) * score[i] / sum;
        bt_u64 lo = i ? cfg->cdf[i - 1] + 1 : 1;
        bt_u64 hi = ((bt_u64)1 << 32) - (cfg->count - i - 1);
        bt_u64 cut = (bt_u64)(cdf * 4294967296.0);
        cfg->cdf[i] = cut < lo ? lo : (cut > hi ? hi : cut);
    }
    cfg->cdf[cfg->count - 1] = (bt_u64)1 << 32;
}

static inline void bt_char_perf(Dict* out, const BtCharStats* stats) {
    for (int c = 0; c < BT_NCHARACTERS; c++) {
        if (!stats[c].wave1_n) continue;
        char key[96];
        snprintf(key, sizeof(key), "perf_%s", BT_CHARACTERS[c].name);
        dict_set(out, key, stats[c].waves / stats[c].wave1_n);
    }
}

static inline void bt_append_chars_csv(const char* path, const BtEnvRoster* cfg,
        const BtCharStats* stats, long epoch, long steps) {
    FILE* file = fopen(path, "a");
    if (!file || fseek(file, 0, SEEK_END)) { perror(path); exit(1); }
    if (ftell(file) == 0)
        fprintf(file, "epoch,agent_steps,character,episodes,wave1_episodes,perf_wave1,episode_return,weight\n");
    bt_u64 masses[BT_NCHARACTERS] = {0};
    for (int i = 0; i < cfg->count; i++)
        masses[cfg->chars[i]] += cfg->cdf[i] - (i ? cfg->cdf[i-1] : 0);
    for (int c = 0; c < BT_NCHARACTERS; c++) {
        if (!masses[c]) continue;
        const BtCharStats* a = &stats[c];
        fprintf(file, "%ld,%ld,%s,%.0f,%.0f,", epoch, steps, BT_CHARACTERS[c].name, a->episodes, a->wave1_n);
        if (a->wave1_n) fprintf(file, "%.9g", a->waves / a->wave1_n);
        fputc(',', file);
        if (a->episodes) fprintf(file, "%.9g", a->returns / a->episodes);
        fprintf(file, ",%.10g\n", masses[c] / 4294967296.0);
    }
    int failed = ferror(file);
    if (fclose(file) || failed) { perror(path); exit(1); }
}
#endif
