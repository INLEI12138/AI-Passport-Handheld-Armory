// main/main.c —— 武器模拟器入口：初始化 BSP，启动界面，把按键事件转给界面。
//
// 音效由 sfx.c 的音频任务播放；息屏和深睡前先 sfx_suspend()，等它停下并让 codec 休眠。
//
// 按键回调运行在 button 组件的 esp_timer 任务里，只入队；输入任务在
// bsp_lvgl_lock() 内调用 app_ui_key()。电量读取走 I2C，也放在输入任务里
// （锁外读取，锁内更新界面），不阻塞 LVGL 渲染。
#include "app_ui.h"
#include "bsp_audio.h"
#include "idle_policy.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "key_guard.h"
#include "sfx.h"

#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "main";

#define INPUT_QUEUE_DEPTH 16
#define BATTERY_POLL_MS 5000
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
#define IDLE_TIMEOUT_MS 30000u      // 30 秒无操作自动息屏
#define DEEP_SLEEP_MS   150000u     // 最后一次操作后 150 秒（息屏后再 2 分钟）进入深度睡眠
#define RESUME_MAGIC    0x57504E31u // "WPN1"
#define BACKLIGHT_ON 100

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t event;
} input_event_t;

static QueueHandle_t s_input_queue;
static volatile bool s_input_ready;
static bool s_battery_ok;
static key_guard_t s_key_guard;
static idle_policy_t s_idle;        // 只在输入任务中访问

// 深睡期间保持在 RTC 内存：醒来后回到睡前的武器与页面（冷启动时 magic 不匹配，忽略）。
static RTC_DATA_ATTR uint32_t s_resume_magic;
static RTC_DATA_ATTR uint8_t s_resume_weapon;
static RTC_DATA_ATTR bool s_resume_range;
static uint32_t s_deep_retry_at;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void push_battery(void) {
    int soc = s_battery_ok ? bsp_battery_soc() : -1;
    if (bsp_lvgl_lock(200)) {
        app_ui_set_battery(soc);
        bsp_lvgl_unlock();
    }
}

static void screen_sleep(void) {
    if (bsp_lvgl_lock(500)) {
        app_ui_sleep();
        bsp_lvgl_unlock();
    }
    bsp_display_backlight(0);
    if (!sfx_suspend(500)) ESP_LOGW(TAG, "音频任务未及时停下");
    ESP_LOGI(TAG, "%u 秒无操作，息屏", (unsigned)(IDLE_TIMEOUT_MS / 1000));
}

static void screen_wake(void) {
    if (bsp_lvgl_lock(500)) {
        app_ui_wake();
        bsp_lvgl_unlock();
    }
    // 先让 LVGL 刷完一帧再开背光，避免亮屏瞬间看到旧画面
    vTaskDelay(pdMS_TO_TICKS(40));
    bsp_display_backlight(BACKLIGHT_ON);
    sfx_resume();
    ESP_LOGI(TAG, "按键唤醒，亮屏");
}

static void log_step(const char *step, esp_err_t err) {
    if (err != ESP_OK) ESP_LOGW(TAG, "深睡准备 %s 失败: %s（继续）", step, esp_err_to_name(err));
}

// 深度睡眠：电流降到微安级，任意键唤醒后应用重启并恢复睡前状态。
// 流程与基线 demo_low_power.c 中已验证的顺序一致。按键被按住时放弃本次入睡。
static void enter_deep_sleep(void) {
    int mv = bsp_button_read_mv();
    if (mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN) {
        ESP_LOGW(TAG, "按键被按住（%d mV），推迟深睡", mv);
        return;
    }
    if (!bsp_lvgl_lock(1000)) {
        ESP_LOGW(TAG, "拿不到 LVGL 锁，推迟深睡");
        return;
    }
    app_ui_get_state(&s_resume_weapon, &s_resume_range);
    s_resume_magic = RESUME_MAGIC;
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, "%u 秒无操作，进入深度睡眠（武器 %u，%s）", (unsigned)(DEEP_SLEEP_MS / 1000),
             s_resume_weapon, s_resume_range ? "靶道" : "军械库");

    // 先停下音频任务：之后 bsp_audio_* 只由本函数调用。
    if (!sfx_suspend(500)) ESP_LOGW(TAG, "音频任务未及时停下（继续深睡）");

    // 以下为终端步骤：按键交回后本次运行不能再用按键，失败只能重启。
    int level = 0;
    if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) {
        ESP_LOGE(TAG, "按键交回失败，重启");
        esp_restart();
    }
    // 三个键共用 GPIO0：任一键按下把该脚拉低。第一个参数是位掩码。
    log_step("GPIO wake", esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO,
                                                           ESP_GPIO_WAKEUP_GPIO_LOW));
    // CW2017 与 ES8311 共用 I2C：先电量计、再 codec，最后释放引脚。
    log_step("CW2017", bsp_battery_sleep());
    log_step("ES8311", bsp_audio_sleep());
    log_step("I2S pins", bsp_audio_prepare_deep_sleep());
    log_step("I2C pins", bsp_i2c_prepare_deep_sleep());
    // 持锁阻止 LVGL 在面板关闭后继续刷屏；之后不再释放（直接深睡）。
    if (!bsp_lvgl_lock(1000)) {
        ESP_LOGE(TAG, "深睡前无法停止刷屏，重启");
        esp_restart();
    }
    log_step("ST7789", bsp_display_prepare_deep_sleep());
    esp_deep_sleep_start();
    ESP_LOGE(TAG, "esp_deep_sleep_start 意外返回，重启");
    esp_restart();
}

