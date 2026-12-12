// main/app_ui.c —— 武器模拟器界面。
//
// 四页：
//   分类    ▲/▼ 选分类（手枪 / 突击步枪 / 战斗步枪 / 冲锋枪）或底部“设置”，OK 进入
//   设置    ▲/▼ 调开火音效音量（0 = 静音，调节时试听），OK 保存并返回
//   军械库  ▲/▼ 在本分类内选枪，OK 装备，▲ 长按回分类
//   靶道    OK 按住扣扳机（单发/三连发/全自动），▼ 换弹，▲ 单击切射击模式，
//           ▲ 长按打开换枪菜单（▲▼ 选择，OK 换上；最后一项回军械库；再长按 ▲ 关闭）
//           屏幕最右侧对着三个物理键（从上到下 ▲ / ▼ / OK）标注灰色小字，按住射击时隐藏
// 动画全部由 weapon_model 按时间采样，本文件只把姿态映射到 LVGL 对象位置。
// 按键回调经 main.c 的输入任务在 bsp_lvgl_lock() 内调用 app_ui_key()；
// 帧刷新是 LVGL 定时器，运行在 LVGL 任务里，因此两边访问模型都受同一把锁保护。
#include "app_ui.h"

#include "app_fonts.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "app_lang.h"
#include "lvgl.h"
#include "sfx.h"
#include "sfx_mix.h"
#include "weapon_layout.h"
#include "weapon_groups.h"
#include "weapon_model.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "weapon_ui";

#define FRAME_MS 20
#define HINT_MS 3200
#define TOAST_MS 1200
#define AR_GUN_CY 68      // 军械库舞台内的枪心 y（舞台从屏幕 y=88 开始）

#define COL_BG_TOP   0x10141B
#define COL_BG_BOT   0x1B2331
#define COL_INK      0xF2F4F7
#define COL_MUTED    0x8A96A8
#define COL_LINE     0x2E3848
#define COL_ACCENT   0xF5B544
#define COL_DANGER   0xFF5A4E
#define COL_BRASS    0xD6A848

typedef enum { LAYER_BODY, LAYER_MAG, LAYER_SLIDE, LAYER_BARREL, LAYER_COUNT } layer_t;

typedef struct {
    lv_obj_t *outline;
    lv_obj_t *fill;
    lv_obj_t *label;
} battery_widget_t;

typedef struct {
    lv_obj_t *obj;
    bool live;
    uint32_t born;
    uint32_t seed;
    int16_t x, y;
    int16_t last_x, last_y;
    uint8_t last_spin;
} shell_t;

typedef struct {
    lv_obj_t *well;          // 弹匣井口裁剪容器：只露出井口线以下的部分，弹匣图本身不变形
    lv_obj_t *mag, *body, *barrel, *ghost[3], *slide;   // ghost：全自动时套筒的虚影
} gun_view_t;

// ---- 素材描述符（启动时由 wpn_bitmap_t 包装成 LVGL 图像） ----
static lv_image_dsc_t *s_dsc;            // [WPN_COUNT][LAYER_COUNT]
static lv_image_dsc_t s_flash_dsc[2];

// ---- 共享状态 ----
static size_t s_weapon;
static lv_obj_t *s_armory_scr, *s_range_scr;
static battery_widget_t s_bat_armory, s_bat_range, s_bat_category;
static lv_timer_t *s_frame_timer;
static int s_battery_soc = -1;

// ---- 军械库 ----
static lv_obj_t *s_ar_title, *s_ar_index, *s_ar_name, *s_ar_category, *s_ar_stage, *s_ar_floor;
static size_t s_prev_weapon;             // ▲ 按下前的武器：长按 ▲ 返回分类时撤销这次翻页

// ---- 分类 ----
static lv_obj_t *s_cat_scr;
static lv_obj_t *s_cat_card[WPN_GROUP_COUNT], *s_cat_name[WPN_GROUP_COUNT];
static int s_group;
static bool s_cat_settings;              // 分类页的选中项是底部“设置”
static lv_obj_t *s_cat_set_card, *s_cat_set_name, *s_cat_set_val;

// 设置页
static lv_obj_t *s_set_scr, *s_set_val, *s_set_unit;
static lv_obj_t *s_set_seg[SFX_LEVEL_MAX];
static battery_widget_t s_bat_settings;
static size_t s_group_last[WPN_GROUP_COUNT];   // 每个分类上次选中的武器
static gun_view_t s_ar_gun;
static lv_obj_t *s_ar_bar_cap, *s_ar_bar_rpm;
static lv_obj_t *s_ar_val_cap, *s_ar_val_rpm, *s_ar_val_mode;

// ---- 靶道 ----
static lv_obj_t *s_rg_category, *s_rg_name, *s_rg_status, *s_rg_floor;
static gun_view_t s_rg_gun;
static lv_obj_t *s_rg_flash;
static lv_obj_t *s_rg_port, *s_rg_bolt, *s_rg_cover;   // 抛壳窗：暗腔、枪机、翻开的防尘盖
static bool s_port_open;
static lv_obj_t *s_rg_ammo, *s_rg_cap, *s_rg_mode, *s_rg_bar;
static shell_t s_shells[WPN_SHELL_MAX];

// ---- 换枪菜单（靶道页上的浮层） ----
#define MENU_ROWS 6
#define MENU_ROW_H 26
static lv_obj_t *s_menu;
static lv_obj_t *s_menu_row[MENU_ROWS], *s_menu_name[MENU_ROWS], *s_menu_tag[MENU_ROWS];
static lv_obj_t *s_menu_more_up, *s_menu_more_down;
static bool s_menu_open;
static int s_menu_sel, s_menu_top;
static uint8_t s_next_shell;

static wpn_model_t s_model;
static wpn_anim_cfg_t s_anim;
static uint32_t s_pending_ev;
// 按键回调里 trigger 打出的那一发（tick 会清掉模型里的 shot_n，先存下来）
static uint8_t s_pending_shots;
static uint32_t s_pending_shot_at[WPN_MAX_SHOTS_PER_TICK];
// 帧周期统计（连射时打日志，方便在串口里看设备上的实际帧率）
static uint32_t s_frame_last, s_frame_sum, s_frame_max, s_frame_cnt, s_frame_log_at;
// 右侧按键提示：物理键从上到下 ▲ / ▼ / OK，均匀分布在屏幕右边缘
#define KEY_HINT_SHOW_DELAY_MS 700      // 松开扳机后多久重新显示（连点时不闪烁）
static lv_obj_t *s_rg_keys, *s_rg_key_up, *s_rg_key_down, *s_rg_key_ok;
static uint32_t s_trigger_up_at;
static bool s_keys_visible;
static uint32_t s_entered_at;
static uint32_t s_toast_until;
static char s_toast[32];
static int s_last_body_x = INT16_MIN, s_last_body_y, s_last_slide_dx, s_last_mag_dy;
static int s_last_mag_opa = -1;
static int s_last_mag_angle;
static int s_last_barrel_angle;
static uint8_t s_last_blur;
static int s_last_flash = -1;
static uint16_t s_last_ammo = UINT16_MAX;

// 像素画风：把姿态位移吸附到像素网格。
static void pose_snap(wpn_pose_t *p, int px) {
    p->body_dx = wpn_snap(p->body_dx, px);
    p->body_dy = wpn_snap(p->body_dy, px);
    p->slide_dx = wpn_snap(p->slide_dx, px);
    p->barrel_dx = wpn_snap(p->barrel_dx, px);
    p->mag_dy = wpn_snap(p->mag_dy, px);
}

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static const wpn_def_t *weapon(void) {
    return &WPN_DEFS[s_weapon];
}

static void make_dsc(lv_image_dsc_t *dsc, const wpn_bitmap_t *b) {
    *dsc = (lv_image_dsc_t){0};
    if (!b->w) return;
    dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc->header.cf = LV_COLOR_FORMAT_RGB565A8;
    dsc->header.w = b->w;
    dsc->header.h = b->h;
    dsc->header.stride = (uint32_t)b->w * 2u;
    dsc->data_size = (uint32_t)b->w * b->h * 3u;
    dsc->data = b->data;
}

