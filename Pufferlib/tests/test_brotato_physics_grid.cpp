#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../ocean/brotato/brotato_core.h"
#include "../ocean/brotato/brotato_physics_grid.h"

static BtState state;
static BtPhysWorld reference, candidate;

static bool compare_steps(const char *name, int steps) {
    candidate = reference;
    for (int t = 0; t < steps; ++t) {
        bt_phys_step(&reference);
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
    bt_core_init_rng(&state, 1, 0, 1, BT_CHARACTER_DEMON,
                     bt_weapon_id_from_name("weapon_ghost_scepter_1"), 1);
    state.invulnerable = 1;
    state.start_wave = 20;
    state.endless = 1;
    bt_core_reset(&state);
    float obs[BT_OBS_SIZE], reward, terminal;
    for (int t = 0; t < 1300; ++t) bt_core_step(&state, 0, obs, &reward, &terminal);
    reference = state.phys;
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
