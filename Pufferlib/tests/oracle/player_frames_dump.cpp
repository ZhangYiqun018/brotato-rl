#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include "../../ocean/brotato/brotato_core.h"

static BtState s;

struct Case {
    std::string mode, character, weapon;
    int frames, speed, attack, reach, pierce, bounce, pickup, distance, injury;
};

static void setup(const Case& c) {
    auto id = c.weapon == "-" ? BT_WEAPON_NONE : bt_weapon_id_from_name(c.weapon.c_str());
    bt_core_init(&s, 123, 0, 1, bt_character_id_from_name(c.character.c_str()), id);
    s.n_live_groups = 0;
    s.difficulty = 0;
    s.wave = 1;
    // 空场景跳过 main.gd 的落地动画，玩家节点在首个采样点前已经过两次空闲帧。
    s.tick_in_wave = 73;
    bt_player_fx_step(&s, 0);
    bt_player_fx_step(&s, 0);
    s.px = 900;
    s.py = 700;
    bt_core_stat_add(&s, 3, c.speed);
    bt_core_stat_add(&s, 15, c.attack);
    bt_core_stat_add(&s, 18, c.reach);
    s.scalar_effect[BT_ISTR_PIERCING] += c.pierce;
    s.scalar_effect[BT_ISTR_BOUNCE] += c.bounce;
    s.scalar_effect[BT_ISTR_PICKUP_RANGE] += c.pickup;
    bt_core_stat_sync(&s);
    bt_player_stats_reset(&s);
    bt_weapon_stats_changed(&s);
    if (c.mode == "gold" || c.mode == "fruit") s.hp -= c.injury;
    if (c.mode == "gold") {
        bt_spawn_material(&s, s.px + c.distance, s.py, 1);
        bt_loot_item_place(s.mat_arc[0], s.matx[0], s.maty[0]);
    }
    if (c.mode == "fruit") {
        s.conalive[0] = s.con_used = 1;
        s.conkind[0] = BT_CONS_FRUIT;
        s.conx[0] = s.px + c.distance;
        s.cony[0] = s.py;
        bt_loot_item_place(s.con_arc[0], s.conx[0], s.cony[0]);
    }
    if (c.weapon == "-") return;
    if (s.wpn_count != 1 || s.wpn_id[0] != id) std::abort();
    int kind = 0;
    while (kind < BT_NKINDS && std::string(BT_KIND_NAME[kind]) != "chaser") ++kind;
    if (kind == BT_NKINDS) std::abort();
    for (int j = 0; j < 3; ++j) {
        bt_spawn_kind_at(&s, j, kind, 1000, 700, 0);
        s.e_hold_tick[j] = -1;
    }
    if (c.mode != "start") s.wpn_cd[0] = 3;
}

static void enemy(int j, float x, float y) {
    s.ehx[j] = s.ex[j] = x;
    s.ehy[j] = s.ey[j] = y;
}

static int weapon(const Case& c, int frame, int last) {
    auto wid = s.wpn_id[0];
    auto g = &BT_WEAPON_GEOM[BT_WEAPONS[wid].geom];
    BtPlayerWeaponStats st;
    if (!bt_weapon_stats(&s, 0, &st)) std::abort();
    bool melee = st.kind == BT_WEAPON_KIND_MELEE;
    float x, y;
    if (melee) bt_melee_origin(&s, 1, 0, g, &x, &y);
    else bt_ranged_origin(&s, 1, 0, g, &x, &y);
    if (c.mode == "tie") {
        enemy(0, x + 100, y + 20);
        enemy(1, x + (frame >= 3 ? 100 : 1200), y - 20);
        enemy(2, x + 186, y + 46);
    } else if (c.mode == "edge") {
        enemy(0, x + st.max_range + (frame <= 8 ? 51.25f : 50.5f), y);
        enemy(1, x + st.max_range + 80, y - 20);
        enemy(2, x + st.max_range + 160, y + 20);
    } else {
        enemy(0, x + 82 + frame % 56, y + 13 + frame % 20);
        enemy(1, x + 128.25f - frame % 56, y - 32);
        enemy(2, x + 186, y + 46);
    }
    bool was_active = s.wpn_melee_hit_on[0];
    bt_melee_step(&s, 0, 0);
    bt_ranged_step(&s, 0, 1);
    bt_ranged_flush_slot(&s, 0);
    bt_melee_flush_slot(&s, 0);
    bt_melee_reaim_frame(&s);
    bool hit = s.wpn_melee_hit_on[0];
    int start = s.wproj.used;
    if (hit && !was_active) bt_melee_spawn_onhit(&s, 0, s.wpn_target[0], wid, &st);
    unsigned short target = s.wpn_target[0];
    printf("[%d,%d,%d,%d,%.9g,%.9g,%.9g,[", target == 65535 ? -1 : target,
           melee ? s.wpn_melee_shots[0] : s.wrng_shots[0],
           melee ? s.wpn_melee_shooting[0] : s.wrng_shoot[0], hit, s.wpn_cd[0],
           melee ? s.wpn_melee_rot[0] : s.wrng_rot[0], melee ? s.wpn_melee_spread[0] : s.wrng_spread[0]);
    if (melee) {
        float px, py, rot;
        int active, phase;
        bt_melee_anim(&s, 0, s.wpn_melee_anim[0], g, &px, &py, &rot, &active, &phase);
        printf("%.9g,%.9g,%.9g", px, py, rot);
        if (hit) printf(",%.9g,%.9g", s.wpn_melee_scan_cx[0], s.wpn_melee_scan_cy[0]);
    }
    printf("],%d,%.9g,%.9g],[", int(st.max_range), x, y);
    int end = melee ? start : s.wproj.used;
    for (int i = last; i < end; ++i) {
        const auto& p = s.wproj.p[i];
        printf("%s[%.9g,%.9g,%.9g,%.9g,%d,%d", i == last ? "" : ",", p.x, p.y,
               std::atan2(p.vy, p.vx), std::hypot(p.vx, p.vy), p.piercing, p.bounce);
        float chance = 0;
        for (int k = 0; k < p.fx_count; ++k) {
            const auto& effect = BT_ITEM_EFF_ROWS[BT_WEAPON_EFF_INDEX[p.fx_first + k]];
            if (bt_item_expl_opcode(effect.opcode)) chance = effect.explode_chance;
        }
        printf(",%.9g", chance);
        if (c.weapon.find("weapon_slingshot") == 0 || c.weapon.find("weapon_shuriken") == 0) {
            bt_wproj_bounce(&s, i, target);
            printf(",%.9g,%d", std::atan2(p.vy, p.vx), p.bounce);
        }
        printf("]");
    }
    printf("]");
    return end;
}