static const lv_image_dsc_t *layer_dsc(size_t idx, layer_t layer) {
    const lv_image_dsc_t *d = &s_dsc[idx * LAYER_COUNT + layer];
    return d->data ? d : NULL;
}

// ---------------------------------------------------------------------------
// 小部件
// ---------------------------------------------------------------------------

static lv_obj_t *plain(lv_obj_t *parent) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

// 语言相关的名称（TR 见 app_lang.h）
static const char *mode_name(wpn_mode_t m) { return TR(wpn_mode_name(m), wpn_mode_name_en(m)); }
static const char *group_title(int g) { return TR(wpn_group_name(g), wpn_group_name_en(g, true)); }
static const char *group_card(int g) { return TR(wpn_group_name(g), wpn_group_name_en(g, false)); }
static const char *category_of(const wpn_def_t *d) { return TR(d->category, d->category_en); }

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static lv_obj_t *screen_create(void) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(COL_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
    return scr;
}

static lv_obj_t *pill(lv_obj_t *parent, uint32_t color) {
    lv_obj_t *l = text(parent, &app_font_cn16, color);
    lv_obj_set_style_border_width(l, 1, 0);
    lv_obj_set_style_border_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_border_opa(l, LV_OPA_60, 0);
    lv_obj_set_style_radius(l, 10, 0);
    lv_obj_set_style_pad_hor(l, 8, 0);
    lv_obj_set_style_pad_ver(l, 1, 0);
    return l;
}

static lv_obj_t *bar(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color) {
    lv_obj_t *b = lv_bar_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(COL_LINE), LV_PART_MAIN);
    lv_obj_set_style_radius(b, h / 2, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_radius(b, h / 2, LV_PART_INDICATOR);
    lv_bar_set_range(b, 0, 1000);
    return b;
}

