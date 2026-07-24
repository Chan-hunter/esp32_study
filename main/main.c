/**
 * @file main.c
 * @brief ESP32-S3 NimBLE BLE 工程主程序入口
 *
 * 该工程基于 ESP-IDF 框架，使用 NimBLE 协议栈实现 BLE 从机功能，
 * 可通过手机端 APP 对 ESP32-S3 的 GPIO 进行读写控制（如点灯）。
 */

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "led.h"
#include "nvs_flash.h"
#include "myble.h"
#include "ws2812_rgb_led.h"

/**
 * @brief 应用程序主入口（ESP-IDF 启动后自动调用）
 *
 * 初始化顺序：
 *   1. NVS Flash：NimBLE 协议栈依赖 NVS 存储配对/绑定等信息；
 *   2. LED：配置用于演示控制的 GPIO 引脚；
 *   3. BLE：初始化 NimBLE 协议栈并启动广播，等待手机连接。
 */
void app_main(void)
{
    nvs_flash_init();   /* 初始化 NVS Flash（NimBLE 依赖） */
    led_init();         /* 初始化 LED 相关 GPIO */
    ble_init();         /* 初始化并启动 NimBLE BLE 协议栈 */

    ws2812_rgb_led_init();   /* 初始化 WS2812 RGB LED（GPIO48） */
}
