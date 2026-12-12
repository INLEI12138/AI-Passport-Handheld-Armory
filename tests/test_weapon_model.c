// Host tests for main/weapon_model.c: fire modes, rate of fire, reload timeline,
// animation poses and shell trajectories.
#include <assert.h>
#include <string.h>

#include "weapon_model.h"

static const wpn_anim_cfg_t CFG = { .recoil_back = 10, .recoil_up = 6, .slide_travel = 20 };
#define ALL_MODES (WPN_MODE_BIT(WPN_MODE_SEMI) | WPN_MODE_BIT(WPN_MODE_BURST) | \
                   WPN_MODE_BIT(WPN_MODE_AUTO))

static int count_shots(wpn_model_t *m, uint32_t from, uint32_t to, uint32_t step) {
    int shots = 0;
    for (uint32_t t = from; t < to; t += step) {
        if (wpn_model_tick(m, t) & WPN_EV_SHOT) shots++;
    }
    return shots;
}

static void test_init_defaults(void) {
    wpn_model_t m;
    wpn_model_init(&m, 0, 0, 0, WPN_MODE_AUTO, false);
    assert(m.capacity == 1 && m.ammo == 1);
    assert(m.interval_ms == 100);                 // rpm 0 -> 600
    assert(m.mode == WPN_MODE_SEMI);              // modes 0 -> semi only

    wpn_model_init(&m, 30, 900, WPN_MODE_BIT(WPN_MODE_BURST) | WPN_MODE_BIT(WPN_MODE_AUTO),
                   WPN_MODE_SEMI, false);
    assert(m.mode == WPN_MODE_BURST);             // default not allowed -> lowest allowed
    assert(m.interval_ms == 66);
}

static void test_semi(void) {
    wpn_model_t m;
    wpn_model_init(&m, 15, 600, WPN_MODE_BIT(WPN_MODE_SEMI), WPN_MODE_SEMI, true);
    assert(wpn_model_trigger(&m, true, 1000) == WPN_EV_SHOT);
    assert(m.ammo == 14);
    assert(wpn_model_trigger(&m, true, 1005) == 0);          // repeated press event ignored
    assert(count_shots(&m, 1010, 2000, 10) == 0);            // holding does not repeat
    assert(wpn_model_trigger(&m, false, 1020) == 0);
    // Pressed again during cooldown: buffered, fired once cooldown ends.
    assert(wpn_model_trigger(&m, true, 1050) == 0);
    assert(wpn_model_tick(&m, 1090) == 0);
    assert(wpn_model_tick(&m, 1100) == WPN_EV_SHOT);
    assert(m.ammo == 13);
    assert(wpn_model_tick(&m, 1300) == 0);
}

static void test_auto_rate(void) {
    wpn_model_t m;
    wpn_model_init(&m, 30, 600, ALL_MODES, WPN_MODE_AUTO, false);
    assert(wpn_model_trigger(&m, true, 0) == WPN_EV_SHOT);
    assert(count_shots(&m, 10, 1000, 10) == 9);              // 100, 200 ... 900
    assert(m.ammo == 20);
    wpn_model_trigger(&m, false, 1000);
    assert(count_shots(&m, 1000, 2000, 10) == 0);
    // Holding until the magazine runs dry stops without dry-fire spam.
    wpn_model_trigger(&m, true, 2000);
    assert(count_shots(&m, 2010, 5000, 10) == 19);
    assert(m.ammo == 0);
    wpn_model_trigger(&m, false, 5000);
    assert(wpn_model_trigger(&m, true, 5100) == WPN_EV_DRY);
}

