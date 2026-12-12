// main/sfx.h —— 音效播放服务：独立音频任务 + 混音 + ES8311 按需唤醒/休眠 + 音量设置。
//
// 线程约定：
// - sfx_play() 只把请求放进队列，不阻塞，可以在 LVGL 回调里调用。
// - sfx_suspend() 会等音频任务停下并让 codec 休眠，之后才能调 bsp_audio_sleep() /
//   深睡流程；只能在输入任务（或启动阶段）调用，不得持 LVGL 锁时等待。
// - bsp_audio_* 在 sfx_init() 之后只由音频任务调用。
#pragma once

#include "weapon_types.h"

#include <stdbool.h>
#include <stdint.h>

// 加载保存的音量（NVS），创建音频任务。调用前 bsp_audio_init() 应已成功；
// audio_ok 为 false 时音效整体禁用，但音量设置照常可调可存。
void sfx_init(bool audio_ok);

// 播放一个音效；jitter = true 时带少量随机音高/音量浮动（枪声用）。
void sfx_play(const wpn_sound_t *snd, bool jitter);

// 按理论时刻 at_ms（esp_timer 毫秒）排期播放：统一晚 SFX_SCHED_MS 发声，换来连射时
// 每发之间的间隔与射速完全一致，不受界面帧周期抖动影响。
void sfx_play_at(const wpn_sound_t *snd, bool jitter, uint32_t at_ms);

// 提前唤醒 codec（进入靶道时调用，免得第一枪有唤醒延迟）。
void sfx_prewarm(void);

// 停止所有声音并让 codec 休眠，最多等 timeout_ms；之后 sfx_play() 被忽略直到 sfx_resume()。
bool sfx_suspend(uint32_t timeout_ms);
void sfx_resume(void);

// 音量档位 0..SFX_LEVEL_MAX（0 = 静音）。set 立即生效；save 在值有变化时写入 NVS。
uint8_t sfx_level(void);
void sfx_set_level(uint8_t level);
void sfx_save(void);
