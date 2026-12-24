/* Potential-based reward shaping with three layers:
 *   1. Universal layer: max HP, early harvesting, luck, wave bonus, and the
 *      damage stat matching the character's starting weapon kind.
 *   2. Character layer: auto-generated per-character weights from CharacterData
 *      wanted_tags, stat bonuses/penalties, and weapon_class_bonus
 *      (ocean/brotato/brotato_character_rewards.h).
 *   3. Manual layer: existing Demon guide items and pivot weapons, gated by
 *      rw_guide_character so non-Demon runs are never steered toward Demon builds.
 *
 * All potential terms share F(s, s') = gamma * Phi(s') - Phi(s) (Ng et al. 1999)
 * scaled by rw_scale * decay_mult, preserving policy invariance and rw_gamma == gamma.
 */
#pragma once

#include "brotato_character_rewards.h"

#ifndef BT_RW_NTERMS
#define BT_RW_NTERMS 8
#endif
#ifndef BT_RW_NITEMS
#define BT_RW_NITEMS 16
#endif
#ifndef BT_RW_NPIVOT
#define BT_RW_NPIVOT 3
#endif
#ifndef BT_RW_GUIDE_ALL
#define BT_RW_GUIDE_ALL 0xFFFFu
#endif
#ifndef BT_RW_GUIDE_NONE
#define BT_RW_GUIDE_NONE 0xFFFEu
#endif

#define BT_RW_STAT_MAX_HP 0
#define BT_RW_STAT_HP_REGEN 1
#define BT_RW_STAT_ARMOR 2
#define BT_RW_STAT_SPEED 3
#define BT_RW_STAT_DODGE 4
#define BT_RW_STAT_PERCENT_DAMAGE 5
#define BT_RW_STAT_MELEE_DAMAGE 6
#define BT_RW_STAT_RANGED_DAMAGE 7
#define BT_RW_STAT_ELEMENTAL_DAMAGE 8
#define BT_RW_STAT_CRIT_CHANCE 9
#define BT_RW_STAT_LUCK 10
#define BT_RW_STAT_HARVESTING 12
#define BT_RW_STAT_ATTACK_SPEED 15
#define BT_RW_STAT_ENGINEERING 16
#define BT_RW_STAT_LIFESTEAL 17

/* Default shaping scale keeps shaping clearly below base game rewards
 * (R_KILL 1.0, R_WAVE 8.0, R_WIN 50.0) when configured via INI. */
#define BT_RW_DEFAULT_SCALE 0.1f

BT_HOST_ONLY(static const char* const BT_RW_TERM_NAME[BT_RW_NTERMS] = {
    "rw_hp", "rw_harvest", "rw_luck", "rw_materials",
    "rw_items", "rw_pivot", "rw_damage", "rw_role"
};)

/* Per-stat inverse natural scale so large-range stats (e.g. range +50) do not
 * drown small-unit stats (e.g. armor +3) inside the auto-generated role layer. */
BT_TABLE float BT_RW_STAT_SCALE[BT_CHAR_RW_NSTATS] = {
    0.05f,  /* 0  stat_max_hp */
    0.10f,  /* 1  stat_hp_regeneration */
    0.20f,  /* 2  stat_armor */
    0.0667f,/* 3  stat_speed */
    0.0667f,/* 4  stat_dodge */
    0.05f,  /* 5  stat_percent_damage */
    0.10f,  /* 6  stat_melee_damage */
    0.10f,  /* 7  stat_ranged_damage */
    0.10f,  /* 8  stat_elemental_damage */
    0.0667f,/* 9  stat_crit_chance */
    0.05f,  /* 10 stat_luck */
    0.05f,  /* 11 stat_crit_damage */
    0.05f,  /* 12 stat_harvesting */
    0.10f,  /* 13 stat_curse */
    0.10f,  /* 14 stat_accuracy */
    0.05f,  /* 15 stat_attack_speed */
    0.10f,  /* 16 stat_engineering */
    0.10f,  /* 17 stat_lifesteal */
    0.02f,  /* 18 stat_range */
};

BT_TABLE unsigned short BT_RW_ITEM_IDX[BT_RW_NITEMS] = {
    BT_ITEM_IDX_PADDING,
    BT_ITEM_IDX_SPICY_SAUCE,
    BT_ITEM_IDX_GARDEN,
    BT_ITEM_IDX_IMPROVED_TOOLS,
    BT_ITEM_IDX_EXPLOSIVE_SHELLS,
    BT_ITEM_IDX_PLASTIC_EXPLOSIVE,
    BT_ITEM_IDX_ALIEN_TONGUE,
    BT_ITEM_IDX_HUNTING_TROPHY,
    BT_ITEM_IDX_TARDIGRADE,
    BT_ITEM_IDX_ANVIL,
    BT_ITEM_IDX_ALIEN_EYES,
    BT_ITEM_IDX_VIGILANTE_RING,
    BT_ITEM_IDX_GRINDS_MAGICAL_LEAF,
    BT_ITEM_IDX_SILVER_BULLET,
    BT_ITEM_IDX_BAG,
    BT_ITEM_IDX_RECYCLING_MACHINE,
};