// 帧周期不整除射击间隔时，全自动射速仍等于 rpm（不被帧周期向上取整）。
static void test_auto_rate_coarse_frames(void) {
    // 帧周期比射击间隔还长（设备上整屏刷新 60~120 ms）时也要补足发数。
    const uint32_t frames[] = { 20, 33, 40, 60, 90, 120 };
    for (int f = 0; f < 6; f++) {
        wpn_model_t m;
        wpn_model_init(&m, 999, 1200, ALL_MODES, WPN_MODE_AUTO, false);   // 50 ms 间隔（G18C）
        assert(wpn_model_trigger(&m, true, 0) == WPN_EV_SHOT);
        assert(m.shot_n == 1 && m.shot_at[0] == 0);
        uint32_t shots = 1, prev = 0;
        for (uint32_t t = frames[f]; t <= 3000; t += frames[f]) {
            uint32_t ev = wpn_model_tick(&m, t);
            assert(!!(ev & WPN_EV_SHOT) == (m.shot_n > 0));
            for (int i = 0; i < m.shot_n; i++) {
                assert(m.shot_at[i] <= t && m.shot_at[i] - prev == 50);   // 理论时刻严格等间隔
                prev = m.shot_at[i];
                shots++;
            }
            if (m.shot_n) assert(wpn_model_last_shot(&m) == prev);
        }
        assert(shots >= 3000 / 50 - 2 && shots <= 3000 / 50 + 1);   // ≈61 发，与帧周期无关
    }
    // 卡顿超过 WPN_MAX_SHOTS_PER_TICK 个间隔：从当前时刻重新起算，只打一发
    wpn_model_t m;
    wpn_model_init(&m, 99, 600, ALL_MODES, WPN_MODE_AUTO, false);
    wpn_model_trigger(&m, true, 0);
    assert(wpn_model_tick(&m, 500) == WPN_EV_SHOT && m.shot_n == 1 && wpn_model_last_shot(&m) == 500);
    assert(wpn_model_tick(&m, 520) == 0 && m.shot_n == 0);
    // 一帧跨三个间隔：补三发
    assert(wpn_model_tick(&m, 820) == WPN_EV_SHOT && m.shot_n == 3);
    assert(m.shot_at[0] == 600 && m.shot_at[1] == 700 && m.shot_at[2] == 800);
    // 弹匣打空时补射也停
    wpn_model_init(&m, 2, 1200, ALL_MODES, WPN_MODE_AUTO, false);
    wpn_model_trigger(&m, true, 0);
    assert(wpn_model_tick(&m, 180) == WPN_EV_SHOT && m.shot_n == 1 && m.ammo == 0);
}

static void test_burst(void) {
    wpn_model_t m;
    wpn_model_init(&m, 5, 600, ALL_MODES, WPN_MODE_BURST, false);
    assert(wpn_model_trigger(&m, true, 0) == WPN_EV_SHOT);
    wpn_model_trigger(&m, false, 20);                        // release does not cancel burst
    assert(count_shots(&m, 10, 1000, 10) == 2);
    assert(m.ammo == 2);
    // Burst truncated by an empty magazine.
    assert(wpn_model_trigger(&m, true, 1000) == WPN_EV_SHOT);
    assert(count_shots(&m, 1010, 2000, 10) == 1);
    assert(m.ammo == 0 && m.burst_left == 0);
}

static void test_modes(void) {
    wpn_model_t m;
    wpn_model_init(&m, 30, 600, WPN_MODE_BIT(WPN_MODE_SEMI) | WPN_MODE_BIT(WPN_MODE_AUTO),
                   WPN_MODE_SEMI, false);
    assert(wpn_model_next_mode(&m) == WPN_EV_MODE && m.mode == WPN_MODE_AUTO);
    assert(wpn_model_next_mode(&m) == WPN_EV_MODE && m.mode == WPN_MODE_SEMI);
    wpn_model_init(&m, 30, 600, WPN_MODE_BIT(WPN_MODE_SEMI), WPN_MODE_SEMI, false);
    assert(wpn_model_next_mode(&m) == WPN_EV_REJECT);
    assert(strcmp(wpn_mode_name(WPN_MODE_BURST), "三连发") == 0);
    assert(strcmp(wpn_mode_name_en(WPN_MODE_AUTO), "Auto") == 0);
}

