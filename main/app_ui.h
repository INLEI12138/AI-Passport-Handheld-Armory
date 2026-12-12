// main/app_ui.h —— 武器模拟器界面：分类、设置（音量）、军械库（选枪）、靶道（射击）。
#pragma once

#include "bsp_button.h"

#include <stdbool.h>
#include <stdint.h>

// 创建界面并显示军械库。必须在 LVGL 任务内或持有 bsp_lvgl_lock() 时调用。
void app_ui_start(void);

// 分发按键事件。必须持有 bsp_lvgl_lock()；不阻塞。
void app_ui_key(bsp_btn_t btn, bsp_btn_ev_t ev);

// 息屏：松开扳机、暂停动画刷新。亮屏：恢复刷新并重置动画缓存。均须持有 bsp_lvgl_lock()。
void app_ui_sleep(void);
void app_ui_wake(void);

// 深睡前保存 / 醒来后恢复：当前武器序号，是否在靶道页。均须持有 bsp_lvgl_lock()。
void app_ui_get_state(uint8_t *weapon, bool *in_range);
void app_ui_restore(uint8_t weapon, bool in_range);

// 更新右上角电量（0..100，-1 = 不可用则隐藏）。必须持有 bsp_lvgl_lock()。
void app_ui_set_battery(int soc);