BT_HOST_ONLY(static const char* const BT_RW_ITEM_KEY[BT_RW_NITEMS] = {
    "item_padding", "item_spicy_sauce", "item_garden", "item_improved_tools",
    "item_explosive_shells", "item_plastic_explosive", "item_alien_tongue",
    "item_hunting_trophy", "item_tardigrade", "item_anvil", "item_alien_eyes",
    "item_vigilante_ring", "item_grinds_magical_leaf", "item_silver_bullet",
    "item_bag", "item_recycling_machine"
};)

#if defined(__cplusplus)
static_assert(BT_RW_NITEMS == 16, "BT_RW_NITEMS must match the BT_RW_ITEM tables");
static_assert(BT_RW_NTERMS == 8, "BT_RW_NTERMS must match BT_RW_TERM_NAME");
#else
_Static_assert(BT_RW_NITEMS == 16, "BT_RW_NITEMS must match the BT_RW_ITEM tables");
_Static_assert(BT_RW_NTERMS == 8, "BT_RW_NTERMS must match BT_RW_TERM_NAME");
#endif

BT_HD static inline float bt_reward_decay_factor(bt_u64 step, bt_u64 decay_steps) {
    if (decay_steps == (bt_u64)0) return 1.0f;
    if (step >= decay_steps) return 0.0f;
    return 1.0f - (float)step / (float)decay_steps;
}

BT_HD static inline void bt_reward_set_train_step(BT_DEVICE BtState* s, bt_u64 step) {
    s->rew.decay_mult = bt_reward_decay_factor(step, s->rew.decay_steps);
}

/* IEEE-correctly-rounded concave compression via bt_sqrtf (__fsqrt_rn on CUDA),
 * preserving bit-exact CPU/CUDA reward parity without libm logf drift. */
BT_HD static inline float bt_rw_concave(float x, float scale) {
    return 2.0f * (bt_sqrtf(1.0f + bt_maxf(0.0f, x) * scale) - 1.0f);
}

BT_HD static inline float bt_rw_concave_signed(float x, float scale, float neg_scale,
                                               float neg_floor) {
    if (x >= 0.0f) return bt_rw_concave(x, scale);
    return bt_maxf(neg_floor, x * neg_scale);
}

BT_HD static inline float bt_rw_weapon_tier_val(unsigned char tier) {
    return 1.0f + 0.65f * (float)tier;
}

/* Read permanent + linked stat (excluding in-wave temp_stat) under concave shaping so
 * transient wave-only modifiers (e.g. Cyborg half-wave conversion, Soldier/Statue
 * stand-still buffs) do not create large spikes when TempStats resets at wave end. */
BT_HD static inline float bt_rw_stat_perm(BT_DEVICE const BtState* s, int id) {
    if (id < 0 || id >= BT_NSTATS) return 0.0f;
    return (s->stat_raw[id] + s->link_stat[id]) * s->stat_gain[id];
}

BT_HD static inline float bt_rw_item_capped(BT_DEVICE const BtState* s, unsigned short idx,
                                            float w, int cap) {
    int n = (int)s->item_owned[idx];
    if (n <= 0) return 0.0f;
    if (n > cap) n = cap;
    return w * (float)n;
}

/* 对照 brotato_fast_core.h 的 Demon 陷阱道具判定，避免唯一限购陷阱道具获得池稀释正权。 */
BT_HD static inline int bt_rw_is_demon_trap(unsigned short idx, int has_sauce) {
    switch (idx) {
    case BT_ITEM_IDX_WEIRD_GHOST:
    case BT_ITEM_IDX_HOURGLASS:
    case BT_ITEM_IDX_BROKEN_HOURGLASS:
    case BT_ITEM_IDX_BLOODY_HAND:
    case BT_ITEM_IDX_BLOOD_DONATION:
    case BT_ITEM_IDX_HANDCUFFS:
    case BT_ITEM_IDX_SHACKLES:
    case BT_ITEM_IDX_ALIEN_BABY:
    case BT_ITEM_IDX_PEACOCK:
    case BT_ITEM_IDX_CELERY_TEA:
    case BT_ITEM_IDX_KNOT:
    case BT_ITEM_IDX_BAIT:
        return 1;
    case BT_ITEM_IDX_SAD_TOMATO:
        return has_sauce == 0 ? 1 : 0;
    default:
        return 0;
    }
}

/* Keep the full shaping body out of line on GPU backends so bt_gpu_step_kernel
 * does not inline two copies (entry + exit) and inflate register/local spills. */
