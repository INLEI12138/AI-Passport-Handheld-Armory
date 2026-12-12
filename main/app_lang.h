// main/app_lang.h —— 界面语言：编译期二选一（Kconfig APP_LANGUAGE）。
//
// 界面文案统一写成 TR("中文", "English")。默认中文；英文版用
//   APP_LANG=en ./tools/validate.sh --firmware
// 编译（叠加 sdkconfig.lang_en）。电脑端模拟器可直接传 -DCONFIG_APP_LANG_EN=1。
#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(CONFIG_APP_LANG_EN) && CONFIG_APP_LANG_EN
#define APP_LANG_EN 1
#define TR(zh, en) (en)
#else
#define APP_LANG_EN 0
#define TR(zh, en) (zh)
#endif
