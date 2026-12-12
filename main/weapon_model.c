// main/weapon_model.c —— 见 weapon_model.h。纯逻辑，host tests 覆盖。
#include "weapon_model.h"

static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// 0..1000 的定点进度曲线，避免依赖浮点库的精度差异。
static int32_t ease_out(int32_t p) {   // 1-(1-p)^2
    int32_t q = 1000 - p;
    return 1000 - q * q / 1000;
}

static int32_t ease_in(int32_t p) {    // p^2
    return p * p / 1000;
}

static int32_t ease_in_out(int32_t p) {
    return p < 500 ? 2 * p * p / 1000 : 1000 - 2 * (1000 - p) * (1000 - p) / 1000;
}

static int32_t progress(uint32_t t, uint32_t start, uint32_t len) {
    if (t <= start) return 0;
    if (len == 0 || t >= start + len) return 1000;
    return (int32_t)((t - start) * 1000u / len);
}

static bool mode_allowed(uint8_t modes, wpn_mode_t mode) {
    return mode < WPN_MODE_COUNT && (modes & WPN_MODE_BIT(mode));
}

void wpn_model_init(wpn_model_t *m, uint16_t capacity, uint16_t rpm, uint8_t modes,
                    wpn_mode_t default_mode, bool has_slide) {
    *m = (wpn_model_t){0};
    m->capacity = capacity ? capacity : 1;
    m->interval_ms = 60000u / (rpm ? rpm : 600u);
    if (m->interval_ms == 0) m->interval_ms = 1;
    m->modes = (uint8_t)(modes & (WPN_MODE_BIT(WPN_MODE_COUNT) - 1u));
    if (!m->modes) m->modes = WPN_MODE_BIT(WPN_MODE_SEMI);
    m->mode = default_mode;
    if (!mode_allowed(m->modes, m->mode)) {
        for (int i = 0; i < WPN_MODE_COUNT; i++) {
            if (mode_allowed(m->modes, (wpn_mode_t)i)) { m->mode = (wpn_mode_t)i; break; }
        }
    }
    m->has_slide = has_slide;
    m->ammo = m->capacity;
}

static bool ready(const wpn_model_t *m, uint32_t now) {
    return !m->has_shot || (uint32_t)(now - m->last_shot) >= m->interval_ms;
}

static uint32_t shoot(wpn_model_t *m, uint32_t now) {
    if (m->shot_n < WPN_MAX_SHOTS_PER_TICK) m->shot_at[m->shot_n++] = now;
    m->ammo--;
    m->has_shot = true;
    m->last_shot = now;
    m->shots_total++;
    return WPN_EV_SHOT;
}

static uint32_t dry(wpn_model_t *m, uint32_t now) {
    m->has_dry = true;
    m->last_dry = now;
    return WPN_EV_DRY;
}

uint32_t wpn_model_trigger(wpn_model_t *m, bool down, uint32_t now) {
    m->shot_n = 0;
    if (!down) {
        m->trigger_held = false;
        return 0;
    }
    if (m->trigger_held) return 0;          // 重复的按下事件
    m->trigger_held = true;
    if (m->reloading) return WPN_EV_REJECT;
    if (m->ammo == 0) return dry(m, now);

    switch (m->mode) {
    case WPN_MODE_SEMI:
        if (ready(m, now)) return shoot(m, now);
        m->semi_pending = true;
        return 0;
    case WPN_MODE_BURST:
        if (m->burst_left) return 0;        // 一组三连发没打完不重新计数
        m->burst_left = WPN_BURST_SHOTS;
        if (ready(m, now)) {
            m->burst_left--;
            return shoot(m, now);
        }
        return 0;
    case WPN_MODE_AUTO:
    default:
        return ready(m, now) ? shoot(m, now) : 0;
    }
}

uint32_t wpn_model_reload(wpn_model_t *m, uint32_t now) {
    if (m->reloading || m->ammo >= m->capacity) return WPN_EV_REJECT;
    m->reloading = true;
    m->reload_from_empty = m->ammo == 0;
    m->mag_out = false;
    m->mag_seated = false;
    m->racked = false;
    m->reload_start = now;
    m->burst_left = 0;
    m->semi_pending = false;
    return WPN_EV_RELOAD_START;
}

