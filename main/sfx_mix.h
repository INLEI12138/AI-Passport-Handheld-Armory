// main/sfx_mix.h —— 音效混音器：多个音效叠加播放（全自动连射时上一发的尾音还没结束）。
//
// 纯逻辑：不依赖 ESP-IDF，tests/test_sfx_mix.c 覆盖。音频任务每次取一小块混好的
// 16 位单声道 PCM 写给 codec。每发枪声带少量随机音高/音量变化，避免连射听起来像复读机。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SFX_VOICES 6
#define SFX_LEVEL_MAX 10           // 设置页音量档位 0..10，0 = 静音
#define SFX_LEVEL_DEFAULT 6

typedef struct {
    const int16_t *pcm;
    uint32_t len;                  // 采样数
    uint32_t pos_q16;              // 当前读位置（16.16 定点）
    uint32_t step_q16;             // 每输出一个采样前进多少（音高）
    int32_t gain_q12;              // 4096 = 原音量
    uint32_t delay;                // 还要先输出多少个静音采样才开始（按理论时刻排期）
} sfx_voice_t;

typedef struct {
    sfx_voice_t v[SFX_VOICES];
    uint32_t rng;
    uint32_t rate_q16;             // 素材采样率 / 实际输出采样率（65536 = 一致），用于纠正硬件速率偏差
} sfx_mixer_t;

void sfx_mix_init(sfx_mixer_t *m, uint32_t seed);

// 开始播放一段 PCM。jitter_pct：音高与音量的随机浮动幅度（百分比，0 = 不变）；
// delay：从下一个混出的采样算起，再过多少个采样才发声（全自动按理论开火时刻对齐）。
// 没有空闲声部时顶替最接近播完的那个。len 为 0 或 pcm 为 NULL 时忽略。
void sfx_mix_start(sfx_mixer_t *m, const int16_t *pcm, uint32_t len, int jitter_pct, uint32_t delay);

// 实际输出采样率与素材（WPN_SFX_RATE）不一致时按比例重采样；out_hz 为 0 视为一致。
void sfx_mix_set_output_rate(sfx_mixer_t *m, uint32_t src_hz, uint32_t out_hz);

// 停掉所有声部。
void sfx_mix_stop(sfx_mixer_t *m);

// 是否还有声部在响。
bool sfx_mix_active(const sfx_mixer_t *m);

// 混出 n 个采样到 out（没有声部时全部填 0）。叠加超过阈值时软压缩，再硬限幅，不会回绕。
void sfx_mix_render(sfx_mixer_t *m, int16_t *out, int n);

// 音量档位 → bsp_audio_set_volume() 百分比。esp_codec_dev 默认把 0..100% 线性映射到
// -50..0 dB，这里每档 3 dB：10 档 = 0 dB，1 档 = -27 dB；0 档静音返回 0。
static inline uint8_t sfx_level_percent(uint8_t level) {
    if (level == 0) return 0;
    if (level > SFX_LEVEL_MAX) level = SFX_LEVEL_MAX;
    return (uint8_t)(100 - 6 * (SFX_LEVEL_MAX - level));
}