static void battery_create(lv_obj_t *parent, battery_widget_t *w) {
    w->label = text(parent, &app_font_cn16, COL_MUTED);
    lv_obj_align(w->label, LV_ALIGN_TOP_RIGHT, -34, 14);
    w->outline = plain(parent);
    lv_obj_set_size(w->outline, 20, 10);
    lv_obj_set_style_border_width(w->outline, 1, 0);
    lv_obj_set_style_border_color(w->outline, lv_color_hex(COL_MUTED), 0);
    lv_obj_set_style_radius(w->outline, 2, 0);
    lv_obj_align_to(w->outline, w->label, LV_ALIGN_OUT_LEFT_MID, -4, 0);
    w->fill = plain(w->outline);
    lv_obj_set_style_bg_opa(w->fill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(w->fill, lv_color_hex(COL_MUTED), 0);
    lv_obj_set_pos(w->fill, 2, 2);
    lv_obj_set_size(w->fill, 0, 6);
}

static void battery_update(battery_widget_t *w, int soc) {
    if (!w->label) return;
    if (soc < 0) {      // 电量计不可用：整组隐藏
        lv_obj_add_flag(w->label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->outline, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(w->label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(w->outline, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(w->label, "%d%%", soc);
    lv_obj_align(w->label, LV_ALIGN_TOP_RIGHT, -34, 14);
    lv_obj_align_to(w->outline, w->label, LV_ALIGN_OUT_LEFT_MID, -4, 0);
    uint32_t col = soc <= 15 ? COL_DANGER : COL_MUTED;
    lv_obj_set_style_bg_color(w->fill, lv_color_hex(col), 0);
    lv_obj_set_width(w->fill, 16 * soc / 100);
}

void app_ui_set_battery(int soc) {
    if (s_set_scr) battery_update(&s_bat_settings, soc);
    s_battery_soc = soc;
    battery_update(&s_bat_armory, soc);
    battery_update(&s_bat_range, soc);
    battery_update(&s_bat_category, soc);
}

// 枪下方的椭圆阴影，纵向位置随武器高度调整（见 wpn_layout_floor_cy）。
static lv_obj_t *floor_create(lv_obj_t *parent) {
    lv_obj_t *f = plain(parent);
    lv_obj_set_size(f, 156, 12);
    lv_obj_set_style_radius(f, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(f, LV_OPA_40, 0);
    lv_obj_set_style_bg_color(f, lv_color_hex(0x000000), 0);
    return f;
}

// 井口容器：从井口线一直到父对象底部，横向铺满；弹匣在容器里的坐标 = 枪身坐标 - 井口线。
static void gun_view_place_well(gun_view_t *v, const wpn_def_t *d, int ox, int oy) {
    int top = oy + d->mag_well_y;
    lv_obj_set_pos(v->well, 0, top);
    lv_obj_set_size(v->well, WPN_SCREEN_W, LV_MAX(1, WPN_SCREEN_H - top));
}

// 枪的三个图层：弹匣在枪身后面，套筒在枪身上面。
static void gun_view_create(lv_obj_t *parent, gun_view_t *v) {
    v->well = plain(parent);             // 子对象默认被父对象区域裁剪
    v->mag = lv_image_create(v->well);
    v->body = lv_image_create(parent);
    v->barrel = lv_image_create(parent);
    for (int i = 0; i < 3; i++) {
        v->ghost[i] = lv_image_create(parent);
        lv_obj_add_flag(v->ghost[i], LV_OBJ_FLAG_HIDDEN);
    }
    v->slide = lv_image_create(parent);
}

static void set_layer(lv_obj_t *img, const lv_image_dsc_t *dsc) {
    if (dsc) {
        lv_image_set_src(img, dsc);
        lv_obj_remove_flag(img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
    }
}

static void gun_view_load(gun_view_t *v, size_t idx, int ox, int oy) {
    const wpn_def_t *d = &WPN_DEFS[idx];
    set_layer(v->mag, layer_dsc(idx, LAYER_MAG));
    set_layer(v->body, layer_dsc(idx, LAYER_BODY));
    set_layer(v->slide, layer_dsc(idx, LAYER_SLIDE));
    for (int i = 0; i < 3; i++) {
        if (d->slide.w) lv_image_set_src(v->ghost[i], layer_dsc(idx, LAYER_SLIDE));
        lv_obj_add_flag(v->ghost[i], LV_OBJ_FLAG_HIDDEN);
    }
    set_layer(v->barrel, layer_dsc(idx, LAYER_BARREL));
    lv_obj_set_pos(v->barrel, ox + d->barrel_pos.x, oy + d->barrel_pos.y);
    lv_image_set_rotation(v->barrel, 0);
    if (d->barrel.w) lv_image_set_pivot(v->barrel, d->barrel.w - 1, d->barrel.h / 2);
    gun_view_place_well(v, d, ox, oy);
    lv_obj_set_pos(v->mag, ox + d->mag_pos.x, d->mag_pos.y - d->mag_well_y);
    lv_obj_set_style_image_opa(v->mag, LV_OPA_COVER, 0);
    lv_image_set_rotation(v->mag, 0);
    // 像素画风旋转用最近邻，保持硬边
    lv_image_set_antialias(v->mag, d->pixel <= 1);
    lv_image_set_antialias(v->barrel, d->pixel <= 1);
    if (d->mag_rock) lv_image_set_pivot(v->mag, d->mag_pivot.x, d->mag_pivot.y);
    lv_obj_set_pos(v->body, ox, oy);
    lv_obj_set_pos(v->slide, ox + d->slide_pos.x, oy + d->slide_pos.y);
}

// ---------------------------------------------------------------------------
// 军械库
// ---------------------------------------------------------------------------

static void stage_slide_cb(void *obj, int32_t v) {
    lv_obj_set_style_translate_x(obj, v, 0);
    lv_obj_set_style_opa(obj, (lv_opa_t)(255 - LV_ABS(v) * 5), 0);
}

static void stat_row(lv_obj_t *parent, int y, const char *name, lv_obj_t **value, lv_obj_t **bar_out) {
    lv_obj_t *l = text(parent, &app_font_cn16, COL_MUTED);
    lv_label_set_text(l, name);
    lv_obj_set_pos(l, 34, y);
    *value = text(parent, &app_font_cn16, COL_INK);
    lv_obj_set_pos(*value, TR(76, 82), y);   // 英文标签（Rate / Mode）比两个汉字宽
    if (bar_out) *bar_out = bar(parent, 162, y + 7, 46, 5, COL_ACCENT);
}

static void armory_build(void) {
    lv_obj_t *scr = s_armory_scr = screen_create();

    s_ar_title = text(scr, &app_font_cn16, COL_ACCENT);
    lv_obj_set_pos(s_ar_title, 34, 14);
    s_ar_index = text(scr, &app_font_cn16, COL_MUTED);
    lv_obj_set_pos(s_ar_index, 110, 14);
    battery_create(scr, &s_bat_armory);

    s_ar_name = text(scr, &app_font_cn24, COL_INK);
    lv_obj_align(s_ar_name, LV_ALIGN_TOP_MID, 0, 40);
    s_ar_category = pill(scr, COL_MUTED);
    lv_obj_align(s_ar_category, LV_ALIGN_TOP_MID, 0, 70);

    // 舞台：枪的底影 + 三个图层，切枪时整体滑入。舞台内枪心在 (120, AR_GUN_CY)。
    s_ar_stage = plain(scr);
    lv_obj_set_size(s_ar_stage, WPN_SCREEN_W, 138);
    lv_obj_set_pos(s_ar_stage, 0, 88);
    s_ar_floor = floor_create(s_ar_stage);
    gun_view_create(s_ar_stage, &s_ar_gun);

    lv_obj_t *line = plain(scr);
    lv_obj_set_size(line, 172, 1);
    lv_obj_set_pos(line, 34, 228);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(line, lv_color_hex(COL_LINE), 0);

    stat_row(scr, 232, TR("弹容", "Mag"), &s_ar_val_cap, &s_ar_bar_cap);
    stat_row(scr, 252, TR("射速", "Rate"), &s_ar_val_rpm, &s_ar_bar_rpm);
    stat_row(scr, 272, TR("模式", "Mode"), &s_ar_val_mode, NULL);

    lv_obj_t *hint = text(scr, &app_font_cn16, COL_MUTED);
    lv_label_set_text(hint, TR("▲▼选择  OK装备  长按▲返回", "▲▼ Pick  OK Equip  Hold▲ Back"));
    lv_obj_set_style_text_font(hint, TR(&app_font_cn16, &app_font_cn12), 0);   // 英文版一行放不下 16 号字
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 294);
    lv_obj_set_style_text_opa(hint, LV_OPA_70, 0);
}

static void armory_show_weapon(int dir) {
    const wpn_def_t *d = weapon();
    // 英文全名 "Assault Rifles" 会顶到页码和电量，标题用短名，下方类别牌有全称
    lv_label_set_text(s_ar_title, TR(group_title(d->group), group_card(d->group)));
    lv_label_set_text_fmt(s_ar_index, "%u/%u", (unsigned)(wpn_group_pos(WPN_DEFS, WPN_COUNT, s_weapon) + 1),
                          (unsigned)wpn_group_count(WPN_DEFS, WPN_COUNT, d->group));
    lv_obj_align_to(s_ar_index, s_ar_title, LV_ALIGN_OUT_RIGHT_MID, 8, 0);
    lv_label_set_text(s_ar_name, d->name);
    lv_obj_align(s_ar_name, LV_ALIGN_TOP_MID, 0, 40);
    lv_label_set_text(s_ar_category, category_of(d));
    lv_obj_align(s_ar_category, LV_ALIGN_TOP_MID, 0, 72);

    // 舞台坐标系里把枪居中在 (120, 62)
    gun_view_load(&s_ar_gun, s_weapon, 120 - d->body.w / 2, AR_GUN_CY - wpn_layout_height(d) / 2);
    lv_obj_set_pos(s_ar_floor, 120 - 78, wpn_layout_floor_cy(d, AR_GUN_CY) - 6);

    lv_label_set_text_fmt(s_ar_val_cap, TR("%u 发", "%u rds"), (unsigned)d->capacity);
    lv_label_set_text_fmt(s_ar_val_rpm, TR("%u 发/分", "%u rpm"), (unsigned)d->rpm);
    char modes[48] = "";
    for (int m = 0; m < WPN_MODE_COUNT; m++) {
        if (!(d->modes & WPN_MODE_BIT(m))) continue;
        if (modes[0]) strncat(modes, "/", sizeof(modes) - strlen(modes) - 1);
        strncat(modes, mode_name((wpn_mode_t)m), sizeof(modes) - strlen(modes) - 1);
    }
    lv_label_set_text(s_ar_val_mode, modes);
    lv_bar_set_value(s_ar_bar_cap, LV_MIN(1000, d->capacity * 1000 / 40), LV_ANIM_ON);
    lv_bar_set_value(s_ar_bar_rpm, LV_MIN(1000, d->rpm * 1000 / 1200), LV_ANIM_ON);

    if (dir) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, s_ar_stage);
        lv_anim_set_exec_cb(&a, stage_slide_cb);
        lv_anim_set_values(&a, dir * 36, 0);
        lv_anim_set_duration(&a, 220);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
    }
}

// ---------------------------------------------------------------------------
// 分类
// ---------------------------------------------------------------------------

static void menu_close(void);

#define CAT_Y0 40
#define CAT_H 40
#define CAT_GAP 4
#define CAT_SET_Y (CAT_Y0 + WPN_GROUP_COUNT * (CAT_H + CAT_GAP))
#define CAT_SET_H 30
#define CAT_X 14
#define CAT_W 212

static void category_build(void) {
    lv_obj_t *scr = s_cat_scr = screen_create();
    lv_obj_t *title = text(scr, &app_font_cn16, COL_ACCENT);
    lv_label_set_text(title, TR("选择分类", "Categories"));
    lv_obj_set_pos(title, 34, 14);
    battery_create(scr, &s_bat_category);

    for (int g = 0; g < WPN_GROUP_COUNT; g++) {
        lv_obj_t *card = s_cat_card[g] = plain(scr);
        lv_obj_set_pos(card, CAT_X, CAT_Y0 + g * (CAT_H + CAT_GAP));
        lv_obj_set_size(card, CAT_W, CAT_H);
        lv_obj_set_style_radius(card, 10, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x161C26), 0);
        lv_obj_set_style_border_width(card, 1, 0);

        // 缩略图：本分类第一把枪（枪身 + 弹匣），绕枪身中心缩放进 80×42 的格子
        size_t first = wpn_group_first(WPN_DEFS, WPN_COUNT, g);
        if (first < WPN_COUNT) {
            const wpn_def_t *d = &WPN_DEFS[first];
            int h = wpn_layout_height(d);
            int sc = LV_MIN(256 * 66 / d->body.w, 256 * (CAT_H - 8) / LV_MAX(1, h));
            int bx = 40 - d->body.w / 2, by = CAT_H / 2 - h / 2;
            const lv_image_dsc_t *md = layer_dsc(first, LAYER_MAG);
            if (md) {
                lv_obj_t *m = lv_image_create(card);
                lv_image_set_src(m, md);
                lv_obj_set_pos(m, bx + d->mag_pos.x, by + d->mag_pos.y);
                lv_image_set_pivot(m, d->body.w / 2 - d->mag_pos.x, h / 2 - d->mag_pos.y);
                lv_image_set_scale(m, sc);
            }
            lv_obj_t *b = lv_image_create(card);
            lv_image_set_src(b, layer_dsc(first, LAYER_BODY));
            lv_obj_set_pos(b, bx, by);
            lv_image_set_pivot(b, d->body.w / 2, h / 2);
            lv_image_set_scale(b, sc);
            const lv_image_dsc_t *sd = layer_dsc(first, LAYER_SLIDE);
            if (sd) {
                lv_obj_t *sl = lv_image_create(card);
                lv_image_set_src(sl, sd);
                lv_obj_set_pos(sl, bx + d->slide_pos.x, by + d->slide_pos.y);
                lv_image_set_pivot(sl, d->body.w / 2 - d->slide_pos.x, h / 2 - d->slide_pos.y);
                lv_image_set_scale(sl, sc);
            }
        }
        s_cat_name[g] = text(card, &app_font_cn24, COL_INK);
        lv_label_set_text(s_cat_name[g], group_card(g));
        lv_obj_align(s_cat_name[g], LV_ALIGN_LEFT_MID, 84, 0);
    }

    lv_obj_t *card = s_cat_set_card = plain(scr);
    lv_obj_set_pos(card, CAT_X, CAT_SET_Y);
    lv_obj_set_size(card, CAT_W, CAT_SET_H);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    s_cat_set_name = text(card, &app_font_cn16, COL_INK);
    lv_label_set_text(s_cat_set_name, TR("设置", "Settings"));
    lv_obj_align(s_cat_set_name, LV_ALIGN_LEFT_MID, 14, 0);
    s_cat_set_val = text(card, &app_font_cn16, COL_MUTED);
    lv_obj_align(s_cat_set_val, LV_ALIGN_RIGHT_MID, -10, 0);

    lv_obj_t *hint = text(scr, &app_font_cn16, COL_MUTED);
    lv_label_set_text(hint, TR("▲▼ 选择   OK 进入", "▲▼ Select   OK Enter"));
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 298);
    lv_obj_set_style_text_opa(hint, LV_OPA_70, 0);
}

static void category_refresh(void) {
    lv_obj_set_style_border_color(s_cat_set_card, lv_color_hex(s_cat_settings ? COL_ACCENT : COL_LINE), 0);
    lv_obj_set_style_border_width(s_cat_set_card, s_cat_settings ? 2 : 1, 0);
    lv_obj_set_style_bg_color(s_cat_set_card, lv_color_hex(s_cat_settings ? 0x241F16 : 0x161C26), 0);
    lv_obj_set_style_text_color(s_cat_set_name, lv_color_hex(s_cat_settings ? COL_ACCENT : COL_INK), 0);
    if (sfx_level()) lv_label_set_text_fmt(s_cat_set_val, TR("音量 %u", "Vol %u"), (unsigned)sfx_level());
    else lv_label_set_text(s_cat_set_val, TR("静音", "Muted"));
    lv_obj_align(s_cat_set_val, LV_ALIGN_RIGHT_MID, -10, 0);
    for (int g = 0; g < WPN_GROUP_COUNT; g++) {
        bool sel = g == s_group && !s_cat_settings;
        bool empty = wpn_group_count(WPN_DEFS, WPN_COUNT, g) == 0;
        lv_obj_set_style_border_color(s_cat_card[g], lv_color_hex(sel ? COL_ACCENT : COL_LINE), 0);
        lv_obj_set_style_border_width(s_cat_card[g], sel ? 2 : 1, 0);
        lv_obj_set_style_bg_color(s_cat_card[g], lv_color_hex(sel ? 0x241F16 : 0x161C26), 0);
        lv_obj_set_style_text_color(s_cat_name[g], lv_color_hex(empty ? COL_MUTED : (sel ? COL_ACCENT : COL_INK)), 0);
    }
}

static void category_enter(void) {
    menu_close();
    lv_timer_pause(s_frame_timer);
    if (wpn_group_count(WPN_DEFS, WPN_COUNT, s_group) == 0) {
        s_group = wpn_group_step_nonempty(WPN_DEFS, WPN_COUNT, s_group, 1);
    }
    category_refresh();
    lv_screen_load(s_cat_scr);
}

// ---------------------------------------------------------------------------
// 设置
// ---------------------------------------------------------------------------

#define SEG_W 14
#define SEG_GAP 4

static void settings_build(void) {
    lv_obj_t *scr = s_set_scr = screen_create();
    lv_obj_t *title = text(scr, &app_font_cn16, COL_ACCENT);
    lv_label_set_text(title, TR("设置", "Settings"));
    lv_obj_set_pos(title, 34, 14);
    battery_create(scr, &s_bat_settings);

    lv_obj_t *card = plain(scr);
    lv_obj_set_pos(card, 20, 52);
    lv_obj_set_size(card, 200, 200);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161C26), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(COL_ACCENT), 0);

    lv_obj_t *name = text(card, &app_font_cn24, COL_INK);
    lv_label_set_text(name, TR("开火音效", "Sound FX"));
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_t *sub = text(card, &app_font_cn16, COL_MUTED);
    lv_label_set_text(sub, TR("射击、换弹、空仓声", "Shots, reloads, dry fire"));
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 46);

    s_set_val = text(card, &app_font_num48, COL_ACCENT);
    lv_obj_align(s_set_val, LV_ALIGN_TOP_MID, 0, 72);
    s_set_unit = text(card, &app_font_cn24, COL_MUTED);
    lv_obj_align(s_set_unit, LV_ALIGN_TOP_MID, 0, 84);

    // 10 格音量条，越往右越高
    int x0 = (200 - 4 - (SFX_LEVEL_MAX * SEG_W + (SFX_LEVEL_MAX - 1) * SEG_GAP)) / 2;
    for (int i = 0; i < SFX_LEVEL_MAX; i++) {
        lv_obj_t *seg = s_set_seg[i] = plain(card);
        int h = 8 + i * 3;
        lv_obj_set_size(seg, SEG_W, h);
        lv_obj_set_pos(seg, x0 + i * (SEG_W + SEG_GAP), 172 - h);
        lv_obj_set_style_radius(seg, 2, 0);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
    }

    lv_obj_t *hint = text(scr, &app_font_cn16, COL_MUTED);
    lv_label_set_text(hint, TR("▲ 加大   ▼ 减小\nOK 保存并返回", "▲ Louder   ▼ Quieter\nOK Save & back"));
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 264);
    lv_obj_set_style_text_opa(hint, LV_OPA_70, 0);
}

