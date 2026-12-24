/* ocean/brotato/brotato_bullet_hell.h -- the Danger-6 BulletHell event.
 *
 *   main.gd:303-311                 pick_random() a scene, _update_bullet_hell_
 *                                   parameters, add it to _enemy_projectiles
 *   bullet_hell.gd:19-26            spawn_rate / projectile_speed / damage by wave
 *   bullets_generator.gd:36-113     generator placement after one idle frame,
 *                                   BulletSpawner duplication and its shot clock
 *   projectile.gd:50-72             sinusoidal velocity offset
 *   bullet_hell_projectile.gd:7-23  stop once MARGIN past the opposite border
 *
 * Shots live in the ordinary enemy projectile pool (bt_spawn_projectile) and
 * reach the player through the same hit queue; pr_bhgen marks them.  Included
 * by brotato_core.h after bt_spawn_projectile and bt_enemy_final_damage. */
#ifndef BROTATO_BULLET_HELL_H
#define BROTATO_BULLET_HELL_H

/* ===================== BEGIN GENERATED =====================
 * extract_bullet_hell.py from singletons/zone_service.tscn bullets_hell and
 * projectiles/bullet_hells/*.tscn.  Do not edit by hand. */
#define BT_NBULLET_HELLS 12
#define BT_NBULLET_GENS 40
#define BT_BH_PROJ_RADIUS 17.0294f  /* bullet_hell_projectile.tscn Hitbox circle */
#define BT_BH_MARGIN 100.0f   /* bullet_hell_projectile.gd MARGIN */
/* BulletHell root (bullet_hell.gd exports). */
typedef struct {
    short projectile_damage;
    float damage_increase_each_wave, projectile_speed, spawn_rate;
    unsigned char gen_first, n_gens;
} BtBulletHell;
/* BulletsGenerator (bullets_generator.gd exports).  dir: 1 = (1,0),
 * 2 = (-1,0), 3 = (0,1), 4 = (0,-1). */
typedef struct {
    unsigned char anchor, dup_along, dir, is_active;
    unsigned short duplications;
    float off_x, off_y, start_cd, dup_dx, dup_dy, dup_start_cd;
    float speed_factor, spawn_rate_factor, damage_factor;
    float dir_x, dir_y, rand_x, rand_y, sin_ax, sin_ay, sin_sx, sin_sy;
} BtBulletGen;
BT_TABLE BtBulletHell BT_BULLET_HELLS[BT_NBULLET_HELLS] = {
    { 3, 1.0f, 200.0f, 2.2f, 0, 2 },  /* BulletHell_Bottom.tscn */
    { 3, 1.0f, 200.0f, 3.0f, 2, 2 },  /* BulletHell_Bottom_2.tscn */
    { 3, 1.0f, 200.0f, 2.0f, 4, 6 },  /* BulletHell_Bottom_3.tscn */
    { 3, 1.0f, 200.0f, 2.2f, 10, 2 },  /* BulletHell_Left.tscn */
    { 3, 1.0f, 200.0f, 3.0f, 12, 2 },  /* BulletHell_Left_2.tscn */
    { 3, 1.0f, 200.0f, 2.0f, 14, 6 },  /* BulletHell_Left_3.tscn */
    { 3, 1.0f, 200.0f, 2.2f, 20, 2 },  /* BulletHell_Right.tscn */
    { 3, 1.0f, 200.0f, 3.0f, 22, 2 },  /* BulletHell_Right_2.tscn */
    { 3, 1.0f, 200.0f, 2.0f, 24, 6 },  /* BulletHell_Right_3.tscn */
    { 3, 1.0f, 200.0f, 2.2f, 30, 2 },  /* BulletHell_Top.tscn */
    { 3, 1.0f, 200.0f, 3.0f, 32, 2 },  /* BulletHell_Top_2.tscn */
    { 3, 1.0f, 200.0f, 2.0f, 34, 6 },  /* BulletHell_Top_3.tscn */
};
BT_HOST_ONLY(static const char* const BT_BULLET_HELL_NAME[BT_NBULLET_HELLS] = {
    "BulletHell_Bottom", "BulletHell_Bottom_2", "BulletHell_Bottom_3", "BulletHell_Left", "BulletHell_Left_2", "BulletHell_Left_3", "BulletHell_Right", "BulletHell_Right_2", "BulletHell_Right_3", "BulletHell_Top", "BulletHell_Top_2", "BulletHell_Top_3" };)
