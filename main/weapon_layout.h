// main/weapon_layout.h —— 射击页武器摆放位置。固件 UI 与电脑端动画预览共用，
// 保证预览 GIF 与真机位置一致。纯头文件，不依赖 LVGL。
#pragma once

#include "weapon_types.h"

#define WPN_SCREEN_W 240
#define WPN_SCREEN_H 320

// 导入工具把枪身缩放进这个框；向左偏，枪口右侧留出约 44px 给枪口火焰。
#define WPN_FIT_W 176
#define WPN_FIT_H 124
#define WPN_STAGE_CX 106
#define WPN_STAGE_CY 146

// 像素画风：把位移吸附到像素块网格（四舍五入），避免图层之间出现“半个像素”的错位。
static inline int16_t wpn_snap(int v, int pixel) {
    if (pixel <= 1) return (int16_t)v;
    int h = pixel / 2;
    return (int16_t)(v >= 0 ? (v + h) / pixel * pixel : -((-v + h) / pixel * pixel));
}

// 枪身 + 插好的弹匣的整体高度（弹匣可能伸出枪身下方，例如加长弹匣）。
static inline int16_t wpn_layout_height(const wpn_def_t *def) {
    int16_t mag_bottom = (int16_t)(def->mag_pos.y + def->mag.h);
    return mag_bottom > (int16_t)def->body.h ? mag_bottom : (int16_t)def->body.h;
}

// 枪身左上角在屏幕上的静止位置：整体（含弹匣）在舞台中居中。
static inline wpn_point_t wpn_layout_body_origin(const wpn_def_t *def) {
    wpn_point_t p = {
        wpn_snap(WPN_STAGE_CX - def->body.w / 2, def->pixel),
        wpn_snap(WPN_STAGE_CY - wpn_layout_height(def) / 2, def->pixel),
    };
    return p;
}

// 地面阴影中心 y：贴着整体下沿，扁长的步枪不至于“飘”在半空。
static inline int16_t wpn_layout_floor_cy(const wpn_def_t *def, int16_t center_y) {
    int16_t y = (int16_t)(center_y + wpn_layout_height(def) / 2 + 4);
    return y > center_y + 66 ? (int16_t)(center_y + 66) : y;
}

// 弹匣下移 dy 时沿弹匣轴线的横向偏移（握把有倾角的手枪等）。
static inline int16_t wpn_layout_mag_dx(const wpn_def_t *def, int16_t dy) {
    return wpn_snap((int)(-(int32_t)def->mag_slope * dy / 1000), def->pixel);
}

// 弹壳精灵尺寸（横放），spin 为奇数帧时宽高互换。像素画风下正好是 4×2 个 2px 像素块。
#define WPN_SHELL_W 8
#define WPN_SHELL_H 4
#define WPN_SHELL_MAX 6
