#pragma once

#include "brotato_action_repeat.h"
#include "brotato_env_roster.h"
#include "brotato_snapshot_pool.h"
#include "brotato_zone_roster.h"

#include <stdint.h>

#define PUF_HAS_CHAR_LOG 1

#define BT_ENV_STATE_BLOB_MAGIC        0x42544553u /* "BTES" */
#define BT_ENV_STATE_BLOB_VERSION      1u
#define BT_ENV_STATE_BLOB_VERSION_V2   2u
#define BT_ENV_STATE_LEGACY_CURR_MAGIC 0x42544355u /* "BTCU" */
#define BT_ENV_STATE_SEC_CURRICULUM    (1u << 0)
#define BT_ENV_STATE_SEC_ROSTER        (1u << 1)
#define BT_ENV_STATE_SEC_ZONES         (1u << 2)
#define BT_ENV_STATE_SEC_KNOWN_V1      (BT_ENV_STATE_SEC_CURRICULUM | BT_ENV_STATE_SEC_ROSTER)
#define BT_ENV_STATE_SEC_KNOWN         (BT_ENV_STATE_SEC_KNOWN_V1 | BT_ENV_STATE_SEC_ZONES)

#define BT_ROSTER_BLOB_MAGIC           0x42545253u /* "BTRS" */
#define BT_ROSTER_BLOB_VERSION         1u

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

BT_HD static inline void bt_roster_seed_ex(BtRosterDraw* draw, unsigned int index, bt_u64 base_off) {
    bt_u64 eff = (bt_u64)index + base_off;
    draw->index = (unsigned int)eff;
    bt_rng_seed(&draw->rng, eff ^ (bt_u64)0x524f535445525f31);
}

