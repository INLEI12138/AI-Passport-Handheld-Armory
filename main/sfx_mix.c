// main/sfx_mix.c —— 见 sfx_mix.h。
#include "sfx_mix.h"

#include <string.h>

#define KNEE 20000                 // 超过这个幅度开始 3:1 软压缩

static uint32_t rnd(sfx_mixer_t *m) {
    // xorshift32：只用于音高/音量的细微随机，不需要密码学质量
    uint32_t x = m->rng ? m->rng : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m->rng = x;
    return x;
}

// [-pct, +pct] 百分比 → 以 4096 为 1 的系数
static int32_t jitter_q12(sfx_mixer_t *m, int pct) {
    if (pct <= 0) return 4096;
    int span = pct * 2 + 1;
    int p = (int)(rnd(m) % (uint32_t)span) - pct;
    return 4096 + p * 4096 / 100;
}

void sfx_mix_init(sfx_mixer_t *m, uint32_t seed) {
    memset(m, 0, sizeof(*m));
    m->rng = seed ? seed : 1;
    m->rate_q16 = 65536;
}

void sfx_mix_set_output_rate(sfx_mixer_t *m, uint32_t src_hz, uint32_t out_hz) {
    m->rate_q16 = (src_hz && out_hz) ? (uint32_t)(((uint64_t)src_hz << 16) / out_hz) : 65536;
}

void sfx_mix_stop(sfx_mixer_t *m) {
    for (int i = 0; i < SFX_VOICES; i++) m->v[i].pcm = NULL;
}

bool sfx_mix_active(const sfx_mixer_t *m) {
    for (int i = 0; i < SFX_VOICES; i++) {
        if (m->v[i].pcm) return true;
    }
    return false;
}

void sfx_mix_start(sfx_mixer_t *m, const int16_t *pcm, uint32_t len, int jitter_pct, uint32_t delay) {
    if (!pcm || len == 0) return;
    int slot = -1;
    uint64_t best = 0;
    for (int i = 0; i < SFX_VOICES; i++) {
        sfx_voice_t *v = &m->v[i];
        if (!v->pcm) { slot = i; break; }
        // 播放进度（0..65536）最大的那个最接近结束，被顶替时最不明显；还没开始的不顶替
        uint64_t prog = v->delay ? 0 : ((uint64_t)(v->pos_q16 >> 16) << 16) / v->len;
        if (slot < 0 || prog > best) { slot = i; best = prog; }
    }
    sfx_voice_t *v = &m->v[slot];
    v->pcm = pcm;
    v->len = len;
    v->pos_q16 = 0;
    v->delay = delay;
    uint32_t step = (uint32_t)(65536 * jitter_q12(m, jitter_pct / 2) / 4096);   // 音高浮动减半
    v->step_q16 = (uint32_t)(((uint64_t)step * m->rate_q16) >> 16);
    v->gain_q12 = jitter_q12(m, jitter_pct);
}

void sfx_mix_render(sfx_mixer_t *m, int16_t *out, int n) {
    int32_t acc[64];
    for (int base = 0; base < n; base += 64) {
        int k = n - base < 64 ? n - base : 64;
        memset(acc, 0, sizeof(acc));
        for (int i = 0; i < SFX_VOICES; i++) {
            sfx_voice_t *v = &m->v[i];
            if (!v->pcm) continue;
            int j = 0;
            if (v->delay) {
                uint32_t skip = v->delay < (uint32_t)k ? v->delay : (uint32_t)k;
                v->delay -= skip;
                j = (int)skip;
            }
            for (; j < k; j++) {
                uint32_t idx = v->pos_q16 >> 16;
                if (idx + 1 >= v->len) { v->pcm = NULL; break; }
                int32_t a = v->pcm[idx], b = v->pcm[idx + 1];
                int32_t frac = (int32_t)(v->pos_q16 & 0xFFFF);
                int32_t s = a + (int32_t)(((int64_t)(b - a) * frac) >> 16);   // 线性插值
                acc[j] += (s * v->gain_q12) >> 12;
                v->pos_q16 += v->step_q16;
            }
        }
        for (int j = 0; j < k; j++) {
            int32_t x = acc[j];
            int32_t ax = x < 0 ? -x : x;
            if (ax > KNEE) ax = KNEE + (ax - KNEE) / 3;
            if (ax > 32767) ax = 32767;
            out[base + j] = (int16_t)(x < 0 ? -ax : ax);
        }
    }
}