BT_TABLE BtBulletGen BT_BULLET_GENS[BT_NBULLET_GENS] = {
    { 7, 1, 4, 1, 1, 0.0f, 64.0f, 0.0f, 640.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 100.0f, 0.0f, 3.0f, 3.0f },  /* BulletHell_Bottom/bottom_spawn */
    { 7, 1, 4, 1, 1, 320.0f, 64.0f, 0.5f, 640.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 100.0f, 0.0f, 3.0f, 3.0f },  /* BulletHell_Bottom/bottom_spawn2 */
    { 7, 1, 4, 1, 1, 0.0f, 64.0f, 0.0f, 600.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, -600.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_2/bottom_spawn */
    { 7, 1, 4, 1, 1, 300.0f, 64.0f, 0.0f, 600.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 600.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_2/bottom_spawn2 */
    { 7, 1, 4, 1, 1, -100.0f, 64.0f, 0.0f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_3/bottom_spawn */
    { 7, 1, 4, 1, 1, -400.0f, 64.0f, 0.166f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_3/bottom_spawn2 */
    { 7, 1, 4, 1, 1, -250.0f, 64.0f, 0.333f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_3/bottom_spawn3 */
    { 7, 1, 4, 1, 1, -100.0f, 64.0f, 0.5f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_3/bottom_spawn4 */
    { 7, 1, 4, 1, 1, -400.0f, 64.0f, 0.667f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_3/bottom_spawn5 */
    { 7, 1, 4, 1, 1, -250.0f, 64.0f, 0.833f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Bottom_3/bottom_spawn6 */
    { 1, 2, 1, 1, 1, -64.0f, 0.0f, 0.0f, 0.0f, 640.0f, 0.0f, 1.0f, 2.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 100.0f, 3.0f, 3.0f },  /* BulletHell_Left/left_spawn */
    { 1, 2, 1, 1, 1, -64.0f, 320.0f, 0.5f, 0.0f, 640.0f, 0.0f, 1.0f, 2.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 100.0f, 3.0f, 3.0f },  /* BulletHell_Left/left_spawn2 */
    { 1, 2, 1, 1, 1, -64.0f, 0.0f, 0.0f, 0.0f, 600.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -600.0f, 1.0f, 1.0f },  /* BulletHell_Left_2/left_spawn */
    { 1, 2, 1, 1, 1, -64.0f, 300.0f, 0.0f, 0.0f, 600.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 600.0f, 1.0f, 1.0f },  /* BulletHell_Left_2/left_spawn2 */
    { 1, 2, 1, 1, 1, -64.0f, -100.0f, 0.0f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Left_3/left_spawn */
    { 1, 2, 1, 1, 1, -64.0f, -400.0f, 0.166f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Left_3/left_spawn3 */
    { 1, 2, 1, 1, 1, -64.0f, -250.0f, 0.333f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Left_3/left_spawn5 */
    { 1, 2, 1, 1, 1, -64.0f, -100.0f, 0.5f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Left_3/left_spawn7 */
    { 1, 2, 1, 1, 1, -64.0f, -400.0f, 0.667f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Left_3/left_spawn9 */
    { 1, 2, 1, 1, 1, -64.0f, -250.0f, 0.833f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Left_3/left_spawn11 */
    { 3, 2, 2, 1, 1, 64.0f, 0.0f, 0.0f, 0.0f, 640.0f, 0.0f, 1.0f, 2.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 100.0f, 3.0f, 3.0f },  /* BulletHell_Right/right_spawn */
    { 3, 2, 2, 1, 1, 64.0f, 320.0f, 0.5f, 0.0f, 640.0f, 0.0f, 1.0f, 2.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 100.0f, 3.0f, 3.0f },  /* BulletHell_Right/right_spawn2 */
    { 3, 2, 2, 1, 1, 64.0f, 0.0f, 0.0f, 0.0f, 600.0f, 0.0f, 1.0f, 1.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -600.0f, 1.0f, 1.0f },  /* BulletHell_Right_2/right_spawn */
    { 3, 2, 2, 1, 1, 64.0f, 300.0f, 0.0f, 0.0f, 600.0f, 0.0f, 1.0f, 1.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 600.0f, 1.0f, 1.0f },  /* BulletHell_Right_2/right_spawn2 */
    { 3, 2, 2, 1, 1, 64.0f, -100.0f, 0.0f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Right_3/right_spawn */
    { 3, 2, 2, 1, 1, 64.0f, -400.0f, 0.167f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Right_3/right_spawn2 */
    { 3, 2, 2, 1, 1, 64.0f, -250.0f, 0.333f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Right_3/right_spawn3 */
    { 3, 2, 2, 1, 1, 64.0f, -100.0f, 0.5f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Right_3/right_spawn4 */
    { 3, 2, 2, 1, 1, 64.0f, -400.0f, 0.667f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Right_3/right_spawn5 */
    { 3, 2, 2, 1, 1, 64.0f, -250.0f, 0.833f, 0.0f, 450.0f, 0.0f, 1.0f, 6.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f, 1.0f, 1.0f },  /* BulletHell_Right_3/right_spawn6 */
    { 1, 1, 3, 1, 1, 0.0f, -64.0f, 0.0f, 640.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 100.0f, 0.0f, 3.0f, 3.0f },  /* BulletHell_Top/top_spawn */
    { 1, 1, 3, 1, 1, 320.0f, -64.0f, 0.5f, 640.0f, 0.0f, 0.0f, 1.0f, 2.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 100.0f, 0.0f, 3.0f, 3.0f },  /* BulletHell_Top/top_spawn2 */
    { 1, 1, 3, 1, 1, 0.0f, -64.0f, 0.0f, 600.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, -600.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_2/top_spawn */
    { 1, 1, 3, 1, 1, 300.0f, -64.0f, 0.0f, 600.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 600.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_2/top_spawn2 */
    { 1, 1, 3, 1, 1, -100.0f, -64.0f, 0.0f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_3/top_spawn */
    { 1, 1, 3, 1, 1, -400.0f, -64.0f, 0.167f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_3/top_spawn2 */
    { 1, 1, 3, 1, 1, -250.0f, -64.0f, 0.333f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_3/top_spawn3 */
    { 1, 1, 3, 1, 1, -100.0f, -64.0f, 0.5f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_3/top_spawn4 */
    { 1, 1, 3, 1, 1, -400.0f, -64.0f, 0.667f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_3/top_spawn5 */
    { 1, 1, 3, 1, 1, -250.0f, -64.0f, 0.833f, 450.0f, 0.0f, 0.0f, 1.0f, 6.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 50.0f, 0.0f, 1.0f, 1.0f },  /* BulletHell_Top_3/top_spawn6 */
};
/* ====================== END GENERATED ====================== */

/* ZoneService.get_anchor_position (zone_service.gd:308-329) on the zone rect. */
BT_HD static float bt_bh_anchor_x(BT_DEVICE BtState* s, int anchor) {
    if (anchor == 2 || anchor == 5 || anchor == 8) return bt_generation_map_width(s) * 0.5f;
    if (anchor == 3 || anchor == 6 || anchor == 9) return bt_generation_map_width(s);
    return 0.0f;
}
BT_HD static float bt_bh_anchor_y(BT_DEVICE BtState* s, int anchor) {
    if (anchor >= 4 && anchor <= 6) return bt_generation_map_height(s) * 0.5f;
    if (anchor >= 7) return bt_generation_map_height(s);
    return 0.0f;
}

BT_HD static int bt_bh_iabs(int v) { return v < 0 ? -v : v; }

/* bullets_generator.gd:44-55: the spawner count along a zone axis. */
BT_HD static int bt_bh_duplications(BT_DEVICE BtState* s, BT_CONST_PTR(BtBulletGen) G, float gx, float gy) {
    if (G->dup_along == 1) {
        if (G->dup_dx > 0.0f)
            return (int)((double)bt_bh_iabs((int)(bt_generation_map_width(s) - gx)) / (double)G->dup_dx + 1.0);
        if (G->dup_dx < 0.0f)
            return (int)((double)bt_bh_iabs((int)(gx - bt_generation_map_width(s))) / (double)G->dup_dx + 1.0);
        return 1;
    }
    if (G->dup_along == 2) {
        if (G->dup_dy > 0.0f)
            return (int)((double)bt_bh_iabs((int)(bt_generation_map_height(s) - gy)) / (double)G->dup_dy + 1.0);
        if (G->dup_dy < 0.0f)
            return (int)((double)bt_bh_iabs((int)(gy - bt_generation_map_height(s))) / (double)G->dup_dy + 1.0);
        return 1;
    }
    return (int)G->duplications;
}

/* BulletSpawner interval: bullet_hell.spawn_rate * generator.spawn_rate_factor. */
BT_HD static double bt_bh_interval(BT_DEVICE BtState* s, int gen) {
    return s->bh_spawn_rate * (double)BT_BULLET_GENS[gen].spawn_rate_factor;
}

/* main.gd:303-311 at a bullet-hell wave start: one pick_random over
 * ZoneService.bullets_hell, then _update_bullet_hell_parameters(min(wave, 20),
 * is_elite_wave, is_horde_wave).  The generators place their spawners one idle
 * frame later (bh_wait). */
BT_HD static void bt_bullet_hell_configure(BT_DEVICE BtState* s, int scene) {
    BT_CONST_PTR(BtBulletHell) H = &BT_BULLET_HELLS[scene];
    double w = (double)(s->wave > 20 ? 20 : s->wave);
    if (bt_wave_has_elite_event(s, s->wave, 0) || bt_wave_has_elite_event(s, s->wave, 1))
        w /= 2.0;
    s->bh_scene = (unsigned char)scene;
    s->bh_spawn_rate = (double)H->spawn_rate - w / 20.0;
    s->bh_speed = (double)H->projectile_speed + w * 2.0;
    double base = 1.0 + H->damage_increase_each_wave * (double)(s->wave - 1);
    s->bh_damage = bt_enemy_final_damage(s, base, -50.0f);
    s->bh_active = 1;
    s->bh_n = 0;
    s->bh_wait = 1;
}
BT_HD static void bt_bullet_hell_start(BT_DEVICE BtState* s) {
    bt_bullet_hell_configure(s, (int)bt_rng_bounded(&s->rng, (unsigned int)BT_NBULLET_HELLS));
}

/* bullets_generator.gd:42-60 + BulletSpawner onready: one spawner per
 * duplication, at the generator position plus index * duplication offset, its
 * clock pre-advanced by interval * (start_cool_down + index * offset_start_cd). */
BT_HD static void bt_bullet_hell_build(BT_DEVICE BtState* s) {
    BT_CONST_PTR(BtBulletHell) H = &BT_BULLET_HELLS[s->bh_scene];
    int n = 0;
    for (int g = (int)H->gen_first; g < (int)H->gen_first + (int)H->n_gens; g++) {
        BT_CONST_PTR(BtBulletGen) G = &BT_BULLET_GENS[g];
        if (!G->is_active) continue;
        float gx = bt_bh_anchor_x(s, (int)G->anchor) + G->off_x;
        float gy = bt_bh_anchor_y(s, (int)G->anchor) + G->off_y;
        int dup = bt_bh_duplications(s, G, gx, gy);
        for (int i = 0; i < dup; i++) {
            if (n >= BT_BH_MAX_EMITTERS) { s->bh_overflow = 1; break; }
            double start_cd = (double)G->start_cd + (double)i * (double)G->dup_start_cd;
            s->bh_gen[n] = (unsigned char)g;
            s->bh_x[n] = gx + (float)i * G->dup_dx;
            s->bh_y[n] = gy + (float)i * G->dup_dy;
            s->bh_tick[n] = bt_bh_interval(s, g) * start_cd;
            n++;
        }
    }
    s->bh_n = (unsigned char)n;
}

/* BulletSpawner.spawn_projectile (bullets_generator.gd:91-113). */
BT_HD static void bt_bullet_hell_fire(BT_DEVICE BtState* s, int e) {
    int g = (int)s->bh_gen[e];
    BT_CONST_PTR(BtBulletGen) G = &BT_BULLET_GENS[g];
    /* get_random_position_spawning: two rand_range draws even at zero spread */
    float ox = bt_rand_range(s, -G->rand_x * 0.5f, G->rand_x * 0.5f);
    float oy = bt_rand_range(s, -G->rand_y * 0.5f, G->rand_y * 0.5f);
    float rot = bt_atan2f(G->dir_y, G->dir_x);   /* direction.angle_to_point(ZERO): Vector2 angle */
    int spd = (int)(s->bh_speed * (double)G->speed_factor);         /* spawn_projectile(rot, spd: int) */
    /* get_base_damage(current_wave) into Hitbox.set_damage(p_value: int) */
    double dmg = (long long)((s->bh_damage + (double)BT_BULLET_HELLS[s->bh_scene].damage_increase_each_wave
                              * (double)(s->wave - 1)) * (double)G->damage_factor);
    int pj = bt_spawn_projectile(s, s->bh_x[e] + ox, s->bh_y[e] + oy, rot, (float)spd, dmg,
                                 BT_SHAPE_CIRCLE, BT_BH_PROJ_RADIUS, 0.0f, 0.0f, rot, 0);
    if (pj < 0) return;
    s->pr_bhgen[pj] = (unsigned char)g;
    s->pr_data[pj].sinusoid.x = 0.0f;
    s->pr_data[pj].sinusoid.y = 0.0f;
}

/* BulletSpawner._physics_process: tick += delta * enemy_time_factor, and every whole interval strictly exceeded fires a shot.  Runs after
 * the enemy projectile pass: a shot spawned this frame moves from the next one. */
BT_HD static void bt_bullet_hell_step(BT_DEVICE BtState* s) {
    if (!s->bh_active) return;
    if (s->bh_wait > 0) {
        if (--s->bh_wait == 0) bt_bullet_hell_build(s);
        return;
    }
    for (int e = 0; e < (int)s->bh_n; e++) {
        double interval = bt_bh_interval(s, (int)s->bh_gen[e]);
        s->bh_tick[e] += (double)BT_DT * s->enemy_time_factor;
        while (s->bh_tick[e] > interval) {
            s->bh_tick[e] -= interval;
            bt_bullet_hell_fire(s, e);
        }
    }
}

/* bullet_hell_projectile.gd:7-23, which runs before the inherited movement
 * (GDScript call_multilevel walks the derived script first): the test reads the
 * position the previous frame left. */
BT_HD static int bt_bh_projectile_out(BT_DEVICE BtState* s, int p) {
    int dir = (int)BT_BULLET_GENS[s->pr_bhgen[p]].dir;
    if (dir == 1) return s->prx[p] > bt_generation_map_width(s) + BT_BH_MARGIN;
    if (dir == 2) return s->prx[p] < -BT_BH_MARGIN;
    if (dir == 3) return s->pry[p] > bt_generation_map_height(s) + BT_BH_MARGIN;
    return s->pry[p] < -BT_BH_MARGIN;
}

/* projectile.gd:58-62: sinusoidal_offset = (sin t.x, sin t.y) * amplitude * 0.5,
 * t advanced by delta * sinusoidal_motion_speed, added to the velocity. */
BT_HD static void bt_bh_projectile_move(BT_DEVICE BtState* s, int p) {
    BT_CONST_PTR(BtBulletGen) G = &BT_BULLET_GENS[s->pr_bhgen[p]];
    float dt = BT_DT * s->enemy_time_factor;
    float offx = 0.0f, offy = 0.0f;
    if (G->sin_ax != 0.0f || G->sin_ay != 0.0f) {
        s->pr_data[p].sinusoid.x += dt * G->sin_sx;
        s->pr_data[p].sinusoid.y += dt * G->sin_sy;
        offx = bt_sinf(s->pr_data[p].sinusoid.x) * G->sin_ax * 0.5f;
        offy = bt_sinf(s->pr_data[p].sinusoid.y) * G->sin_ay * 0.5f;
    }
    s->prx[p] += (s->prvx[p] + offx) * dt;
    s->pry[p] += (s->prvy[p] + offy) * dt;
}

#endif /* BROTATO_BULLET_HELL_H */