BT_HD static inline void bt_roster_seed(BtRosterDraw* draw, unsigned int index) {
    bt_roster_seed_ex(draw, index, (bt_u64)0);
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

static inline int bt_roster_step_zones(BtState* s, int action, float* obs, float* reward,
        float* terminal, BtRosterBatch* batch, BtRosterDraw* draw,
        const BtZoneRoster* zones, BtZoneDraw* zone_draw, int repeat) {
    int need_defer = (batch->config.dynamic != 0 || (zones != NULL && zones->dynamic != 0));
    s->defer_reset = (unsigned char)need_defer;
    int frames = bt_step_repeat(s, action, obs, reward, terminal, repeat);
    s->defer_reset = 0;
    if (*terminal == 0.0f || !need_defer) return frames;
    bt_roster_record(s, batch);
    if (zones != NULL && zones->dynamic) {
        s->zone = bt_zone_pick(zones, zone_draw);
    }
    bt_roster_reset(s, &batch->config, draw);
    bt_core_observe(s, obs);
    return frames;
}

static inline int bt_roster_step(BtState* s, int action, float* obs, float* reward,
        float* terminal, BtRosterBatch* batch, BtRosterDraw* draw, int repeat) {
    return bt_roster_step_zones(s, action, obs, reward, terminal, batch, draw, NULL, NULL, repeat);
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
static inline bt_u64 bt_env_seed_offset(Dict* kwargs) {
    if (kwargs == NULL) return (bt_u64)0;
    DictItem* it = dict_find(kwargs, "seed_offset");
    if (it == NULL || it->value <= 0.0) return (bt_u64)0;
    return (bt_u64)it->value;
}

static inline int bt_env_dp_rank(Dict* kwargs) {
    if (kwargs == NULL) return 0;
    DictItem* it = dict_find(kwargs, "_dp_rank");
    if (it == NULL || it->value <= 0.0) return 0;
    return (int)it->value;
}

static inline void bt_roster_perturb_draws_for_dp_rank(
        BtRosterDraw* draws, int count, int dp_rank, bt_u64 base_off) {
    if (draws == NULL || count <= 0 || dp_rank <= 0) return;
    for (int i = 0; i < count; i++) {
        bt_u64 eff = (bt_u64)i + base_off;
        bt_u64 mixed = bt_splitmix64(
            draws[i].rng.state
            ^ ((bt_u64)dp_rank * (bt_u64)0xD1B54A32D192ED03)
            ^ eff);
        bt_rng_seed(&draws[i].rng, mixed);
        draws[i].index = (unsigned int)eff;
    }
}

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

typedef struct BtEnvStateBlobHeader {
    unsigned int magic;
    unsigned int version;
    unsigned int sections;
    unsigned int reserved;
    unsigned long long curr_bytes;
    unsigned long long roster_bytes;
} BtEnvStateBlobHeader;

typedef struct BtEnvStateBlobHeaderV2 {
    unsigned int magic;
    unsigned int version;
    unsigned int sections;
    unsigned int reserved;
    unsigned long long curr_bytes;
    unsigned long long roster_bytes;
    unsigned long long zones_bytes;
} BtEnvStateBlobHeaderV2;

typedef struct BtEnvStateView {
    int legacy_curriculum;
    int has_curriculum;
    const void* curr_buf;
    size_t curr_bytes;
    int has_roster;
    const void* roster_buf;
    size_t roster_bytes;
    int has_zones;
    const void* zones_buf;
    size_t zones_bytes;
} BtEnvStateView;

typedef struct BtRosterBlobHeader {
    unsigned int magic;
    unsigned int version;
    int count;
    int adaptive;
    int interval;
    int window;
    int win_epochs;
    int win_next;
    int has_history;
    int num_envs;
    bt_u64 cdf[BT_NCHARACTERS];
    BtCharStats inbox[BT_NCHARACTERS];
} BtRosterBlobHeader;

static inline size_t bt_env_state_pack_ex(
        const void* curr_buf, size_t curr_bytes,
        const void* roster_buf, size_t roster_bytes,
        const void* zones_buf, size_t zones_bytes,
        void** out_buf) {
    *out_buf = NULL;
    unsigned int sections = 0u;
    if (curr_buf != NULL && curr_bytes > 0) sections |= BT_ENV_STATE_SEC_CURRICULUM;
    else curr_bytes = 0;
    if (roster_buf != NULL && roster_bytes > 0) sections |= BT_ENV_STATE_SEC_ROSTER;
    else roster_bytes = 0;
    if (zones_buf != NULL && zones_bytes > 0) sections |= BT_ENV_STATE_SEC_ZONES;
    else zones_bytes = 0;
    if (sections == 0u) return 0;

    if (zones_bytes == 0) {
        /* Keep v1 32-byte header when no zones section is present for byte-exact compatibility. */
        BtEnvStateBlobHeader hdr;
        memset(&hdr, 0, sizeof(hdr));
        hdr.magic = BT_ENV_STATE_BLOB_MAGIC;
        hdr.version = BT_ENV_STATE_BLOB_VERSION;
        hdr.sections = sections;
        hdr.curr_bytes = (unsigned long long)curr_bytes;
        hdr.roster_bytes = (unsigned long long)roster_bytes;

        size_t total = sizeof(hdr) + curr_bytes + roster_bytes;
        unsigned char* buf = (unsigned char*)malloc(total);
        if (buf == NULL) {
            fprintf(stderr, "brotato: failed to allocate env state serialize buffer (%zu bytes)\n", total);
            exit(1);
        }
        memcpy(buf, &hdr, sizeof(hdr));
        size_t off = sizeof(hdr);
        if (curr_bytes > 0) {
            memcpy(buf + off, curr_buf, curr_bytes);
            off += curr_bytes;
        }
        if (roster_bytes > 0) {
            memcpy(buf + off, roster_buf, roster_bytes);
        }
        *out_buf = buf;
        return total;
    }

    BtEnvStateBlobHeaderV2 hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BT_ENV_STATE_BLOB_MAGIC;
    hdr.version = BT_ENV_STATE_BLOB_VERSION_V2;
    hdr.sections = sections;
    hdr.curr_bytes = (unsigned long long)curr_bytes;
    hdr.roster_bytes = (unsigned long long)roster_bytes;
    hdr.zones_bytes = (unsigned long long)zones_bytes;

    size_t total = sizeof(hdr) + curr_bytes + roster_bytes + zones_bytes;
    unsigned char* buf = (unsigned char*)malloc(total);
    if (buf == NULL) {
        fprintf(stderr, "brotato: failed to allocate env state serialize buffer (%zu bytes)\n", total);
        exit(1);
    }
    memcpy(buf, &hdr, sizeof(hdr));
    size_t off = sizeof(hdr);
    if (curr_bytes > 0) {
        memcpy(buf + off, curr_buf, curr_bytes);
        off += curr_bytes;
    }
    if (roster_bytes > 0) {
        memcpy(buf + off, roster_buf, roster_bytes);
        off += roster_bytes;
    }
    if (zones_bytes > 0) {
        memcpy(buf + off, zones_buf, zones_bytes);
    }
    *out_buf = buf;
    return total;
}

static inline size_t bt_env_state_pack(
        const void* curr_buf, size_t curr_bytes,
        const void* roster_buf, size_t roster_bytes,
        void** out_buf) {
    return bt_env_state_pack_ex(curr_buf, curr_bytes, roster_buf, roster_bytes, NULL, 0, out_buf);
}

static inline int bt_env_state_unpack(const void* buf, size_t nbytes, BtEnvStateView* out) {
    if (out == NULL) return 0;
    memset(out, 0, sizeof(*out));
    if (buf == NULL || nbytes < sizeof(unsigned int)) return 0;

    unsigned int magic = 0u;
    memcpy(&magic, buf, sizeof(magic));
    if (magic == BT_ENV_STATE_LEGACY_CURR_MAGIC) {
        out->legacy_curriculum = 1;
        out->has_curriculum = 1;
        out->curr_buf = buf;
        out->curr_bytes = nbytes;
        return 1;
    }
    if (magic != BT_ENV_STATE_BLOB_MAGIC || nbytes < sizeof(BtEnvStateBlobHeader)) {
        return 0;
    }

    unsigned int version = 0u;
    memcpy(&version, (const unsigned char*)buf + sizeof(unsigned int), sizeof(version));

    unsigned int sections = 0u;
    unsigned long long curr_bytes = 0ull;
    unsigned long long roster_bytes = 0ull;
    unsigned long long zones_bytes = 0ull;
    size_t hdr_size = 0;

    if (version == BT_ENV_STATE_BLOB_VERSION) {
        BtEnvStateBlobHeader hdr;
        memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.sections == 0u || (hdr.sections & ~BT_ENV_STATE_SEC_KNOWN_V1) != 0u) return 0;
        sections = hdr.sections;
        curr_bytes = hdr.curr_bytes;
        roster_bytes = hdr.roster_bytes;
        zones_bytes = 0ull;
        hdr_size = sizeof(hdr);
    } else if (version == BT_ENV_STATE_BLOB_VERSION_V2) {
        if (nbytes < sizeof(BtEnvStateBlobHeaderV2)) return 0;
        BtEnvStateBlobHeaderV2 hdr;
        memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.sections == 0u || (hdr.sections & ~BT_ENV_STATE_SEC_KNOWN) != 0u) return 0;
        sections = hdr.sections;
        curr_bytes = hdr.curr_bytes;
        roster_bytes = hdr.roster_bytes;
        zones_bytes = hdr.zones_bytes;
        hdr_size = sizeof(hdr);
    } else {
        return 0;
    }

    int want_curr = (sections & BT_ENV_STATE_SEC_CURRICULUM) != 0u;
    int want_roster = (sections & BT_ENV_STATE_SEC_ROSTER) != 0u;
    int want_zones = (sections & BT_ENV_STATE_SEC_ZONES) != 0u;
    if ((want_curr && curr_bytes == 0) || (!want_curr && curr_bytes != 0)) return 0;
    if ((want_roster && roster_bytes == 0) || (!want_roster && roster_bytes != 0)) return 0;
    if ((want_zones && zones_bytes == 0) || (!want_zones && zones_bytes != 0)) return 0;

    size_t body = nbytes - hdr_size;
    if (curr_bytes > (unsigned long long)body) return 0;
    body -= (size_t)curr_bytes;
    if (roster_bytes > (unsigned long long)body) return 0;
    body -= (size_t)roster_bytes;
    if (zones_bytes != (unsigned long long)body) return 0;

    const unsigned char* p = (const unsigned char*)buf + hdr_size;
    if (want_curr) {
        out->has_curriculum = 1;
        out->curr_buf = p;
        out->curr_bytes = (size_t)curr_bytes;
        p += (size_t)curr_bytes;
    }
    if (want_roster) {
        out->has_roster = 1;
        out->roster_buf = p;
        out->roster_bytes = (size_t)roster_bytes;
        p += (size_t)roster_bytes;
    }
    if (want_zones) {
        out->has_zones = 1;
        out->zones_buf = p;
        out->zones_bytes = (size_t)zones_bytes;
    }
    return 1;
}