static void test_reload_empty(void) {
    wpn_model_t m;
    wpn_model_init(&m, 2, 600, WPN_MODE_BIT(WPN_MODE_SEMI), WPN_MODE_SEMI, true);
    assert(wpn_model_reload(&m, 0) == WPN_EV_REJECT);       // already full
    wpn_model_trigger(&m, true, 0);
    wpn_model_trigger(&m, false, 10);
    wpn_model_trigger(&m, true, 200);
    wpn_model_trigger(&m, false, 210);
    assert(m.ammo == 0);

    const uint32_t s = 1000;
    assert(wpn_model_reload(&m, s) == WPN_EV_RELOAD_START);
    assert(wpn_model_reload(&m, s + 10) == WPN_EV_REJECT);
    assert(wpn_model_trigger(&m, true, s + 20) == WPN_EV_REJECT);
    wpn_model_trigger(&m, false, s + 30);
    assert(wpn_model_next_mode(&m) == WPN_EV_REJECT);

    uint32_t seen = 0;
    for (uint32_t t = s; t <= s + WPN_RL_DONE_EMPTY + 20; t += 10) {
        uint32_t ev = wpn_model_tick(&m, t);
        if (ev & WPN_EV_MAG_SEATED) assert(t - s >= WPN_RL_SEATED && m.ammo == 2);
        if (ev & WPN_EV_RELOAD_DONE) assert(t - s >= WPN_RL_DONE_EMPTY);
        if (ev & WPN_EV_RACK) assert(t - s >= WPN_RL_RACK_AT && t - s < WPN_RL_RACK_AT + 10);
        assert(!(ev & WPN_EV_SHOT));
        seen |= ev;
    }
    assert(seen == (WPN_EV_MAG_OUT | WPN_EV_MAG_SEATED | WPN_EV_RACK | WPN_EV_RELOAD_DONE));
    assert(!m.reloading && m.ammo == 2);
    assert(wpn_model_trigger(&m, true, s + 1200) == WPN_EV_SHOT);
}

static void test_reload_tactical(void) {
    wpn_model_t m;
    wpn_model_init(&m, 10, 600, WPN_MODE_BIT(WPN_MODE_AUTO), WPN_MODE_AUTO, false);
    wpn_model_trigger(&m, true, 0);
    wpn_model_trigger(&m, false, 10);
    assert(m.ammo == 9);
    wpn_model_reload(&m, 100);
    assert(wpn_model_tick(&m, 100 + WPN_RL_DIP_END) == WPN_EV_MAG_OUT);
    assert(m.ammo == 0);
    assert(wpn_model_tick(&m, 100 + WPN_RL_DONE_TACTICAL) ==
           (WPN_EV_MAG_SEATED | WPN_EV_RELOAD_DONE));
    assert(m.ammo == 10);
}

static void test_pose_fire(void) {
    wpn_model_t m;
    wpn_pose_t p;
    wpn_model_init(&m, 1, 300, WPN_MODE_BIT(WPN_MODE_SEMI), WPN_MODE_SEMI, true);
    wpn_model_pose(&m, &CFG, 0, &p);
    assert(p.body_dx == 0 && p.body_dy == 0 && p.slide_dx == 0 && !p.flash_visible);
    assert(p.mag_opa == 255 && p.mag_dy == 0);

    wpn_model_trigger(&m, true, 1000);
    wpn_model_pose(&m, &CFG, 1000, &p);
    assert(p.flash_visible && p.body_dx == 0);
    assert(p.barrel_dx == 0 && p.barrel_angle == 0);   // still in battery
    wpn_model_pose(&m, &CFG, 1025, &p);
    assert(p.body_dx == -10 && p.body_dy == -6);
    assert(p.slide_dx == -20);
    wpn_model_pose(&m, &CFG, 1060, &p);
    assert(!p.flash_visible);
    wpn_model_pose(&m, &CFG, 1400, &p);
    assert(p.body_dx == 0 && p.body_dy == 0);
    // Last round fired: slide stays locked back, barrel short-recoiled and tilted muzzle-up.
    assert(p.slide_dx == -20);
    assert(p.barrel_dx == -(20 * WPN_BARREL_SHORT_RECOIL_PCT / 100));
    assert(p.barrel_angle == WPN_BARREL_TILT);

    // Dry trigger nudges the gun.
    wpn_model_trigger(&m, false, 1500);
    assert(wpn_model_trigger(&m, true, 1600) == WPN_EV_DRY);
    wpn_model_pose(&m, &CFG, 1610, &p);
    assert(p.body_dx < 0);
    wpn_model_pose(&m, &CFG, 1700, &p);
    assert(p.body_dx == 0);
}

