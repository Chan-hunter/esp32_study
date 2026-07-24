/**
 * @file ws2812_rgb_led.c
 * @brief WS2812 RGB LED 控制实现
 *
 * 基于 ESP-IDF RMT 外设驱动 WS2812 地址化 LED
 * 适用于 ESP32-S3-DevKitC（GPIO48）
 *
 * 使用 ESP-IDF v5.x 标准 RMT 编码器接口（bytes encoder + copy encoder），
 * 兼容 v5.1.2 及以上版本。
 */

#include "ws2812_rgb_led.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/rmt_tx.h"
#include "esp_check.h"

static const char *TAG = "led_ctrl";

/* ========== WS2812 时序定义 ========== */

/** T0H = 0.3us, T0L = 0.9us */
static const rmt_symbol_word_t ws2812_zero = {
    .level0 = 1,
    .duration0 = 0.3 * LED_RMT_RESOLUTION / 1000000,
    .level1 = 0,
    .duration1 = 0.9 * LED_RMT_RESOLUTION / 1000000,
};

/** T1H = 0.9us, T1L = 0.3us */
static const rmt_symbol_word_t ws2812_one = {
    .level0 = 1,
    .duration0 = 0.9 * LED_RMT_RESOLUTION / 1000000,
    .level1 = 0,
    .duration1 = 0.3 * LED_RMT_RESOLUTION / 1000000,
};

/** Reset = 50us（低电平），拆成两段各 25us */
static const rmt_symbol_word_t ws2812_reset = {
    .level0 = 0,
    .duration0 = LED_RMT_RESOLUTION / 1000000 * 50 / 2,
    .level1 = 0,
    .duration1 = LED_RMT_RESOLUTION / 1000000 * 50 / 2,
};

/* ========== 自定义 RMT 编码器（bytes + reset 组合） ========== */

/**
 * 自定义编码器结构体，封装：
 *   - bytes_encoder：将字节数据按 WS2812 bit 编码
 *   - copy_encoder：  发送 reset 信号
 */
typedef struct {
    rmt_encoder_t base;              /**< 编码器基类 */
    rmt_encoder_t *bytes_encoder;    /**< 字节编码器 */
    rmt_encoder_t *copy_encoder;     /**< 复制编码器（用于 reset） */
    rmt_symbol_word_t reset_code;    /**< reset 符号 */
} ws2812_encoder_t;

/**
 * 编码函数：先编码数据字节，再追加 reset 信号
 */
static size_t ws2812_encode(rmt_encoder_t *encoder, rmt_channel_handle_t channel,
                            const void *primary_data, size_t data_size,
                            rmt_encode_state_t *ret_state)
{
    ws2812_encoder_t *self = __containerof(encoder, ws2812_encoder_t, base);
    rmt_encode_state_t session_state = 0;
    rmt_encode_state_t state = 0;
    size_t encoded_symbols = 0;

    /* 第一步：编码数据字节 */
    encoded_symbols += self->bytes_encoder->encode(
        self->bytes_encoder, channel, primary_data, data_size, &session_state);

    /* 数据编码完成后，发送 reset 信号 */
    if (session_state & RMT_ENCODING_COMPLETE) {
        rmt_symbol_word_t reset = self->reset_code;
        encoded_symbols += self->copy_encoder->encode(
            self->copy_encoder, channel, &reset, sizeof(reset), &state);
    }

    /* 合并状态 */
    *ret_state = 0;
    if (state & RMT_ENCODING_COMPLETE) {
        *ret_state |= RMT_ENCODING_COMPLETE;
    }
    if (session_state & RMT_ENCODING_MEM_FULL) {
        *ret_state |= RMT_ENCODING_MEM_FULL;
    }

    return encoded_symbols;
}

/**
 * 删除编码器：释放内部子编码器
 */