#if defined(__METAL_VERSION__) || defined(__CUDACC__)
__attribute__((noinline))
#endif
BT_HD static float bt_reward_phi_impl(BT_DEVICE BtState* s, BT_THREAD float* part) {
    float mult = s->rew.scale * s->rew.decay_mult;
    if (mult <= 0.0f) return 0.0f;

    unsigned int penalized = 0u;
    if (s->character < (unsigned short)BT_NCHARACTERS) {
        penalized = BT_CHAR_REWARDS[s->character].penalized_stat_mask;
    }

    const int concave = (int)s->rew.concave;

    /* Layer 1: universal shaping terms. */
    const int role_gate = (s->rew.auto_role > 0.0f);
    float max_hp = concave ? bt_rw_stat_perm(s, BT_RW_STAT_MAX_HP)
                           : bt_core_stat_read(s, BT_RW_STAT_MAX_HP);
    if (concave) {
        if (s->rew.hp != 0.0f) {
            float def_score = 0.0f;
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_ARMOR)))) {
                float arm = bt_rw_stat_perm(s, BT_RW_STAT_ARMOR);
                def_score += 0.40f * bt_rw_concave_signed(arm, 0.20f, 0.08f, -1.5f);
            }
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_DODGE)))) {
                float dodge = bt_minf(bt_rw_stat_perm(s, BT_RW_STAT_DODGE), 60.0f);
                def_score += 0.30f * bt_rw_concave_signed(dodge, 0.0667f, 0.015f, -1.0f);
            }
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_SPEED)))) {
                float spd = bt_rw_stat_perm(s, BT_RW_STAT_SPEED);
                def_score += 0.25f * bt_rw_concave_signed(spd, 0.0667f, 0.015f, -1.0f);
            }
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_LIFESTEAL)))) {
                float ls = bt_rw_stat_perm(s, BT_RW_STAT_LIFESTEAL);
                def_score += 0.25f * bt_rw_concave_signed(ls, 0.10f, 0.02f, -0.5f);
            }
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_HP_REGEN)))) {
                float reg = bt_rw_stat_perm(s, BT_RW_STAT_HP_REGEN);
                def_score += 0.20f * bt_rw_concave_signed(reg, 0.10f, 0.02f, -0.5f);
            }
            part[0] = s->rew.hp * (bt_sqrtf(bt_maxf(0.0f, max_hp)) + def_score);
        }
    } else {
        part[0] = s->rew.hp * bt_sqrtf(bt_maxf(0.0f, max_hp));
    }
    if ((s->rew.harvest_max_wave <= 0 || s->wave <= s->rew.harvest_max_wave) &&
        !(role_gate && (penalized & (1u << BT_RW_STAT_HARVESTING)))) {
        float harv = concave ? bt_rw_stat_perm(s, BT_RW_STAT_HARVESTING)
                             : bt_core_stat_read(s, BT_RW_STAT_HARVESTING);
        part[1] = concave
            ? s->rew.harvest * bt_rw_concave_signed(harv, 0.05f, 0.01f, -2.0f)
            : s->rew.harvest * harv;
    }
    {
        float luck = concave ? bt_rw_stat_perm(s, BT_RW_STAT_LUCK)
                             : bt_core_stat_read(s, BT_RW_STAT_LUCK);
        part[2] = concave
            ? s->rew.luck * bt_rw_concave_signed(luck, 0.05f, 0.01f, -2.0f)
            : s->rew.luck * luck;
    }
    if (s->wave >= s->rew.late_wave) {
        if (concave) {
            float mat = bt_maxf(0.0f, s->materials);
            float eff_mat = (s->item_owned[BT_ITEM_IDX_PADDING] > 0)
                ? mat : bt_minf(mat, 120.0f);
            part[3] = s->rew.materials * bt_rw_concave(eff_mat, 0.004f);
        } else {
            part[3] = s->rew.materials * s->materials;
        }
    }

    if (s->rew.damage != 0.0f) {
        if (concave) {
            float flat_dmg_term = 0.0f;
            if (s->starting_weapon != BT_WEAPON_NONE &&
                s->starting_weapon < (unsigned short)BT_NWEAPONS) {
                int dmg_stat = BT_WEAPONS[s->starting_weapon].kind == BT_WEAPON_KIND_RANGED
                    ? BT_RW_STAT_RANGED_DAMAGE : BT_RW_STAT_MELEE_DAMAGE;
                if (!(role_gate && (penalized & (1u << dmg_stat)))) {
                    float dv = bt_rw_stat_perm(s, dmg_stat);
                    flat_dmg_term = bt_rw_concave_signed(dv, 0.10f, 0.02f, -2.0f);
                }
            } else if (s->starting_weapon == BT_WEAPON_NONE && s->weapon_slot_limit == 0) {
                const int no_wpn_stats[4] = {
                    BT_RW_STAT_MELEE_DAMAGE,
                    BT_RW_STAT_RANGED_DAMAGE,
                    BT_RW_STAT_ELEMENTAL_DAMAGE,
                    BT_RW_STAT_ENGINEERING
                };
                for (int k = 0; k < 4; k++) {
                    int sid = no_wpn_stats[k];
                    if (!(role_gate && (penalized & (1u << sid)))) {
                        float dv = bt_rw_stat_perm(s, sid);
                        flat_dmg_term += 0.30f * bt_rw_concave_signed(dv, 0.10f, 0.02f, -2.0f);
                    }
                }
            }
            float off_score = 0.0f;
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_PERCENT_DAMAGE)))) {
                float pdmg = bt_rw_stat_perm(s, BT_RW_STAT_PERCENT_DAMAGE);
                off_score += 0.55f * bt_rw_concave_signed(pdmg, 0.05f, 0.015f, -1.5f);
            }
            if (s->weapon_slot_limit > 0 &&
                !(role_gate && (penalized & (1u << BT_RW_STAT_ATTACK_SPEED)))) {
                float aspd = bt_rw_stat_perm(s, BT_RW_STAT_ATTACK_SPEED);
                off_score += 0.60f * bt_rw_concave_signed(aspd, 0.05f, 0.015f, -1.5f);
            }
            if (!(role_gate && (penalized & (1u << BT_RW_STAT_CRIT_CHANCE)))) {
                float crit = bt_rw_stat_perm(s, BT_RW_STAT_CRIT_CHANCE);
                off_score += 0.35f * bt_rw_concave_signed(crit, 0.0667f, 0.01f, -0.5f);
            }
            part[6] = s->rew.damage * (flat_dmg_term + off_score);
        } else if (s->starting_weapon != BT_WEAPON_NONE &&
                   s->starting_weapon < (unsigned short)BT_NWEAPONS) {
            int dmg_stat = BT_WEAPONS[s->starting_weapon].kind == BT_WEAPON_KIND_RANGED
                ? BT_RW_STAT_RANGED_DAMAGE : BT_RW_STAT_MELEE_DAMAGE;
            if (!(role_gate && (penalized & (1u << dmg_stat)))) {
                float dv = bt_core_stat_read(s, dmg_stat);
                part[6] = s->rew.damage * dv;
            }
        }
    }

    /* Layer 3: manual Demon guide items & pivot weapons (per-character gated). */
    int guide_on = (s->rew.guide_char == (unsigned short)BT_RW_GUIDE_ALL) ||
                   (s->rew.guide_char == s->character);
    if (guide_on) {
        float items = 0.0f;
        for (int k = 0; k < BT_RW_NITEMS; k++) {
            unsigned short idx = BT_RW_ITEM_IDX[k];
            if (idx >= BT_NITEMS || s->item_owned[idx] == 0) continue;
            float w = s->rew.item_w[k] != 0.0f ? s->rew.item_w[k] : s->rew.items;
            if (w != 0.0f) {
                int owned = (int)s->item_owned[idx];
                if (concave && owned > 8) owned = 8;
                items += w * (float)owned;
            }
        }
        if (concave) {
            /* 对照 brotato_fast_core.h:660-760：在 Demon 引导层内补充早期经济/穿透/无尽核心道具、
             * 非陷阱唯一限购道具池稀释奖励，并对自杀陷阱道具施加负势能（严格限于 guide_on）。 */
            int has_sauce = (s->item_owned[BT_ITEM_IDX_SPICY_SAUCE] > 0);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_COUPON, 0.025f, 5);
            if (s->wave < 20)
                items += bt_rw_item_capped(s, BT_ITEM_IDX_CROWN, 0.035f, 4);
            if (s->wave <= 20)
                items += bt_rw_item_capped(s, BT_ITEM_IDX_PIGGY_BANK, 0.035f, 2);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_DANGEROUS_BUNNY, 0.025f, 3);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_LURE, 0.025f, 4);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_RETROMATIONS_HOODIE, 0.055f, 2);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_SHARP_BULLET, 0.045f, 2);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_BANDANA, 0.060f, 2);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_COMMUNITY_SUPPORT, 0.030f, 2);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_GIANT_BELT, 0.035f, 2);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_PEARL, 0.032f, 20);
            items += bt_rw_item_capped(s, BT_ITEM_IDX_MIRROR, 0.055f, 6);

            int uniq_thin = 0;
            for (int idx = 0; idx < BT_NITEMS; idx++) {
                if (s->item_owned[idx] <= 0) continue;
                if (BT_ITEMS[idx].max_nb == 1 && !bt_rw_is_demon_trap((unsigned short)idx, has_sauce)) {
                    if (++uniq_thin >= 25) break;
                }
            }
            if (uniq_thin > 0) items += 0.012f * (float)uniq_thin;

            int n_onehp = (int)s->item_owned[BT_ITEM_IDX_WEIRD_GHOST]
                        + (int)s->item_owned[BT_ITEM_IDX_HOURGLASS]
                        + (int)s->item_owned[BT_ITEM_IDX_BROKEN_HOURGLASS];
            if (n_onehp > 0) items -= 0.55f * (float)n_onehp;
            int n_bleed = (int)s->item_owned[BT_ITEM_IDX_BLOOD_DONATION]
                        + (int)s->item_owned[BT_ITEM_IDX_BLOODY_HAND];
            if (n_bleed > 0) items -= 0.45f * (float)n_bleed;
            if (s->item_owned[BT_ITEM_IDX_HANDCUFFS] > 0) items -= 1.00f;
            if (s->item_owned[BT_ITEM_IDX_SHACKLES] > 0)  items -= 0.35f;
            if (s->item_owned[BT_ITEM_IDX_BAIT] > 0)
                items -= 0.50f * (float)s->item_owned[BT_ITEM_IDX_BAIT];
        }
        part[4] = items;

        float pivot = 0.0f;
        if (!concave) {
            for (int w = 0; w < (int)s->wpn_count; w++) {
                unsigned short id = s->wpn_id[w];
                if (id == BT_WEAPON_NONE || id >= BT_NWEAPONS) continue;
                unsigned short fam = BT_WEAPONS[id].family;
                for (int k = 0; k < BT_RW_NPIVOT; k++) {
                    if (s->rew.pivot_family[k] == 0xFFFFu) continue;
                    if (s->rew.pivot_family[k] == fam)
                        pivot += (float)(BT_WEAPONS[id].tier + 1);
                }
            }
        } else if (s->weapon_slot_limit > 0) {
            int pivot_ready = ((s->wave >= 25 && max_hp >= 400.0f) ||
                               (s->wave >= 30 && max_hp >= 250.0f));
            unsigned short scepter_fam = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1].family;
            unsigned short axe_fam = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_GHOST_AXE_1].family;
            unsigned short flint_fam = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_GHOST_FLINT_1].family;
            unsigned short pruner_fam = BT_WEAPONS[BT_WEAPON_IDX_WEAPON_PRUNER_1].family;
            unsigned short start_fam =
                (s->starting_weapon != BT_WEAPON_NONE &&
                 s->starting_weapon < (unsigned short)BT_NWEAPONS)
                    ? BT_WEAPONS[s->starting_weapon].family
                    : (unsigned short)BT_WEAPON_NONE;
            int has_sauce = (s->item_owned[BT_ITEM_IDX_SPICY_SAUCE] > 0);
            for (int w = 0; w < (int)s->wpn_count; w++) {
                unsigned short id = s->wpn_id[w];
                if (id == BT_WEAPON_NONE || id >= BT_NWEAPONS) continue;
                BT_CONST_PTR(BtWeaponDef) def = &BT_WEAPONS[id];
                unsigned short fam = def->family;
                float tier_val = bt_rw_weapon_tier_val(def->tier);
                int is_pivot = 0;
                for (int k = 0; k < BT_RW_NPIVOT; k++) {
                    if (s->rew.pivot_family[k] != 0xFFFFu &&
                        s->rew.pivot_family[k] == fam) {
                        is_pivot = 1;
                        break;
                    }
                }
                if (is_pivot) {
                    if (fam == pruner_fam) {
                        if (pivot_ready && has_sauce) pivot += 2.00f * tier_val;
                        else if (pivot_ready || has_sauce) pivot += 1.40f * tier_val;
                    } else {
                        pivot += (pivot_ready ? 2.00f : 1.30f) * tier_val;
                    }
                } else if (fam == scepter_fam ||
                           (start_fam != (unsigned short)BT_WEAPON_NONE && fam == start_fam)) {
                    pivot += (pivot_ready ? 1.40f : 1.60f) * tier_val;
                } else if (fam == axe_fam || fam == flint_fam) {
                    pivot += (pivot_ready ? 0.50f : 0.95f) * tier_val;
                } else {
                    pivot -= 0.25f;
                }
            }
            if (pivot > 36.0f) pivot = 36.0f + bt_rw_concave(pivot - 36.0f, 1.0f);
        }
        part[5] = s->rew.pivot * pivot;
    }

    /* Layer 2: auto-generated character layer (wanted_tags, stat bonuses, weapon_class_bonus). */
    if (s->rew.auto_role != 0.0f && s->character < (unsigned short)BT_NCHARACTERS) {
        BT_CONST_PTR(BtCharRewardDef) cr = &BT_CHAR_REWARDS[s->character];
        float role_phi = 0.0f;
        for (int sid = 0; sid < BT_CHAR_RW_NSTATS; sid++) {
            float sw = cr->stat_w[sid];
            if (sw > 0.0f) {
                float val = concave ? bt_rw_stat_perm(s, sid)
                                    : bt_core_stat_read(s, sid);
                float sc = BT_RW_STAT_SCALE[sid];
                role_phi += concave
                    ? sw * bt_rw_concave_signed(val, sc, sc * 0.2f, -2.0f)
                    : sw * val * sc;
            }
        }
        for (int k = 0; k < (int)cr->item_count; k++) {
            BT_CONST_PTR(BtCharRwItem) entry = &BT_CHAR_RW_ITEMS[cr->item_first + k];
            int owned = (int)s->item_owned[entry->item];
            if (owned > 0) {
                if (concave && owned > 8) owned = 8;
                role_phi += entry->weight * (float)owned;
            }
        }
        if (!concave) {
            if (cr->weapon_class_w > 0.0f) {
                for (int w = 0; w < (int)s->wpn_count; w++) {
                    unsigned short wid = s->wpn_id[w];
                    if (wid == BT_WEAPON_NONE || wid >= BT_NWEAPONS) continue;
                    BT_CONST_PTR(BtWeaponDef) def = &BT_WEAPONS[wid];
                    int match = 0;
                    if (cr->wanted_weapon_type_mask & (1u << def->kind)) match = 1;
                    if (!match && cr->wanted_set_mask != 0u) {
                        for (int j = 0; j < (int)def->set_count; j++) {
                            unsigned char sid = BT_WEAPON_SET_IDS[def->set_first + j];
                            if (sid < 32 && (cr->wanted_set_mask & (1u << sid))) {
                                match = 1;
                                break;
                            }
                        }
                    }
                    if (match) role_phi += cr->weapon_class_w * (float)(def->tier + 1);
                }
            }
        } else if (s->weapon_slot_limit > 0 &&
                   s->scalar_effect[BT_ISTR_DESTROY_WEAPONS] <= 0.0f) {
            /* Avoid double-counting Demon's starting weapon here because Layer 3 owns
             * Demon's Ghost Scepter -> pivot transition weights. */
            int allow_start_fam = !(guide_on && s->rew.pivot != 0.0f);
            unsigned short start_fam =
                (allow_start_fam &&
                 s->starting_weapon != BT_WEAPON_NONE &&
                 s->starting_weapon < (unsigned short)BT_NWEAPONS)
                    ? BT_WEAPONS[s->starting_weapon].family
                    : (unsigned short)BT_WEAPON_NONE;
            if (cr->weapon_class_w > 0.0f || start_fam != (unsigned short)BT_WEAPON_NONE) {
                float w_wpn = cr->weapon_class_w > 0.0f ? cr->weapon_class_w : 1.0f;
                float wpn_phi = 0.0f;
                for (int w = 0; w < (int)s->wpn_count; w++) {
                    unsigned short wid = s->wpn_id[w];
                    if (wid == BT_WEAPON_NONE || wid >= BT_NWEAPONS) continue;
                    BT_CONST_PTR(BtWeaponDef) def = &BT_WEAPONS[wid];
                    int match = 0;
                    if (cr->weapon_class_w > 0.0f) {
                        if (cr->wanted_weapon_type_mask & (1u << def->kind)) match = 1;
                        if (!match && cr->wanted_set_mask != 0u) {
                            for (int j = 0; j < (int)def->set_count; j++) {
                                unsigned char sid = BT_WEAPON_SET_IDS[def->set_first + j];
                                if (sid < 32 && (cr->wanted_set_mask & (1u << sid))) {
                                    match = 1;
                                    break;
                                }
                            }
                        }
                    }
                    if (!match && start_fam != (unsigned short)BT_WEAPON_NONE &&
                        def->family == start_fam) {
                        match = 1;
                    }
                    if (match) wpn_phi += w_wpn * bt_rw_weapon_tier_val(def->tier);
                }
                if (wpn_phi > 18.0f) wpn_phi = 18.0f + bt_rw_concave(wpn_phi - 18.0f, 1.0f);
                role_phi += wpn_phi;
            }
        }
        part[7] = s->rew.auto_role * role_phi;
    }

    float phi = 0.0f;
    for (int i = 0; i < BT_RW_NTERMS; i++) {
        part[i] *= mult;
        phi += part[i];
    }
    return phi;
}

