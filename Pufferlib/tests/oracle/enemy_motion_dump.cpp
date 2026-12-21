#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

static void capture();
#define BT_WPROJ_PHASE(s, r) capture()
#define BT_CONTACT_PHASE(s, r) ((void)0)
#define BT_TIMER_PHASE(s, r) ((s)->p_speed_pct = target_speed_pct)
static float target_speed_pct;
#include "../../ocean/brotato/brotato_core.h"

static BtState s;
static int frame, frames;
static std::string mode;
static bool winding, charging, jumping;

static int find_kind(const std::string& name) {
    for (int k = 0; k < BT_NKINDS; ++k)
        if (BT_KIND_NAME[k] == name) return k;
    std::abort();
}

static void capture() {
    BtRng rng;
    bt_rng_seed(&rng, 15000 + frame);
    printf("[");
    const char* sep = "";
    auto event = [&](const char* type) {
        printf("%s[\"%s\"]", sep, type);
        sep = ",";
    };
    if (!winding && s.ewind[0]) event("prepare");
    if (charging != (s.echarge[0] > 0)) event(charging ? "unlock" : "charge");
    if (jumping != bool(s.e_jump_flags[0] & 1)) event(jumping ? "land" : "jump");
    if ((mode == "burst" || mode == "no_burst") && frame == frames) {
        s.e_death_shot[0] = mode == "burst";
        bt_enemy_death_shot(&s, 0, 0);
    }
    for (int j = 0; j < s.n_pend_summons; ++j) {
        const auto& p = s.pend_summons[j];
        printf("%s[\"spawn\",\"%s\",%.9g,%.9g]", sep, BT_KIND_SCENE[p.kind], p.x, p.y);
        sep = ",";
    }
    s.n_pend_summons = 0;
    for (int j = 0; j < s.pr_used; ++j) {
        if (!s.pralive[j] || s.prshape[j] == BT_SHAPE_ORBIT) continue;
        printf("%s[\"bullet\",%.9g,%.9g,%.9g,%.9g,%g]", sep, s.prx[j], s.pry[j],
               s.prvx[j], s.prvy[j], s.prdmg[j]);
        s.pralive[j] = 0;
        sep = ",";
    }
    printf("],[");
    for (int i = 0; rng.state != s.rng.state; ++i) {
        if (i >= 1024) std::abort();
        printf("%s%u", i ? "," : "", bt_rng_next(&rng));
    }
    printf("]");
}

static void setup(int k, float x, float y, float px, float py, float cd) {
    bt_core_init(&s, 123, 0, 1, BT_CHARACTER_BULL, BT_WEAPON_NONE);
    s.n_live_groups = 0;
    s.difficulty = 0;
    s.wave = 1;
    s.px = px;
    s.py = py;
    s.iframe = 10000;
    bt_spawn_kind_at(&s, 0, k, x, y, 0);
    s.e_hold_tick[0] = -1;
    s.espd[0] = 120;
    if (mode == "center") s.estate[0] = 0;
    if (mode == "avoid") {
        s.hole_n = 1;
        s.hole_x[0] = 750;
        s.hole_y[0] = 650;
    }
    if (mode == "gold") {
        bt_spawn_material(&s, 80, 1100, 1);
        bt_spawn_material(&s, 1700, 440, 1);
    }
    if (mode == "edge" || mode == "right") {
        s.e_br_flags[0] |= BT_BR_FIRST;
        bt_brachio_move_to_new_edge(&s, 0);
    }
    if (mode == "pair" || BT_KIND_FOOT[k] >= 0) {
        if (mode == "pair") {
            bt_spawn_kind_at(&s, 1, k, x + 12, y + 3, 0);
            s.espd[1] = 120;
        } else {
            bt_spawn_kind_at(&s, 1, find_kind("brachiosaurus"), 100, 200, 0);
            s.e_ft_mom[0] = 1;
            s.e_ft_mom_uid[0] = bt_object_uid(&s, 1);
            s.espd[1] = 0;
        }
        s.e_hold_tick[1] = -1;
    }
    s.eatk[0] = cd;
    for (int i = 0; i < BT_KIND_INIT_FRESH_N[k]; ++i) {
        const auto& op = BT_ENEMY_INIT_OPS[BT_KIND_INIT_FRESH_FIRST[k] + i];
        double value;
        switch (op.dest) {
            case BT_INITDEST_MOV_ACTUAL: value = 240; break;
            case BT_INITDEST_MOV_ACTUAL_RANGE: value = 300; break;
            case BT_INITDEST_MOV_DIST_X: value = 144; break;
            case BT_INITDEST_MOV_DIST_Y: value = 192; break;
            default: continue;
        }
        std::memcpy(&bt_pool_val(&s, s.e_instance[0])[i], &value, sizeof(value));
    }
}

