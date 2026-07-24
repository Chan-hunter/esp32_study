/**
 * @file led_control.h
 * @brief WS2812 RGB LED 控制模块
 * 
 * 适用于 ESP32-S3-DevKitC（板载 WS2812 LED，GPIO48）
 * 基于 RMT 外设驱动，支持多种灯效
 */
#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ========== 配置宏 ========== */

/** WS2812 LED 连接的 GPIO 引脚（DevKitC 默认 GPIO48） */
#define LED_GPIO_NUM        48

/** RMT 分辨率：10MHz，1 tick = 0.1us */
#define LED_RMT_RESOLUTION  10000000

/** LED 数量（DevKitC 板载 1 颗） */
#define LED_COUNT           1

/* ========== 颜色结构体 ========== */

typedef struct {
    uint8_t r;  ///< 红色 (0-255)
    uint8_t g;  ///< 绿色 (0-255)
    uint8_t b;  ///< 蓝色 (0-255)
} led_color_t;

/* ========== 预定义颜色 ========== */

#define LED_COLOR_BLACK   ((led_color_t){0,   0,   0})
#define LED_COLOR_RED     ((led_color_t){255, 0,   0})
#define LED_COLOR_GREEN   ((led_color_t){0,   255, 0})
#define LED_COLOR_BLUE    ((led_color_t){0,   0,   255})
#define LED_COLOR_WHITE   ((led_color_t){255, 255, 255})
#define LED_COLOR_YELLOW  ((led_color_t){255, 255, 0})
#define LED_COLOR_CYAN    ((led_color_t){0,   255, 255})
#define LED_COLOR_MAGENTA ((led_color_t){255, 0,   255})
#define LED_COLOR_ORANGE  ((led_color_t){255, 80,  0})
#define LED_COLOR_PURPLE  ((led_color_t){128, 0,   128})

/* ========== API 函数 ========== */

/**
 * @brief 初始化 LED 控制模块
 * @return ESP_OK 成功，其他值表示失败
 */
esp_err_t ws2812_rgb_led_init(void);

/**
 * @brief 反初始化，释放资源
 * @return ESP_OK 成功
 */
esp_err_t ws2812_rgb_led_deinit(void);

/**
 * @brief 设置 LED 显示纯色
 * @param color RGB 颜色值
 */
void ws2812_rgb_led_set_color(led_color_t color);

/**
 * @brief 通过 RGB 值设置颜色
 * @param r 红色 (0-255)
 * @param g 绿色 (0-255)
 * @param b 蓝色 (0-255)
 */
void ws2812_rgb_led_set_rgb(uint8_t r, uint8_t g, uint8_t b);

/**
 * @brief 关闭 LED（黑色）
 */
void ws2812_rgb_led_off(void);

/**
 * @brief HSV 转换为 RGB
 * @param h 色相 (0-359)
 * @param s 饱和度 (0-100)
 * @param v 明度 (0-100)
 * @return led_color_t RGB 颜色
 */
led_color_t ws2812_rgb_led_hsv_to_rgb(uint16_t h, uint8_t s, uint8_t v);

/* ========== 灯效函数 ========== */

/**
 * @brief 闪烁效果
 * @param color 闪烁颜色
 * @param count 闪烁次数
 * @param interval_ms 亮灭间隔（毫秒）
 */
void ws2812_rgb_led_effect_blink(led_color_t color, int count, int interval_ms);

/**
 * @brief 呼吸灯效果
 * @param color 呼吸颜色
 * @param duration_ms 一个完整呼吸周期（毫秒）
 */
void ws2812_rgb_led_effect_breathe(led_color_t color, int duration_ms);

/**
 * @brief 彩虹渐变效果
 * @param duration_s 持续时间（秒）
 * @param speed 色相变化速度（每步增加的度数，建议 1-10）
 */
void ws2812_rgb_led_effect_rainbow(int duration_s, uint8_t speed);

/**
 * @brief 颜色渐变效果
 * @param from 起始颜色
 * @param to 目标颜色
 * @param duration_ms 渐变持续时间（毫秒）
 */
void ws2812_rgb_led_effect_fade(led_color_t from, led_color_t to, int duration_ms);

#ifdef __cplusplus
}
#endif
