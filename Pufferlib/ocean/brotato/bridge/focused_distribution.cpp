#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cassert>
#include <vector>
#include "../brotato_state.h"

static std::vector<int> shots;
static int frame;
struct Metrics { int hits, repeat, chaser, damaged; };
static Metrics metrics;
static void hit(const BtState& state, int slot, float hp, int killed);
#define BT_WPROJ_HIT_OBSERVER(s, j, hp, killed) hit(*(s), j, hp, killed)
#define BT_SHOT_OBSERVER(s) shots.push_back(frame)
#include "../brotato_core.h"

static BtState s;

static int kind(const char* name) {
    for (int i = 0; i < BT_NKINDS; ++i)
        if (std::strcmp(BT_KIND_NAME[i], name) == 0) return i;
    std::abort();
}

static void hit(const BtState& state, int slot, float hp, int killed) {
    ++metrics.hits;
    metrics.repeat += hp < state.emax[slot];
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

static void shoot(const char* name, int seed) {
    start(30, seed);
    shots.clear();
    int j = bt_reserve_slot(&s);
    bt_spawn_kind_at(&s, j, kind(name), 1324, 768, 0);
    int born[BT_MAX_PROJ] = {}, ordinal[BT_MAX_PROJ] = {};
    std::vector<int> life;
    float obs[BT_OBS_SIZE], reward, terminal = 0;
    for (frame = 1; frame <= 3600; ++frame) {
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
    constexpr int cycle[] = {3, 5, 7, 1};
    for (frame = 1; frame <= 3599; ++frame) {
        unsigned before = s.mat_seq_next;
        unsigned created = s.wproj.cre_next;
        bt_core_step(&s, cycle[(s.tick_in_wave / 90) % 4], obs, &reward, &terminal);
        assert(!terminal && s.wave == wave);
        drops += s.mat_seq_next > before;
        if (s.wproj.cre_next > created) fired += s.wproj.cre_next - created;
    }
    std::printf("{\"case\":\"combat\",\"wave\":%d,\"seed\":%d,\"ordered\":%d,"
                "\"shots\":%u,\"hits\":%d,\"drops\":%u,\"chaser\":%d,\"damaged\":%d,\"repeat\":%d}\n",
                wave, seed, ordered, fired, metrics.hits, drops,
                metrics.chaser, metrics.damaged, metrics.repeat);
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3 || std::atoi(argv[1]) < 1) return 2;
    if (argc == 3) {
        int ordered = std::atoi(argv[2]);
        if (ordered != 0 && ordered != 1) return 2;
        for (int i = 0; i < std::atoi(argv[1]); ++i)
            for (int wave : {9, 10}) combat(wave, 101+i, ordered);
        return 0;
    }
    groups();
    loot();
    const char* names[] = {"spitter","horned_spitter","junkie","dire_junkie","slasher","mad_slasher",
        "tentacle","lamprey","fly","horned_fly","butcher","colossus","croc","gargoyle","mantis","mom",
        "monk","rhino","invoker","predator"};
    for (int i = 0; i < std::atoi(argv[1]); ++i)
        for (auto name : names) shoot(name, 101+i);
}
