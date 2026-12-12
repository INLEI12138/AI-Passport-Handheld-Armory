// main/weapon_model.h —— 武器射击 / 换弹状态机与动画姿态采样。
//
// 纯逻辑：不依赖 LVGL / ESP-IDF，时间统一用调用方给的毫秒时间戳（单调递增）。
// UI 每帧调用 wpn_model_tick() 推进状态，再用 wpn_model_pose() 取各图层偏移。
// 这样射速、换弹时序、动画曲线都能在 host tests 里精确验证。
#pragma once

#include "weapon_types.h"

#include <stdbool.h>
#include <stdint.h>

// 事件位：多个事件可在同一次调用中同时返回。
enum {
    WPN_EV_SHOT         = 1u << 0,  // 打出一发
    WPN_EV_DRY          = 1u << 1,  // 空仓扣扳机
    WPN_EV_RELOAD_START = 1u << 2,  // 开始换弹
    WPN_EV_MAG_OUT      = 1u << 3,  // 旧弹匣离枪（弹药数归零）
    WPN_EV_MAG_SEATED   = 1u << 4,  // 新弹匣到位（弹药数补满）
    WPN_EV_RELOAD_DONE  = 1u << 5,  // 换弹结束，可以开火
    WPN_EV_MODE         = 1u << 6,  // 射击模式已切换
    WPN_EV_REJECT       = 1u << 7,  // 操作被拒绝（满弹换弹、换弹中切模式等）
    WPN_EV_RACK         = 1u << 8,  // 空仓换弹：释放套筒/拉机柄，枪机复进（WPN_RL_RACK_AT）
};

// 换弹时间轴（毫秒，相对换弹开始）。
#define WPN_RL_DIP_END      90u    // 枪身下沉
#define WPN_RL_MAG_OUT_END  380u   // 旧弹匣下落淡出
#define WPN_RL_MAG_IN_START 540u   // 新弹匣开始上升
#define WPN_RL_SEATED       840u   // 新弹匣到位
#define WPN_RL_DONE_TACTICAL 960u  // 战术换弹（膛内有弹）结束
#define WPN_RL_RACK_AT      900u   // 空仓换弹：释放套筒/拉机柄的时刻
#define WPN_RL_DONE_EMPTY   1080u  // 空仓换弹结束

#define WPN_BURST_SHOTS     3u
#define WPN_FLASH_MS        40u
#define WPN_SHELL_LIFE_MS   700u

// 界面一帧可能比射击间隔长（SPI 屏整屏刷新要几十毫秒，G18C 50 ms 一发）。
// 一次 tick 最多补打这么多发，保证射速不被帧率封顶；落后更多（卡顿）就不补。
#define WPN_MAX_SHOTS_PER_TICK 4

typedef struct {
    // 配置
    uint16_t capacity;
    uint32_t interval_ms;
    uint8_t modes;
    bool has_slide;

    // 状态
    uint16_t ammo;
    wpn_mode_t mode;
    bool trigger_held;
    bool semi_pending;       // 冷却中按下的单发，冷却结束立即补射
    uint8_t burst_left;

    bool reloading;
    bool reload_from_empty;
    bool mag_out;
    bool mag_seated;
    bool racked;
    uint32_t reload_start;

    bool has_shot;
    uint32_t last_shot;
    uint32_t shots_total;
    uint8_t shot_n;                     // 本次 trigger/tick 打出的发数（全自动可一帧多发）
    uint32_t shot_at[WPN_MAX_SHOTS_PER_TICK];   // 每发的理论开火时刻

    bool has_dry;
    uint32_t last_dry;
} wpn_model_t;

