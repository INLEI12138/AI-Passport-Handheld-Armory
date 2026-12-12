// main/weapon_types.h —— 导入工具生成的武器数据格式。
//
// 本头文件不依赖 LVGL / ESP-IDF：固件、host tests 和电脑端动画预览器共用。
// 数据由 tools/weapon_import.py 从 assets/weapons/weapons.json 生成到
// main/generated/weapon_data.c，不要手改生成文件。
#pragma once

#include <stddef.h>
#include <stdint.h>

// RGB565A8 位图：先是 w*h 个小端 RGB565 像素（stride = w*2），
// 紧跟 w*h 字节 alpha 平面。与 LVGL 的 LV_COLOR_FORMAT_RGB565A8 布局一致。
// w == 0 表示该图层不存在（例如没有套筒的步枪）。
typedef struct {
    uint16_t w;
    uint16_t h;
    const uint8_t *data;
} wpn_bitmap_t;

// 音效：16 kHz / 16 位 / 单声道 PCM（tools/sfx_synth.py 合成）
#define WPN_SFX_RATE 16000

typedef struct {
    uint32_t len;            // 采样数
    const int16_t *pcm;
} wpn_sound_t;

typedef enum {
    WPN_MODE_SEMI = 0,   // 单发：按一次打一发
    WPN_MODE_BURST,      // 三连发：按一次打三发
    WPN_MODE_AUTO,       // 全自动：按住连射
    WPN_MODE_COUNT,
} wpn_mode_t;

#define WPN_MODE_BIT(m) (1u << (m))

typedef struct {
    int16_t x;
    int16_t y;
} wpn_point_t;

// 武器分类（分类菜单的顺序）
typedef enum {
    WPN_GROUP_PISTOL = 0,    // 手枪
    WPN_GROUP_ASSAULT,       // 突击步枪
    WPN_GROUP_BATTLE,        // 战斗步枪
    WPN_GROUP_SMG,           // 冲锋枪
    WPN_GROUP_SHOTGUN,       // 霰弹枪
    WPN_GROUP_COUNT,
} wpn_group_t;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;           // w == 0 表示不存在
    int16_t h;
} wpn_rect_t;

typedef struct {
    const char *id;          // ASCII，日志用
    const char *name;        // UTF-8 显示名，字形已收录进生成字体
    const char *category;
    const char *category_en; // 英文界面用的类别名（导入工具生成）    // UTF-8 类别标签，例如“全自动手枪”（显示用）
    uint8_t group;           // wpn_group_t：分类菜单归属

    uint16_t capacity;       // 弹匣容量
    uint16_t rpm;            // 射速（发/分钟），决定连射间隔
    uint8_t modes;           // WPN_MODE_BIT() 组合
    uint8_t default_mode;    // wpn_mode_t

    // 所有坐标都相对枪身图层左上角，单位：屏幕像素。
    wpn_bitmap_t body;       // 枪身（外露弹匣已挖空；套筒下方已压暗成“枪管”）
    wpn_bitmap_t mag;        // 弹匣，绘制在枪身后面
    wpn_point_t mag_pos;
    wpn_bitmap_t slide;      // 套筒/枪机，可选，绘制在枪身上面
    wpn_point_t slide_pos;
    wpn_bitmap_t barrel;     // 枪管（有套筒的手枪），绘制在枪身与套筒之间；绕枪口端偏转
    wpn_point_t barrel_pos;

    // 抛壳窗（可选）：第一发后防尘盖弹开，窗内枪机随射击往复，空仓挂机。
    wpn_rect_t port;
    wpn_point_t muzzle;      // 枪口火焰锚点（火焰左边缘中点）
    wpn_point_t eject;       // 抛壳口
    uint8_t recoil_back;     // 开火后坐：向后位移像素
    uint8_t recoil_up;       // 开火上跳：向上位移像素
    uint8_t slide_travel;    // 套筒/枪机后退行程像素（两者都没有时为 0）
    uint8_t mag_in_grip;     // 1 = 弹匣藏在握把里，枪身不挖空
    uint8_t mag_rock;        // 1 = AK 式“前挂后卡”：绕前挂钩摆动卸下/装上
    wpn_point_t mag_pivot;   // 摆动支点（相对弹匣图层左上角），mag_rock 时有效
    int16_t mag_slope;       // 弹匣沿轴线进出：每下移 1000px 横移多少（正 = 向后/向左）
    uint8_t pixel;           // 像素画风的像素块边长（屏幕像素）；1 = 照片画风，不吸附
    int16_t mag_well_y;      // 弹匣井口线（枪身坐标 y）：弹匣只在这条线以下显示，线以上视为在枪里

    uint8_t shell_w;         // 抛出弹壳的长度（屏幕像素）：手枪/冲锋枪短，战斗步枪长
    uint8_t shell_h;         // 弹壳粗细（霰弹壳更粗）
    uint8_t shell_head;      // 底部金属壳头的长度（0 = 整个弹壳一种颜色，如铜弹壳）
    uint32_t shell_rgb;      // 弹壳颜色 0xRRGGBB（霰弹壳为红色塑料）

    wpn_sound_t snd_shot;    // 开火
    wpn_sound_t snd_mag_out; // 按弹匣释放钮、拔出弹匣
    wpn_sound_t snd_mag_in;  // 弹匣插入到位
    wpn_sound_t snd_rack;    // 空仓换弹后释放套筒/枪机复进
} wpn_def_t;

extern const wpn_def_t WPN_DEFS[];
extern const size_t WPN_COUNT;

// 枪口火焰精灵（两帧交替），火焰左边缘中点对齐 muzzle。
extern const wpn_bitmap_t WPN_FLASH[2];

// 空仓扣扳机的“咔哒”声（所有武器共用）。
extern const wpn_sound_t WPN_SND_DRY;