static void standalone(const BtMovSpec& spec) {
    auto& body = s.phys.bodies[0];
    s.p_cmd_vx = BT_MOVE_X[frame > 10 && frame <= 40 ? 7 : 0];
    auto movement = bt_mov_beh(&s, 0, BT_MAX_STATES, &spec, s.ekind[0], s.ex[0], s.ey[0]);
    auto cmd = bt_move_input(movement, s.espd[0], 0, 0);
    capture();
    bt_phys_step(&s.phys);
    s.ex[0] = body.pos.x;
    s.ey[0] = body.pos.y;
    s.e_cmdvx[0] = cmd.x;
    s.e_cmdvy[0] = cmd.y;
    body.vel = cmd;
}

int main() {
    std::string name;
    float x, y, px, py, speed, cd;
    float obs[BT_OBS_SIZE], reward, terminal;
    while (std::cin >> name >> mode >> frames >> x >> y >> px >> py >> speed >> cd) {
        setup(find_kind(name), x, y, px, py, cd);
        int facing = 1;
        BtMovSpec extra{};
        if (mode == "patrol_around_the_map_movement_behavior") {
            extra.beh = BT_INITBEH_MOV_PATROL_AROUND_MAP;
            extra.p0 = 0.8f;
            extra.p1 = 0.5f;
        }
        if (mode == "copy_nearby_entities_movement_behavior") extra.beh = BT_INITBEH_MOV_COPY_NEARBY;
        if (mode == "player_movement_behavior") extra.beh = BT_INITBEH_MOV_PLAYER;
        for (frame = 1; frame <= frames; ++frame) {
            winding = s.ewind[0] != 0;
            charging = s.echarge[0] > 0;
            jumping = s.e_jump_flags[0] & 1;
            bt_rng_seed(&s.rng, 15000 + frame);
            target_speed_pct = 100 * (speed / BT_PLAYER_SPEED - 1);
            s.cur_spawn_delay = 0;
            if (BT_KIND_FOOT[s.ekind[0]] >= 0) s.e_hold_tick[1] = s.ticks;
            printf("[");
            if (mode.find("behavior") != std::string::npos) {
                standalone(extra);
            } else {
                bt_core_step(&s, speed ? 5 : 0, obs, &reward, &terminal);
                if (terminal || !s.ealive[0]) std::abort();
            }
            float timer = s.ewind[0] || !s.ebeh[0] ? 0 : bt_maxf(s.eatk[0], 0);
            if (s.ebeh[0] == BT_BEH_JUMP) timer = s.e_jump_timer[0] * 60;
            BtVec2 v = bt_v2(s.e_cmdvx[0], s.e_cmdvy[0]);
            float len = bt_sqrtf(bt_v2lensq(v));
            if (v.x) facing = v.x < 0 ? -1 : 1;
            if (BT_KIND_BRACHIO[s.ekind[0]] >= 0 && (s.e_edge_flags[0] & (BT_EDGE_APPEARING | BT_EDGE_AT_EDGE)))
                facing = s.e_edge_flags[0] & BT_EDGE_LEFT ? 1 : -1;
            if (s.e_jump_flags[0] & 1) facing = s.e_jump_tx[0] < s.ex[0] ? -1 : 1;
            float separation = mode == "pair" ? std::hypot(s.ex[0] - s.ex[1], s.ey[0] - s.ey[1]) : 0;
            printf(",%d,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%.9g]\n", frame, s.ex[0], s.ey[0], v.x, v.y,
                   len ? v.x / len : 0, len ? v.y / len : 0, timer, facing, separation);
        }
    }
}
