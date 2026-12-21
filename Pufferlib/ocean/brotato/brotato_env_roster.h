/* Per-environment character and starting-weapon roster resolution.
 * Shared between CPU (brotato.h) and CUDA (brotato.cu) so env i gets
 * character i % K identically on both backends. */
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brotato_characters.h"
#include "brotato_weapons.h"

typedef struct BtEnvRoster {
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

static inline unsigned short bt_roster_auto_weapon(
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
    const char* first_name = BT_CHARACTER_START_WEAPONS[def->start_first];
    return (unsigned short)bt_weapon_id_from_name(first_name);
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

    if (chars_raw[0] == '\0') {
        out->count = 1;
        out->chars[0] = single_char;
        out->weapons[0] = single_wpn;
        return;
    }

    if (strcmp(chars_raw, "all") == 0) {
        out->count = BT_NCHARACTERS;
        for (int i = 0; i < BT_NCHARACTERS; i++) {
            out->chars[i] = (unsigned short)i;
        }
    } else {
        char tokens[BT_NCHARACTERS][64];
        int n = bt_roster_split_csv(chars_raw, tokens, BT_NCHARACTERS);
        if (n <= 0) {
            out->count = 1;
            out->chars[0] = single_char;
            out->weapons[0] = single_wpn;
            return;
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
        if (n_wpns > 0) {
            const char* wtok = (n_wpns == 1) ? wpn_tokens[0] : wpn_tokens[i % n_wpns];
            if (strcmp(wtok, "auto") == 0) {
                out->weapons[i] = bt_roster_auto_weapon(cid, single_char, single_wpn);
            } else if (strcmp(wtok, "none") == 0) {
                out->weapons[i] = (unsigned short)BT_WEAPON_NONE;
            } else {
                out->weapons[i] = (unsigned short)bt_weapon_id_from_name(wtok);
            }
        } else {
            out->weapons[i] = bt_roster_auto_weapon(cid, single_char, single_wpn);
        }
    }
}

#endif /* !defined(__CUDA_ARCH__) */