BT_HD static void bt_reward_anchor_reset(BT_DEVICE BtState* s) {
    float p0[BT_RW_NTERMS];
    for (int i = 0; i < BT_RW_NTERMS; i++) p0[i] = 0.0f;
    if (s->rew.on && s->rew.anchor_init && s->rew.scale * s->rew.decay_mult > 0.0f) {
        (void)bt_reward_phi_impl(s, p0);
    }
    for (int i = 0; i < BT_RW_NTERMS; i++) s->ep_phi0[i] = p0[i];
}

BT_HD static inline float bt_reward_phi(BT_DEVICE BtState* s, BT_THREAD float* part) {
    for (int i = 0; i < BT_RW_NTERMS; i++) part[i] = 0.0f;
    if (!s->rew.on || s->rew.scale * s->rew.decay_mult <= 0.0f) return 0.0f;
    float phi = bt_reward_phi_impl(s, part);
    if (s->rew.anchor_init) {
        phi = 0.0f;
        for (int i = 0; i < BT_RW_NTERMS; i++) {
            part[i] -= s->ep_phi0[i];
            phi += part[i];
        }
    }
    return phi;
}

#if defined(__METAL_VERSION__) || defined(__CUDACC__)
__attribute__((noinline))
#endif
BT_HD static float bt_reward_shaping_impl(BT_DEVICE BtState* s, const BT_THREAD float* p0,
                                          int terminal) {
    if (terminal && s->rew.terminal_phi_cap > 0.0f) {
        /* 对齐 brotato_fast_core.h:818-825：死亡终局限制势能回收上限，避免与 rw_death 叠加触发 [-1,1] 截断。 */
        float phi_prev = 0.0f;
        for (int i = 0; i < BT_RW_NTERMS; i++) phi_prev += p0[i];
        float f = 0.0f;
        if (s->hp <= 0.0f && phi_prev > 0.0f) {
            f = -bt_clampf(0.15f * phi_prev, 0.0f, s->rew.terminal_phi_cap);
            float ratio = f / phi_prev;
            for (int i = 0; i < BT_RW_NTERMS; i++) s->log.rw[i] += p0[i] * ratio;
        }
        s->log.rw_total += f;
        s->ep_rew_shaping += f;
        return f;
    }
    float p1[BT_RW_NTERMS];
    if (!terminal) (void)bt_reward_phi(s, p1);
    if (terminal) for (int i = 0; i < BT_RW_NTERMS; i++) p1[i] = 0.0f;
    float f = 0.0f;
    for (int i = 0; i < BT_RW_NTERMS; i++) {
        float d = s->rew.gamma * p1[i] - p0[i];
        s->log.rw[i] += d;
        f += d;
    }
    s->log.rw_total += f;
    s->ep_rew_shaping += f;
    return f;
}