static void settings_refresh(void) {
    uint8_t lv = sfx_level();
    if (lv) {
        lv_label_set_text_fmt(s_set_val, "%u", (unsigned)lv);
        lv_obj_remove_flag(s_set_val, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_set_unit, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(s_set_unit, TR("静音", "Muted"));
        lv_obj_add_flag(s_set_val, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_set_unit, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_align(s_set_val, LV_ALIGN_TOP_MID, 0, 72);
    lv_obj_align(s_set_unit, LV_ALIGN_TOP_MID, 0, 84);
    for (int i = 0; i < SFX_LEVEL_MAX; i++) {
        lv_obj_set_style_bg_color(s_set_seg[i], lv_color_hex(i < lv ? COL_ACCENT : COL_LINE), 0);
    }
}

static void settings_enter(void) {
    menu_close();
    lv_timer_pause(s_frame_timer);
    settings_refresh();
    lv_screen_load(s_set_scr);
}

static void settings_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    if (ev != BSP_BTN_PRESS) return;
    if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
        int lv = sfx_level() + (btn == BSP_BTN_UP ? 1 : -1);
        if (lv < 0 || lv > SFX_LEVEL_MAX) return;
        sfx_set_level((uint8_t)lv);
        settings_refresh();
        sfx_play(&weapon()->snd_shot, false);   // 用当前武器的枪声试听
    } else if (btn == BSP_BTN_OK) {
        sfx_save();
        category_enter();
    }
}

// ---------------------------------------------------------------------------
// 靶道
// ---------------------------------------------------------------------------

static void menu_build(lv_obj_t *scr);

static void range_build(void) {
    lv_obj_t *scr = s_range_scr = screen_create();

    s_rg_category = pill(scr, COL_MUTED);
    lv_obj_set_pos(s_rg_category, 30, 12);
    battery_create(scr, &s_bat_range);

    s_rg_name = text(scr, &app_font_cn24, COL_INK);
    lv_obj_set_width(s_rg_name, 168);                      // 右上要给 ▲ 键提示让位：限宽、居中在左侧
    lv_obj_set_style_text_align(s_rg_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_rg_name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(s_rg_name, 6, 40);

    s_rg_floor = floor_create(scr);

    gun_view_create(scr, &s_rg_gun);
    s_rg_cover = plain(scr);
    lv_obj_set_style_bg_opa(s_rg_cover, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_rg_cover, lv_color_hex(0x3A3E44), 0);
    s_rg_port = plain(scr);              // 子对象默认被父对象裁剪：枪机只在窗口内可见
    lv_obj_set_style_bg_opa(s_rg_port, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_rg_port, lv_color_hex(0x0C0D0F), 0);
    s_rg_bolt = plain(s_rg_port);
    lv_obj_set_style_bg_opa(s_rg_bolt, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_rg_bolt, lv_color_hex(0x969AA4), 0);
    lv_obj_set_style_bg_grad_color(s_rg_bolt, lv_color_hex(0x5A5E66), 0);
    lv_obj_set_style_bg_grad_dir(s_rg_bolt, LV_GRAD_DIR_VER, 0);
    lv_obj_add_flag(s_rg_port, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_rg_cover, LV_OBJ_FLAG_HIDDEN);

    s_rg_flash = lv_image_create(scr);
    lv_obj_add_flag(s_rg_flash, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < WPN_SHELL_MAX; i++) {
        lv_obj_t *o = plain(scr);
        lv_obj_set_size(o, WPN_SHELL_W, WPN_SHELL_H);
        lv_obj_set_style_radius(o, 1, 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(COL_BRASS), 0);
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        s_shells[i] = (shell_t){ .obj = o };
    }

    s_rg_status = text(scr, &app_font_cn16, COL_MUTED);
    lv_obj_set_width(s_rg_status, 200);
    lv_obj_set_style_text_align(s_rg_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_rg_status, LV_ALIGN_TOP_MID, 0, 220);

    s_rg_mode = pill(scr, COL_ACCENT);
    lv_obj_set_pos(s_rg_mode, 30, 270);

    s_rg_ammo = text(scr, &app_font_num48, COL_INK);
    lv_obj_set_width(s_rg_ammo, 80);
    lv_obj_set_style_text_align(s_rg_ammo, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_rg_ammo, 76, 242);              // 整体左移，给右下 OK 键提示让位
    s_rg_cap = text(scr, &app_font_cn24, COL_MUTED);
    lv_obj_set_pos(s_rg_cap, 158, 264);

    s_rg_bar = bar(scr, 30, 300, 180, 4, COL_ACCENT);

    // 按键提示小字：对齐右侧三个物理键（屏幕高度三等分的中点 ≈ 53 / 160 / 267）
    s_rg_keys = plain(scr);
    lv_obj_set_size(s_rg_keys, 80, 320);
    lv_obj_set_pos(s_rg_keys, 240 - 80, 0);
    static const int key_y[3] = { 53, 160, 267 };
    lv_obj_t **keys[3] = { &s_rg_key_up, &s_rg_key_down, &s_rg_key_ok };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *l = *keys[i] = text(s_rg_keys, &app_font_cn12, COL_MUTED);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_line_space(l, 1, 0);
        lv_obj_set_style_text_opa(l, LV_OPA_80, 0);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -5, key_y[i] - 7);
    }
    lv_label_set_text(s_rg_key_down, TR("换弹", "Reload"));
    lv_label_set_text(s_rg_key_ok, TR("射击", "Fire"));
    menu_build(scr);
}

