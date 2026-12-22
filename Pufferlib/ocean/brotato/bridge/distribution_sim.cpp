#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include "../brotato_state.h"

static void capture(const BtState& state);
static void spawn(const BtState& state, int slot);
static void shot(const BtState& state);
#define BT_SPAWN_OBSERVER(s, slot) spawn(*(s), (slot))
#define BT_SHOT_OBSERVER(s) shot(*(s))

// bt_core_step 在返回终止标记前重置整局，最后一个串行阶段仍可读取致死帧。
#define BT_SERIAL(...) do { if (s->done) capture(*s); __VA_ARGS__ } while (0)
#include "../brotato_core.h"

using Counts = std::map<std::string, int>;
static BtState state;
static std::map<int, Counts> waves;
static Counts items, weapons;
static unsigned pickups, coins;
static int consumables, crates, ticks;
static long long materials, damage;
static int values[BT_MAX_MAT];
struct Wave {
    int ticks, materials, consumables, crates, projectiles, elites, bosses, horde, dropped;
    float duration;
    std::map<std::string, std::array<long long, 5>> stats;
};
static std::map<int, Wave> measurements;
static int until_wave;

static void shot(const BtState& s) {
    if (until_wave && !s.done) ++measurements[s.wave].projectiles;
}

// 敌人池满时，同一个槽位可能在一帧内多次复用。
static void spawn(const BtState& s, int i) {
    if (s.eneutral[i] || s.done) return;
    const char* id = BT_KIND_ID[s.ekind[i]];
    ++waves[s.wave][id];
    if (!until_wave) return;
    auto& wave = measurements[s.wave];
    wave.elites += s.eelite[i] == 1;
    wave.bosses += s.eelite[i] == 2;
    auto& totals = wave.stats[id];
    if (!totals[0]) {
        totals[3] = (long long)s.emax[i];
        totals[4] = (long long)s.edmg[i];
    }
    ++totals[0];
    totals[1] += (long long)s.emax[i];
    totals[2] += (long long)s.edmg[i];
}

static void check_events(const BtState& s, const char* name, unsigned seen, unsigned expected) {
    if (seen == expected) return;
    std::fprintf(stderr, "第 %d 波第 %d 帧 %s 数量不符，记录 %u，生成 %u\n",
                 s.wave, s.tick_in_wave, name, seen, expected);
    std::exit(1);
}

static void capture(const BtState& s) {
    if (s.shop_go_pending) return;
    auto& wave = measurements[s.wave];
    wave.duration = s.wave_duration;
    wave.dropped = s.pr_dropped;
    wave.horde = s.is_horde_wave;
    damage = (long long)s.dmg_taken;
    if (pickups != s.con_seq_next) {
        unsigned seen = 0;
        for (int i = 0; i < s.con_used; ++i) {
            if (s.con_seq[i] < pickups) continue;
            ++seen;
            if (bt_loot_counts_toward_wave(s.conkind[i])) { ++crates; ++wave.crates; }
            else { ++consumables; ++wave.consumables; }
        }
        check_events(s, "消耗品", seen, s.con_seq_next - pickups);
        pickups = s.con_seq_next;
    }
    unsigned seen = 0;
    for (int i = 0; i < s.mat_used; ++i) {
        // 同帧拾取会清除存活位，生成序号与面值保留到下次复用。
        if (!s.matalive[i] && s.mat_seq[i] < coins) continue;
        if (s.mat_seq[i] >= coins) {
            ++seen;
            values[i] = 0;
        }
        int added = std::max(0, (int)s.matval[i] - values[i]);
        materials += added;
        wave.materials += added;
        values[i] = s.matval[i];
    }
    check_events(s, "材料", seen, s.mat_seq_next - coins);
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
    if (s.time_left > 0) { ++ticks; ++measurements[s.wave].ticks; }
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

static void emit_waves() {
    std::printf(",\"by_wave\":{");
    for (const auto& [id, w] : measurements) {
        std::printf("%s\"%d\":{\"ticks\":%d,\"duration\":%g,\"materials\":%d,"
                    "\"consumables\":%d,\"crates\":%d,\"projectiles\":%d,\"dropped\":%d,"
                    "\"elites\":%d,\"bosses\":%d,\"horde\":%d,\"invulnerable\":%d,"
                    "\"factor\":%.15g,\"stats\":{", id == measurements.begin()->first ? "" : ",",
                    id, w.ticks, w.duration, w.materials, w.consumables, w.crates,
                    w.projectiles, w.dropped, w.elites, w.bosses, w.horde,
                    state.invulnerable, bt_loot_endless_factor(id));
        bool first = true;
        for (const auto& [name, t] : w.stats) {
            std::printf("%s\"%s\":[%lld,%lld,%lld,%lld,%lld]", first ? "" : ",", name.c_str(),
                        t[0], t[1], t[2], t[3], t[4]);
            first = false;
        }
        std::printf("}}");
    }
    std::printf("}");
}

int main(int argc, char** argv) {
    if (argc < 4 || argc > 6) return 2;
    const auto seed = std::strtoull(argv[1], nullptr, 10);
    const int limit = std::atoi(argv[2]);
    const int wave_start = std::atoi(argv[3]);
    until_wave = argc >= 5 ? std::atoi(argv[4]) : 0;
    if (wave_start < 1 || wave_start > 65535 || until_wave > 65535 || (until_wave ? until_wave < wave_start : wave_start != 1 && wave_start != 11)) return 2;
    bt_core_init_rng(&state, seed, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0);
    state.endless = 1;
    state.invulnerable = until_wave > 0;
    state.order_hurts = argc == 6 && std::atoi(argv[5]) != 0;
    state.start_wave = wave_start;
    state.difficulty = 6;
    state.particles_rng = 0;
    state.rng_ready = 0;
    bt_core_reset(&state);
    std::printf("{\"events\":[");
    bool first_event = true;
    for (int i = 0; i < BT_ELITE_EVENTS; ++i) {
        if (!state.elite_wave[i]) continue;
        const char* id = state.elite_type[i] ? "" : BT_KIND_ID[state.elite_kind[i]];
        std::printf("%s[%d,%d,\"%s\"]", first_event ? "" : ",", state.elite_wave[i], state.elite_type[i], id);
        first_event = false;
    }
    std::printf("],");
    float obs[BT_OBS_SIZE], reward, terminal = 0;
    bool rerolled = false;
    for (int i = 0; i < limit; ++i) {
        if (state.wave == until_wave && state.phase == 1 && !state.shop_go_pending) break;
        int action = choose(state, rerolled);
        bt_core_step(&state, action, obs, &reward, &terminal);
        if (terminal) break;
        capture(state);
    }
    std::printf("\"dead\":%s,\"ticks\":%d,\"damage\":%lld,\"materials\":%lld,"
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
    std::printf("}");
    if (until_wave) {
        if (!terminal && (state.wave != until_wave || state.phase != 1 || state.shop_go_pending)) {
            std::fprintf(stderr, "wave=%d phase=%d ticks=%d\n", state.wave, state.phase, ticks);
            return 1;
        }
        emit_waves();
    }
    std::puts("}");
}
