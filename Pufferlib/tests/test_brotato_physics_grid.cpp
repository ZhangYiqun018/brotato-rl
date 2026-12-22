#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_physics_grid.h"

static BtState state;
static BtPhysWorld reference, candidate;

static void prepare_contacts(int cluster, int isolated_pairs) {
    bt_phys_world_init(&reference, BT_DT, 8);
    reference.body_count = cluster + 2 * isolated_pairs;
    for (int i = 0; i < reference.body_count; ++i) {
        float x = i < cluster ? 100.f + i : 200.f + 100.f * ((i - cluster) / 2) + (i & 1);
        BtPhysicsBody &body = reference.bodies[i];
        body = bt_phys_body_circle(bt_v2(x, 100.f), bt_v2zero(), 20.f, 1.f, 1, 1, BT_PHYS_MODE_CHARACTER);
        body.vel = bt_v2(-i, i);
        body.friction = 0.1f;
    }
    bt_phys_begin_step(&reference);
    bt_phys_update_pairs(&reference);
    bt_phys_setup_pairs(&reference);
    bt_phys_sort_pairs(&reference);
}

static bool compare_contact_limit(int isolated_pairs) {
    prepare_contacts(23, isolated_pairs);
    int active = 0;
    for (int k = 0; k < reference.active_pair_count; ++k) {
        const BtPhysPair &p = reference.pairs[reference.active_pairs[k]];
        if (!p.collided) continue;
        for (int j = 0; j < p.contact_count; ++j) active += p.contacts[j].active;
    }
    if (active != 253 + isolated_pairs) return false;
    candidate = reference;
    bt_phys_solve_sorted(&reference);
    bt_phys_grid_solve(&candidate);
    return std::memcmp(&reference, &candidate, sizeof(reference)) == 0;
}

static bool compare_steps(const char *name, int steps) {
    candidate = reference;
    for (int t = 0; t < steps; ++t) {
        unsigned short gap = reference.gap_end;
        reference.gap_end = 0;
        bt_phys_step(&reference);
        reference.gap_end = gap;
        bt_phys_begin_step(&candidate);
        bt_phys_grid_contacts(&candidate);
        bt_phys_integrate_velocities(&candidate);
        if (std::memcmp(&reference, &candidate, sizeof(reference)) == 0) continue;
        std::fprintf(stderr, "%s step %d: physics state mismatch\n", name, t);
        return false;
    }
    return true;
}

int main() {
    for (int pairs : {15, 16, 17}) {
        prepare_contacts(32, pairs);
        if (reference.active_pair_count != 496 + pairs) return 1;
        // Reuse a released slot later in the same scan (step_2d_sw.cpp:78-85).
        reference.bodies[32].active = 0;
        reference.bodies[33].pos = reference.bodies[34].pos;
        if (!compare_steps("order cache boundary", 3)) return 1;
    }
    for (int pairs : {2, 3, 4}) {
        if (compare_contact_limit(pairs)) continue;
        std::fprintf(stderr, "solver mismatch at %d contacts\n", 253 + pairs);
        return 1;
    }
    bt_phys_world_init(&reference, BT_DT, 8);
    reference.body_count = BT_PHYS_MAX_BODIES;
    for (int i = 0; i < reference.body_count; i++) reference.bodies[i].active = 0;
    for (int i : {256, BT_PHYS_MAX_BODIES - 1}) {
        reference.bodies[i] = bt_phys_body_circle(bt_v2(i == 256 ? 100.f : 126.f, 100.f),
            bt_v2zero(), 20.f, 1.f, 1, 1, BT_PHYS_MODE_CHARACTER);
    }
    if (!compare_steps("wide contact indices", 2)) return 1;
    bt_core_init_rng(&state, 1, 0, 1, BT_CHARACTER_DEMON,
                     bt_weapon_id_from_name("weapon_ghost_scepter_1"), 1);
    state.invulnerable = 1;
    state.start_wave = 20;
    state.endless = 1;
    bt_core_reset(&state);
    float obs[BT_OBS_SIZE], reward, terminal;
    for (int t = 0; t < 1300; ++t) bt_core_step(&state, 0, obs, &reward, &terminal);
    reference = state.phys;
    if (reference.gap_begin == 0 || reference.gap_begin >= reference.gap_end) return 1;
    if (reference.active_pair_count < BT_PHYS_GRID_THRESHOLD) return 1;
    if (!compare_steps("dense", 40)) return 1;
    reference = state.phys;
    for (int i = 0; i < BT_MAX; i += 3) reference.bodies[i].active = 0;
    if (!compare_steps("inactive", 4)) return 1;
    for (int n : {65, 64, 33, 32, 31, 0}) {
        reference = state.phys;
        reference.body_count = n;
        if (!compare_steps("shrink", 2)) return 1;
    }
    reference = state.phys;
    std::reverse(reference.active_pairs, reference.active_pairs + reference.active_pair_count);
    if (!compare_steps("unsorted", 2)) return 1;
    reference = state.phys;
    reference.born_counter = ~0u;
    for (int i = 0; i < BT_MAX; ++i) reference.bodies[i].pos = bt_v2(64.0f, 64.0f);
    if (!compare_steps("wrap", 1) || reference.born_counter == ~0u) return 1;
    if (reference.active_pair_count <= BT_PHYS_ORDER_CACHE) return 1;
    if (!compare_steps("order cache overflow", 3)) return 1;
    std::puts("PASS: dense and boundary physics states match the serial scan");
    return 0;
}
