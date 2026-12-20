#pragma once

enum BtAnglerfishState {
    BT_ANGLER_CHILLING = 0,
    BT_ANGLER_CHASING = 1,
    BT_ANGLER_CHARGING = 2,
    BT_ANGLER_RECOVERING = 3,
    BT_ANGLER_DECIDING = 4,
};

BT_HD static int bt_anglerfish_enabled(int kind) {
    return BT_KIND_ANGLERFISH[kind].enabled != 0;
}

BT_HD static void bt_anglerfish_reset_boost_timers(BT_DEVICE BtState* s, int slot, int kind) {
    BT_CONST_PTR(BtAnglerfish) A = &BT_KIND_ANGLERFISH[kind];
    s->eangler_delay[slot] = A->delay_frames;
    s->ebtimer[slot] = A->boost_cd;
}

BT_HD static void bt_anglerfish_reset_attack_data(BT_DEVICE BtState* s, int slot, int kind) {
    s->eangler_long[slot] = 0;
    s->eboost_n[slot] = 0;
    if (!s->edying[slot]) bt_egeom_refresh(s, slot);
}

BT_HD static void bt_anglerfish_switch_state(BT_DEVICE BtState* s, int slot, int kind, int state) {
    BT_CONST_PTR(BtAnglerfish) A = &BT_KIND_ANGLERFISH[kind];
    s->eangler_state[slot] = (unsigned char)state;
    if (state == BT_ANGLER_CHILLING) {
        bt_anglerfish_reset_boost_timers(s, slot, kind);
        *bt_pool_mvflag(s, s->e_instance[slot], BT_MAX_STATES) &= (unsigned char)~1u;
        bt_anglerfish_reset_attack_data(s, slot, kind);
        return;
    }
    if (state == BT_ANGLER_CHASING) {
        s->ebonus[slot] = BT_MOV_ROOT[kind].p1 +
            (float)s->enboost[slot] * BT_KIND_SELFBOOST[kind].speed;
        return;
    }
    if (state == BT_ANGLER_CHARGING) {
        bt_anglerfish_reset_boost_timers(s, slot, kind);
        return;
    }
    if (state == BT_ANGLER_RECOVERING) {
        bt_anglerfish_reset_boost_timers(s, slot, kind);
        s->ebonus[slot] = 0.0f;
        s->eangler_state_timer[slot] = A->recovering_frames;
        return;
    }
    bt_anglerfish_reset_boost_timers(s, slot, kind);
    s->ebonus[slot] = 0.0f;
    s->eangler_state_timer[slot] = A->deciding_frames;
}

BT_HD static void bt_anglerfish_spawn(BT_DEVICE BtState* s, int slot, int kind) {
    if (!bt_anglerfish_enabled(kind)) return;
    s->eangler_state[slot] = BT_ANGLER_CHILLING;
    s->eangler_delay[slot] = 0.0f;
    s->eangler_state_timer[slot] = 0.0f;
    s->eangler_long[slot] = 0;
    s->enboost[slot] = 0;
    s->ebonus[slot] = 0.0f;
    s->ebtimer[slot] = BT_KIND_ANGLERFISH[kind].boost_cd;
    *bt_pool_mvflag(s, s->e_instance[slot], BT_MAX_STATES) &= (unsigned char)~1u;
}

BT_HD static void bt_anglerfish_on_detected_player(BT_DEVICE BtState* s, int slot, int kind) {
    if (!bt_anglerfish_enabled(kind)) return;
    bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_CHASING);
}

BT_HD static void bt_anglerfish_apply_attack(BT_DEVICE BtState* s, int slot, int kind,
                                             BT_DEVICE BtAttack* attack) {
    if (!bt_anglerfish_enabled(kind)) return;
    BT_CONST_PTR(BtAnglerfish) A = &BT_KIND_ANGLERFISH[kind];
    float boosts = (float)s->enboost[slot];
    attack->max_range = A->initial_max_range + BT_KIND_SELFBOOST[kind].speed * boosts * A->max_range_mul;
    attack->charge_duration = A->initial_charge_duration +
        BT_KIND_SELFBOOST[kind].speed * boosts / A->charge_duration_divisor;
    attack->charge_speed = A->initial_charge_speed +
        BT_KIND_SELFBOOST[kind].speed * boosts * A->charge_speed_mul;
}

BT_HD static void bt_anglerfish_started_charging(BT_DEVICE BtState* s, int slot, int kind) {
    if (bt_anglerfish_enabled(kind)) bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_CHARGING);
}

BT_HD static void bt_anglerfish_entered_long_cooldown(BT_DEVICE BtState* s, int slot, int kind) {
    if (bt_anglerfish_enabled(kind)) s->eangler_long[slot] = 1;
}

BT_HD static void bt_anglerfish_finished_charging(BT_DEVICE BtState* s, int slot, int kind) {
    if (!bt_anglerfish_enabled(kind) || s->eangler_state[slot] != BT_ANGLER_CHARGING) return;
    if (s->eangler_long[slot]) {
        bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_RECOVERING);
        s->eangler_long[slot] = 0;
        return;
    }
    bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_CHASING);
}

BT_HD static void bt_anglerfish_boost_self(BT_DEVICE BtState* s, int slot, int kind) {
    if (!bt_anglerfish_enabled(kind)) return;
    if (!(*bt_pool_mvflag(s, s->e_instance[slot], BT_MAX_STATES) & 1u)) return;
    if ((int)s->enboost[slot] >= (int)BT_KIND_SELFBOOST[kind].max_boosts) return;
    bt_enemy_self_boost(s, slot, kind);
}

BT_HD static void bt_anglerfish_hit(BT_DEVICE BtState* s, int slot, int kind) {
    if (!bt_anglerfish_enabled(kind)) return;
    s->enboost[slot] = 0;
    s->eangler_long[slot] = 0;
    s->eshots[slot] = 0;
    s->e_move_locked[slot] = 0;
    bt_anglerfish_reset_attack_data(s, slot, kind);
    bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_DECIDING);
}

BT_HD static void bt_anglerfish_tick(BT_DEVICE BtState* s, int slot, int kind) {
    if (!bt_anglerfish_enabled(kind)) return;
    int state = (int)s->eangler_state[slot];
    if (state == BT_ANGLER_CHASING) {
        if (s->eangler_delay[slot] >= 0.0f) {
            s->eangler_delay[slot] -= 1.0f;
            return;
        }
        s->ebtimer[slot] -= 1.0f;
        if (s->ebtimer[slot] <= 0.0f) {
            bt_anglerfish_boost_self(s, slot, kind);
            s->ebtimer[slot] = BT_KIND_ANGLERFISH[kind].boost_cd;
        }
        return;
    }
    if (state == BT_ANGLER_RECOVERING) {
        s->eangler_state_timer[slot] -= 1.0f;
        if (s->eangler_state_timer[slot] <= 0.0f) bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_CHASING);
        return;
    }
    if (state == BT_ANGLER_DECIDING) {
        s->eangler_state_timer[slot] -= 1.0f;
        if (s->eangler_state_timer[slot] <= 0.0f) bt_anglerfish_switch_state(s, slot, kind, BT_ANGLER_CHILLING);
    }
}