BT_HD static inline float bt_reward_shaping(BT_DEVICE BtState* s, const BT_THREAD float* p0,
                                            int terminal) {
    if (!s->rew.on) return 0.0f;
    return bt_reward_shaping_impl(s, p0, terminal);
}

BT_HD static inline float bt_reward_drip_wave(BT_DEVICE BtState* s) {
    float p = s->pending_wave_rew;
    if (p <= 0.0f) return 0.0f;
    float cap = s->rew.wave_drip_max;
    if (cap <= 0.0f) return 0.0f;
    float d = p > cap ? cap : p;
    s->pending_wave_rew = p - d;
    s->ep_rew_wave += d;
    return d;
}

/* 无尽模式 W21+ 过波奖线性斜率为 rw_wave * rw_wave_scale * 0.1 / 波；
 * 与 brotato_fast_core.h:2680（+0.08/波）对应关系：rw_wave=0.45 时 rw_wave_scale=1.78 -> +0.0801/波。 */
BT_HD static float bt_reward_wave_bonus(BT_DEVICE BtState* s) {
    float w = (float)s->wave;
    float extra = s->rew.wave_scale;
    float base = s->rew.wave;
    if (extra <= 0.0f || s->wave <= BT_WAVES) return base;
    return base * (1.0f + extra * (w - (float)BT_WAVES) * 0.1f);
}

