#ifndef BT_PHYSICS_GRID_H
#define BT_PHYSICS_GRID_H

enum {
    BT_PHYS_GRID_WORDS = (BT_PHYS_MAX_BODIES + 31) / 32,
    BT_PHYS_GRID_SIDE = 32,
    BT_PHYS_GRID_THRESHOLD = 16,
    BT_PHYS_ORDER_CACHE = 512,
    BT_PHYS_CONTACT_CACHE = 256
};

typedef struct {
    unsigned int cells[2 * BT_PHYS_GRID_SIDE][BT_PHYS_GRID_WORDS];
    unsigned int previous[BT_PHYS_MAX_BODIES];
    unsigned int rows[BT_PHYS_GRID_WORDS], columns[BT_PHYS_GRID_WORDS];
    unsigned int occupied;
} BtPhysGrid;

BT_HD static inline int bt_phys_first_bit(unsigned int bits) {
#if defined(__CUDA_ARCH__)
    return __ffs((int)bits) - 1;
#else
    return __builtin_ctz(bits);
#endif
}

BT_HD static inline int bt_phys_grid_cell(float x) {
    return (int)fminf(fmaxf(x * (1.0f / 64.0f), 0.0f), (float)(BT_PHYS_GRID_SIDE - 1));
}

BT_HD static inline void bt_phys_grid_index(BtPhysGrid *g, const BtPhysWorld *w, int word) {
    g->occupied |= 1u << word;
    for (int c = 0; c < 2 * BT_PHYS_GRID_SIDE; ++c) g->cells[c][word] = 0;
    for (unsigned int bits = g->columns[word]; bits; bits &= bits - 1) {
        int i = 32 * word + bt_phys_first_bit(bits);
        const BtPhysicsBody *b = &w->bodies[i];
        if (!b->active) continue;
        unsigned int bit = 1u << (i & 31);
        BtPhysRect r = bt_phys_shape_aabb(*b, b->pos);
        for (int x = bt_phys_grid_cell(r.x); x <= bt_phys_grid_cell(r.x + r.w); ++x)
            g->cells[x][word] |= bit;
        for (int y = bt_phys_grid_cell(r.y); y <= bt_phys_grid_cell(r.y + r.h); ++y)
            g->cells[BT_PHYS_GRID_SIDE + y][word] |= bit;
    }
}

BT_HD static inline void bt_phys_grid_row(BtPhysWorld *w, const BtPhysGrid *g, int i) {
    const BtPhysicsBody *a = &w->bodies[i];
    BtPhysRect r = a->active ? bt_phys_shape_aabb(*a, a->pos) : bt_phys_rect(0, 0, 0, 0);
    int x0 = bt_phys_grid_cell(r.x), x1 = bt_phys_grid_cell(r.x + r.w);
    int y0 = bt_phys_grid_cell(r.y), y1 = bt_phys_grid_cell(r.y + r.h);
    unsigned int previous = g->previous[i];
    for (unsigned int cols = g->occupied & (~0u << (i >> 5)); cols; cols &= cols - 1) {
        int word = bt_phys_first_bit(cols);
        unsigned int xs = 0, ys = 0;
        for (int x = x0; x <= x1; ++x) xs |= g->cells[x][word];
        for (int y = y0; y <= y1; ++y) ys |= g->cells[BT_PHYS_GRID_SIDE + y][word];
        /* A separated pair must still release its slot in scan order. Folding
         * old columns modulo 32 only adds candidates to the exact test. */
        unsigned int candidates = (xs & ys) | (previous & g->columns[word]);
        if (word == (i >> 5)) candidates &= ~1u << (i & 31);
        for (; candidates; candidates &= candidates - 1) {
            int j = 32 * word + bt_phys_first_bit(candidates);
            int pi = bt_phys_pair_index(i, j);
            if (bt_phys_body_pair_live(w, i, j, r)) bt_phys_pool_claim(w, i, j, pi);
            else bt_phys_pair_release(w, pi);
        }
    }
}

