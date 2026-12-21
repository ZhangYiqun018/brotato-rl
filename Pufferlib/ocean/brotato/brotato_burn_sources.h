#pragma once

BT_HD static void bt_burn_sources_clear(BT_DEVICE BtState* s, int enemy) {
    while (s->burn_head[enemy]) {
        unsigned short id = s->burn_head[enemy];
        BT_DEVICE BtBurnSource* b = &s->burn_sources[id - 1];
        s->burn_head[enemy] = b->next;
        b->next = s->burn_free;
        s->burn_free = id;
    }
}

/* unit.gd:824-842,894-900: all sources share one timer, each expires independently. */
BT_HD static void bt_burn_sources_refresh(BT_DEVICE BtState* s, int enemy, int tick) {
    float damage = 0.0f;
    int longest = 0;
    BT_DEVICE unsigned short* link = &s->burn_head[enemy];
    while (*link) {
        unsigned short id = *link;
        BT_DEVICE BtBurnSource* b = &s->burn_sources[id - 1];
        if (tick && --b->ticks == 0) {
            *link = b->next;
            b->next = s->burn_free;
            s->burn_free = id;
            continue;
        }
        damage += b->damage;
        if (b->ticks > longest) longest = b->ticks;
        link = &b->next;
    }
    int period = (int)bt_burn_period_frames(s);
    int phase = !tick && period > 0 ? (int)s->eburn[enemy] % period : 0;
    s->eburndmg[enemy] = damage;
    s->eburn[enemy] = (float)(longest * period - (phase ? period - phase : 0));
}

BT_HD static void bt_apply_burn_from(BT_DEVICE BtState* s, int enemy, unsigned int source,
                                      float damage, float duration) {
    if (duration < 1.0f || damage <= 0.0f) return;
    float spread = s->scalar_effect[BT_ISTR_BURNING_SPREAD];
    if (spread > 65535.0f) s->stat_reg_overflow = 1;
    if (s->eburn[enemy] <= 0.0f) s->eburn_spread[enemy] = 0;
    if (spread > s->eburn_spread[enemy]) s->eburn_spread[enemy] = (unsigned short)bt_minf(65535.0f, spread);
    if (s->scalar_effect[BT_ISTR_BURNING_STACKS] <= 0.0f) {
        bt_apply_shared_burn(s, enemy, damage, duration);
        return;
    }
    unsigned short id = s->burn_head[enemy];
    while (id && s->burn_sources[id - 1].source != source) id = s->burn_sources[id - 1].next;
    if (!id) {
        if (s->burn_free) {
            id = s->burn_free;
            s->burn_free = s->burn_sources[id - 1].next;
        } else {
            if (s->burn_used >= BT_BURN_SOURCES) { s->stat_reg_overflow = 1; return; }
            id = ++s->burn_used;
        }
        BT_DEVICE BtBurnSource* b = &s->burn_sources[id - 1];
        b->source = source;
        b->damage = 0.0f;
        b->ticks = 0;
        b->next = s->burn_head[enemy];
        if (!b->next) bt_combat_audio_enemy_burn_apply(s, s->ekind[enemy], s->eneutral[enemy]);
        s->burn_head[enemy] = id;
    }
    BT_DEVICE BtBurnSource* b = &s->burn_sources[id - 1];
    b->damage = bt_maxf(b->damage, damage);
    if (duration > b->ticks) b->ticks = (unsigned short)duration;
    bt_burn_sources_refresh(s, enemy, 0);
}

BT_HD static void bt_apply_enemy_burn(BT_DEVICE BtState* s, int enemy, float damage, float duration) {
    bt_apply_burn_from(s, enemy, BT_WEAPON_UID_NONE, damage, duration);
}
