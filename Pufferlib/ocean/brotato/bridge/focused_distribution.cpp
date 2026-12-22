#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cassert>
#include <vector>
#include <fstream>
#include <sstream>
#include <map>
#include "../brotato_state.h"

static std::vector<int> shots;
using Counts = std::map<std::string, int>;
static Counts kills;
static constexpr const char* ids[] = {"consumable_fruit", "consumable_item_box", "consumable_legendary_item_box",
    "meca_consumable_fruit", "mutant_consumable_fruit", "mutation_consumable_fruit", "meca_parts_consumable",
    "consumable_poisoned_fruit"};
static int frame;
struct Metrics { int hits, repeat, chaser, damaged; };
static Metrics metrics;
static void hit(const BtState& state, int slot, double hp, int killed);
#define BT_WPROJ_HIT_OBSERVER(s, j, hp, killed) hit(*(s), j, hp, killed)
#define BT_SHOT_OBSERVER(s) shots.push_back(frame)
#include "../brotato_core.h"

static BtState s;

static int kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; ++i)
        if (std::strcmp(BT_KIND_NAME[i], name) == 0) return i;
    std::abort();
}

static void hit(const BtState& state, int slot, double hp, int killed) {
    ++metrics.hits;
    metrics.repeat += hp < state.emax[slot];
    if (killed && state.wave == 6) {
        int k = state.ekind[slot];
        if (state.eneutral[slot]) ++kills[BT_NEUTRAL_NAME[k]];
        else if (BT_KINDS[k].can_drop_consumables) ++kills[BT_KIND_NAME[k]];
    }
    if (!state.eneutral[slot] && state.ekind[slot] == kind("chaser")) {
        ++metrics.damaged;
        metrics.chaser += killed;
    }
}

static void start(int wave, int seed) {
    bt_core_init_rng(&s, seed, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_NONE, 0);
    s.start_wave = wave;
    s.difficulty = 6;
    s.endless = s.invulnerable = 1;
    s.constant_projectile = s.rng_ready = 0;
    bt_core_reset(&s);
    s.n_live_groups = s.n_group_repeats = s.n_births = 0;
    s.n_pend_enemy = s.n_pend_tree = s.n_pend_boss = s.n_pend_summons = 0;
    s.wpn_count = 0;
    s.time_left = s.wave_duration = 180;
    bt_rng_seed(&s.rng, seed);
    bt_rng_seed(&s.utils_rng, seed);
}

static void groups() {
    start(30, 101);
    for (unsigned seed = 1; seed <= 1024; ++seed) {
        bt_rng_seed(&s.rng, seed);
        int n = 0;
        bt_build_endless_groups(&s, 6, 60, 0, 6.f/5, 1, &n);
        std::printf("{\"case\":\"groups\",\"seed\":%u,\"groups\":[", seed);
        for (int g = 0; g < n; ++g)
            std::printf("%s[%d,%d,%d,%d,\"%s\",%d,%d]", g ? "," : "", s.lg_timing[g],
                s.lg_edge[g], (int)s.lg_area[g], (int)s.lg_interval[g], BT_KIND_NAME[s.lg_kind[g]],
                s.lg_minn[g], s.lg_maxn[g]);
        std::printf("],\"next\":%u}\n", bt_rng_next(&s.rng));
    }
}

static void array(const std::vector<int>& values) {
    std::printf("[");
    for (unsigned i = 0; i < values.size(); ++i) std::printf("%s%d", i ? "," : "", values[i]);
    std::printf("]");
}