BT_HD static void bt_reward_cfg_off(BT_DEVICE BtState* s) {
    s->rew.gamma = 0.99f;
    s->rew.hp = s->rew.harvest = s->rew.luck = 0.0f;
    s->rew.materials = s->rew.items = s->rew.pivot = 0.0f;
    s->rew.wave_scale = 0.0f;
    s->rew.wave = R_WAVE;
    s->rew.damage = 0.0f;
    s->rew.auto_role = 0.0f;
    s->rew.scale = 1.0f;
    s->rew.decay_mult = 1.0f;
    s->rew.kill = R_KILL;
    s->rew.herd = R_HERD;
    s->rew.dmg = R_DMG;
    s->rew.regen = R_REGEN;
    s->rew.win = R_WIN;
    s->rew.death = R_DEATH;
    s->rew.buy = R_BUY;
    s->rew.upgrade = R_UPGRADE;
    s->rew.dodge = R_DODGE;
    s->rew.gold = 0.0f;
    s->rew.wave_drip_max = 0.0f;
    s->rew.terminal_phi_cap = 0.0f;
    s->rew.dmg_norm = 0;
    s->rew.concave = 0;
    s->rew.anchor_init = 0;
    s->rew.rw_pad[0] = 0;
    s->rew.decay_steps = (bt_u64)0;
    for (int k = 0; k < BT_RW_NITEMS; k++) s->rew.item_w[k] = 0.0f;
    for (int k = 0; k < BT_RW_NPIVOT; k++) s->rew.pivot_family[k] = 0xFFFFu;
    s->rew.guide_char = (unsigned short)BT_RW_GUIDE_ALL;
    s->rew.harvest_max_wave = 0;
    s->rew.late_wave = BT_WAVES;
    s->rew.on = 0;
}

