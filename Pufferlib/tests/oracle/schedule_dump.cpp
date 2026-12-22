#include "../../ocean/brotato/brotato_core.h"
#include <iostream>
#include <string>

using std::cout;
static BtState state;

static void event(int wave, int type, int kind, int index) {
    cout << (index ? "," : "") << "[" << wave << "," << type << ",\"" << (type ? "" : BT_KIND_SCENE[kind]) << "\"]";
}

int main() {
    std::string name;
    int zone, difficulty, mode, seed;
    while (std::cin >> name >> zone >> difficulty >> mode >> seed) {
        auto& s = state;
        bt_core_init(&s, 1, zone, 1, bt_character_id_from_name(name.c_str()), BT_WEAPON_NONE);
        s.difficulty = difficulty;
        s.constant_projectile = mode;
        bt_rng_seed(&s.rng, seed);
        bt_rng_seed(&s.utils_rng, seed);
        bt_schedule_run(&s);
        cout << "{\"bosses\":[";
        for (int i = 0; i < bt_boss_count(difficulty); ++i)
            cout << (i ? "," : "") << "\"" << BT_KIND_SCENE[s.boss_kind[i]] << "\"";
        cout << "],\"elites\":[";
        int count = 0;
        for (int i = 0; i < BT_ELITE_EVENTS; ++i)
            if (s.elite_wave[i]) event(s.elite_wave[i], s.elite_type[i], s.elite_kind[i], count++);
        int events[40] = {};
        for (int base : {10, 20, 30}) {
            if (base > 10) {
                s.wave = base - 10;
                bt_schedule_elites_endless(&s, base, 0);
                if (base == 20) bt_schedule_elites_endless(&s, base, 0);
            }
            for (int w = base == 10 ? 1 : base; w < base + 10; ++w)
                events[w] = bt_nm_has(s.nm_fog_mask, s.nm_origin, w) + 2 * bt_nm_has(s.nm_bh_mask, s.nm_origin, w);
        }
        for (int i = 0; i < s.oe_n; ++i) event(s.oe_wave[i], s.oe_type[i], s.oe_kind[i], count++);
        cout << "],\"nightmare\":[";
        for (int w = 1; w < 40; ++w) cout << (w > 1 ? "," : "") << events[w];
        cout << "],\"rng\":[" << bt_rng_next(&s.rng) << "," << bt_rng_next(&s.utils_rng) << "]}\n";
    }
}
