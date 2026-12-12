// main/sfx.c —— 见 sfx.h。
//
// 延迟控制：I2S 有 6 × 240 帧（约 90 ms）的 DMA 缓冲，一直写满的话连射时声音会比
// 画面晚一截。这里按墙钟节拍只领先播放位置约 SFX_AHEAD_US，新的一枪最多晚 ~30 ms。
// 没有声音时停止写入，DMA 自动补静音；空闲 SFX_SLEEP_AFTER_MS 后 ES8311 休眠省电。
//
// 输出走 BSP 验证过的单声道格式（bsp_audio_set_format 固定 channel_mask = 通道 0，
// 写立体声数据会被当成单声道逐帧消耗，反而变成半速）。每次开机第一次唤醒 codec 时
// 实测 I2S 的真实消耗速率（写满 DMA 后计时），偏差超过 5% 就按实测速率重采样和计时，
// 结果打印到串口。
//
// 连射的枪声按理论开火时刻排期：延迟 = 最近请求实际迟到量的峰值 + 余量（自适应），
// 界面帧再慢，每发之间的间隔也等于射速。
#include "sfx.h"
#include "sfx_mix.h"

#include "bsp_audio.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "sfx";

#define SFX_CHUNK 160                  // 10 ms @ 16 kHz
#define SFX_AHEAD_US 30000
#define SFX_SCHED_MIN_US 30000         // 排期延迟下限
#define SFX_SCHED_MAX_US 150000        // 上限：再迟就不等了，直接播
#define SFX_SCHED_MARGIN_US 15000
#define SFX_SLEEP_AFTER_MS 6000
#define SFX_QUEUE_DEPTH 12
#define NVS_NS "weapon"
#define NVS_KEY "sfx_level"

typedef enum { CMD_PLAY, CMD_PREWARM, CMD_SUSPEND, CMD_RESUME, CMD_LEVEL } cmd_kind_t;

typedef struct {
    cmd_kind_t kind;
    bool jitter;
    bool scheduled;
    const int16_t *pcm;
    uint32_t len;
    uint32_t at_ms;
} cmd_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_suspended;  // 音频任务确认已停下、codec 已休眠
static volatile uint8_t s_level = SFX_LEVEL_DEFAULT;
static uint8_t s_saved_level = 0xFF;
static bool s_nvs_ok;
static bool s_audio_ok;

// --- 以下只在音频任务里访问 ---
static sfx_mixer_t s_mix;
static bool s_awake;                   // codec 已唤醒并设好格式
static bool s_blocked;                 // sfx_suspend() 之后忽略播放请求
static int64_t s_t0;                   // 本段连续播放的起点（墙钟）
static uint32_t s_written;             // 本段已写入的采样数
static bool s_streaming;
static int64_t s_last_sound_us;
static uint32_t s_hw_rate = WPN_SFX_RATE;   // 实测的 I2S 输出采样率
static bool s_rate_measured;
static int64_t s_late_peak_us;         // 排期请求迟到量的衰减峰值

static esp_err_t write_mono(const int16_t *mono, int n) {
    return bsp_audio_write(mono, (size_t)n * sizeof(int16_t));
}

// 写静音把 DMA 填满后，再写 N 块并计时：阻塞写入的节奏就是硬件真实的消耗速率。
static void measure_rate(void) {
    static const int16_t zero[SFX_CHUNK];
    s_rate_measured = true;
    for (int i = 0; i < 12; i++) {
        if (write_mono(zero, SFX_CHUNK) != ESP_OK) return;
    }
    const int n = 12;
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < n; i++) {
        if (write_mono(zero, SFX_CHUNK) != ESP_OK) return;
    }
    int64_t dt = esp_timer_get_time() - t0;
    if (dt <= 0) return;
    uint32_t hz = (uint32_t)((int64_t)n * SFX_CHUNK * 1000000 / dt);
    uint32_t diff = hz > WPN_SFX_RATE ? hz - WPN_SFX_RATE : WPN_SFX_RATE - hz;
    if (diff * 20 > WPN_SFX_RATE && hz > 2000 && hz < 96000) {
        s_hw_rate = hz;
        sfx_mix_set_output_rate(&s_mix, WPN_SFX_RATE, hz);
        ESP_LOGW(TAG, "I2S 实测输出 %u Hz（设定 %u Hz），已按实测速率重采样", (unsigned)hz, WPN_SFX_RATE);
    } else {
        ESP_LOGI(TAG, "I2S 实测输出 %u Hz（设定 %u Hz），正常", (unsigned)hz, WPN_SFX_RATE);
    }
}

