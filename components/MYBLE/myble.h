/**
 * @file myble.h
 * @brief NimBLE BLE 协议栈驱动头文件
 *
 * 声明 BLE 初始化与广播启动接口，供 main 调用。
 * 提供一个自定义 GATT 服务（UUID 0x00FF），含：
 *   - 0xFF01 写特征：手机 -> ESP32-S3，控制 GPIO 输出；
 *   - 0xFF02 读/通知特征：ESP32-S3 -> 手机，上报数据。
 */
#ifndef __MYBLE_H_
#define __MYBLE_H_

/**
 * @brief 启动 BLE 广播
 * @note  在协议栈同步完成或断开连接时由内部回调自动调用，也可手动调用。
 */
void start_advertising(void);

/**
 * @brief 初始化 NimBLE 协议栈并启动主机任务
 *        完成后会触发同步回调，进而自动开始广播。
 */
void ble_init(void);

#endif