// ---------------------------------------------------------------------------
// 换枪菜单
// ---------------------------------------------------------------------------

// 换枪菜单的条目：本分类的武器，然后“返回军械库”“选择分类”。
static int menu_weapons(void) {
    return (int)wpn_group_count(WPN_DEFS, WPN_COUNT, weapon()->group);
}

static int menu_count(void) {
    return menu_weapons() + 2;
}

static void menu_build(lv_obj_t *scr) {
    s_menu = plain(scr);
    lv_obj_set_pos(s_menu, 22, 58);
    lv_obj_set_size(s_menu, 196, 212);
    lv_obj_set_style_bg_opa(s_menu, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_menu, lv_color_hex(0x0A0E14), 0);
    lv_obj_set_style_border_width(s_menu, 1, 0);
    lv_obj_set_style_border_color(s_menu, lv_color_hex(COL_LINE), 0);
    lv_obj_set_style_radius(s_menu, 14, 0);

    lv_obj_t *title = text(s_menu, &app_font_cn16, COL_ACCENT);
    lv_label_set_text(title, TR("换枪", "Weapons"));
    lv_obj_set_pos(title, 14, 7);
    s_menu_more_up = text(s_menu, &app_font_cn16, COL_MUTED);
    lv_label_set_text(s_menu_more_up, "▲");
    lv_obj_set_pos(s_menu_more_up, 168, 7);

    for (int i = 0; i < MENU_ROWS; i++) {
        lv_obj_t *row = s_menu_row[i] = plain(s_menu);
        lv_obj_set_pos(row, 10, 32 + i * MENU_ROW_H);
        lv_obj_set_size(row, 176, MENU_ROW_H - 2);
        lv_obj_set_style_radius(row, 7, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_ACCENT), 0);
        s_menu_name[i] = text(row, &app_font_cn16, COL_INK);
        lv_obj_align(s_menu_name[i], LV_ALIGN_LEFT_MID, 8, 0);
        s_menu_tag[i] = text(row, &app_font_cn16, COL_MUTED);
        lv_obj_align(s_menu_tag[i], LV_ALIGN_RIGHT_MID, -8, 0);
    }
    s_menu_more_down = text(s_menu, &app_font_cn16, COL_MUTED);
    lv_label_set_text(s_menu_more_down, "▼");
    lv_obj_set_pos(s_menu_more_down, 168, 188);
    lv_obj_t *hint = text(s_menu, &app_font_cn16, COL_MUTED);
    lv_label_set_text(hint, TR("OK 换上", "OK Equip"));
    lv_obj_set_pos(hint, 14, 188);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
}

