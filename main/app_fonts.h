// main/app_fonts.h —— 由 tools/weapon_import.py 生成的字体子集（main/generated/）。
// 字符清单见 main/generated/font_charset.txt：界面文案 + 武器名 + ASCII。
// 新增界面文案或武器名后要重新运行导入工具，否则新字会显示为缺字占位框。
#pragma once

#include "lvgl.h"

LV_FONT_DECLARE(app_font_cn12);   // 靶道右侧按键提示小字
LV_FONT_DECLARE(app_font_cn16);   // 正文、提示
LV_FONT_DECLARE(app_font_cn24);   // 武器名、标题
LV_FONT_DECLARE(app_font_num48);  // 弹药数字，仅 0-9 / -
