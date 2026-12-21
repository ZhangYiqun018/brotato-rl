#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include "../brotato_state.h"

static void capture(const BtState& state);

// bt_core_step 在返回终止标记前重置整局，最后一个串行阶段仍可读取致死帧。
#define BT_SERIAL(...) do { if (s->done) capture(*s); __VA_ARGS__ } while (0)
#include "../brotato_core.h"

using Counts = std::map<std::string, int>;
static BtState state;
static std::map<int, Counts> waves;
static Counts items, weapons;
static unsigned enemies, pickups, coins;
static int materials, consumables, crates, damage, ticks;
static int values[BT_MAX_MAT];

static void capture(const BtState& s) {
    damage = (int)s.dmg_taken;
    if (enemies != s.e_act_next) {
        unsigned seen = 0;
        for (int i = 0; i < s.e_used; ++i) {
            if (s.e_act[i] < enemies || (!s.ealive[i] && !s.edying[i])) continue;
            ++seen;
            if (!s.eneutral[i]) ++waves[s.wave][BT_KIND_ID[s.ekind[i]]];
        }
        if (seen != s.e_act_next - enemies) std::abort();
        enemies = s.e_act_next;
    }
    if (pickups != s.con_seq_next) {
        unsigned seen = 0;
        for (int i = 0; i < s.con_used; ++i) {
            if (s.con_seq[i] < pickups || !s.conalive[i]) continue;
            ++seen;
            if (bt_loot_counts_toward_wave(s.conkind[i])) ++crates;
            else ++consumables;
        }
        if (seen != s.con_seq_next - pickups) std::abort();
        pickups = s.con_seq_next;
    }
    unsigned seen = 0;
    for (int i = 0; i < s.mat_used; ++i) {
        if (!s.matalive[i]) continue;
        if (s.mat_seq[i] >= coins) {
            ++seen;
            values[i] = 0;
        }
        materials += std::max(0, (int)s.matval[i] - values[i]);
        values[i] = s.matval[i];
    }
    if (seen != s.mat_seq_next - coins) std::abort();
    coins = s.mat_seq_next;
}

static int choose(const BtState& s, bool& rerolled) {
    if (s.shop_go_pending) return BT_ACT_HOLD;
    if (s.phase == 2) return s.crate_kind == BT_SHOP_NONE ? 0 : BT_ACT_CRATE_RECYCLE;
    if (s.phase == 1) {
        for (int i = 0; i < 4; ++i) {
            int id = s.shop_id[i];
            if (s.shop_kind[i] == BT_SHOP_ITEM) ++items[std::to_string(BT_ITEMS[id].tier)];
            if (s.shop_kind[i] == BT_SHOP_WEAPON) ++weapons[std::to_string(BT_WEAPONS[id].tier)];
        }
        if (rerolled) return BT_ACT_SKIP;
        rerolled = true;
        return BT_ACT_REROLL;
    }
    waves.try_emplace(s.wave);
    if (s.time_left > 0) ++ticks;
    constexpr int cycle[] = {3, 5, 7, 1};
    return cycle[(s.tick_in_wave / 90) % 4];
}

static void emit(const Counts& counts) {
    std::printf("{");
    bool first = true;
    for (const auto& [name, n] : counts) {
        std::printf("%s\"%s\":%d", first ? "" : ",", name.c_str(), n);
        first = false;
    }
    std::printf("}");
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const auto seed = std::strtoull(argv[1], nullptr, 10);
    const int limit = std::atoi(argv[2]);
    const int wave_start = std::atoi(argv[3]);
    if (wave_start != 1 && wave_start != 11) return 2;
    bt_core_init_rng(&state, seed, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0);
    state.endless = 1;
    state.start_wave = wave_start;
    state.difficulty = 6;
    state.particles_rng = 0;
    state.rng_ready = 0;
    bt_core_reset(&state);
    std::printf("{\"events\":[");
    for (int i = 0; i < BT_ELITE_EVENTS; ++i) {
        const char* id = state.elite_type[i] ? "" : BT_KIND_ID[state.elite_kind[i]];
        std::printf("%s[%d,%d,\"%s\"]", i ? "," : "", state.elite_wave[i], state.elite_type[i], id);
    }
    std::printf("],");
    enemies = state.e_act_next;
    float obs[BT_OBS_SIZE], reward, terminal = 0;
    bool rerolled = false;
    for (int i = 0; i < limit; ++i) {
        int action = choose(state, rerolled);
        bt_core_step(&state, action, obs, &reward, &terminal);
        if (terminal) break;
        capture(state);
    }
    std::printf("\"dead\":%s,\"ticks\":%d,\"damage\":%d,\"materials\":%d,"
                "\"consumables\":%d,\"crates\":%d,\"items\":",
                terminal ? "true" : "false", ticks, damage, materials, consumables, crates);
    emit(items);
    std::printf(",\"weapons\":");
    emit(weapons);
    std::printf(",\"waves\":{");
    for (const auto& [wave, kinds] : waves) {
        std::printf("%s\"%d\":", wave == wave_start ? "" : ",", wave);
        emit(kinds);
    }
    std::puts("}}");
}