static inline size_t bt_roster_serialize(
        const BtEnvRoster* cfg, const BtRosterWindow* w,
        const BtCharStats* inbox, const BtRosterDraw* draws, int num_envs,
        void** out_buf) {
    *out_buf = NULL;
    if (cfg == NULL || !cfg->dynamic || cfg->count <= 0 || cfg->count > BT_NCHARACTERS || num_envs < 0) {
        return 0;
    }

    int has_history = (cfg->adaptive && w != NULL && w->history != NULL && cfg->window > 0) ? 1 : 0;
    BtRosterBlobHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BT_ROSTER_BLOB_MAGIC;
    hdr.version = BT_ROSTER_BLOB_VERSION;
    hdr.count = cfg->count;
    hdr.adaptive = cfg->adaptive ? 1 : 0;
    hdr.interval = cfg->interval;
    hdr.window = cfg->window;
    hdr.win_epochs = (w != NULL) ? w->epochs : 0;
    hdr.win_next = (w != NULL) ? w->next : 0;
    hdr.has_history = has_history;
    hdr.num_envs = num_envs;
    memcpy(hdr.cdf, cfg->cdf, sizeof(hdr.cdf));
    if (inbox != NULL) {
        memcpy(hdr.inbox, inbox, sizeof(hdr.inbox));
    }

    size_t chars_bytes = (size_t)cfg->count * sizeof(unsigned short);
    size_t hist_bytes = has_history
        ? (size_t)cfg->window * (size_t)BT_NCHARACTERS * sizeof(BtCharStats)
        : 0;
    size_t draws_bytes = (size_t)num_envs * sizeof(BtRosterDraw);
    size_t total = sizeof(hdr) + chars_bytes + hist_bytes + draws_bytes;

    unsigned char* buf = (unsigned char*)malloc(total);
    if (buf == NULL) {
        fprintf(stderr, "brotato: failed to allocate roster serialize buffer (%zu bytes)\n", total);
        exit(1);
    }
    size_t off = 0;
    memcpy(buf + off, &hdr, sizeof(hdr));
    off += sizeof(hdr);
    memcpy(buf + off, cfg->chars, chars_bytes);
    off += chars_bytes;
    if (has_history) {
        memcpy(buf + off, w->history, hist_bytes);
        off += hist_bytes;
    }
    if (draws_bytes > 0) {
        if (draws != NULL) {
            memcpy(buf + off, draws, draws_bytes);
        } else {
            memset(buf + off, 0, draws_bytes);
        }
    }
    *out_buf = buf;
    return total;
}

