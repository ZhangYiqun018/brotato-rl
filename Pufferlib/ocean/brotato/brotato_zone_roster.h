#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brotato_state.h"

#define BT_MAX_ZONE_ROSTER      16
#define BT_ZONE_SEED_XOR        ((bt_u64)0x5A4F4E455F524F53ull)
#define BT_ZONES_BLOB_MAGIC     0x42545A4Eu /* "BTZN" */
#define BT_ZONES_BLOB_VERSION   1u

typedef struct BtZoneRoster {
    int dynamic;
    int count;
    unsigned char zones[BT_MAX_ZONE_ROSTER];
} BtZoneRoster;

typedef struct BtZoneDraw {
    BtRng rng;
} BtZoneDraw;

BT_HD static inline void bt_zone_seed_ex(BtZoneDraw* draw, unsigned int index, bt_u64 base_off) {
    bt_rng_seed(&draw->rng, ((bt_u64)index + base_off) ^ BT_ZONE_SEED_XOR);
}

BT_HD static inline void bt_zone_seed(BtZoneDraw* draw, unsigned int index) {
    bt_zone_seed_ex(draw, index, (bt_u64)0);
}

BT_HD static inline int bt_zone_pick(const BtZoneRoster* cfg, BtZoneDraw* draw) {
    if (cfg->count <= 1) return cfg->count == 1 ? (int)cfg->zones[0] : 0;
    return (int)cfg->zones[bt_rng_bounded(&draw->rng, (unsigned int)cfg->count)];
}

#if !defined(__CUDA_ARCH__)

typedef struct BtZonesBlobHeader {
    unsigned int magic;
    unsigned int version;
    int count;
    int num_envs;
} BtZonesBlobHeader;

static inline int bt_parse_zone_token(const char* tok) {
    if (tok == NULL || tok[0] == '\0') return -1;
    char* end = NULL;
    long v = strtol(tok, &end, 10);
    if (end == tok || *end != '\0') return -1;
    if (v < 0 || v >= BT_ZONES) return -1;
    return (int)v;
}

static inline void bt_zone_roster_resolve(Dict* kwargs, BtZoneRoster* out) {
    memset(out, 0, sizeof(*out));
    int single_zone = 0;
    if (kwargs != NULL) {
        DictItem* it_zone = dict_find(kwargs, "zone");
        if (it_zone != NULL) single_zone = (int)it_zone->value;
    }
    if (single_zone < 0 || single_zone >= BT_ZONES) single_zone = 0;

    DictItem* it_zones = (kwargs != NULL) ? dict_find(kwargs, "zones") : NULL;
    if (it_zones == NULL) {
        out->count = 1;
        out->zones[0] = (unsigned char)single_zone;
        out->dynamic = 0;
        return;
    }

    if (it_zones->str != NULL) {
        const char* raw = it_zones->str;
        while (*raw == ' ' || *raw == '\t') raw++;
        if (raw[0] == '\0') {
            out->count = 1;
            out->zones[0] = (unsigned char)single_zone;
            out->dynamic = 0;
            return;
        }
        if (strcmp(raw, "all") == 0) {
            out->count = BT_ZONES;
            for (int z = 0; z < BT_ZONES; z++) out->zones[z] = (unsigned char)z;
            out->dynamic = (out->count > 1) ? 1 : 0;
            return;
        }
        int count = 0;
        const char* p = raw;
        while (1) {
            while (*p == ' ' || *p == '\t') p++;
            const char* start = p;
            while (*p != '\0' && *p != ',') p++;
            const char* end = p;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
            size_t len = (size_t)(end - start);
            if (len == 0) {
                fprintf(stderr, "brotato: empty token in [env] zones '%s' (expected 0..%d or 'all')\n",
                        raw, BT_ZONES - 1);
                exit(1);
            }
            if (count >= BT_MAX_ZONE_ROSTER) {
                fprintf(stderr, "brotato: [env] zones exceeds maximum %d entries\n",
                        BT_MAX_ZONE_ROSTER);
                exit(1);
            }
            char tok[32];
            if (len >= sizeof(tok)) {
                fprintf(stderr, "brotato: invalid token in [env] zones\n");
                exit(1);
            }
            memcpy(tok, start, len);
            tok[len] = '\0';
            int z = bt_parse_zone_token(tok);
            if (z < 0) {
                fprintf(stderr, "brotato: invalid zone '%s' in [env] zones (expected 0..%d or 'all')\n",
                        tok, BT_ZONES - 1);
                exit(1);
            }
            out->zones[count++] = (unsigned char)z;
            if (*p == '\0') break;
            p++;
        }
        out->count = count;
        out->dynamic = (count > 1) ? 1 : 0;
        return;
    }

    int n = it_zones->len > 0 ? it_zones->len : 1;
    if (n > BT_MAX_ZONE_ROSTER) {
        fprintf(stderr, "brotato: [env] zones exceeds maximum %d entries\n",
                BT_MAX_ZONE_ROSTER);
        exit(1);
    }
    for (int i = 0; i < n; i++) {
        double raw_v = it_zones->len > 0 ? it_zones->values[i] : it_zones->value;
        int z = (int)raw_v;
        if ((double)z != raw_v || z < 0 || z >= BT_ZONES) {
            fprintf(stderr, "brotato: invalid zone %.6g in [env] zones (expected 0..%d)\n",
                    raw_v, BT_ZONES - 1);
            exit(1);
        }
        out->zones[i] = (unsigned char)z;
    }
    out->count = n;
    out->dynamic = (n > 1) ? 1 : 0;
}