static bool codec_wake(void) {
    if (s_awake) return true;
    esp_err_t e = bsp_audio_wake();
    if (e == ESP_OK) e = bsp_audio_set_format(WPN_SFX_RATE, 16, 1);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "codec 唤醒失败: %s", esp_err_to_name(e));
        (void)bsp_audio_sleep();
        return false;
    }
    bsp_audio_set_volume(sfx_level_percent(s_level));
    s_awake = true;
    s_last_sound_us = esp_timer_get_time();
    if (!s_rate_measured) measure_rate();
    return true;
}

static void codec_sleep(void) {
    sfx_mix_stop(&s_mix);
    s_streaming = false;
    if (!s_awake) return;
    esp_err_t e = bsp_audio_sleep();
    if (e != ESP_OK) ESP_LOGW(TAG, "codec 休眠失败: %s", esp_err_to_name(e));
    s_awake = false;
}

static void handle(const cmd_t *c) {
    switch (c->kind) {
    case CMD_PLAY:
        if (s_blocked || s_level == 0) return;
        if (!codec_wake()) return;
        {
            uint32_t delay = 0;
            if (c->scheduled) {
                int64_t now = esp_timer_get_time();
                // at_ms 是 32 位毫秒（会回绕），先换算成“距今多久以前”
                int64_t ago = (int64_t)(uint32_t)((uint32_t)(now / 1000) - c->at_ms) * 1000;
                if (ago > SFX_SCHED_MAX_US) ago = SFX_SCHED_MAX_US;
                // 迟到量峰值：新的更大就跟上，否则每次缓慢回落 2 ms
                s_late_peak_us = ago > s_late_peak_us - 2000 ? ago : s_late_peak_us - 2000;
                int64_t sched = s_late_peak_us + SFX_SCHED_MARGIN_US;
                if (sched < SFX_SCHED_MIN_US) sched = SFX_SCHED_MIN_US;
                if (sched > SFX_SCHED_MAX_US) sched = SFX_SCHED_MAX_US;
                // 下一个混出的采样大约在 now + 领先量 时播出
                int64_t lead = 0;
                if (s_streaming) {
                    lead = (int64_t)s_written * 1000000 / s_hw_rate - (now - s_t0);
                    if (lead < 0) lead = 0;
                }
                int64_t wait = sched - ago - lead;
                if (wait > 0) delay = (uint32_t)(wait * s_hw_rate / 1000000);
            }
            sfx_mix_start(&s_mix, c->pcm, c->len, c->jitter ? 8 : 0, delay);
        }
        s_last_sound_us = esp_timer_get_time();
        break;
    case CMD_PREWARM:
        if (!s_blocked && s_level) (void)codec_wake();
        break;
    case CMD_SUSPEND:
        s_blocked = true;
        codec_sleep();
        xSemaphoreGive(s_suspended);
        break;
    case CMD_RESUME:
        s_blocked = false;
        break;
    case CMD_LEVEL:
        if (s_level == 0) codec_sleep();
        else if (s_awake) bsp_audio_set_volume(sfx_level_percent(s_level));
        break;
    }
}

static void audio_task(void *arg) {
    (void)arg;
    int16_t buf[SFX_CHUNK];
    sfx_mix_init(&s_mix, (uint32_t)esp_timer_get_time() | 1u);
    for (;;) {
        bool active = sfx_mix_active(&s_mix);
        TickType_t wait = portMAX_DELAY;
        if (active) {
            // 领先播放位置太多就等一会儿（期间照样收新请求）
            int64_t now = esp_timer_get_time();
            int64_t ahead = (int64_t)s_written * 1000000 / s_hw_rate - (now - s_t0);
            wait = ahead > SFX_AHEAD_US ? pdMS_TO_TICKS((ahead - SFX_AHEAD_US) / 1000 + 1) : 0;
        } else if (s_awake) {
            wait = pdMS_TO_TICKS(500);           // 定期检查是否该休眠
        }

        cmd_t c;
        if (xQueueReceive(s_queue, &c, wait) == pdTRUE) {
            handle(&c);
            while (xQueueReceive(s_queue, &c, 0) == pdTRUE) handle(&c);
            continue;                            // 重新计算领先量
        }

        if (!sfx_mix_active(&s_mix)) {
            s_streaming = false;
            if (s_awake && esp_timer_get_time() - s_last_sound_us > SFX_SLEEP_AFTER_MS * 1000LL) {
                codec_sleep();
            }
            continue;
        }

        int64_t now = esp_timer_get_time();
        if (!s_streaming) {
            s_streaming = true;
            s_t0 = now;
            s_written = 0;
        } else {
            int64_t played = now - s_t0;
            int64_t written_us = (int64_t)s_written * 1000000 / s_hw_rate;
            if (written_us < played) {           // 掉队了（DMA 已补静音）：重新对时
                s_t0 = now;
                s_written = 0;
            }
        }
        sfx_mix_render(&s_mix, buf, SFX_CHUNK);
        if (write_mono(buf, SFX_CHUNK) != ESP_OK) {
            ESP_LOGW(TAG, "写入失败，休眠 codec");
            codec_sleep();
            continue;
        }
        s_written += SFX_CHUNK;
        s_last_sound_us = esp_timer_get_time();
    }
}

