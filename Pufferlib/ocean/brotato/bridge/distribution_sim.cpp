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
static void direct_hit(const BtState& state, int value);
static void player_hit(const BtState& state, int value);
static void acid_pool(const BtState& state);
#define BT_DIRECT_HIT_OBSERVER(s, value) direct_hit(*(s), (int)(value))
#define BT_PLAYER_HIT_OBSERVER(s, value) player_hit(*(s), (int)(value))
#define BT_ACID_OBSERVER(s) acid_pool(*(s))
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
    int structures, pets, burning, burn_frames, steals, shifts, mapped;
    int evolution, mutants, mechs, samples, weapon_damage, weapon_range;
    int gold, parts, attack_speed;
    int direct_damage, hits, damage_taken, acid_frames, acid_pools;
    float duration;
    std::map<std::string, std::array<long long, 5>> stats;
};
static std::map<int, Wave> measurements;
static int until_wave;
static bool measure_characters;
static bool shift_active;

static void direct_hit(const BtState& s, int value) {
    if (measure_characters) measurements[s.wave].direct_damage += value;
}

static void player_hit(const BtState& s, int value) {
    if (!measure_characters) return;
    auto& wave = measurements[s.wave];
    ++wave.hits;
    wave.damage_taken += value;
    damage += value;
}

static void acid_pool(const BtState& s) {
    if (measure_characters) ++measurements[s.wave].acid_pools;
}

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
    if (!measure_characters) damage = (long long)s.dmg_taken;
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

static void measure_character(BtState& s, Wave& w) {
    if (s.acid_in_puddle) ++w.acid_frames;
    if (w.ticks == 1) {
        w.mapped = bt_wave_resource_index(&s) + 1;
        w.attack_speed = (int)bt_core_stat_read(&s, 15);
        w.evolution = (int)bt_core_stat_read(&s, BT_STAT_EVOLUTION);
        if (s.wpn_id[0] != BT_WEAPON_NONE) {
            BtPlayerWeaponStats stats;
            bt_weapon_stats(&s, 0, &stats);
            w.weapon_damage = stats.damage;
            w.weapon_range = stats.max_range;
        }
        shift_active = false;
    }
    if (s.ticks % 240 == 0) {
        float obs[BT_OBS_SIZE];
        bt_core_observe(&s, obs);
        ++w.samples;
        for (int i = 0; i < 6; ++i) {
            float camp = obs[BT_OBS_V7_ENEXT_BASE + 7*i + 3];
            w.mutants += camp < 0;
            w.mechs += camp > 0;
        }
    }
    int structures = 0, pets = 0;
    for (int i = 0; i < s.pet_n; ++i) {
        if (!s.pet_alive[i]) continue;
        if (s.pet_isstruct[i]) ++structures;
        else ++pets;
    }
    w.structures = std::max(w.structures, structures);
    w.pets = std::max(w.pets, pets);
    int burning = bt_wfx_burning_enemies(&s);
    w.burning = std::max(w.burning, burning);
    w.burn_frames += burning;
    w.parts = s.meca_parts;
    w.gold = (int)s.materials;
    w.shifts += s.enemy_slow_frames > 0 && !shift_active;
    shift_active = s.enemy_slow_frames > 0;
}

static int choose(BtState& s, bool& rerolled) {
    if (s.shop_go_pending) return BT_ACT_HOLD;
    if (s.phase == 2) return s.crate_kind == BT_SHOP_NONE ? 0 : BT_ACT_CRATE_RECYCLE;
    if (s.phase == 1) {
        for (int i = 0; i < 4; ++i) {
            int id = s.shop_id[i];
            if (s.shop_kind[i] == BT_SHOP_ITEM) ++items[std::to_string(BT_ITEMS[id].tier)];
            if (s.shop_kind[i] == BT_SHOP_WEAPON) ++weapons[std::to_string(BT_WEAPONS[id].tier)];
        }
        if (measure_characters) {
            if (measurements[s.wave].steals) return BT_ACT_SKIP;
            for (int i = 0; i < 4; ++i)
                if (bt_action_legal(&s, BT_ACT_STEAL0 + i)) return BT_ACT_STEAL0 + i;
            return BT_ACT_SKIP;
        }
        if (rerolled) return BT_ACT_SKIP;
        rerolled = true;
        return BT_ACT_REROLL;
    }
    waves.try_emplace(s.wave);
    if (s.time_left > 0) {
        ++ticks;
        auto& wave = measurements[s.wave];
        ++wave.ticks;
        if (measure_characters) measure_character(s, wave);
    }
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
        std::printf("}");
        if (measure_characters) {
            std::printf(",\"direct_damage\":%d,\"hits\":%d,\"damage_taken\":%d,"
                        "\"acid_frames\":%d,\"acid_pools\":%d",
                        w.direct_damage, w.hits, w.damage_taken, w.acid_frames, w.acid_pools);
            std::printf(",\"structures\":%d,\"pets\":%d,\"burning\":%d,\"burn_frames\":%d,"
                        "\"mutants\":%d,\"mechs\":%d,\"steals\":%d,\"shifts\":%d,"
                        "\"mapped\":%d,\"gold\":%d,\"parts\":%d,\"attack_speed\":%d,"
                        "\"samples\":%d,\"evolution\":%d,\"weapon_damage\":%d,\"weapon_range\":%d",
                        w.structures, w.pets, w.burning, w.burn_frames, w.mutants, w.mechs,
                        w.steals, w.shifts, w.mapped, w.gold, w.parts, w.attack_speed,
                        w.samples, w.evolution, w.weapon_damage, w.weapon_range);
        }
        std::printf("}");
    }
    std::printf("}");
}

int main(int argc, char** argv) {
    if (argc < 4 || (argc > 6 && argc != 8)) return 2;
    const auto seed = std::strtoull(argv[1], nullptr, 10);
    const int limit = std::atoi(argv[2]);
    const int wave_start = std::atoi(argv[3]);
    until_wave = argc >= 5 ? std::atoi(argv[4]) : 0;
    if (wave_start < 1 || wave_start > 65535 || until_wave > 65535 || (until_wave ? until_wave < wave_start : wave_start != 1 && wave_start != 11)) return 2;
    measure_characters = argc == 8;
    int character = BT_CHARACTER_DEMON, weapon = BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1;
    if (measure_characters) {
        character = bt_character_id_from_name(argv[6]);
        weapon = bt_weapon_index_from_id(argv[7]);
        if (!until_wave || (argv[6] != std::string(BT_CHARACTERS[character].id) &&
                            argv[6] != std::string(BT_CHARACTERS[character].name)) ||
            (weapon == BT_WEAPON_NONE && std::string(argv[7]) != "none")) return 2;
    }
    bt_core_init_rng(&state, seed, 0, 1, character, weapon, 0);
    state.endless = 1;
    state.invulnerable = until_wave > 0;
    state.order_hurts = argc >= 6 && std::atoi(argv[5]) != 0;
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
        int remaining = state.shop_item_steals;
        bt_core_step(&state, action, obs, &reward, &terminal);
        if (action >= BT_ACT_STEAL0 && action < BT_ACT_STEAL0 + 4) {
            if (remaining != state.shop_item_steals + 1) return 1;
            ++measurements[state.wave].steals;
        }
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
