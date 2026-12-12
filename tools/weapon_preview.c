// tools/weapon_preview.c —— 电脑端动画预览渲染器（由 tools/weapon_import.py 调用）。
//
// 链接固件同一份 weapon_model.c 和生成的 weapon_data.c，按真机射击页的摆放位置
// 把“开火 → 打空挂机 → 换弹”逐帧（20 ms）合成为 240x320 PPM。只画武器与特效，
// 不画 LVGL 文字，因此用于检查素材拆层与动画，不等于真机截图。
//
// 用法：weapon_preview <武器序号> <输出目录>
#include "weapon_layout.h"
#include "weapon_model.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W WPN_SCREEN_W
#define H WPN_SCREEN_H

static uint8_t s_fb[H][W][3];
static int s_clip_top = 0;   // 只画 y >= s_clip_top 的像素（弹匣井口线）

static int s_floor_cy = WPN_STAGE_CY + 60;

static void bg(void) {
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            s_fb[y][x][0] = (uint8_t)(16 + y * 10 / H);
            s_fb[y][x][1] = (uint8_t)(20 + y * 14 / H);
            s_fb[y][x][2] = (uint8_t)(27 + y * 21 / H);
        }
    }
    // floor shadow (same geometry as the firmware stage)
    for (int y = s_floor_cy - 6; y < s_floor_cy + 6; y++) {
        for (int x = WPN_STAGE_CX - 78; x < WPN_STAGE_CX + 78; x++) {
            double nx = (x - WPN_STAGE_CX) / 78.0, ny = (y - s_floor_cy) / 6.0;
            if (nx * nx + ny * ny <= 1.0) {
                for (int c = 0; c < 3; c++) s_fb[y][x][c] = (uint8_t)(s_fb[y][x][c] * 6 / 10);
            }
        }
    }
}

static void blit(const wpn_bitmap_t *b, int ox, int oy, int opa) {
    if (!b->w || opa <= 0) return;
    const uint8_t *alpha = b->data + (size_t)b->w * b->h * 2;
    for (int y = 0; y < b->h; y++) {
        int sy = oy + y;
        if (sy < s_clip_top || sy >= H) continue;
        for (int x = 0; x < b->w; x++) {
            int sx = ox + x;
            if (sx < 0 || sx >= W) continue;
            int a = alpha[y * b->w + x] * opa / 255;
            if (!a) continue;
            uint16_t v = (uint16_t)(b->data[(y * b->w + x) * 2] | b->data[(y * b->w + x) * 2 + 1] << 8);
            int rgb[3] = { (v >> 11) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31 };
            for (int c = 0; c < 3; c++) {
                s_fb[sy][sx][c] = (uint8_t)((rgb[c] * a + s_fb[sy][sx][c] * (255 - a)) / 255);
            }
        }
    }
}

// 绕 (px, py)（相对位图）旋转 angle（0.1°，顺时针为正，同 LVGL）后绘制，最近邻采样。
static void blit_rot(const wpn_bitmap_t *b, int ox, int oy, int opa, int angle, int px, int py) {
    if (!angle) {
        blit(b, ox, oy, opa);
        return;
    }
    if (!b->w || opa <= 0) return;
    const double a = angle * 3.14159265358979 / 1800.0, c = cos(a), s = sin(a);
    const double wx = ox + px, wy = oy + py;
    const uint8_t *alpha = b->data + (size_t)b->w * b->h * 2;
    int r = (int)(sqrt((double)b->w * b->w + (double)b->h * b->h)) + 2;
    for (int y = (int)wy - r; y <= (int)wy + r; y++) {
        if (y < s_clip_top || y >= H) continue;
        for (int x = (int)wx - r; x <= (int)wx + r; x++) {
            if (x < 0 || x >= W) continue;
            double dx = x - wx, dy = y - wy;
            int sx = (int)lround(c * dx + s * dy + px);   // inverse rotation
            int sy = (int)lround(-s * dx + c * dy + py);
            if (sx < 0 || sy < 0 || sx >= b->w || sy >= b->h) continue;
            int al = alpha[sy * b->w + sx] * opa / 255;
            if (!al) continue;
            uint16_t v = (uint16_t)(b->data[(sy * b->w + sx) * 2] | b->data[(sy * b->w + sx) * 2 + 1] << 8);
            int rgb[3] = { (v >> 11) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31 };
            for (int k = 0; k < 3; k++) {
                s_fb[y][x][k] = (uint8_t)((rgb[k] * al + s_fb[y][x][k] * (255 - al)) / 255);
            }
        }
    }
}