#ifdef PUF_BACKEND
#define BT_RW_NUM(field, key, def) \
    s->rew.field = ((it = dict_find(kv, key)) != NULL) ? (float)it->value : (def)
BT_HOST_ONLY(static inline void bt_reward_cfg_init(BT_DEVICE BtState* s, Dict* kv) {
    bt_reward_cfg_off(s);
    DictItem* it;
    BT_RW_NUM(gamma, "rw_gamma", 0.99f);
    BT_RW_NUM(hp, "rw_hp", 0.0f);
    BT_RW_NUM(harvest, "rw_harvest", 0.0f);
    BT_RW_NUM(luck, "rw_luck", 0.0f);
    BT_RW_NUM(materials, "rw_materials", 0.0f);
    BT_RW_NUM(items, "rw_items", 0.0f);
    BT_RW_NUM(pivot, "rw_pivot", 0.0f);
    BT_RW_NUM(wave_scale, "rw_wave_scale", 0.0f);
    BT_RW_NUM(wave, "rw_wave", R_WAVE);
    BT_RW_NUM(damage, "rw_damage", 0.0f);
    BT_RW_NUM(auto_role, "rw_auto_role", 0.0f);
    BT_RW_NUM(scale, "rw_scale", BT_RW_DEFAULT_SCALE);
    BT_RW_NUM(kill, "rw_kill", R_KILL);
    BT_RW_NUM(herd, "rw_herd", R_HERD);
    BT_RW_NUM(dmg, "rw_dmg", R_DMG);
    BT_RW_NUM(regen, "rw_regen", R_REGEN);
    BT_RW_NUM(win, "rw_win", R_WIN);
    BT_RW_NUM(death, "rw_death", R_DEATH);
    BT_RW_NUM(buy, "rw_buy", R_BUY);
    BT_RW_NUM(upgrade, "rw_upgrade", R_UPGRADE);
    BT_RW_NUM(dodge, "rw_dodge", R_DODGE);
    BT_RW_NUM(gold, "rw_gold", 0.0f);
    BT_RW_NUM(wave_drip_max, "rw_wave_drip_max", 0.0f);
    BT_RW_NUM(terminal_phi_cap, "rw_terminal_phi_cap", 0.0f);
    it = dict_find(kv, "rw_dmg_norm");
    s->rew.dmg_norm = (it != NULL && it->value != 0.0) ? 1 : 0;
    it = dict_find(kv, "rw_concave");
    s->rew.concave = (it != NULL && it->value != 0.0) ? 1 : 0;
    it = dict_find(kv, "rw_anchor_init");
    s->rew.anchor_init = (it != NULL && it->value != 0.0) ? 1 : 0;
    s->rew.rw_pad[0] = 0;
    it = dict_find(kv, "rw_decay_steps");
    s->rew.decay_steps = (it != NULL && it->value > 0.0) ? (bt_u64)it->value : (bt_u64)0;
    s->rew.decay_mult = 1.0f;
    it = dict_find(kv, "rw_harvest_max_wave");
    s->rew.harvest_max_wave = (it != NULL && it->value > 0.0) ? (int)it->value : 0;
    it = dict_find(kv, "rw_late_wave");
    s->rew.late_wave = it ? (int)it->value : BT_WAVES;

    it = dict_find(kv, "rw_guide_character");
    if (it != NULL && it->str != NULL && it->str[0] != '\0') {
        if (strcmp(it->str, "none") == 0 || strcmp(it->str, "off") == 0) {
            s->rew.guide_char = (unsigned short)BT_RW_GUIDE_NONE;
        } else if (strcmp(it->str, "all") == 0) {
            s->rew.guide_char = (unsigned short)BT_RW_GUIDE_ALL;
        } else {
            s->rew.guide_char = bt_character_id_from_name(it->str);
        }
    } else {
        s->rew.guide_char = (unsigned short)BT_RW_GUIDE_ALL;
    }

    for (int k = 0; k < BT_RW_NITEMS; k++) {
        char key[48];
        snprintf(key, sizeof(key), "rw_%s", BT_RW_ITEM_KEY[k]);
        it = dict_find(kv, key);
        if (it == NULL) it = dict_find(kv, BT_RW_ITEM_KEY[k]);
        s->rew.item_w[k] = (it != NULL) ? (float)it->value : 0.0f;
    }
    for (int k = 0; k < BT_RW_NPIVOT; k++) {
        char key[16];
        snprintf(key, sizeof(key), "rw_pivot_%d", k + 1);
        it = dict_find(kv, key);
        if (it == NULL || it->str == NULL || it->str[0] == '\0') continue;
        int row = bt_weapon_index_from_id(it->str);
        if (row == (int)BT_WEAPON_NONE || row < 0 || row >= BT_NWEAPONS) continue;
        s->rew.pivot_family[k] = BT_WEAPONS[row].family;
    }
    int on = s->rew.hp != 0.0f || s->rew.harvest != 0.0f || s->rew.luck != 0.0f ||
             s->rew.materials != 0.0f || s->rew.items != 0.0f || s->rew.pivot != 0.0f ||
             s->rew.damage != 0.0f || s->rew.auto_role != 0.0f;
    for (int k = 0; k < BT_RW_NITEMS; k++) if (s->rew.item_w[k] != 0.0f) on = 1;
    s->rew.on = on;
})
#undef BT_RW_NUM
#else
BT_HOST_ONLY(static inline void bt_reward_cfg_init(BT_DEVICE BtState* s, void* kv) {
    (void)kv;
    bt_reward_cfg_off(s);
})
#endif