static inline size_t bt_zones_serialize(
        const BtZoneRoster* cfg, const BtZoneDraw* draws, int num_envs,
        void** out_buf) {
    *out_buf = NULL;
    if (cfg == NULL || !cfg->dynamic || cfg->count <= 1 ||
        cfg->count > BT_MAX_ZONE_ROSTER || num_envs < 0) {
        return 0;
    }

    BtZonesBlobHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BT_ZONES_BLOB_MAGIC;
    hdr.version = BT_ZONES_BLOB_VERSION;
    hdr.count = cfg->count;
    hdr.num_envs = num_envs;

    size_t list_bytes = (size_t)cfg->count * sizeof(unsigned char);
    size_t draws_bytes = (size_t)num_envs * sizeof(BtZoneDraw);
    size_t total = sizeof(hdr) + list_bytes + draws_bytes;
    unsigned char* buf = (unsigned char*)malloc(total);
    if (buf == NULL) {
        fprintf(stderr, "brotato: failed to allocate zones serialize buffer (%zu bytes)\n", total);
        exit(1);
    }
    size_t off = 0;
    memcpy(buf + off, &hdr, sizeof(hdr));
    off += sizeof(hdr);
    memcpy(buf + off, cfg->zones, list_bytes);
    off += list_bytes;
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

static inline void bt_zones_perturb_draws_for_dp_rank(
        BtZoneDraw* draws, int count, int dp_rank, bt_u64 base_off) {
    if (draws == NULL || count <= 0 || dp_rank <= 0) return;
    for (int i = 0; i < count; i++) {
        bt_u64 eff = (bt_u64)i + base_off;
        bt_u64 mixed = bt_splitmix64(
            draws[i].rng.state
            ^ ((bt_u64)dp_rank * (bt_u64)0x94D049BB133111EB)
            ^ eff);
        bt_rng_seed(&draws[i].rng, mixed);
    }
}

static inline int bt_zones_deserialize_ex(
        const BtZoneRoster* cfg, BtZoneDraw* draws_out, int num_envs,
        const void* buf, size_t nbytes, bt_u64 base_off) {
    if (cfg == NULL || buf == NULL || num_envs < 0 ||
        (num_envs > 0 && draws_out == NULL) ||
        nbytes < sizeof(BtZonesBlobHeader)) {
        fprintf(stderr, "brotato: invalid zones checkpoint payload (%zu bytes)\n", nbytes);
        return 0;
    }

    BtZonesBlobHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != BT_ZONES_BLOB_MAGIC || hdr.version != BT_ZONES_BLOB_VERSION) {
        fprintf(stderr, "brotato: unsupported zones checkpoint header (magic=0x%08x version=%u)\n",
                hdr.magic, hdr.version);
        return 0;
    }
    if (hdr.count < 1 || hdr.count > BT_MAX_ZONE_ROSTER || hdr.num_envs < 0) {
        fprintf(stderr, "brotato: corrupted zones checkpoint metadata\n");
        return 0;
    }
    if ((size_t)hdr.num_envs > SIZE_MAX / sizeof(BtZoneDraw)) {
        fprintf(stderr, "brotato: zones checkpoint draws size overflow\n");
        return 0;
    }

    size_t list_bytes = (size_t)hdr.count * sizeof(unsigned char);
    size_t draws_bytes = (size_t)hdr.num_envs * sizeof(BtZoneDraw);
    size_t rem = nbytes - sizeof(hdr);
    if (list_bytes > rem || draws_bytes != rem - list_bytes) {
        fprintf(stderr, "brotato: truncated or mismatched zones checkpoint size (%zu bytes)\n", nbytes);
        return 0;
    }

    const unsigned char* p = (const unsigned char*)buf + sizeof(hdr);
    for (int i = 0; i < hdr.count; i++) {
        if (p[i] >= (unsigned char)BT_ZONES) {
            fprintf(stderr, "brotato: invalid zone id %u in zones checkpoint\n", (unsigned)p[i]);
            return 0;
        }
    }
    const unsigned char* p_draws = p + list_bytes;
    int copy_n = hdr.num_envs < num_envs ? hdr.num_envs : num_envs;
    if (copy_n > 0) {
        memcpy(draws_out, p_draws, (size_t)copy_n * sizeof(BtZoneDraw));
    }
    for (int i = copy_n; i < num_envs; i++) {
        bt_zone_seed_ex(&draws_out[i], (unsigned int)i, base_off);
    }
    return 1;
}

static inline int bt_zones_deserialize(
        const BtZoneRoster* cfg, BtZoneDraw* draws_out, int num_envs,
        const void* buf, size_t nbytes) {
    return bt_zones_deserialize_ex(cfg, draws_out, num_envs, buf, nbytes, (bt_u64)0);
}

#endif /* !defined(__CUDA_ARCH__) */