static void shoot(const char* name, int seed, int wave) {
    start(wave, seed);
    shots.clear();
    int j = bt_reserve_slot(&s);
    bt_spawn_kind_at(&s, j, kind(name), 1324, 768, 0);
    int born[BT_MAX_PROJ] = {}, ordinal[BT_MAX_PROJ] = {};
    std::vector<int> life;
    float obs[BT_OBS_SIZE], reward, terminal = 0;
    for (frame = 1; frame <= (wave == 20 ? 5400 : 3600); ++frame) {
        s.ex[j] = s.ehx[j] = 1324;
        s.ey[j] = s.ehy[j] = 768;
        s.phys.bodies[j].pos = bt_v2(1324, 768);
        s.phys.bodies[j].vel = bt_v2zero();
        s.n_pend_summons = s.n_births = 0;
        bt_core_step(&s, BT_ACT_HOLD, obs, &reward, &terminal);
        assert(!terminal && s.ealive[j] && s.pr_dropped == 0);
        for (int i = 0; i < s.pr_used; ++i) {
            int current = s.pralive[i] && s.prshape[i] != BT_SHAPE_ORBIT ? s.prcre[i] : 0;
            if (current == ordinal[i]) continue;
            if (ordinal[i]) life.push_back(frame - born[i]);
            ordinal[i] = current;
            born[i] = frame;
        }
    }
    std::printf("{\"case\":\"shot\",\"seed\":%d,\"id\":\"%s\",\"count\":%zu,\"added\":", seed, name, shots.size());
    array(shots);
    std::printf(",\"life\":");
    array(life);
    std::printf(",\"alive\":%d,\"pos\":[%g,%g],\"player\":[%g,%g]}\n",
                int(shots.size()) - int(life.size()),s.ex[j],s.ey[j],s.px,s.py);
}

static int total() {
    int value = 0;
    for (int i = 0; i < s.mat_used; ++i)
        if (s.matalive[i]) value += s.matval[i];
    return value;
}

static void loot() {
    int tree = 0;
    while (tree < BT_NNEUTRALS &&
           std::strcmp(BT_NEUTRAL_SCENE[tree], "res://entities/units/neutral/tree.tscn")) ++tree;
    assert(tree < BT_NNEUTRALS);
    start(9, 101);
    s.bonus_gold = 2;
    bt_loot_spawn_gold(&s, BT_NEUTRALS[tree].value, 1324, 768, BT_NEUTRALS[tree].gold_spread);
    int boosted = total(), bonus = s.bonus_gold;
    s.materials = 0;
    s.harvest = 10;
    bt_progress_end_wave(&s);
    std::printf("{\"case\":\"harvest\",\"tree\":%d,\"gold\":%d,\"materials\":%d,\"bonus\":%d}\n",
                boosted, (int)s.materials, total() - boosted, bonus);
    for (int wave : {9, 10}) {
        start(wave, 101);
        bt_loot_spawn_gold(&s, BT_LOOT_MAX_GOLDS, 1324, 768, 0);
        assert(s.matcount == BT_LOOT_MAX_GOLDS);
        for (int danger : {0, 6}) for (int endless : {0, 1}) for (int horde : {0, 1}) {
            s.difficulty = danger;
            s.endless = endless;
            s.is_horde_wave = horde;
            for (int neutral : {0, 1}) {
                const auto* k = neutral ? &BT_NEUTRALS[tree] : &BT_KINDS[kind("chaser")];
                int before = total();
                for (int i = 0; i < 4096; ++i) {
                    bt_rng_seed(&s.rng, 100000*wave+i);
                    if (!bt_loot_gold_drop(&s, k, neutral, wave, horde)) continue;
                    float value = bt_loot_gold_value(&s, neutral, k->value);
                    bt_loot_spawn_gold(&s, value, 1324, 768, bt_loot_gold_spread(k, value));
                }
                std::printf("{\"case\":\"loot\",\"wave\":%d,\"danger\":%d,\"endless\":%d,"
                            "\"horde\":%d,\"tree\":%d,\"value\":%d}\n",
                            wave, danger, endless, horde, neutral, total()-before);
            }
        }
    }
}

static void write_counts(const Counts& counts) {
    bool first = true;
    for (const auto& [name, n] : counts) {
        std::printf("%s\"%s\":%d", first ? "" : ",", name.c_str(), n);
        first = false;
    }
}