static esp_err_t ws2812_del(rmt_encoder_t *encoder)
{
    ws2812_encoder_t *self = __containerof(encoder, ws2812_encoder_t, base);
    rmt_del_encoder(self->bytes_encoder);
    rmt_del_encoder(self->copy_encoder);
    free(self);
    return ESP_OK;
}

/**
 * 重置编码器：重置内部子编码器
 */
static esp_err_t ws2812_encoder_reset(rmt_encoder_t *encoder)
{
    ws2812_encoder_t *self = __containerof(encoder, ws2812_encoder_t, base);
    rmt_encoder_reset(self->bytes_encoder);
    rmt_encoder_reset(self->copy_encoder);
    return ESP_OK;
}

/**
 * 创建 WS2812 自定义编码器
 */
static rmt_encoder_handle_t ws2812_create_encoder(void)
{
    ws2812_encoder_t *encoder = calloc(1, sizeof(ws2812_encoder_t));
    if (!encoder) {
        return NULL;
    }

    encoder->base.encode = ws2812_encode;
    encoder->base.del = ws2812_del;
    encoder->base.reset = ws2812_encoder_reset;

    /* 配置字节编码器：bit0 = ws2812_zero, bit1 = ws2812_one, MSB 先发 */
    rmt_bytes_encoder_config_t bytes_cfg = {
        .bit0 = ws2812_zero,
        .bit1 = ws2812_one,
        .flags.msb_first = 1,
    };
    rmt_new_bytes_encoder(&bytes_cfg, &encoder->bytes_encoder);

    /* 配置复制编码器（用于 reset 信号） */
    rmt_copy_encoder_config_t copy_cfg = {};
    rmt_new_copy_encoder(&copy_cfg, &encoder->copy_encoder);

    encoder->reset_code = ws2812_reset;

    return &encoder->base;
}

/* ========== 模块内部状态 ========== */

static rmt_channel_handle_t s_led_channel = NULL;
static rmt_encoder_handle_t  s_led_encoder = NULL;
static rmt_transmit_config_t s_tx_config = {
    .loop_count = 0,  /* 不循环 */
};

/* ========== API 实现 ========== */

esp_err_t ws2812_rgb_led_init(void)
{
    ESP_LOGI(TAG, "Initializing LED control (GPIO%d, WS2812)", LED_GPIO_NUM);

    /* 创建 RMT TX 通道 */
    rmt_tx_channel_config_t tx_chan_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = LED_GPIO_NUM,
        .mem_block_symbols = 64,
        .resolution_hz = LED_RMT_RESOLUTION,
        .trans_queue_depth = 4,
    };
    ESP_ERROR_CHECK(rmt_new_tx_channel(&tx_chan_config, &s_led_channel));

    /* 创建自定义 WS2812 编码器 */
    s_led_encoder = ws2812_create_encoder();
    if (s_led_encoder == NULL) {
        ESP_LOGE(TAG, "Failed to create WS2812 encoder");
        return ESP_ERR_NO_MEM;
    }

    /* 启用 RMT 通道 */
    ESP_ERROR_CHECK(rmt_enable(s_led_channel));

    /* 初始化为关闭状态 */
    ws2812_rgb_led_off();

    ESP_LOGI(TAG, "LED control initialized successfully");
    return ESP_OK;
}

esp_err_t ws2812_rgb_led_deinit(void)
{
    if (s_led_encoder) {
        rmt_del_encoder(s_led_encoder);
        s_led_encoder = NULL;
    }
    if (s_led_channel) {
        rmt_disable(s_led_channel);
        s_led_channel = NULL;
    }
    return ESP_OK;
}

void ws2812_rgb_led_set_color(led_color_t color)
{
    /* WS2812 数据顺序：GRB */
    uint8_t pixels[3] = { color.g, color.r, color.b };
    rmt_transmit(s_led_channel, s_led_encoder, pixels, sizeof(pixels), &s_tx_config);
    rmt_tx_wait_all_done(s_led_channel, portMAX_DELAY);
}

void ws2812_rgb_led_set_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    ws2812_rgb_led_set_color((led_color_t){ r, g, b });
}

