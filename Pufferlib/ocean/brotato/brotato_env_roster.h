#pragma once

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brotato_characters.h"
#include "brotato_weapons.h"

#define BT_ROSTER_AUTO 0xfffeu

typedef struct BtEnvRoster {
    int dynamic;
    int adaptive;
    int interval;
    int window;
    double temperature;
    double floor_frac;
    bt_u64 cdf[BT_NCHARACTERS];
    int count;
    unsigned short chars[BT_NCHARACTERS];
    unsigned short weapons[BT_NCHARACTERS];
} BtEnvRoster;

#if !defined(__CUDA_ARCH__)

static inline int bt_roster_find_char_strict(const char* tok) {
    if (tok == NULL || tok[0] == '\0') return -1;
    for (int i = 0; i < BT_NCHARACTERS; i++) {
        if (strcmp(BT_CHARACTERS[i].id, tok) == 0 ||
            strcmp(BT_CHARACTERS[i].name, tok) == 0) {
            return i;
        }
    }
    return -1;
}

static inline unsigned short bt_roster_default_weapon(
        unsigned short cid, unsigned short preferred_char, unsigned short preferred_wpn) {
    if (cid >= (unsigned short)BT_NCHARACTERS) return (unsigned short)BT_WEAPON_NONE;
    const BtCharacterDef* def = &BT_CHARACTERS[cid];
    if (def->weapon_slots == 0 || def->start_count == 0) {
        return (unsigned short)BT_WEAPON_NONE;
    }
    if (cid == preferred_char && preferred_wpn != (unsigned short)BT_WEAPON_NONE &&
        preferred_wpn < (unsigned short)BT_NWEAPONS) {
        return preferred_wpn;
    }
    return BT_CHARACTER_START_IDS[def->start_first];
}

static inline int bt_roster_split_csv(const char* raw, char out[][64], int max_items) {
    int count = 0;
    const char* p = raw;
    while (p != NULL && *p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '\0') break;
        const char* start = p;
        while (*p != '\0' && *p != ',') p++;
        const char* end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        size_t len = (size_t)(end - start);
        if (len == 0) continue;
        if (count >= max_items) {
            fprintf(stderr, "brotato: roster list exceeds maximum %d entries\n", max_items);
            exit(1);
        }
        if (len >= 64) len = 63;
        memcpy(out[count], start, len);
        out[count][len] = '\0';
        count++;
    }
    return count;
}

static inline void bt_env_roster_resolve(Dict* kwargs, BtEnvRoster* out) {
    memset(out, 0, sizeof(*out));
    const char* single_char_str = dict_get_str(kwargs, "character");
    const char* single_wpn_str = dict_get_str(kwargs, "starting_weapon");
    unsigned short single_char = bt_character_id_from_name(single_char_str);
    unsigned short single_wpn = (unsigned short)bt_weapon_id_from_name(single_wpn_str);

    DictItem* it_chars = dict_find(kwargs, "characters");
    const char* chars_raw = (it_chars != NULL && it_chars->str != NULL) ? it_chars->str : "";
    while (*chars_raw == ' ' || *chars_raw == '\t') chars_raw++;

    DictItem* mode = dict_find(kwargs, "roster_weighting");
    const char* weighting = mode && mode->str ? mode->str : "uniform";
    out->adaptive = strcmp(weighting, "adaptive") == 0;
    out->dynamic = out->adaptive;
    if (!out->adaptive && strcmp(weighting, "uniform") != 0) {
        fprintf(stderr, "brotato: invalid roster_weighting '%s'\n", weighting);
        exit(1);
    }
    if (out->adaptive) {
        DictItem* interval = dict_find(kwargs, "roster_interval");
        DictItem* window = dict_find(kwargs, "roster_window");
        DictItem* temp = dict_find(kwargs, "roster_temperature");
        DictItem* floor = dict_find(kwargs, "roster_floor");
        out->interval = interval ? (int)interval->value : 8;
        out->window = window ? (int)window->value : 16;
        out->temperature = temp ? temp->value : 2.0;
        out->floor_frac = floor ? floor->value : 0.2;
        if (out->interval < 1 || out->window < 1 ||
            !(out->temperature > 0.0) || !(out->floor_frac > 0.0 && out->floor_frac <= 1.0)) {
            fprintf(stderr, "brotato: invalid adaptive roster parameters\n");
            exit(1);
        }
    }
    if (chars_raw[0] == '\0') {
        out->count = 1;
        out->chars[0] = single_char;
    } else if (strcmp(chars_raw, "all") == 0) {
        out->count = BT_NCHARACTERS;
        for (int i = 0; i < BT_NCHARACTERS; i++) {
            out->chars[i] = (unsigned short)i;
        }
    } else {
        char tokens[BT_NCHARACTERS][64];
        int n = bt_roster_split_csv(chars_raw, tokens, BT_NCHARACTERS);
        if (n <= 0) {
            fprintf(stderr, "brotato: empty character list\n");
            exit(1);
        }
        out->count = n;
        for (int i = 0; i < n; i++) {
            int cid = bt_roster_find_char_strict(tokens[i]);
            if (cid < 0) {
                fprintf(stderr, "brotato: unknown character '%s' in [env] characters\n", tokens[i]);
                exit(1);
            }
            out->chars[i] = (unsigned short)cid;
        }
    }

    char wpn_tokens[BT_NCHARACTERS][64];
    int n_wpns = 0;
    DictItem* it_wpns = dict_find(kwargs, "starting_weapons");
    if (it_wpns != NULL && it_wpns->str != NULL && it_wpns->str[0] != '\0') {
        n_wpns = bt_roster_split_csv(it_wpns->str, wpn_tokens, BT_NCHARACTERS);
    }

    for (int i = 0; i < out->count; i++) {
        unsigned short cid = out->chars[i];
        out->cdf[i] = ((bt_u64)(i + 1) << 32) / out->count;
        if (n_wpns > 0) {
            const char* wtok = (n_wpns == 1) ? wpn_tokens[0] : wpn_tokens[i % n_wpns];
            if (strcmp(wtok, "auto") == 0) {
                out->dynamic = 1;
                out->weapons[i] = BT_ROSTER_AUTO;
            } else if (strcmp(wtok, "none") == 0) {
                out->weapons[i] = (unsigned short)BT_WEAPON_NONE;
            } else {
                out->weapons[i] = (unsigned short)bt_weapon_id_from_name(wtok);
            }
        } else {
            out->weapons[i] = chars_raw[0] == '\0' ? single_wpn :
                bt_roster_default_weapon(cid, single_char, single_wpn);
        }
    }
}

#endif /* !defined(__CUDA_ARCH__) */