static void menu_refresh(void) {
    int n = menu_count();
    if (s_menu_sel < s_menu_top) s_menu_top = s_menu_sel;
    if (s_menu_sel >= s_menu_top + MENU_ROWS) s_menu_top = s_menu_sel - MENU_ROWS + 1;
    for (int i = 0; i < MENU_ROWS; i++) {
        int item = s_menu_top + i;
        lv_obj_t *row = s_menu_row[i];
        if (item >= n) {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
        bool selected = item == s_menu_sel;
        size_t wi = item < menu_weapons()
                  ? wpn_group_at(WPN_DEFS, WPN_COUNT, weapon()->group, (size_t)item) : WPN_COUNT;
        if (wi < WPN_COUNT) {
            lv_label_set_text(s_menu_name[i], WPN_DEFS[wi].name);
            lv_label_set_text(s_menu_tag[i], wi == s_weapon ? TR("使用中", "In use") : TR(WPN_DEFS[wi].category, ""));   // 英文类别名太长会压住枪名
        } else {
            lv_label_set_text(s_menu_name[i], item == menu_weapons() ? TR("返回军械库", "Armory") : TR("选择分类", "Categories"));
            lv_label_set_text(s_menu_tag[i], "");
        }
        lv_obj_align(s_menu_tag[i], LV_ALIGN_RIGHT_MID, -8, 0);
        lv_obj_set_style_bg_opa(row, selected ? LV_OPA_30 : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(s_menu_name[i], lv_color_hex(selected ? COL_ACCENT : COL_INK), 0);
        lv_obj_set_style_text_color(s_menu_tag[i],
            lv_color_hex(wi == s_weapon ? COL_ACCENT : COL_MUTED), 0);
    }
    if (s_menu_top > 0) lv_obj_remove_flag(s_menu_more_up, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_menu_more_up, LV_OBJ_FLAG_HIDDEN);
    if (s_menu_top + MENU_ROWS < n) lv_obj_remove_flag(s_menu_more_down, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_menu_more_down, LV_OBJ_FLAG_HIDDEN);
}

static void keys_show(bool on) {
    if (on == s_keys_visible) return;
    s_keys_visible = on;
    if (on) lv_obj_remove_flag(s_rg_keys, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_rg_keys, LV_OBJ_FLAG_HIDDEN);
}

// 按住射击、刚松开不久、或换枪菜单打开时隐藏右侧按键提示。
static void keys_update(uint32_t now) {
    keys_show(!s_model.trigger_held && !s_menu_open && now - s_trigger_up_at >= KEY_HINT_SHOW_DELAY_MS);
}

static void menu_open(uint32_t now) {
    s_pending_ev |= wpn_model_trigger(&s_model, false, now);
    s_menu_open = true;
    keys_show(false);
    s_menu_sel = (int)wpn_group_pos(WPN_DEFS, WPN_COUNT, s_weapon);
    s_menu_top = 0;
    menu_refresh();
    lv_obj_remove_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_menu);
}

static void menu_close(void) {
    s_menu_open = false;
    if (s_menu) lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
}

static void armory_enter(void);
static void range_enter(void);
static void category_enter(void);

static void menu_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    int n = menu_count();
    if (btn == BSP_BTN_UP && ev == BSP_BTN_LONG) {
        menu_close();
    } else if (ev != BSP_BTN_PRESS) {
        return;
    } else if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
        s_menu_sel = (s_menu_sel + n + (btn == BSP_BTN_DOWN ? 1 : -1)) % n;
        menu_refresh();
    } else if (btn == BSP_BTN_OK) {
        menu_close();
        if (s_menu_sel == menu_weapons()) {
            armory_enter();
        } else if (s_menu_sel > menu_weapons()) {
            s_group = weapon()->group;
            category_enter();
        } else {
            size_t wi = wpn_group_at(WPN_DEFS, WPN_COUNT, weapon()->group, (size_t)s_menu_sel);
            if (wi < WPN_COUNT && wi != s_weapon) {
                s_weapon = wi;
                range_enter();
            }
        }
    }
}

static void toast(const char *msg, uint32_t now) {
    snprintf(s_toast, sizeof(s_toast), "%s", msg);
    s_toast_until = now + TOAST_MS;
}

static void range_update_status(uint32_t now) {
    const char *msg = "";
    uint32_t color = COL_MUTED;
    lv_opa_t opa = LV_OPA_COVER;
    if (s_model.reloading) {
        msg = TR("换弹中…", "Reloading…");
        color = COL_ACCENT;
    } else if ((int32_t)(s_toast_until - now) > 0) {
        msg = s_toast;
        color = COL_INK;
    } else if (s_model.ammo == 0) {
        msg = TR("空仓 · 按 ▼ 换弹", "Empty · ▼ to reload");
        color = COL_DANGER;
        opa = ((now / 400u) & 1u) ? LV_OPA_40 : LV_OPA_COVER;
    } else if (now - s_entered_at < HINT_MS) {
        msg = TR("OK 开火  ▼ 换弹  ▲ 模式", "OK fire ▼ reload ▲ mode");
    } else if (now - s_entered_at < 2 * HINT_MS) {
        msg = TR("长按 ▲ 换枪", "Hold ▲ for weapons");
    }
    if (strcmp(lv_label_get_text(s_rg_status), msg) != 0) lv_label_set_text(s_rg_status, msg);
    lv_obj_set_style_text_color(s_rg_status, lv_color_hex(color), 0);
    lv_obj_set_style_text_opa(s_rg_status, opa, 0);
}

static void range_update_ammo(void) {
    uint16_t ammo = wpn_model_ammo(&s_model);
    if (ammo == s_last_ammo) return;
    s_last_ammo = ammo;
    lv_label_set_text_fmt(s_rg_ammo, "%u", (unsigned)ammo);
    uint32_t col = ammo == 0 ? COL_DANGER
                 : (ammo * 4u <= s_model.capacity ? COL_ACCENT : COL_INK);
    lv_obj_set_style_text_color(s_rg_ammo, lv_color_hex(col), 0);
    lv_bar_set_value(s_rg_bar, ammo * 1000 / s_model.capacity, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_rg_bar, lv_color_hex(col == COL_INK ? COL_ACCENT : col),
                              LV_PART_INDICATOR);
}

static void range_update_mode(void) {
    lv_label_set_text(s_rg_mode, mode_name(s_model.mode));
}

static void spawn_shell(int bx, int by, uint32_t now) {
    const wpn_def_t *d = weapon();
    shell_t *s = &s_shells[s_next_shell];
    s_next_shell = (uint8_t)((s_next_shell + 1) % WPN_SHELL_MAX);
    s->live = true;
    s->born = now;
    s->seed = s_model.shots_total;
    s->x = (int16_t)(bx + d->eject.x);
    s->y = (int16_t)(by + d->eject.y);
    s->last_x = INT16_MIN;
    lv_obj_set_style_bg_color(s->obj, lv_color_hex(d->shell_rgb ? d->shell_rgb : COL_BRASS), 0);
    lv_obj_set_style_border_color(s->obj, lv_color_hex(COL_BRASS), 0);
    lv_obj_set_style_border_width(s->obj, d->shell_head, 0);
    lv_obj_remove_flag(s->obj, LV_OBJ_FLAG_HIDDEN);
}

