// main/weapon_groups.h —— 分类菜单的纯逻辑：按 wpn_group_t 在武器表里计数、定位、翻页。
// 不依赖 LVGL，host tests 覆盖（tests/test_weapon_groups.c）。
#pragma once

#include "weapon_types.h"

#include <stdbool.h>
#include <stddef.h>

static inline const char *wpn_group_name(int group) {
    static const char *const NAMES[WPN_GROUP_COUNT] = { "手枪", "突击步枪", "战斗步枪", "冲锋枪", "霰弹枪" };
    return (group >= 0 && group < WPN_GROUP_COUNT) ? NAMES[group] : "?";
}

// 英文名：full 用于标题，short 用于分类卡片（卡片宽度放不下 "Assault Rifles"）。
static inline const char *wpn_group_name_en(int group, bool full) {
    static const char *const FULL[WPN_GROUP_COUNT] = { "Pistols", "Assault Rifles", "Battle Rifles", "SMGs", "Shotguns" };
    static const char *const SHORT[WPN_GROUP_COUNT] = { "Pistols", "Assault", "Battle", "SMGs", "Shotguns" };
    return (group >= 0 && group < WPN_GROUP_COUNT) ? (full ? FULL : SHORT)[group] : "?";
}

// 该分类有几把枪。
static inline size_t wpn_group_count(const wpn_def_t *defs, size_t n, int group) {
    size_t c = 0;
    for (size_t i = 0; i < n; i++) c += defs[i].group == group;
    return c;
}

// 该分类第一把枪的全局序号；分类为空时返回 n。
static inline size_t wpn_group_first(const wpn_def_t *defs, size_t n, int group) {
    for (size_t i = 0; i < n; i++) {
        if (defs[i].group == group) return i;
    }
    return n;
}

// cur 在其分类内的位置（0 起）。
static inline size_t wpn_group_pos(const wpn_def_t *defs, size_t n, size_t cur) {
    size_t p = 0;
    for (size_t i = 0; i < n && i < cur; i++) p += defs[i].group == defs[cur].group;
    return p;
}

// 分类内第 pos 把枪的全局序号；越界返回 n。
static inline size_t wpn_group_at(const wpn_def_t *defs, size_t n, int group, size_t pos) {
    for (size_t i = 0; i < n; i++) {
        if (defs[i].group != group) continue;
        if (pos-- == 0) return i;
    }
    return n;
}

// 同分类内循环翻到上一把 / 下一把（dir = -1 / +1）。
static inline size_t wpn_group_step(const wpn_def_t *defs, size_t n, size_t cur, int dir) {
    int g = defs[cur].group;
    size_t cnt = wpn_group_count(defs, n, g);
    if (cnt <= 1) return cur;
    size_t pos = wpn_group_pos(defs, n, cur);
    pos = (pos + cnt + (size_t)(dir > 0 ? 1 : cnt - 1)) % cnt;
    return wpn_group_at(defs, n, g, pos);
}

// 分类菜单里循环移动到下一个“有枪”的分类；全部为空时原样返回。
static inline int wpn_group_step_nonempty(const wpn_def_t *defs, size_t n, int group, int dir) {
    for (int k = 1; k <= WPN_GROUP_COUNT; k++) {
        int g = ((group + dir * k) % WPN_GROUP_COUNT + WPN_GROUP_COUNT) % WPN_GROUP_COUNT;
        if (wpn_group_count(defs, n, g)) return g;
    }
    return group;
}
