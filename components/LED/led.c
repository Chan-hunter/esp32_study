#include "led.h"
#include "driver/gpio.h"

/**
 * @brief 初始化 LED 相关 GPIO 引脚
 *
 * 配置 GPIO38/39/41/42 为输入输出模式，内部上拉、无中断，
 * 初始化完成后将四个引脚置为高电平（对应 LED 熄灭状态）。
 */
void led_init(void)
{
    esp_err_t err ;
    gpio_config_t gpio_cfg = {
        .intr_type = GPIO_INTR_DISABLE,                            /* 不使用 GPIO 中断 */
        .mode = GPIO_MODE_INPUT_OUTPUT,                            /* 输入输出模式 */
        .pin_bit_mask = (1ull << GPIO_NUM_38)|(1ull << GPIO_NUM_39)|(1ull << GPIO_NUM_41)|(1ull << GPIO_NUM_42), /* 使能 GPIO38/39/41/42 */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,                     /* 禁用下拉 */
        .pull_up_en = GPIO_PULLUP_ENABLE,                          /* 使能内部上拉 */
    };
    err =  gpio_config(&gpio_cfg);
    if(err != ESP_OK)
    {
        printf("gpio init error!\r\n");
    }
    /* 默认拉高四个引脚，使 LED 处于熄灭状态（低电平点亮） */
    gpio_set_level(GPIO_NUM_38,1);
    gpio_set_level(GPIO_NUM_39,1);
    gpio_set_level(GPIO_NUM_41,1);
    gpio_set_level(GPIO_NUM_42,1);
}

/**
 * @brief 翻转指定 GPIO 引脚的电平状态
 * @param gpio_num 目标 GPIO 引脚号
 * @note  读取当前电平后取反输出，实现电平翻转功能。
 */
void gpio_toggle(gpio_num_t gpio_num)
{
    if( gpio_get_level(gpio_num) == 0 )
    {
        gpio_set_level(gpio_num,1);
    }
    else
    {
        gpio_set_level(gpio_num,0);
    }
}