uint32_t wpn_model_next_mode(wpn_model_t *m) {
    if (m->reloading) return WPN_EV_REJECT;
    for (int step = 1; step < WPN_MODE_COUNT; step++) {
        wpn_mode_t next = (wpn_mode_t)((m->mode + step) % WPN_MODE_COUNT);
        if (mode_allowed(m->modes, next)) {
            m->mode = next;
            m->burst_left = 0;
            m->semi_pending = false;
            return WPN_EV_MODE;
        }
    }
    return WPN_EV_REJECT;
}

uint32_t wpn_model_tick(wpn_model_t *m, uint32_t now) {
    uint32_t ev = 0;
    m->shot_n = 0;
    if (m->reloading) {
        uint32_t t = now - m->reload_start;
        if (!m->mag_out && t >= WPN_RL_DIP_END) {
            m->mag_out = true;
            m->ammo = 0;
            ev |= WPN_EV_MAG_OUT;
        }
        if (!m->mag_seated && t >= WPN_RL_SEATED) {
            m->mag_seated = true;
            m->ammo = m->capacity;
            ev |= WPN_EV_MAG_SEATED;
        }
        if (m->reload_from_empty && !m->racked && t >= WPN_RL_RACK_AT) {
            m->racked = true;
            ev |= WPN_EV_RACK;
        }
        uint32_t done = m->reload_from_empty ? WPN_RL_DONE_EMPTY : WPN_RL_DONE_TACTICAL;
        if (t >= done) {
            m->reloading = false;
            ev |= WPN_EV_RELOAD_DONE;
        }
        return ev;
    }

    if (!ready(m, now)) return ev;
    if (m->semi_pending) {
        m->semi_pending = false;
        if (m->ammo) return ev | shoot(m, now);
    }
    if (m->burst_left) {
        if (m->ammo == 0) {
            m->burst_left = 0;
            return ev;
        }
        m->burst_left--;
        return ev | shoot(m, now);
    }
    if (m->mode == WPN_MODE_AUTO && m->trigger_held && m->ammo) {
        // 连射保持节拍：下一发按“上一发的理论时刻 + 间隔”计，而不是按本帧时刻。
        // 否则每发都被帧周期（20~40 ms）向上取整，800 发/分会掉到 500~600 发/分。
        // 落后超过一个间隔（卡顿、刚松开又按下）就从当前时刻重新起算，不补射。
        // 一帧跨过几个间隔就补打几发（每发记各自的理论时刻），最多 WPN_MAX_SHOTS_PER_TICK。
        // 落后超过这个范围（卡顿、刚松开又按下）就从当前时刻重新起算，不补射。
        uint32_t due = m->last_shot + m->interval_ms;
        if ((uint32_t)(now - due) >= m->interval_ms * WPN_MAX_SHOTS_PER_TICK) due = now;
        while (m->ammo && m->shot_n < WPN_MAX_SHOTS_PER_TICK && (int32_t)(now - due) >= 0) {
            ev |= shoot(m, due);
            due += m->interval_ms;
        }
    }
    return ev;
}

static void barrel_follow(const wpn_anim_cfg_t *cfg, wpn_pose_t *out);