static void update_shells(uint32_t now) {
    for (int i = 0; i < WPN_SHELL_MAX; i++) {
        shell_t *s = &s_shells[i];
        if (!s->live) continue;
        int16_t dx, dy;
        uint8_t spin;
        if (!wpn_shell_offset(now - s->born, s->seed, &dx, &dy, &spin) ||
            s->y + dy > WPN_SCREEN_H) {
            s->live = false;
            lv_obj_add_flag(s->obj, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        bool upright = spin & 1u;
        int len = weapon()->shell_w ? weapon()->shell_w : WPN_SHELL_W;
        int thick = weapon()->shell_h ? weapon()->shell_h : WPN_SHELL_H;
        int w = upright ? thick : len, h = upright ? len : thick;
        int px = weapon()->pixel;
        int x = wpn_snap(s->x + dx - w / 2, px), y = wpn_snap(s->y + dy - h / 2, px);
        bool resize = spin != s->last_spin || s->last_x == INT16_MIN;   // 新弹壳：按本枪弹壳长度重设尺寸
        if (x != s->last_x || y != s->last_y) {
            lv_obj_set_pos(s->obj, x, y);
            s->last_x = (int16_t)x;
            s->last_y = (int16_t)y;
        }
        if (resize) {
            // 霰弹壳的铜壳头：横着时在后端（左），竖着时在上端
            lv_obj_set_style_border_side(s->obj, upright ? LV_BORDER_SIDE_TOP : LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_size(s->obj, w, h);
            s->last_spin = spin;
        }
    }
}

static void frame_cb(lv_timer_t *t) {
    (void)t;
    const wpn_def_t *d = weapon();
    uint32_t now = now_ms();
    uint32_t ev = s_pending_ev | wpn_model_tick(&s_model, now);
    s_pending_ev = 0;

    // 本帧要处理的所有发（按键那一发 + tick 补打的几发），各带理论开火时刻
    uint32_t shot_at[2 * WPN_MAX_SHOTS_PER_TICK];
    int shots = 0;
    for (int i = 0; i < s_pending_shots; i++) shot_at[shots++] = s_pending_shot_at[i];
    for (int i = 0; i < s_model.shot_n; i++) shot_at[shots++] = s_model.shot_at[i];
    s_pending_shots = 0;

    if (s_frame_last) {
        uint32_t dt = now - s_frame_last;
        s_frame_sum += dt;
        s_frame_cnt++;
        if (dt > s_frame_max) s_frame_max = dt;
        if (s_model.trigger_held && now - s_frame_log_at > 3000 && s_frame_cnt) {
            ESP_LOGI(TAG, "帧周期 平均 %u ms 最长 %u ms（%s %u 发/分）", (unsigned)(s_frame_sum / s_frame_cnt),
                     (unsigned)s_frame_max, d->name, (unsigned)d->rpm);
            s_frame_log_at = now;
            s_frame_sum = s_frame_cnt = s_frame_max = 0;
        }
    }
    s_frame_last = now;
    keys_update(now);

    wpn_pose_t p;
    wpn_model_pose(&s_model, &s_anim, now, &p);
    pose_snap(&p, d->pixel);
    wpn_point_t o = wpn_layout_body_origin(d);
    int bx = o.x + p.body_dx, by = o.y + p.body_dy;

    if ((ev & WPN_EV_SHOT) && d->port.w && !s_port_open) {
        s_port_open = true;              // 第一发：防尘盖弹开并保持打开
        lv_obj_set_size(s_rg_port, d->port.w, d->port.h);
        lv_obj_set_size(s_rg_bolt, d->port.w - 2, LV_MAX(1, d->port.h - 2));
        lv_obj_set_size(s_rg_cover, d->port.w, 2);
        lv_obj_remove_flag(s_rg_port, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_rg_cover, LV_OBJ_FLAG_HIDDEN);
        s_last_body_x = INT16_MIN;       // 强制本帧定位
    }
    for (int i = 0; i < shots; i++) {
        spawn_shell(bx, by, shot_at[i]);   // 补打的弹壳按各自时刻起飞，已在空中的位置自然错开
        sfx_play_at(&d->snd_shot, true, shot_at[i]);
    }
    if (ev & WPN_EV_DRY) sfx_play(&WPN_SND_DRY, false);
    if (ev & WPN_EV_RELOAD_START) sfx_play(&d->snd_mag_out, false);
    if (ev & WPN_EV_MAG_SEATED) sfx_play(&d->snd_mag_in, false);
    if (ev & WPN_EV_RACK) sfx_play(&d->snd_rack, false);
    if (ev & WPN_EV_MODE) {
        range_update_mode();
        char msg[32];
        snprintf(msg, sizeof(msg), TR("切换为 %s", "Mode: %s"), mode_name(s_model.mode));
        toast(msg, now);
    }
    if ((ev & WPN_EV_REJECT) && !s_model.reloading && s_model.ammo == s_model.capacity) {
        toast(TR("弹匣已满", "Magazine full"), now);
    }

    if (bx != s_last_body_x || by != s_last_body_y) {
        lv_obj_set_pos(s_rg_gun.body, bx, by);
        gun_view_place_well(&s_rg_gun, d, 0, by);
        s_last_body_x = bx;
        s_last_body_y = by;
        s_last_slide_dx = INT16_MIN;     // 跟随枪身重新定位
        s_last_mag_dy = INT16_MIN;
    }
    // 套筒虚影：原位 / 行程中间 / 最后方各一层，压在真实套筒下面，覆盖整段往复行程
    if (d->slide.w && (p.slide_blur || s_last_blur)) {
        static const uint8_t GHOST_OPA[3] = { 120, 90, 120 };
        for (int i = 0; i < 3; i++) {
            lv_obj_t *g = s_rg_gun.ghost[i];
            if (!p.slide_blur) {
                lv_obj_add_flag(g, LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            int gx = -(int)d->slide_travel * i / 2;
            lv_obj_set_pos(g, bx + d->slide_pos.x + wpn_snap(gx, d->pixel), by + d->slide_pos.y);
            lv_obj_set_style_image_opa(g, (lv_opa_t)(GHOST_OPA[i] * p.slide_blur / 255), 0);
            lv_obj_remove_flag(g, LV_OBJ_FLAG_HIDDEN);
        }
        s_last_blur = p.slide_blur;
    }
    if (p.slide_dx != s_last_slide_dx) {
        if (d->slide.w) {
            lv_obj_set_pos(s_rg_gun.slide, bx + d->slide_pos.x + p.slide_dx, by + d->slide_pos.y);
        }
        if (d->barrel.w) {
            lv_obj_set_pos(s_rg_gun.barrel, bx + d->barrel_pos.x + p.barrel_dx, by + d->barrel_pos.y);
            if (p.barrel_angle != s_last_barrel_angle) {
                lv_image_set_rotation(s_rg_gun.barrel, p.barrel_angle);
                s_last_barrel_angle = p.barrel_angle;
            }
        }
        if (s_port_open) {
            lv_obj_set_pos(s_rg_port, bx + d->port.x, by + d->port.y);
            lv_obj_set_pos(s_rg_cover, bx + d->port.x, by + d->port.y + d->port.h);
            lv_obj_set_pos(s_rg_bolt, 1 + p.slide_dx, 1);
        }
        s_last_slide_dx = p.slide_dx;
    }
    if (p.mag_dy != s_last_mag_dy) {
        lv_obj_set_pos(s_rg_gun.mag, bx + d->mag_pos.x + wpn_layout_mag_dx(d, p.mag_dy),
                       d->mag_pos.y + p.mag_dy - d->mag_well_y);
        s_last_mag_dy = p.mag_dy;
    }
    if (p.mag_angle != s_last_mag_angle) {
        lv_image_set_rotation(s_rg_gun.mag, p.mag_angle);
        s_last_mag_angle = p.mag_angle;
    }
    if (p.mag_opa != s_last_mag_opa) {
        if (p.mag_opa == 0) {
            lv_obj_add_flag(s_rg_gun.mag, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(s_rg_gun.mag, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_image_opa(s_rg_gun.mag, p.mag_opa, 0);
        }
        s_last_mag_opa = p.mag_opa;
    }

    int flash = p.flash_visible ? p.flash_frame : -1;
    if (flash != s_last_flash || flash >= 0) {
        if (flash < 0) {
            lv_obj_add_flag(s_rg_flash, LV_OBJ_FLAG_HIDDEN);
        } else {
            const lv_image_dsc_t *f = &s_flash_dsc[flash];
            if (flash != s_last_flash) lv_image_set_src(s_rg_flash, f);
            lv_obj_set_pos(s_rg_flash, bx + d->muzzle.x, by + d->muzzle.y - (int)f->header.h / 2);
            lv_obj_remove_flag(s_rg_flash, LV_OBJ_FLAG_HIDDEN);
        }
        s_last_flash = flash;
    }

    update_shells(now);
    range_update_ammo();
    range_update_status(now);
}

static void range_enter(void) {
    const wpn_def_t *d = weapon();
    uint32_t now = now_ms();
    wpn_model_init(&s_model, d->capacity, d->rpm, d->modes, (wpn_mode_t)d->default_mode,
                   d->slide.w != 0);
    s_anim = (wpn_anim_cfg_t){ d->recoil_back, d->recoil_up, d->slide_travel, d->mag_rock != 0 };
    s_last_mag_angle = 0;
    s_last_barrel_angle = 0;
    s_last_blur = 0;
    s_pending_ev = 0;
    s_pending_shots = 0;
    s_frame_last = 0;
    s_entered_at = now;
    s_toast_until = now;
    s_last_body_x = INT16_MIN;
    s_last_mag_opa = -1;
    s_last_flash = -1;
    s_last_ammo = UINT16_MAX;
    for (int i = 0; i < WPN_SHELL_MAX; i++) {
        s_shells[i].live = false;
        lv_obj_add_flag(s_shells[i].obj, LV_OBJ_FLAG_HIDDEN);
    }

    lv_label_set_text(s_rg_category, category_of(d));
    lv_label_set_text(s_rg_name, d->name);
    // ▲：只有一种射击模式时不提示“切换模式”；两行时整块仍以 ▲ 键为中心
    bool multi = (d->modes & (d->modes - 1)) != 0;
    lv_label_set_text(s_rg_key_up, multi ? TR("切换模式\n长按退出", "Mode\nHold: exit") : TR("长按退出", "Hold: exit"));
    lv_obj_align(s_rg_key_up, LV_ALIGN_TOP_RIGHT, -5, multi ? 53 - 14 : 53 - 7);
    s_trigger_up_at = now - KEY_HINT_SHOW_DELAY_MS;
    s_keys_visible = false;
    keys_show(true);
    lv_obj_align(s_rg_name, LV_ALIGN_TOP_MID, 0, 40);
    lv_label_set_text_fmt(s_rg_cap, "/%u", (unsigned)d->capacity);
    wpn_point_t o = wpn_layout_body_origin(d);
    gun_view_load(&s_rg_gun, s_weapon, o.x, o.y);
    lv_obj_set_pos(s_rg_floor, WPN_STAGE_CX - 78, wpn_layout_floor_cy(d, WPN_STAGE_CY) - 6);
    lv_obj_add_flag(s_rg_flash, LV_OBJ_FLAG_HIDDEN);
    s_port_open = false;
    lv_obj_add_flag(s_rg_port, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_rg_cover, LV_OBJ_FLAG_HIDDEN);
    range_update_mode();
    range_update_ammo();
    range_update_status(now);

    menu_close();
    lv_screen_load(s_range_scr);
    lv_timer_resume(s_frame_timer);
    sfx_prewarm();
    ESP_LOGI(TAG, "装备 %s：容量 %u，射速 %u", d->id, d->capacity, d->rpm);
}

static void armory_enter(void) {
    menu_close();
    s_group = weapon()->group;
    s_group_last[s_group] = s_weapon;
    s_prev_weapon = s_weapon;
    lv_timer_pause(s_frame_timer);
    armory_show_weapon(0);
    lv_screen_load(s_armory_scr);
}

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------

void app_ui_start(void) {
    s_dsc = lv_malloc_zeroed(sizeof(lv_image_dsc_t) * WPN_COUNT * LAYER_COUNT);
    LV_ASSERT_MALLOC(s_dsc);
    for (size_t i = 0; i < WPN_COUNT; i++) {
        make_dsc(&s_dsc[i * LAYER_COUNT + LAYER_BODY], &WPN_DEFS[i].body);
        make_dsc(&s_dsc[i * LAYER_COUNT + LAYER_MAG], &WPN_DEFS[i].mag);
        make_dsc(&s_dsc[i * LAYER_COUNT + LAYER_SLIDE], &WPN_DEFS[i].slide);
        make_dsc(&s_dsc[i * LAYER_COUNT + LAYER_BARREL], &WPN_DEFS[i].barrel);
    }
    make_dsc(&s_flash_dsc[0], &WPN_FLASH[0]);
    make_dsc(&s_flash_dsc[1], &WPN_FLASH[1]);

    armory_build();
    range_build();
    category_build();
    settings_build();
    s_frame_timer = lv_timer_create(frame_cb, FRAME_MS, NULL);
    lv_timer_pause(s_frame_timer);
    app_ui_set_battery(s_battery_soc);

    for (int g = 0; g < WPN_GROUP_COUNT; g++) {
        size_t f = wpn_group_first(WPN_DEFS, WPN_COUNT, g);
        s_group_last[g] = f < WPN_COUNT ? f : 0;
    }
    s_group = wpn_group_step_nonempty(WPN_DEFS, WPN_COUNT, WPN_GROUP_COUNT - 1, 1);   // 第一个有枪的分类
    s_weapon = s_group_last[s_group];
    category_enter();
    ESP_LOGI(TAG, "武器库 %u 把", (unsigned)WPN_COUNT);
}

void app_ui_sleep(void) {
    if (lv_screen_active() == s_range_scr) {
        s_pending_ev |= wpn_model_trigger(&s_model, false, now_ms());
    }
    lv_timer_pause(s_frame_timer);
}

void app_ui_wake(void) {
    if (lv_screen_active() == s_range_scr) {
        s_last_body_x = INT16_MIN;       // 强制下一帧重新定位所有图层
        s_last_mag_opa = -1;
        s_last_flash = -1;
        lv_timer_resume(s_frame_timer);
    }
    lv_obj_invalidate(lv_screen_active());
}

void app_ui_get_state(uint8_t *weapon, bool *in_range) {
    *weapon = (uint8_t)s_weapon;
    *in_range = lv_screen_active() == s_range_scr;
}

void app_ui_restore(uint8_t weapon, bool in_range) {
    if (weapon >= WPN_COUNT) return;     // 固件换过、武器数量变了：保持默认
    s_weapon = weapon;
    s_group = WPN_DEFS[weapon].group;
    s_group_last[s_group] = weapon;
    if (in_range) range_enter();
    else armory_enter();
}

void app_ui_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    uint32_t now = now_ms();
    if (lv_screen_active() == s_set_scr) {
        settings_key(btn, ev);
        return;
    }
    if (lv_screen_active() == s_cat_scr) {
        if (ev != BSP_BTN_PRESS) return;
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            // 分类循环：首个有枪的分类 … 最后一个有枪的分类 → 设置 → 回到开头
            int dir = btn == BSP_BTN_DOWN ? 1 : -1;
            int first = wpn_group_step_nonempty(WPN_DEFS, WPN_COUNT, WPN_GROUP_COUNT - 1, 1);
            int last = wpn_group_step_nonempty(WPN_DEFS, WPN_COUNT, 0, -1);
            if (s_cat_settings) {
                s_cat_settings = false;
                s_group = dir > 0 ? first : last;
            } else if ((dir > 0 && s_group == last) || (dir < 0 && s_group == first)) {
                s_cat_settings = true;
            } else {
                s_group = wpn_group_step_nonempty(WPN_DEFS, WPN_COUNT, s_group, dir);
            }
            category_refresh();
        } else if (btn == BSP_BTN_OK) {
            if (s_cat_settings) {
                settings_enter();
            } else if (wpn_group_count(WPN_DEFS, WPN_COUNT, s_group)) {
                s_weapon = s_group_last[s_group];
                armory_enter();
            }
        }
        return;
    }

    if (lv_screen_active() == s_armory_scr) {
        if (btn == BSP_BTN_UP && ev == BSP_BTN_LONG) {
            s_weapon = s_prev_weapon;        // 撤销长按前那一下 ▲ 的翻页
            s_group_last[s_group] = s_weapon;
            category_enter();
            return;
        }
        if (ev != BSP_BTN_PRESS) return;
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {
            int dir = btn == BSP_BTN_DOWN ? 1 : -1;
            s_prev_weapon = s_weapon;
            s_weapon = wpn_group_step(WPN_DEFS, WPN_COUNT, s_weapon, dir);
            s_group_last[s_group] = s_weapon;
            if (s_weapon != s_prev_weapon) armory_show_weapon(dir);
        } else if (btn == BSP_BTN_OK) {
            range_enter();
        }
        return;
    }

    if (s_menu_open) {
        menu_key(btn, ev);
        return;
    }

    switch (btn) {
    case BSP_BTN_OK:
        if (ev == BSP_BTN_PRESS) {
            s_pending_ev |= wpn_model_trigger(&s_model, true, now);
            for (int i = 0; i < s_model.shot_n && s_pending_shots < WPN_MAX_SHOTS_PER_TICK; i++) {
                s_pending_shot_at[s_pending_shots++] = s_model.shot_at[i];
            }
        }
        else if (ev == BSP_BTN_RELEASE) {
            s_pending_ev |= wpn_model_trigger(&s_model, false, now);
            s_trigger_up_at = now;
        }
        break;
    case BSP_BTN_DOWN:
        if (ev == BSP_BTN_PRESS) s_pending_ev |= wpn_model_reload(&s_model, now);
        break;
    case BSP_BTN_UP:
        if (ev == BSP_BTN_CLICK) {
            uint32_t r = wpn_model_next_mode(&s_model);
            if (r & WPN_EV_REJECT) {
                toast(s_model.reloading ? TR("换弹中…", "Reloading…") : TR("该武器只有一种模式", "Only one fire mode"), now);
            }
            s_pending_ev |= r & ~WPN_EV_REJECT;
        } else if (ev == BSP_BTN_LONG) {
            menu_open(now);
        }
        break;
    default:
        break;
    }
}