static void test_pose_reload(void) {
    wpn_model_t m;
    wpn_pose_t p;
    wpn_model_init(&m, 1, 600, WPN_MODE_BIT(WPN_MODE_SEMI), WPN_MODE_SEMI, true);
    wpn_model_trigger(&m, true, 0);
    const uint32_t s = 1000;
    wpn_model_reload(&m, s);

    wpn_model_pose(&m, &CFG, s + 50, &p);
    assert(p.body_dy > 0 && p.mag_dy == 0 && p.mag_opa == 255);
    assert(p.slide_dx == -20);                               // still locked
    wpn_model_pose(&m, &CFG, s + 300, &p);
    assert(p.mag_dy > 40 && p.mag_opa < 255);
    wpn_model_pose(&m, &CFG, s + 450, &p);
    assert(p.mag_opa == 0);
    wpn_model_pose(&m, &CFG, s + 600, &p);
    assert(p.mag_dy > 0 && p.mag_dy <= 80 && p.mag_opa > 0);
    wpn_model_tick(&m, s + WPN_RL_SEATED);
    wpn_model_pose(&m, &CFG, s + WPN_RL_SEATED, &p);
    assert(p.mag_dy == 0 && p.mag_opa == 255);
    assert(p.slide_dx == -20);                               // released only at rack time
    wpn_model_pose(&m, &CFG, s + WPN_RL_RACK_AT + 35, &p);
    assert(p.slide_dx > -20 && p.slide_dx < 0 && p.body_dx < 0);
    wpn_model_tick(&m, s + WPN_RL_DONE_EMPTY);
    wpn_model_pose(&m, &CFG, s + WPN_RL_DONE_EMPTY + 5, &p);
    assert(p.slide_dx == 0 && p.body_dx == 0 && p.body_dy == 0 && p.mag_dy == 0);
    assert(p.barrel_dx == 0 && p.barrel_angle == 0);   // back in battery after the rack
}

static void test_pose_rock(void) {
    wpn_model_t m;
    wpn_pose_t p;
    const wpn_anim_cfg_t rock = { .recoil_back = 8, .recoil_up = 4, .mag_rock = true };
    wpn_model_init(&m, 30, 600, WPN_MODE_BIT(WPN_MODE_AUTO), WPN_MODE_AUTO, false);
    wpn_model_trigger(&m, true, 0);
    wpn_model_trigger(&m, false, 10);
    const uint32_t s = 1000;
    wpn_model_reload(&m, s);
    wpn_model_pose(&m, &rock, s + 60, &p);
    assert(p.mag_angle == 0 && p.mag_dy == 0);
    wpn_model_pose(&m, &rock, s + 230, &p);
    assert(p.mag_angle == WPN_ROCK_ANGLE && p.mag_dy == 0);   // swung forward, still hooked
    wpn_model_pose(&m, &rock, s + 350, &p);
    assert(p.mag_angle == WPN_ROCK_ANGLE && p.mag_dy > 40);   // dropping
    wpn_model_pose(&m, &rock, s + 470, &p);
    assert(p.mag_opa == 0);
    wpn_model_pose(&m, &rock, s + 690, &p);
    assert(p.mag_angle == WPN_ROCK_ANGLE && p.mag_dy == 0 && p.mag_opa == 255);  // front hooked
    wpn_model_pose(&m, &rock, s + 770, &p);
    assert(p.mag_angle < 0 && p.mag_angle > WPN_ROCK_ANGLE);  // rocking back
    wpn_model_tick(&m, s + WPN_RL_SEATED);
    wpn_model_pose(&m, &rock, s + WPN_RL_SEATED, &p);
    assert(p.mag_angle == 0 && p.mag_dy == 0);
    // straight magazines never rotate
    wpn_model_pose(&m, &CFG, s + 300, &p);
    assert(p.mag_angle == 0);
}