void wpn_model_pose(const wpn_model_t *m, const wpn_anim_cfg_t *cfg, uint32_t now,
                    wpn_pose_t *out) {
    *out = (wpn_pose_t){ .mag_opa = 255 };

    // ---- 开火：后坐 + 上跳 + 套筒往复 + 枪口火焰 ----
    bool slide_locked = false;
    if (m->has_shot) {
        uint32_t t = now - m->last_shot;
        uint32_t kick = 25;
        uint32_t settle = clamp_u32(m->interval_ms * 8u / 10u, 60, 165) - kick;
        int32_t f = t < kick ? ease_out(progress(t, 0, kick))
                             : 1000 - ease_in_out(progress(t, kick, settle));
        out->body_dx = (int16_t)(-(int32_t)cfg->recoil_back * f / 1000);
        out->body_dy = (int16_t)(-(int32_t)cfg->recoil_up * f / 1000);

        uint32_t flash_ms = WPN_FLASH_MS;
        if (flash_ms > m->interval_ms / 2u + 8u) flash_ms = m->interval_ms / 2u + 8u;
        out->flash_visible = t < flash_ms;
        out->flash_frame = (uint8_t)(m->shots_total & 1u);

        if (cfg->slide_travel) {
            // 空仓挂机：最后一发打完套筒停在后方，直到换弹释放。
            slide_locked = m->reloading
                ? (m->reload_from_empty && (now - m->reload_start) < WPN_RL_RACK_AT)
                : m->ammo == 0;
            uint32_t back = 18, hold = 14;
            uint32_t ret = clamp_u32(m->interval_ms * 6u / 10u, 24, 80);
            int32_t s;
            if (t < back) s = ease_out(progress(t, 0, back));
            else if (t < back + hold || slide_locked) s = 1000;
            else s = 1000 - ease_in(progress(t, back + hold, ret));
            out->slide_dx = (int16_t)(-(int32_t)cfg->slide_travel * s / 1000);
        }
    }

    // ---- 空仓扣扳机：轻微一抖 ----
    if (m->has_dry && (uint32_t)(now - m->last_dry) < 90u) {
        uint32_t t = now - m->last_dry;
        out->body_dx += (int16_t)(t < 45 ? -2 : -1);
    }

    // ---- 换弹 ----
    if (m->reloading) {
        uint32_t t = now - m->reload_start;
        uint32_t done = m->reload_from_empty ? WPN_RL_DONE_EMPTY : WPN_RL_DONE_TACTICAL;
        // 枪身下沉 6px，弹匣到位后回正
        int32_t dip = ease_out(progress(t, 0, WPN_RL_DIP_END));
        if (t > WPN_RL_SEATED) dip = 1000 - ease_in_out(progress(t, WPN_RL_SEATED, 120));
        out->body_dy += (int16_t)(6 * dip / 1000);

        if (cfg->mag_rock) {
            // 前挂后卡：后端先放下、绕前挂钩向前摆出 → 脱钩下落；
            // 装上时前端先挂住（倾斜状态上升）→ 向后摆正卡住。
            const uint32_t swing_end = 230, drop_end = 400, hook_end = 690;
            if (t < WPN_RL_DIP_END) {
                out->mag_dy = 0;
            } else if (t < swing_end) {
                int32_t p = progress(t, WPN_RL_DIP_END, swing_end - WPN_RL_DIP_END);
                out->mag_angle = (int16_t)(WPN_ROCK_ANGLE * ease_out(p) / 1000);
            } else if (t < drop_end) {
                int32_t p = progress(t, swing_end, drop_end - swing_end);
                out->mag_angle = WPN_ROCK_ANGLE;
                out->mag_dy = (int16_t)(150 * ease_in(p) / 1000);
                out->mag_opa = (uint8_t)(p < 550 ? 255 : 255 - 255 * (p - 550) / 450);
            } else if (t < WPN_RL_MAG_IN_START) {
                out->mag_angle = WPN_ROCK_ANGLE;
                out->mag_opa = 0;
                out->mag_dy = 150;
            } else if (t < hook_end) {
                int32_t p = progress(t, WPN_RL_MAG_IN_START, hook_end - WPN_RL_MAG_IN_START);
                out->mag_angle = WPN_ROCK_ANGLE;
                out->mag_dy = (int16_t)(70 * (1000 - ease_out(p)) / 1000);
                out->mag_opa = (uint8_t)(p < 400 ? 255 * p / 400 : 255);
            } else if (t < WPN_RL_SEATED) {
                int32_t p = progress(t, hook_end, WPN_RL_SEATED - hook_end);
                out->mag_angle = (int16_t)(WPN_ROCK_ANGLE * (1000 - ease_in(p)) / 1000);
            }
        } else if (t < WPN_RL_DIP_END) {
            out->mag_dy = 0;
        } else if (t < WPN_RL_MAG_OUT_END) {
            int32_t p = progress(t, WPN_RL_DIP_END, WPN_RL_MAG_OUT_END - WPN_RL_DIP_END);
            out->mag_dy = (int16_t)(150 * ease_in(p) / 1000);
            out->mag_opa = (uint8_t)(p < 550 ? 255 : 255 - 255 * (p - 550) / 450);
        } else if (t < WPN_RL_MAG_IN_START) {
            out->mag_opa = 0;
            out->mag_dy = 150;
        } else if (t < WPN_RL_SEATED) {
            int32_t p = progress(t, WPN_RL_MAG_IN_START, WPN_RL_SEATED - WPN_RL_MAG_IN_START);
            out->mag_dy = (int16_t)(80 * (1000 - ease_out(p)) / 1000);
            out->mag_opa = (uint8_t)(p < 400 ? 255 * p / 400 : 255);
        }

        if (m->reload_from_empty && t >= WPN_RL_RACK_AT && t < done) {
            // 释放套筒 / 拉机柄：套筒弹回，整枪向后顿一下
            int32_t p = progress(t, WPN_RL_RACK_AT, 70);
            if (cfg->slide_travel) {
                out->slide_dx = (int16_t)(-(int32_t)cfg->slide_travel * (1000 - ease_in(p)) / 1000);
            }
            out->body_dx += (int16_t)(p < 1000 ? -3 : -1);
        }
    }
    barrel_follow(cfg, out);

    // 快速全自动：套筒在两端之间来回，画虚影表现“快到看不清”的往复
    if (cfg->slide_travel && m->has_shot && m->mode == WPN_MODE_AUTO &&
        m->interval_ms <= WPN_BLUR_MAX_INTERVAL_MS && !m->reloading) {
        uint32_t t = now - m->last_shot;
        uint32_t hold = m->interval_ms + 20u;     // 下一发应该到来的时间 + 余量
        if (t < hold) {
            out->slide_blur = 255;
        } else if (t < hold + WPN_BLUR_FADE_MS) {
            out->slide_blur = (uint8_t)(255u - 255u * (t - hold) / WPN_BLUR_FADE_MS);
        }
        if (m->ammo == 0 && t >= m->interval_ms) out->slide_blur = 0;   // 打空挂机：不再往复
    }
}