static void rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
            s_fb[yy][xx][0] = r; s_fb[yy][xx][1] = g; s_fb[yy][xx][2] = b;
        }
    }
}

static void corners(void) {
    const int r = 30;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int cx = x < r ? r : (x >= W - r ? W - 1 - r : x);
            int cy = y < r ? r : (y >= H - r ? H - 1 - r : y);
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) memset(s_fb[y][x], 0, 3);
        }
    }
}

// 像素画风：把姿态位移吸附到像素网格。
static void pose_snap(wpn_pose_t *p, int px) {
    p->body_dx = wpn_snap(p->body_dx, px);
    p->body_dy = wpn_snap(p->body_dy, px);
    p->slide_dx = wpn_snap(p->slide_dx, px);
    p->barrel_dx = wpn_snap(p->barrel_dx, px);
    p->mag_dy = wpn_snap(p->mag_dy, px);
}

typedef struct { bool live; uint32_t born; uint32_t seed; int x, y; } shell_t;

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <index> <outdir>\n", argv[0]);
        return 2;
    }
    size_t idx = (size_t)atoi(argv[1]);
    if (idx >= WPN_COUNT) return 2;
    const wpn_def_t *d = &WPN_DEFS[idx];
    s_floor_cy = wpn_layout_floor_cy(d, WPN_STAGE_CY);
    const wpn_anim_cfg_t cfg = { d->recoil_back, d->recoil_up, d->slide_travel, d->mag_rock != 0 };
    bool has_auto = d->modes & WPN_MODE_BIT(WPN_MODE_AUTO);
    wpn_model_t m;
    wpn_model_init(&m, d->capacity, d->rpm, d->modes,
                   has_auto ? WPN_MODE_AUTO : WPN_MODE_SEMI, d->slide.w != 0);
    // Short demo: leave just a few rounds so the clip ends with a locked slide.
    m.ammo = has_auto ? 8 : 4;

    shell_t shells[WPN_SHELL_MAX] = {0};
    int next_shell = 0;
    const wpn_point_t o = wpn_layout_body_origin(d);
    uint32_t tap_gap = m.interval_ms > 170 ? m.interval_ms : 170;
    int frame = 0;
    for (uint32_t t = 0; t <= 3200; t += 20) {
        uint32_t ev = 0;
        if (has_auto) {
            if (t == 300) ev |= wpn_model_trigger(&m, true, t);
            if (t == 1300) ev |= wpn_model_trigger(&m, false, t);
        } else if (t >= 300 && t < 1300 && (t - 300) % tap_gap < 20) {
            ev |= wpn_model_trigger(&m, true, t);
        } else {
            ev |= wpn_model_trigger(&m, false, t);
        }
        if (t == 1700) ev |= wpn_model_reload(&m, t);
        ev |= wpn_model_tick(&m, t);

        wpn_pose_t p;
        wpn_model_pose(&m, &cfg, t, &p);
        pose_snap(&p, d->pixel);
        int bx = o.x + p.body_dx, by = o.y + p.body_dy;
        if (ev & WPN_EV_SHOT) {
            shells[next_shell] = (shell_t){ true, t, m.shots_total, bx + d->eject.x, by + d->eject.y };
            next_shell = (next_shell + 1) % WPN_SHELL_MAX;
        }

        bg();
        s_clip_top = by + d->mag_well_y;
        blit_rot(&d->mag, bx + d->mag_pos.x + wpn_layout_mag_dx(d, p.mag_dy), by + d->mag_pos.y + p.mag_dy, p.mag_opa,
                 p.mag_angle, d->mag_pivot.x, d->mag_pivot.y);
        s_clip_top = 0;
        blit(&d->body, bx, by, 255);
        blit_rot(&d->barrel, bx + d->barrel_pos.x + p.barrel_dx, by + d->barrel_pos.y, 255,
                 p.barrel_angle, d->barrel.w - 1, d->barrel.h / 2);
        if (d->slide.w && p.slide_blur) {           // 全自动套筒虚影（与固件相同）
            static const int GHOST_OPA[3] = { 120, 90, 120 };
            for (int g = 0; g < 3; g++) {
                blit(&d->slide, bx + d->slide_pos.x + wpn_snap(-(int)d->slide_travel * g / 2, d->pixel),
                     by + d->slide_pos.y, GHOST_OPA[g] * p.slide_blur / 255);
            }
        }
        blit(&d->slide, bx + d->slide_pos.x + p.slide_dx, by + d->slide_pos.y, 255);
        if (d->port.w && m.has_shot) {
            // 防尘盖翻开挂在窗口下方；窗内暗腔 + 往复的枪机（与固件 app_ui.c 相同画法）
            int px = bx + d->port.x, py = by + d->port.y;
            rect(px, py + d->port.h, d->port.w, 2, 58, 62, 68);
            rect(px, py, d->port.w, d->port.h, 12, 13, 15);
            int bolt_x = px + 1 + p.slide_dx;
            for (int yy = py + 1; yy < py + d->port.h - 1; yy++) {
                for (int xx = bolt_x; xx < bolt_x + d->port.w - 2; xx++) {
                    if (xx < px + 1 || xx >= px + d->port.w - 1) continue;
                    uint8_t v = (uint8_t)(yy == py + 1 ? 150 : 104);
                    rect(xx, yy, 1, 1, v, (uint8_t)(v + 4), (uint8_t)(v + 10));
                }
            }
        }
        if (p.flash_visible) {
            const wpn_bitmap_t *f = &WPN_FLASH[p.flash_frame];
            blit(f, bx + d->muzzle.x, by + d->muzzle.y - f->h / 2, 255);
        }
        for (int i = 0; i < WPN_SHELL_MAX; i++) {
            int16_t dx, dy;
            uint8_t spin;
            if (!shells[i].live) continue;
            if (!wpn_shell_offset(t - shells[i].born, shells[i].seed, &dx, &dy, &spin)) {
                shells[i].live = false;
                continue;
            }
            int len = d->shell_w ? d->shell_w : WPN_SHELL_W;
            int thick = d->shell_h ? d->shell_h : WPN_SHELL_H;
            int w = (spin & 1) ? thick : len, h = (spin & 1) ? len : thick;
            int sx = wpn_snap(shells[i].x + dx - w / 2, d->pixel), sy = wpn_snap(shells[i].y + dy - h / 2, d->pixel);
            uint32_t c = d->shell_rgb ? d->shell_rgb : 0xD6A848;
            rect(sx, sy, w, h, (c >> 16) & 255, (c >> 8) & 255, c & 255);
            if (d->shell_head) {                 // 铜壳头：横着在左端，竖着在上端
                if (spin & 1) rect(sx, sy, w, d->shell_head, 214, 168, 72);
                else rect(sx, sy, d->shell_head, h, 214, 168, 72);
            }
        }
        // ammo bar (same idea as the firmware HUD)
        rect(30, 300, 180, 4, 40, 48, 60);
        rect(30, 300, 180 * m.ammo / m.capacity, 4, 236, 186, 84);
        corners();

        char path[512];
        snprintf(path, sizeof(path), "%s/f%04d.ppm", argv[2], frame++);
        FILE *fp = fopen(path, "wb");
        if (!fp) return 1;
        fprintf(fp, "P6\n%d %d\n255\n", W, H);
        fwrite(s_fb, 1, sizeof(s_fb), fp);
        fclose(fp);
    }
    return 0;
}
