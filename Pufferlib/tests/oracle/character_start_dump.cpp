/* tests/oracle/character_start_dump.cpp
 *
 * Sim side of the character run-start oracle (tests/oracle/character_start.gd):
 * reads "<character my_id> <weapon my_id or ->" lines on stdin and writes one
 * JSON line per character after bt_core_init with that character and weapon.
 * A character the sim does not have is written as {"character": id, "supported": 0}.
 */

#include "../../ocean/brotato/brotato_core.h"

#include <stdio.h>
#include <string.h>

static BtState S;

static const int CAPPED[] = {0, 3, 4, 9, BT_STAT_CURSE};

static void json_str(const char* s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        putchar(*s);
    }
    putchar('"');
}

static void slot_trace(unsigned short ch) {
    if (ch == BT_CHARACTER_BABY) {
        S.phase = 2;
        S.level = 25;
        S.pending_upgrades = 24;
        bt_progress_roll_upgrade(&S);
        for (int i = 0; i < 24; i++) {
            int n = 0;
            for (int j = 0; j < 4; j++) n += bt_lvl_offer_present(&S, j);
            if (n == 1) bt_progress_choose_upgrade(&S, 0);
            float obs[BT_OBS_SIZE];
            bt_core_observe(&S, obs);
            int cap = bt_weapon_slot_cap(&S);
            if (cap != S.weapon_slot_limit || obs[140] != cap / 6.0f) cap = -1;
            printf("%s[%d,%d]", i ? "," : "", n, cap);
        }
        return;
    }
    if (ch != BT_CHARACTER_MULTITASKER && ch != BT_CHARACTER_SURVIVOR) return;
    unsigned short weapon = S.wpn_id[0];
    for (int i = 0; i < 24 && bt_weapon_slot_available(&S, weapon); i++) {
        if (ch == BT_CHARACTER_SURVIVOR) {
            S.phase = 2;
            S.pending_items = 1;
            S.pending_item_kind[0] = BT_CONS_ITEM_BOX;
            bt_progress_next_crate_offer(&S);
            if (S.crate_kind != BT_SHOP_WEAPON || !bt_action_legal(&S, BT_ACT_CRATE_TAKE)) break;
            weapon = S.crate_id;
            bt_progress_choose_upgrade(&S, BT_ACT_CRATE_TAKE);
            if (S.wpn_id[S.wpn_count - 1] != weapon) break;
        } else {
            if (bt_weapon_buy(&S, weapon, 0, 0.0f) < 0) break;
        }
        float dmg = ch == BT_CHARACTER_MULTITASKER ? bt_core_stat_read(&S, 5) : 0;
        printf("%s[%d,%d,%.6g]", i ? "," : "", (int)S.wpn_count,
               bt_weapon_slot_cap(&S) - (int)S.wpn_count, (double)dmg);
    }
}

int main(void) {
    char ch_name[128], wp_name[128];
    while (scanf("%127s %127s", ch_name, wp_name) == 2) {
        unsigned short ch = bt_character_id_from_name(ch_name);
        if (strcmp(BT_CHARACTERS[ch].id, ch_name) != 0 ||
            !BT_CHARACTERS[ch].oracle_supported) {
            printf("{\"character\":");
            json_str(ch_name);
            printf(",\"supported\":0}\n");
            continue;
        }
        unsigned short wp = strcmp(wp_name, "-") == 0 ? (unsigned short)BT_WEAPON_NONE : bt_weapon_id_from_name(wp_name);
        bt_core_init(&S, 1u, 0, 1, ch, wp);
        printf("{\"character\":");
        json_str(ch_name);
        printf(",\"supported\":1,\"stats\":{");
        for (int i = 0; i < BT_NSTATS; i++) {
            if (i == 14) continue;
            printf("%s", i ? "," : "");
            json_str(BT_STAT_KEYS[i]);
            printf(":%.6g", (double)bt_core_stat_read(&S, i));
        }
        printf(",\"xp_gain\":%.6g,\"explosion_damage\":%.6g",
               (double)S.scalar_effect[BT_ISTR_XP_GAIN],
               (double)S.scalar_effect[BT_ISTR_EXPLOSION_DAMAGE]);
        printf("},\"capped\":{");
        for (int k = 0; k < (int)(sizeof(CAPPED) / sizeof(CAPPED[0])); k++) {
            printf("%s", k ? "," : "");
            json_str(BT_STAT_KEYS[CAPPED[k]]);
            printf(":%.6g", (double)bt_core_stat_capped(&S, CAPPED[k]));
        }
        printf("},\"weapons\":[");
        for (int w = 0; w < (int)S.wpn_count; w++) {
            printf("%s{\"id\":", w ? "," : "");
            json_str(BT_WEAPONS[S.wpn_id[w]].my_id);
            printf(",\"tier\":%d}", (int)S.wpn_tier[w]);
        }
        printf("],\"items\":[");
        int first = 1;
        for (int it = 0; it < BT_NITEMS; it++) {
            for (int n = 0; n < (int)S.item_owned[it]; n++) {
                printf("%s\"item_%s\"", first ? "" : ",", BT_ITEMS[it].name);
                first = 0;
            }
        }
        printf("],\"weapon_slots\":%d,\"weapon_slot_limit\":%d,\"slot_trace\":[",
               (int)BT_CHARACTERS[ch].weapon_slots, (int)S.weapon_slot_limit);
        slot_trace(ch);
        printf("]}\n");
    }
    return 0;
}