static void combat(int wave, int seed, int ordered) {
    bt_core_init_rng(&s, seed, 0, 1, BT_CHARACTER_DEMON, BT_WEAPON_IDX_WEAPON_GHOST_SCEPTER_1, 0);
    s.start_wave = wave;
    s.difficulty = 6;
    s.order_hurts = ordered;
    s.endless = s.invulnerable = 1;
    s.particles_rng = s.constant_projectile = s.rng_ready = 0;
    bt_core_reset(&s);
    metrics = {};
    float obs[BT_OBS_SIZE], reward, terminal;
    unsigned fired = 0, drops = 0;
    std::map<std::string, std::vector<int>> enemy_shots;
    Counts types;
    kills.clear();
    shots.clear();
    constexpr int cycle[] = {3, 5, 7, 1};
    for (frame = 1; frame <= (wave == 20 ? 5399 : 3599); ++frame) {
        unsigned before = s.mat_seq_next;
        unsigned pickups = s.con_seq_next;
        unsigned created = s.wproj.cre_next;
        unsigned last = s.pr_cre_next;
        auto seen = shots.size();
        bt_core_step(&s, cycle[(s.tick_in_wave / 90) % 4], obs, &reward, &terminal);
        assert(!terminal && s.wave == wave);
        if (wave == 6 && s.con_seq_next > pickups) {
            unsigned n = 0;
            for (int i = 0; i < s.con_used; ++i) {
                if (s.con_seq[i] < pickups) continue;
                ++types[ids[s.conkind[i]]];
                ++n;
            }
            assert(n == s.con_seq_next - pickups);
        }
        if (wave == 20 && seen != shots.size()) {
            for (int i = 0; i < s.pr_used; ++i) {
                if (s.prcre[i] <= last || s.prshape[i] == BT_SHAPE_ORBIT || s.prfriendly[i]) continue;
                int j = s.prsrc[i];
                assert(j < s.e_used);
                std::string name = BT_KIND_NAME[s.ekind[j]];
                if (name == "invoker") name += "_" + std::to_string(s.estate[j] == 255 ? -1 : s.estate[j]);
                enemy_shots[name].push_back(frame);
                ++seen;
            }
            assert(seen == shots.size() && !s.pr_dropped);
        }
        drops += s.mat_seq_next > before;
        if (s.wproj.cre_next > created) fired += s.wproj.cre_next - created;
    }
    std::printf("{\"case\":\"combat\",\"wave\":%d,\"seed\":%d,\"ordered\":%d,"
                "\"shots\":%u,\"hits\":%d,\"drops\":%u,\"chaser\":%d,\"damaged\":%d,\"repeat\":%d,\"fired\":{",
                wave, seed, ordered, fired, metrics.hits, drops,
                metrics.chaser, metrics.damaged, metrics.repeat);
    bool first = true;
    for (const auto& [name, frames] : enemy_shots) {
        std::printf("%s\"%s\":", first ? "" : ",", name.c_str());
        array(frames);
        first = false;
    }
    std::printf("},\"types\":{");
    write_counts(types);
    std::printf("},\"kills\":{");
    write_counts(kills);
    std::puts("}}");
}