void ws2812_rgb_led_off(void)
{
    ws2812_rgb_led_set_color(LED_COLOR_BLACK);
}

led_color_t ws2812_rgb_led_hsv_to_rgb(uint16_t h, uint8_t s, uint8_t v)
{
    led_color_t rgb = { 0, 0, 0 };
    h %= 360;

    uint32_t rgb_max = v * 2.55f;
    uint32_t rgb_min = rgb_max * (100 - s) / 100.0f;
    uint32_t i = h / 60;
    uint32_t diff = h % 60;
    uint32_t rgb_adj = (rgb_max - rgb_min) * diff / 60;

    switch (i) {
    case 0:
        rgb.r = rgb_max;
        rgb.g = rgb_min + rgb_adj;
        rgb.b = rgb_min;
        break;
    case 1:
        rgb.r = rgb_max - rgb_adj;
        rgb.g = rgb_max;
        rgb.b = rgb_min;
        break;
    case 2:
        rgb.r = rgb_min;
        rgb.g = rgb_max;
        rgb.b = rgb_min + rgb_adj;
        break;
    case 3:
        rgb.r = rgb_min;
        rgb.g = rgb_max - rgb_adj;
        rgb.b = rgb_max;
        break;
    case 4:
        rgb.r = rgb_min + rgb_adj;
        rgb.g = rgb_min;
        rgb.b = rgb_max;
        break;
    default:
        rgb.r = rgb_max;
        rgb.g = rgb_min;
        rgb.b = rgb_max - rgb_adj;
        break;
    }

    return rgb;
}

/* ========== 灯效实现 ========== */

void ws2812_rgb_led_effect_blink(led_color_t color, int count, int interval_ms)
{
    for (int i = 0; i < count; i++) {
        ws2812_rgb_led_set_color(color);
        vTaskDelay(pdMS_TO_TICKS(interval_ms));
        ws2812_rgb_led_off();
        vTaskDelay(pdMS_TO_TICKS(interval_ms));
    }
}

void ws2812_rgb_led_effect_breathe(led_color_t color, int duration_ms)
{
    const int steps = 80;
    int step_ms = duration_ms / (steps * 2);
    if (step_ms < 5) step_ms = 5;

    /* 渐亮 */
    for (int i = 0; i <= steps; i++) {
        float brightness = (float)i / steps;
        ws2812_rgb_led_set_rgb(
            (uint8_t)(color.r * brightness),
            (uint8_t)(color.g * brightness),
            (uint8_t)(color.b * brightness)
        );
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }

    /* 渐暗 */
    for (int i = steps; i >= 0; i--) {
        float brightness = (float)i / steps;
        ws2812_rgb_led_set_rgb(
            (uint8_t)(color.r * brightness),
            (uint8_t)(color.g * brightness),
            (uint8_t)(color.b * brightness)
        );
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }
}

void ws2812_rgb_led_effect_rainbow(int duration_s, uint8_t speed)
{
    uint16_t hue = 0;
    int steps = duration_s * 20;  /* 每步 50ms */
    for (int i = 0; i < steps; i++) {
        led_color_t color = ws2812_rgb_led_hsv_to_rgb(hue, 100, 100);
        ws2812_rgb_led_set_color(color);
        hue = (hue + speed) % 360;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    ws2812_rgb_led_off();
}

void ws2812_rgb_led_effect_fade(led_color_t from, led_color_t to, int duration_ms)
{
    const int steps = 60;
    int step_ms = duration_ms / steps;
    if (step_ms < 5) step_ms = 5;

    for (int i = 0; i <= steps; i++) {
        float t = (float)i / steps;
        ws2812_rgb_led_set_rgb(
            (uint8_t)(from.r + (to.r - from.r) * t),
            (uint8_t)(from.g + (to.g - from.g) * t),
            (uint8_t)(from.b + (to.b - from.b) * t)
        );
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }
}