static void input_task(void *arg) {
    (void)arg;
    TickType_t last_battery = xTaskGetTickCount();
    idle_init(&s_idle, IDLE_TIMEOUT_MS, now_ms());
    idle_set_deep(&s_idle, DEEP_SLEEP_MS);
    for (;;) {
        input_event_t in;
        uint32_t wait = idle_remaining_ms(&s_idle, now_ms());
        if (wait > BATTERY_POLL_MS) wait = BATTERY_POLL_MS;
        if (wait < 10) wait = 10;
        if (xQueueReceive(s_input_queue, &in, pdMS_TO_TICKS(wait)) == pdTRUE) {
            idle_action_t act = idle_on_key(&s_idle, in.btn, in.event == BSP_BTN_PRESS,
                                            in.event == BSP_BTN_RELEASE, now_ms());
            if (act == IDLE_WAKE) {
                screen_wake();
            } else if (act == IDLE_PASS) {
                if (bsp_lvgl_lock(500)) {
                    app_ui_key(in.btn, in.event);
                    bsp_lvgl_unlock();
                } else {
                    ESP_LOGW(TAG, "LVGL 锁超时，丢弃按键 %d/%d", in.btn, in.event);
                }
            }
        }
        if (idle_should_sleep(&s_idle, now_ms())) {
            screen_sleep();
        }
        if (idle_should_deep_sleep(&s_idle, now_ms()) &&
            (int32_t)(now_ms() - s_deep_retry_at) >= 0) {
            enter_deep_sleep();          // 成功则不返回；按键按住等情况推迟 2 秒再试
            s_deep_retry_at = now_ms() + 2000;
        }
        if (xTaskGetTickCount() - last_battery >= pdMS_TO_TICKS(BATTERY_POLL_MS)) {
            last_battery = xTaskGetTickCount();
            push_battery();
        }
    }
}

// 按键唤醒后那颗键可能仍按着：先挡住，直到松手（见 key_guard.h）。
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) return;
    if (!s_input_ready || !s_input_queue) return;
    const input_event_t in = { .btn = btn, .event = ev };
    (void)xQueueSend(s_input_queue, &in, 0);
}

void app_main(void) {
    ESP_LOGI(TAG, "FoloToy AI Passport 武器模拟器启动");
    if (esp_sleep_get_wakeup_causes() & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
    }

    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败，检查 SPI（MOSI=%d SCLK=%d CS=%d DC=%d BL=%d）",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    bsp_display_backlight(BACKLIGHT_ON);
    s_battery_ok = bsp_battery_init() == ESP_OK;
    // 开机先让 ES8311 休眠，只在有声音要播时由音频任务唤醒，空闲几秒后再休眠。
    bool audio_ok = bsp_audio_init() == ESP_OK;
    if (audio_ok) {
        esp_err_t ae = bsp_audio_sleep();
        if (ae != ESP_OK) ESP_LOGW(TAG, "ES8311 休眠失败: %s", esp_err_to_name(ae));
    } else {
        ESP_LOGW(TAG, "音频初始化失败，音效禁用，codec 保持上电默认状态");
    }
    sfx_init(audio_ok);                  // 读取保存的音量（NVS），界面要用，须在 app_ui_start() 前

    if (bsp_lvgl_lock(1000)) {
        app_ui_start();
        if (s_resume_magic == RESUME_MAGIC &&
            (esp_sleep_get_wakeup_causes() & (1u << ESP_SLEEP_WAKEUP_GPIO))) {
            app_ui_restore(s_resume_weapon, s_resume_range);
            ESP_LOGI(TAG, "从深睡唤醒，恢复武器 %u（%s）", s_resume_weapon,
                     s_resume_range ? "靶道" : "军械库");
        }
        s_resume_magic = 0;
        bsp_lvgl_unlock();
    }

    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(input_event_t));
    if (!s_input_queue ||
        xTaskCreate(input_task, "weapon_input", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "输入任务创建失败");
        return;
    }
    esp_err_t e = bsp_button_init(on_key, NULL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "按键初始化失败: %s", esp_err_to_name(e));
    } else if (s_key_guard.armed) {
        key_guard_sync_released(&s_key_guard, bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
    }
    push_battery();
    s_input_ready = true;
    ESP_LOGI(TAG, "就绪：按键=%s 电量计=%s", e == ESP_OK ? "OK" : "FAIL",
             s_battery_ok ? "OK" : "不可用");
}