static void body(const Case& c, int frame) {
    float reward = 0, terminal, obs[BT_OBS_SIZE];
    if (c.mode == "move" && c.distance) {
        if (frame == 14) s.petrol_in_puddle = 1;
        if (frame == 49) s.petrol_in_puddle = 0;
    }
    int action = frame < 6 ? 0 : frame < 26 ? 3 : frame < 46 ? 4 : frame < 61 ? 5 : frame < 76 ? 7 : 0;
    s.cur_spawn_delay = 0;
    bt_main_audio_reset(&s);
    bt_birth_audio_reset(&s);
    bt_core_step(&s, c.mode == "move" ? action : 0, obs, &reward, &terminal);
    if (terminal) std::abort();
    if (c.mode == "hurt" && (frame == 2 || frame == 4 || frame == 15 || frame == 29))
        bt_player_take_damage(&s, c.injury, 1, 0, 0, -1, &reward);
}

static void loot(const Case& c) {
    bool gold = c.mode == "gold";
    bool alive = gold ? s.matalive[0] : s.conalive[0];
    float speed = (gold ? s.mat_arc[0] : s.con_arc[0])[BT_LOOT_ARC_SPEED];
    printf("%.9g,%d,%d,%.9g,%.9g,%.9g", bt_scalar_attract_radius(&s),
           alive && (gold ? s.mat_attr[0] : s.con_attr[0]), !alive,
           gold ? s.matx[0] : s.conx[0], gold ? s.maty[0] : s.cony[0],
           alive ? speed : BT_LOOT_ITEM_ATTRACT_SPEED);
}

int main() {
    Case c;
    while (std::cin >> c.mode >> c.character >> c.weapon >> c.frames >> c.speed >> c.attack
                    >> c.reach >> c.pierce >> c.bounce >> c.pickup >> c.distance >> c.injury) {
        setup(c);
        int last = 0;
        for (int f = 1; f <= c.frames; ++f) {
            bt_rng_seed(&s.rng, 29000 + f);
            auto rng = s.rng;
            if (c.weapon == "-") body(c, f);
            printf("[%d,%.9g,%.9g,%.9g,%.9g,%d,%d,[", f, s.px, s.py, s.p_cmd_vx, s.p_cmd_vy, int(s.iframe), int(s.hp));
            if (c.mode == "gold" || c.mode == "fruit") loot(c);
            printf("],");
            if (c.weapon != "-") last = weapon(c, f, last);
            else printf("[],[]");
            printf(",[");
            for (int i = 0; rng.state != s.rng.state; ++i) {
                if (i >= 1024) std::abort();
                printf("%s%u", i ? "," : "", bt_rng_next(&rng));
            }
            printf("],[");
            if (c.weapon != "-")
                for (int j = 0; j < 3; ++j) printf("%s[%.9g,%.9g]", j ? "," : "", s.ex[j], s.ey[j]);
            puts("]]");
        }
    }
}