BT_HD static inline int bt_phys_grid_update(BtPhysWorld *w, int n, unsigned short *old) {
    int count = w->active_pair_count <= BT_PHYS_ORDER_CACHE ? w->active_pair_count : -1;
    unsigned int last = w->born_counter;
    BtPhysGrid g;
    g.occupied = 0;
    int words = (n + 31) / 32;
    for (int i = bt_phys_next_body(w, 0); i < n; i = bt_phys_next_body(w, i + 1)) g.previous[i] = 0;
    for (int word = 0; word < words; ++word) g.rows[word] = g.columns[word] = 0;
    for (int k = 0; k < w->active_pair_count; ++k) {
        int slot = w->active_pairs[k];
        const BtPhysPair *p = &w->pairs[slot];
        if (k < count) {
            unsigned int stamp = p->born;
            if (stamp > last || stamp == 0) count = -1;
            last = stamp - 1;
            old[k] = (unsigned short)slot;
        }
        if (p->a < n && p->b < n) {
            g.previous[p->a] |= 1u << (p->b & 31);
            g.columns[p->b >> 5] |= 1u << (p->b & 31);
        }
        bt_phys_pair_retire(w, slot, n);
    }
    w->active_pair_count = 0;
    for (int i = bt_phys_next_body(w, 0); i < n; i = bt_phys_next_body(w, i + 1)) {
        unsigned int bit = 1u << (i & 31);
        if (w->bodies[i].active || g.previous[i]) g.rows[i >> 5] |= bit;
        if (w->bodies[i].active) g.columns[i >> 5] |= bit;
    }
    for (int word = 0; word < words; ++word)
        if (g.columns[word]) bt_phys_grid_index(&g, w, word);
    for (int word = 0; word < words; ++word)
        for (unsigned int bits = g.rows[word]; bits; bits &= bits - 1)
            bt_phys_grid_row(w, &g, 32 * word + bt_phys_first_bit(bits));
    return count;
}

BT_HD static inline void bt_phys_restore_order(BtPhysWorld *w, const unsigned short *old,
                                             int count, unsigned int born) {
    if (count < 0 || w->born_counter < born) {
        bt_phys_sort_pairs(w);
        return;
    }
    /* New pairs are born in scan order. The solver prepends them in reverse,
     * then visits survivors in their previous order (step_2d_sw.cpp:78-85). */
    int added = 0;
    for (int k = 0; k < w->active_pair_count; ++k) {
        unsigned short slot = w->active_pairs[k];
        if (w->pairs[slot].born > born) w->active_pairs[added++] = slot;
    }
    for (int k = 0; k < added / 2; ++k) {
        unsigned short slot = w->active_pairs[k];
        w->active_pairs[k] = w->active_pairs[added - 1 - k];
        w->active_pairs[added - 1 - k] = slot;
    }
    for (int k = 0; k < count; ++k) {
        unsigned short slot = old[k];
        const BtPhysPair *p = &w->pairs[slot];
        if (p->born <= born && bt_phys_pair_slot(w, bt_phys_pair_index(p->a, p->b)) == slot)
            w->active_pairs[added++] = slot;
    }
}

BT_HD static inline void bt_phys_grid_solve(BtPhysWorld *w) {
    /* Setup fixes contact activity and body roles for every solve pass
     * (body_pair_2d_sw.cpp:411-475). Preserve the sorted pair and contact order. */
#if BT_PHYS_MAX_BODIES > 512
#error "contact cache requires at most 512 body indices"
#endif
    unsigned int entries[BT_PHYS_CONTACT_CACHE];
    int count = 0;
    for (int k = 0; k < w->active_pair_count; ++k) {
        int slot = w->active_pairs[k];
        BtPhysPair *p = &w->pairs[slot];
        if (!p->collided) continue;
        BtPhysicsBody *a, *b;
        bt_phys_pair_roles(w, p, &a, &b);
        for (int j = 0; j < p->contact_count; ++j) {
            if (!p->contacts[j].active) continue;
            if (count == BT_PHYS_CONTACT_CACHE || slot >= (1 << 14) / BT_PHYS_MAX_CONTACTS) {
                bt_phys_solve_sorted(w);
                return;
            }
            entries[count++] = ((unsigned int)(slot * BT_PHYS_MAX_CONTACTS + j) << 18)
                             | ((unsigned int)(a - w->bodies) << 9) | (unsigned int)(b - w->bodies);
        }
    }
    for (int it = 0; it < w->iterations; ++it) {
#if defined(__CUDA_ARCH__)
#pragma unroll 2
#endif
        for (int k = 0; k < count; ++k) {
            unsigned int e = entries[k];
            unsigned int contact = e >> 18;
            BtPhysicsBody *a = &w->bodies[(e >> 9) & 511], *b = &w->bodies[e & 511];
            BtPhysPair *p = &w->pairs[contact / BT_PHYS_MAX_CONTACTS];
            BtPhysContact *c = &p->contacts[contact % BT_PHYS_MAX_CONTACTS];
            bt_phys_solve_contact(a, b, c, bt_phys_combine_friction(a, b));
        }
    }
}

BT_HD static inline void bt_phys_grid_contacts(BtPhysWorld *w) {
    unsigned short old[BT_PHYS_ORDER_CACHE];
    unsigned int born = w->born_counter;
    int count = bt_phys_grid_update(w, bt_phys_scan_body_count(w), old);
    bt_phys_setup_pairs(w);
    bt_phys_restore_order(w, old, count, born);
    bt_phys_grid_solve(w);
}
#endif