static void send(const cmd_t *c) {
    if (s_queue) (void)xQueueSend(s_queue, c, 0);
}

static void load_level(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS 需要擦除重建: %s", esp_err_to_name(e));
        if (nvs_flash_erase() == ESP_OK) e = nvs_flash_init();
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "NVS 不可用（%s），音量不保存", esp_err_to_name(e));
        return;
    }
    s_nvs_ok = true;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v;
        if (nvs_get_u8(h, NVS_KEY, &v) == ESP_OK && v <= SFX_LEVEL_MAX) {
            s_level = v;
            s_saved_level = v;
        }
        nvs_close(h);
    }
}

void sfx_init(bool audio_ok) {
    load_level();
    ESP_LOGI(TAG, "音量 %u/%u", s_level, SFX_LEVEL_MAX);
    s_audio_ok = audio_ok;
    if (!audio_ok) return;
    s_queue = xQueueCreate(SFX_QUEUE_DEPTH, sizeof(cmd_t));
    s_suspended = xSemaphoreCreateBinary();
    if (!s_queue || !s_suspended ||
        xTaskCreate(audio_task, "sfx", 3584, NULL, 6, NULL) != pdPASS) {
        ESP_LOGE(TAG, "音频任务创建失败，音效禁用");
        s_queue = NULL;
        s_audio_ok = false;
    }
}

void sfx_play(const wpn_sound_t *snd, bool jitter) {
    if (!snd || !snd->pcm || !snd->len || s_level == 0) return;
    cmd_t c = { .kind = CMD_PLAY, .jitter = jitter, .pcm = snd->pcm, .len = snd->len };
    send(&c);
}

void sfx_play_at(const wpn_sound_t *snd, bool jitter, uint32_t at_ms) {
    if (!snd || !snd->pcm || !snd->len || s_level == 0) return;
    cmd_t c = { .kind = CMD_PLAY, .jitter = jitter, .scheduled = true,
                .pcm = snd->pcm, .len = snd->len, .at_ms = at_ms };
    send(&c);
}

void sfx_prewarm(void) {
    cmd_t c = { .kind = CMD_PREWARM };
    send(&c);
}

bool sfx_suspend(uint32_t timeout_ms) {
    if (!s_audio_ok || !s_queue) return true;
    xSemaphoreTake(s_suspended, 0);              // 清掉旧的确认
    cmd_t c = { .kind = CMD_SUSPEND };
    if (xQueueSend(s_queue, &c, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return false;
    return xSemaphoreTake(s_suspended, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void sfx_resume(void) {
    cmd_t c = { .kind = CMD_RESUME };
    send(&c);
}

uint8_t sfx_level(void) {
    return s_level;
}

void sfx_set_level(uint8_t level) {
    s_level = level > SFX_LEVEL_MAX ? SFX_LEVEL_MAX : level;
    cmd_t c = { .kind = CMD_LEVEL };
    send(&c);
}

void sfx_save(void) {
    if (!s_nvs_ok || s_level == s_saved_level) return;
    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_u8(h, NVS_KEY, s_level);
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e == ESP_OK) {
        s_saved_level = s_level;
        ESP_LOGI(TAG, "音量 %u 已保存", s_level);
    } else {
        ESP_LOGW(TAG, "音量保存失败: %s", esp_err_to_name(e));
    }
}