static inline int bt_roster_deserialize_ex(
        BtEnvRoster* cfg, BtRosterWindow* w, BtCharStats* inbox_out,
        BtRosterDraw* draws_out, int num_envs,
        const void* buf, size_t nbytes, bt_u64 base_off) {
    if (cfg == NULL || w == NULL || inbox_out == NULL || buf == NULL ||
        num_envs < 0 || (num_envs > 0 && draws_out == NULL) ||
        nbytes < sizeof(BtRosterBlobHeader)) {
        fprintf(stderr, "brotato: invalid roster checkpoint payload (%zu bytes)\n", nbytes);
        return 0;
    }

    BtRosterBlobHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != BT_ROSTER_BLOB_MAGIC || hdr.version != BT_ROSTER_BLOB_VERSION) {
        fprintf(stderr, "brotato: unsupported roster checkpoint header (magic=0x%08x version=%u)\n",
                hdr.magic, hdr.version);
        return 0;
    }
    if (hdr.count <= 0 || hdr.count > BT_NCHARACTERS ||
        (hdr.adaptive != 0 && hdr.adaptive != 1) ||
        (hdr.has_history != 0 && hdr.has_history != 1) ||
        hdr.num_envs < 0 || hdr.win_epochs < 0 || hdr.win_next < 0) {
        fprintf(stderr, "brotato: corrupted roster checkpoint metadata\n");
        return 0;
    }
    if (hdr.has_history) {
        if (hdr.window < 1 || hdr.win_next >= hdr.window) {
            fprintf(stderr, "brotato: corrupted roster checkpoint window (window=%d next=%d)\n",
                    hdr.window, hdr.win_next);
            return 0;
        }
        if ((size_t)hdr.window > (SIZE_MAX / (size_t)BT_NCHARACTERS) / sizeof(BtCharStats)) {
            fprintf(stderr, "brotato: roster checkpoint history size overflow\n");
            return 0;
        }
    } else if (hdr.window < 0) {
        fprintf(stderr, "brotato: corrupted roster checkpoint window (%d)\n", hdr.window);
        return 0;
    }
    if ((size_t)hdr.num_envs > SIZE_MAX / sizeof(BtRosterDraw)) {
        fprintf(stderr, "brotato: roster checkpoint draws size overflow\n");
        return 0;
    }

    size_t chars_bytes = (size_t)hdr.count * sizeof(unsigned short);
    size_t hist_bytes = hdr.has_history
        ? (size_t)hdr.window * (size_t)BT_NCHARACTERS * sizeof(BtCharStats)
        : 0;
    size_t draws_bytes = (size_t)hdr.num_envs * sizeof(BtRosterDraw);
    size_t rem = nbytes - sizeof(hdr);
    if (chars_bytes > rem || hist_bytes > rem - chars_bytes ||
        draws_bytes != rem - chars_bytes - hist_bytes) {
        fprintf(stderr, "brotato: truncated or mismatched roster checkpoint size (%zu bytes)\n", nbytes);
        return 0;
    }

    const unsigned char* p = (const unsigned char*)buf + sizeof(hdr);
    unsigned short saved_chars[BT_NCHARACTERS];
    memcpy(saved_chars, p, chars_bytes);
    p += chars_bytes;
    const unsigned char* p_hist = p;
    p += hist_bytes;
    const unsigned char* p_draws = p;

    for (int i = 0; i < hdr.count; i++) {
        if (saved_chars[i] >= (unsigned short)BT_NCHARACTERS) {
            fprintf(stderr, "brotato: invalid character id %u in roster checkpoint\n",
                    (unsigned)saved_chars[i]);
            return 0;
        }
    }
    if (hdr.count != cfg->count) {
        fprintf(stderr, "brotato: roster checkpoint character count mismatch (checkpoint=%d, current=%d)\n",
                hdr.count, cfg->count);
        return 0;
    }
    for (int i = 0; i < cfg->count; i++) {
        if (saved_chars[i] != cfg->chars[i]) {
            fprintf(stderr, "brotato: roster checkpoint character mismatch at slot %d (checkpoint=%u, current=%u)\n",
                    i, (unsigned)saved_chars[i], (unsigned)cfg->chars[i]);
            return 0;
        }
    }

    if (hdr.cdf[0] == 0 || hdr.cdf[hdr.count - 1] != ((bt_u64)1 << 32)) {
        fprintf(stderr, "brotato: invalid roster checkpoint cdf bounds\n");
        return 0;
    }
    for (int i = 1; i < hdr.count; i++) {
        if (hdr.cdf[i] <= hdr.cdf[i - 1]) {
            fprintf(stderr, "brotato: non-monotonic roster checkpoint cdf at slot %d\n", i);
            return 0;
        }
    }

    free(w->history);
    w->history = NULL;
    w->epochs = 0;
    w->next = 0;

    if (cfg->adaptive) {
        memcpy(cfg->cdf, hdr.cdf, sizeof(cfg->cdf));
        memcpy(inbox_out, hdr.inbox, BT_NCHARACTERS * sizeof(BtCharStats));
        if (hdr.window == cfg->window && cfg->window > 0) {
            w->epochs = hdr.win_epochs;
            w->next = (hdr.win_next < cfg->window) ? hdr.win_next : 0;
            if (hdr.has_history) {
                w->history = (BtCharStats*)calloc((size_t)cfg->window * BT_NCHARACTERS, sizeof(BtCharStats));
                if (w->history == NULL) {
                    fprintf(stderr, "brotato: failed to allocate roster window history\n");
                    exit(1);
                }
                memcpy(w->history, p_hist, hist_bytes);
            }
        }
    } else {
        memset(inbox_out, 0, BT_NCHARACTERS * sizeof(BtCharStats));
    }

    int copy_n = hdr.num_envs < num_envs ? hdr.num_envs : num_envs;
    if (copy_n > 0) {
        memcpy(draws_out, p_draws, (size_t)copy_n * sizeof(BtRosterDraw));
        for (int i = 0; i < copy_n; i++) {
            draws_out[i].index = (unsigned int)((bt_u64)i + base_off);
        }
    }
    for (int i = copy_n; i < num_envs; i++) {
        bt_roster_seed_ex(&draws_out[i], (unsigned int)i, base_off);
    }
    return 1;
}

static inline int bt_roster_deserialize(
        BtEnvRoster* cfg, BtRosterWindow* w, BtCharStats* inbox_out,
        BtRosterDraw* draws_out, int num_envs,
        const void* buf, size_t nbytes) {
    return bt_roster_deserialize_ex(cfg, w, inbox_out, draws_out, num_envs, buf, nbytes, (bt_u64)0);
}
#endif
