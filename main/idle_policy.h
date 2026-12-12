// main/idle_policy.h —— 无操作自动息屏的状态机（纯逻辑，host tests 覆盖）。
//
// 规则：
//   - 最后一次按键活动后 timeout_ms 无操作 → 息屏；
//   - 有键按住（例如按住扳机全自动连射）时不计时，松开后重新计时；
//   - 息屏时任意键按下 → 亮屏，并吞掉这颗键直到它松开（不触发开火/切枪等动作）；
//   - 息屏后继续无操作，到 deep_ms（从最后一次活动算起）→ 进入深度睡眠（0 = 不深睡）。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define IDLE_DEFAULT_TIMEOUT_MS 30000u
#define IDLE_DEFAULT_DEEP_MS    150000u   // 30 s 息屏 + 再 2 分钟

typedef enum {
    IDLE_PASS = 0,      // 正常交给界面处理
    IDLE_SWALLOW,       // 吞掉（唤醒键的后续事件）
    IDLE_WAKE,          // 吞掉，并且现在应该亮屏
} idle_action_t;

typedef struct {
    uint32_t timeout_ms;
    uint32_t deep_ms;
    uint32_t last_ms;       // 最后一次活动时间
    bool asleep;
    int swallow_btn;        // 唤醒键编号，-1 = 无
    uint8_t held;           // 当前按住的键位图
} idle_policy_t;

static inline void idle_init(idle_policy_t *p, uint32_t timeout_ms, uint32_t now) {
    p->timeout_ms = timeout_ms ? timeout_ms : IDLE_DEFAULT_TIMEOUT_MS;
    p->deep_ms = 0;
    p->last_ms = now;
    p->asleep = false;
    p->swallow_btn = -1;
    p->held = 0;
}

// 每个按键事件调用一次。press/release 分别表示按下、抬起瞬间，其它事件（单击/长按等）两者都为 false。
static inline idle_action_t idle_on_key(idle_policy_t *p, int btn, bool press, bool release, uint32_t now) {
    p->last_ms = now;
    if (btn >= 0 && btn < 8) {
        if (press) p->held |= (uint8_t)(1u << btn);
        if (release) p->held &= (uint8_t)~(1u << btn);
    }
    if (p->asleep) {
        if (!press) return IDLE_SWALLOW;     // 息屏期间只有“按下”能唤醒
        p->asleep = false;
        p->swallow_btn = btn;
        return IDLE_WAKE;
    }
    if (p->swallow_btn >= 0 && btn == p->swallow_btn) {
        if (release) p->swallow_btn = -1;
        return IDLE_SWALLOW;
    }
    return IDLE_PASS;
}

// 周期调用。返回 true 表示现在应该息屏（只返回一次，直到下次唤醒）。
static inline bool idle_should_sleep(idle_policy_t *p, uint32_t now) {
    if (p->asleep) return false;
    if (p->held) {                          // 有键按住：持续算作活动
        p->last_ms = now;
        return false;
    }
    if ((uint32_t)(now - p->last_ms) >= p->timeout_ms) {
        p->asleep = true;
        return true;
    }
    return false;
}

// 设置深睡阈值（从最后一次活动算起，必须大于息屏阈值；0 = 关闭深睡）。
static inline void idle_set_deep(idle_policy_t *p, uint32_t deep_ms) {
    p->deep_ms = (deep_ms && deep_ms <= p->timeout_ms) ? p->timeout_ms + 1u : deep_ms;
}

// 已息屏且无操作达到 deep_ms → 返回 true（调用方负责真正进入深睡）。
static inline bool idle_should_deep_sleep(const idle_policy_t *p, uint32_t now) {
    return p->deep_ms && p->asleep && !p->held && (uint32_t)(now - p->last_ms) >= p->deep_ms;
}

// 距离息屏还剩多少毫秒（用于输入任务的等待超时）；已息屏或有键按住时返回 timeout。
static inline uint32_t idle_remaining_ms(const idle_policy_t *p, uint32_t now) {
    if (p->held) return p->timeout_ms;
    if (p->asleep) {
        if (!p->deep_ms) return p->timeout_ms;
        uint32_t used = now - p->last_ms;
        return used >= p->deep_ms ? 0 : p->deep_ms - used;
    }
    uint32_t used = now - p->last_ms;
    return used >= p->timeout_ms ? 0 : p->timeout_ms - used;
}
