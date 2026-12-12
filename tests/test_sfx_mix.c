// tests/test_sfx_mix.c —— 音效混音器的 host 测试。
#include "sfx_mix.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int16_t ramp[1000], loud[400];

static void test_silence(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 1);
    int16_t out[100];
    for (int i = 0; i < 100; i++) out[i] = 123;
    sfx_mix_render(&m, out, 100);
    for (int i = 0; i < 100; i++) assert(out[i] == 0);
    assert(!sfx_mix_active(&m));
    sfx_mix_start(&m, NULL, 10, 0, 0);
    sfx_mix_start(&m, ramp, 0, 0, 0);
    assert(!sfx_mix_active(&m));
}

static void test_exact_playback_and_end(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 1);
    sfx_mix_start(&m, ramp, 1000, 0, 0);            // 无浮动：逐采样原样输出
    int16_t out[1200];
    sfx_mix_render(&m, out, 1200);
    for (int i = 0; i < 999; i++) assert(out[i] == ramp[i]);
    for (int i = 999; i < 1200; i++) assert(out[i] == 0);
    assert(!sfx_mix_active(&m));
}

static void test_overlap_and_limit(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 7);
    for (int i = 0; i < 3; i++) sfx_mix_start(&m, loud, 400, 0, 0);
    int16_t out[64];
    sfx_mix_render(&m, out, 64);
    // 3 × 30000 叠加：软压缩 + 限幅，不回绕成负数
    for (int i = 0; i < 64; i++) assert(out[i] == 32767);
    assert(sfx_mix_active(&m));
}

static void test_voice_steal(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 3);
    for (int i = 0; i < SFX_VOICES; i++) {
        sfx_mix_start(&m, ramp, 1000, 0, 0);
        int16_t tmp[50];
        sfx_mix_render(&m, tmp, 50);             // 先开的声部播得更远
    }
    sfx_mix_start(&m, loud, 400, 0, 0);             // 顶替进度最大的第 0 个声部
    assert(m.v[0].pcm == loud && m.v[0].pos_q16 == 0);
    for (int i = 1; i < SFX_VOICES; i++) assert(m.v[i].pcm == ramp);
}

static void test_jitter_bounds(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 99);
    for (int n = 0; n < 2000; n++) {
        sfx_mix_start(&m, ramp, 1000, 8, 0);
        for (int i = 0; i < SFX_VOICES; i++) {
            if (!m.v[i].pcm) continue;
            assert(m.v[i].gain_q12 >= 4096 - 8 * 4096 / 100 - 1 && m.v[i].gain_q12 <= 4096 + 8 * 4096 / 100 + 1);
            assert(m.v[i].step_q16 >= 65536 * 96 / 100 - 2 && m.v[i].step_q16 <= 65536 * 104 / 100 + 2);
        }
        sfx_mix_stop(&m);
    }
}

static void test_delay(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 1);
    sfx_mix_start(&m, ramp, 1000, 0, 100);       // 100 个采样后开始，跨块边界
    int16_t out[300];
    sfx_mix_render(&m, out, 70);
    sfx_mix_render(&m, out + 70, 230);
    for (int i = 0; i < 100; i++) assert(out[i] == 0);
    for (int i = 100; i < 300; i++) assert(out[i] == ramp[i - 100]);
}

static void test_output_rate(void) {
    sfx_mixer_t m;
    sfx_mix_init(&m, 1);
    sfx_mix_set_output_rate(&m, 16000, 8000);    // 硬件只有一半速率：每个输出采样跳两个素材采样
    sfx_mix_start(&m, ramp, 1000, 0, 0);
    int16_t out[600];
    sfx_mix_render(&m, out, 600);
    for (int i = 0; i < 499; i++) assert(out[i] == ramp[2 * i]);
    for (int i = 500; i < 600; i++) assert(out[i] == 0);
    sfx_mix_set_output_rate(&m, 16000, 0);
    assert(m.rate_q16 == 65536);
}

static void test_level_percent(void) {
    assert(sfx_level_percent(0) == 0);
    assert(sfx_level_percent(1) == 46);
    assert(sfx_level_percent(SFX_LEVEL_MAX) == 100);
    assert(sfx_level_percent(200) == 100);
    for (int l = 1; l < SFX_LEVEL_MAX; l++) assert(sfx_level_percent(l) < sfx_level_percent(l + 1));
}

int main(void) {
    for (int i = 0; i < 1000; i++) ramp[i] = (int16_t)(i * 30 - 15000);
    for (int i = 0; i < 400; i++) loud[i] = 30000;
    test_silence();
    test_exact_playback_and_end();
    test_overlap_and_limit();
    test_voice_steal();
    test_jitter_bounds();
    test_delay();
    test_output_rate();
    test_level_percent();
    puts("test_sfx_mix: OK");
    return 0;
}