static void test_slide_blur(void) {
    wpn_model_t m;
    wpn_pose_t p;
    // Glock 18C-like: 1200 rpm (50 ms) full auto -> blur while firing, fades after release.
    wpn_model_init(&m, 33, 1200, WPN_MODE_BIT(WPN_MODE_SEMI) | WPN_MODE_BIT(WPN_MODE_AUTO),
                   WPN_MODE_AUTO, true);
    wpn_model_pose(&m, &CFG, 0, &p);
    assert(p.slide_blur == 0);                                 // not fired yet
    wpn_model_trigger(&m, true, 0);
    for (uint32_t t = 10; t <= 300; t += 10) {
        wpn_model_tick(&m, t);
        wpn_model_pose(&m, &CFG, t, &p);
        assert(p.slide_blur == 255);
    }
    wpn_model_trigger(&m, false, 300);
    uint32_t last = m.last_shot;
    wpn_model_pose(&m, &CFG, last + 50 + 20 + 40, &p);
    assert(p.slide_blur > 0 && p.slide_blur < 255);            // fading out
    wpn_model_pose(&m, &CFG, last + 50 + 20 + WPN_BLUR_FADE_MS, &p);
    assert(p.slide_blur == 0);
    // Semi mode: never blurred.
    wpn_model_next_mode(&m);
    assert(m.mode == WPN_MODE_SEMI);
    wpn_model_trigger(&m, true, 1000);
    wpn_model_pose(&m, &CFG, 1010, &p);
    assert(p.slide_blur == 0);
    // Slow full auto (600 rpm = 100 ms still fast; 300 rpm = 200 ms is not): no blur.
    wpn_model_init(&m, 30, 300, WPN_MODE_BIT(WPN_MODE_AUTO), WPN_MODE_AUTO, true);
    wpn_model_trigger(&m, true, 0);
    wpn_model_pose(&m, &CFG, 10, &p);
    assert(p.slide_blur == 0);
    // No slide: no blur.
    const wpn_anim_cfg_t noslide = { .recoil_back = 5, .recoil_up = 3 };
    wpn_model_init(&m, 30, 1200, WPN_MODE_BIT(WPN_MODE_AUTO), WPN_MODE_AUTO, false);
    wpn_model_trigger(&m, true, 0);
    wpn_model_pose(&m, &noslide, 10, &p);
    assert(p.slide_blur == 0);
}

static void test_shell(void) {
    int16_t dx, dy;
    uint8_t spin;
    assert(wpn_shell_offset(0, 3, &dx, &dy, &spin) && dx == 0 && dy == 0);
    assert(wpn_shell_offset(100, 3, &dx, &dy, &spin) && dx > 0 && dy < 0);
    int16_t apex = dy;
    assert(wpn_shell_offset(600, 3, &dx, &dy, &spin) && dy > apex);  // falling again
    assert(spin < 4);
    assert(!wpn_shell_offset(WPN_SHELL_LIFE_MS, 3, &dx, &dy, &spin));
}

int main(void) {
    test_init_defaults();
    test_semi();
    test_auto_rate();
    test_auto_rate_coarse_frames();
    test_burst();
    test_modes();
    test_reload_empty();
    test_reload_tactical();
    test_pose_fire();
    test_pose_reload();
    test_pose_rock();
    test_slide_blur();
    test_shell();
    return 0;
}