typedef struct {
    int16_t body_dx;         // 整枪偏移（负值 = 向后/向左）
    int16_t body_dy;         // 整枪偏移（负值 = 向上）
    int16_t slide_dx;        // 套筒相对枪身的额外偏移（负值 = 后退）
    int16_t mag_dy;          // 弹匣相对安装位置的下移量
    uint8_t mag_opa;         // 0..255
    int16_t mag_angle;       // 弹匣绕支点的转角，0.1° 单位，顺时针为正（与 LVGL 相同）
    int16_t barrel_dx;       // 枪管随套筒短后坐的位移（负值 = 向后）
    int16_t barrel_angle;    // 枪管偏转（0.1°，负值 = 枪口端上翘、尾端下沉），绕枪口端
    uint8_t slide_blur;      // 套筒高速往复的虚影强度 0..255（只在快速全自动连射时 > 0）
    bool flash_visible;
    uint8_t flash_frame;     // 0/1，两帧火焰交替
} wpn_pose_t;

typedef struct {
    uint8_t recoil_back;
    uint8_t recoil_up;
    uint8_t slide_travel;
    bool mag_rock;           // AK 式前挂后卡换弹
} wpn_anim_cfg_t;

// 枪管偏转闭锁：套筒全程后退时枪管后移 / 上翘的最大量
#define WPN_BARREL_SHORT_RECOIL_PCT 18   // 枪管后移 = 套筒行程的 18%，然后停住
#define WPN_BARREL_TILT (-40)            // 最大上翘 4.0°

// 套筒虚影：全自动且每发间隔不超过这个值时显示，停火后在 WPN_BLUR_FADE_MS 内淡出
#define WPN_BLUR_MAX_INTERVAL_MS 120u
#define WPN_BLUR_FADE_MS 80u

// 前挂后卡：弹匣向前摆出的角度（0.1°，负值 = 逆时针，下端向枪口方向摆）
#define WPN_ROCK_ANGLE (-250)

// rpm 为 0 时按 600 处理；modes 为 0 时只允许单发；default_mode 不在 modes 里时
// 选 modes 中编号最小的模式。初始满弹。
void wpn_model_init(wpn_model_t *m, uint16_t capacity, uint16_t rpm, uint8_t modes,
                    wpn_mode_t default_mode, bool has_slide);

// 扳机按下/松开。返回事件位。
uint32_t wpn_model_trigger(wpn_model_t *m, bool down, uint32_t now_ms);

// 请求换弹。满弹或换弹中返回 WPN_EV_REJECT。
uint32_t wpn_model_reload(wpn_model_t *m, uint32_t now_ms);

// 切到下一个可用射击模式。只有一种模式或正在换弹时返回 WPN_EV_REJECT。
uint32_t wpn_model_next_mode(wpn_model_t *m);

// 推进连发/补射/换弹时间轴。每次调用最多打出一发，调用间隔应不大于射击间隔。
uint32_t wpn_model_tick(wpn_model_t *m, uint32_t now_ms);

// 最近一发的理论开火时刻（毫秒）。全自动时可能略早于触发它的那次 tick 的 now，
// 音效按这个时刻排期，连射节奏不受帧周期抖动影响。
static inline uint32_t wpn_model_last_shot(const wpn_model_t *m) { return m->last_shot; }

// 弹药显示值（换弹中旧弹匣离枪后为 0，新弹匣到位后为满）。
static inline uint16_t wpn_model_ammo(const wpn_model_t *m) { return m->ammo; }

// 采样当前动画姿态。
void wpn_model_pose(const wpn_model_t *m, const wpn_anim_cfg_t *cfg, uint32_t now_ms,
                    wpn_pose_t *out);

// 弹壳轨迹：抛出 t 毫秒后的位移（相对抛壳口，x 向右、y 向下）。
// seed 决定初速的细微差异。返回 false 表示已经落出画面应回收。
// spin 返回 0..3 的翻转帧序号。
bool wpn_shell_offset(uint32_t t_ms, uint32_t seed, int16_t *dx, int16_t *dy, uint8_t *spin);

// 模式名（UTF-8，界面用）。
const char *wpn_mode_name(wpn_mode_t mode);
const char *wpn_mode_name_en(wpn_mode_t mode);