static int drop_cases(const char* path, int n) {
    int tree = 0;
    while (tree < BT_NNEUTRALS &&
           std::strcmp(BT_NEUTRAL_SCENE[tree], "res://entities/units/neutral/tree.tscn")) ++tree;
    assert(tree < BT_NNEUTRALS);
    std::ifstream file(path);
    if (!file) return 2;
    std::string line, source;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream row(line);
        int wave, difficulty, endless, luck, prior, crate, extra, poison;
        if (!(row >> source >> wave >> difficulty >> endless >> luck >> prior >> crate >> extra >> poison)) return 2;
        start(wave, 101);
        s.difficulty = difficulty;
        s.endless = endless;
        s.luck = luck;
        s.scalar_effect[BT_ISTR_CRATE_CHANCE] = crate;
        s.scalar_effect[BT_ISTR_ENEMY_FRUIT_DROPS] = extra;
        s.scalar_effect[BT_ISTR_POISONED_FRUIT] = poison;
        bool neutral = source == "tree";
        bool evo = source == "mutation" || source == "evolution" || source == "meca";
        int k = neutral ? tree : kind(evo || source == "garden" ? "chaser" : source.c_str());
        const auto* stats = neutral ? &BT_NEUTRALS[k] : &BT_KINDS[k];
        Counts counts;
        for (int i = 0; i < n; ++i) {
            bt_rng_seed(&s.rng, 600000+i);
            bt_rng_seed(&s.utils_rng, 600000+i);
            int drop = BT_CONS_NONE;
            if (evo || source == "garden") {
                s.conalive[0] = 0;
                if (evo) {
                    s.eneutral[0] = 0;
                    s.eevo[0] = source == "mutation" ? BT_EVO_MUTANT : source == "meca" ? BT_EVO_MECA : 0;
                    s.evo_mut_misses = s.evo_mut_dropped = s.evo_meca_misses = s.evo_meca_dropped = 0;
                    bt_evo_loot(&s, 0, 1324, 768, stats->gold_spread);
                } else {
                    bt_garden_emit_fruit(&s, 1324, 768);
                }
                if (s.conalive[0]) drop = s.conkind[0];
            } else if (!neutral && bt_loot_is_boss(k) && wave <= BT_WAVES && stats->always_drop_consumables) {
                // 精英和首领共用 Boss 脚本，必须经过真实死亡分支才能验证调用点的类型判断。
                start(wave, 600000+i);
                int j = bt_reserve_slot(&s);
                bt_spawn_kind_at(&s, j, k, 1324, 768, 0);
                s.items_spawned_this_wave = prior;
                bt_mark_enemy_dead(&s, j, 1, 0);
                assert(s.conalive[0]);
                drop = s.conkind[0];
            } else {
                double chance = bt_loot_item_chance(&s, stats, prior, wave);
                drop = bt_loot_roll_consumable(&s, stats, chance, !neutral && bt_loot_is_boss(k), wave);
            }
            if (drop != BT_CONS_NONE) ++counts[ids[drop]];
        }
        std::printf("{\"case\":\"%s\",\"samples\":%d,\"counts\":{", line.c_str(), n);
        write_counts(counts);
        std::puts("}}");
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3 || std::atoi(argv[1]) < 1) return 2;
    const char* selected = std::getenv("BROTATO_ORACLE_WAVE");
    int wave = selected ? std::atoi(selected) : 0;
    if (wave != 0 && wave != 20 && !(wave == 6 && argc == 3)) return 2;
    if (argc == 3) {
        int ordered = std::atoi(argv[2]);
        if (ordered != 0 && ordered != 1) return 2;
        for (int i = 0; i < std::atoi(argv[1]); ++i) {
            if (wave) combat(wave, 101+i, ordered);
            else for (int wave : {9, 10}) combat(wave, 101+i, ordered);
        }
        return 0;
    }
    int count = std::atoi(argv[1]);
    if (const char* path = std::getenv("BROTATO_ORACLE_DROPS")) return drop_cases(path, count);
    if (wave == 20) {
        for (int i = 0; i < count; ++i)
            for (auto name : {"dire_junkie", "mad_slasher", "invoker", "predator"}) shoot(name, 101+i, 20);
        return 0;
    }
    groups();
    loot();
    const char* names[] = {"spitter","horned_spitter","junkie","dire_junkie","slasher","mad_slasher",
        "tentacle","lamprey","fly","horned_fly","butcher","colossus","croc","gargoyle","mantis","mom",
        "monk","rhino","invoker","predator"};
    for (int i = 0; i < std::atoi(argv[1]); ++i)
        for (auto name : names) shoot(name, 101+i, 30);
}