// 枪管跟随套筒：先一起后移一小段（短后坐），之后套筒继续后退、枪管尾端下沉（枪口上翘）。
static void barrel_follow(const wpn_anim_cfg_t *cfg, wpn_pose_t *out) {
    if (!cfg->slide_travel || out->slide_dx >= 0) return;
    int32_t back = -out->slide_dx;                       // 0 .. travel
    int32_t lock = cfg->slide_travel * WPN_BARREL_SHORT_RECOIL_PCT / 100;
    if (lock < 1) lock = 1;
    out->barrel_dx = (int16_t)-(back < lock ? back : lock);
    int32_t tilt_span = cfg->slide_travel - lock;
    if (back > lock && tilt_span > 0) {
        int32_t f = (back - lock) * 1000 / tilt_span;
        if (f > 1000) f = 1000;
        out->barrel_angle = (int16_t)(WPN_BARREL_TILT * f / 1000);
    }
}

bool wpn_shell_offset(uint32_t t, uint32_t seed, int16_t *dx, int16_t *dy, uint8_t *spin) {
    if (t >= WPN_SHELL_LIFE_MS) return false;
    // 单位：px/ms，以千分之一为定点。
    int32_t vx = 110 + (int32_t)(seed % 7u) * 12;          // 向右抛出
    int32_t vy = -(320 + (int32_t)(seed % 5u) * 22);       // 向上
    const int32_t g = 16;                                  // 0.0016 px/ms^2 ×10^4
    int32_t ti = (int32_t)t;
    *dx = (int16_t)(vx * ti / 1000);
    *dy = (int16_t)((vy * ti) / 1000 + g * ti * ti / 20000);
    *spin = (uint8_t)((t / 45u + seed) & 3u);
    return true;
}

const char *wpn_mode_name(wpn_mode_t mode) {
    switch (mode) {
    case WPN_MODE_SEMI:  return "单发";
    case WPN_MODE_BURST: return "三连发";
    case WPN_MODE_AUTO:  return "全自动";
    default:             return "?";
    }
}

const char *wpn_mode_name_en(wpn_mode_t mode) {
    switch (mode) {
    case WPN_MODE_SEMI:  return "Semi";
    case WPN_MODE_BURST: return "Burst";
    case WPN_MODE_AUTO:  return "Auto";
    default:             return "?";
    }
}
