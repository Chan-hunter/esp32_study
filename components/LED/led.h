/**
 * @file led.h
 * @brief LED（GPIO）驱动头文件
 *
 * 声明 LED 初始化与 GPIO 电平翻转接口，供 main 及 BLE 模块调用。
 */
#ifndef __LED_H_
#define __LED_H_

#include "driver/gpio.h"

/**
 * @brief 初始化 LED 相关 GPIO 引脚
 *        配置 GPIO38/39/41/42 为输入输出模式，并默认输出高电平（灯灭）。
 */
void led_init(void);

/**
 * @brief 翻转指定 GPIO 引脚的电平状态
 * @param gpio_num 目标 GPIO 引脚号
 */
void gpio_toggle(gpio_num_t gpio_num);
#endif
