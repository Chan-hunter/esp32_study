# ESP32-S3 手机 BLE 控制 RGB LED 使用说明

> 基于现有 NimBLE BLE 协议栈 + WS2812 RMT 驱动，通过手机 BLE 调试 APP 发送命令控制板载 RGB LED 的颜色与灯效。

---

## 一、功能概述

本项目在 ESP32-S3-DevKitC 上实现了手机蓝牙控制 WS2812 RGB LED 的完整链路：

- **BLE 通信**：NimBLE 协议栈，自定义 GATT 服务（UUID `0x00FF`），写特征 `0xFF01` 接收手机命令
- **RGB 驱动**：基于 RMT 外设驱动 WS2812（GPIO48），支持纯色、闪烁、呼吸、彩虹等灯效
- **异步处理**：BLE 回调解析命令后通过 FreeRTOS 队列投递给独立灯效任务，避免阻塞协议栈

支持的控制功能：

| 功能 | 命令码 | 说明 |
|------|--------|------|
| 设置颜色 | `0x01` | 指定 RGB 值显示纯色 |
| 关灯 | `0x02` | 熄灭 LED |
| 闪烁 | `0x03` | 指定颜色、次数、间隔闪烁 |
| 呼吸灯 | `0x04` | 指定颜色和周期的呼吸效果 |
| 彩虹渐变 | `0x05` | 自动循环色相变化 |

---

## 二、系统架构

### 数据流

```
手机 APP ──BLE写──▶ 写特征 0xFF01 ──▶ GATT 回调 ──队列──▶ LED 灯效任务 ──▶ WS2812 (GPIO48)
                     (NimBLE)        (解析命令)   xQueueSend  (异步执行)      (RMT 驱动)
```

### 模块组成

| 模块 | 文件 | 职责 |
|------|------|------|
| 主程序 | `main/main.c` | 初始化 NVS、LED、WS2812、BLE |
| BLE 协议栈 | `components/MYBLE/myble.c` | NimBLE 初始化、GATT 服务、命令解析 |
| WS2812 驱动 | `components/WS2812_RGB_LED/ws2812_rgb_led.c` | RMT 编码器、颜色设置、灯效函数 |
| LED GPIO | `components/LED/led.c` | GPIO38/39/41/42 控制（保留） |

### 初始化顺序

```c
// main.c
void app_main(void)
{
    nvs_flash_init();          // 1. NVS Flash（NimBLE 依赖）
    led_init();                // 2. GPIO LED 初始化
    ws2812_rgb_led_init();     // 3. WS2812 RGB LED 初始化（GPIO48）
    ble_init();                // 4. BLE 初始化 + 创建命令队列 + 启动灯效任务
}
```

---

## 三、BLE 命令协议

手机通过向写特征 `0xFF01` 发送字节流控制 LED。第 0 字节固定为命令码，后续字节为参数。

### 3.1 命令格式总表

| 命令码 | 功能 | 数据格式 | 字节数 | 示例（Hex） |
|--------|------|----------|--------|-------------|
| `0x01` | 设置颜色 | `01 R G B` | 4 | `01 FF 00 00` |
| `0x02` | 关灯 | `02` | 1 | `02` |
| `0x03` | 闪烁 | `03 R G B count iLo iHi` | 7 | `03 FF 00 00 05 E8 03` |
| `0x04` | 呼吸灯 | `04 R G B dLo dHi` | 6 | `04 00 00 FF 88 13` |
| `0x05` | 彩虹 | `05 dLo dHi speed` | 4 | `05 0A 00 05` |

> **注意**：多字节参数（interval / duration）采用**小端序**（Little-Endian），低位字节在前。

### 3.2 参数说明

- **R / G / B**：红绿蓝分量，范围 `0x00`-`0xFF`（0-255）
- **count**：闪烁次数，1 字节（1-255）
- **iLo / iHi**：闪烁间隔毫秒数，2 字节小端序。例如 `E8 03` = `0x03E8` = 1000ms
- **dLo / dHi**：呼吸灯周期毫秒数，2 字节小端序。例如 `88 13` = `0x1388` = 5000ms
- **speed**：彩虹色相变化速度，1 字节，建议值 1-10（值越大变色越快）

### 3.3 常用颜色值

| 颜色 | R | G | B | Hex |
|------|---|---|---|-----|
| 红 | 255 | 0 | 0 | `FF 00 00` |
| 绿 | 0 | 255 | 0 | `00 FF 00` |
| 蓝 | 0 | 0 | 255 | `00 00 FF` |
| 白 | 255 | 255 | 255 | `FF FF FF` |
| 黄 | 255 | 255 | 0 | `FF FF 00` |
| 青 | 0 | 255 | 255 | `00 FF FF` |
| 紫 | 255 | 0 | 255 | `FF 00 FF` |
| 橙 | 255 | 80 | 0 | `FF 50 00` |

### 3.4 完整命令示例

```
设置纯红色       →  01 FF 00 00
设置白色         →  01 FF FF FF
关灯             →  02
红色闪烁3次间隔1秒 →  03 FF 00 00 03 E8 03
绿色闪烁5次间隔500ms → 03 00 FF 00 05 F4 01
蓝色呼吸周期5秒  →  04 00 00 FF 88 13
紫色呼吸周期3秒  →  04 FF 00 FF B8 0B
彩虹持续10秒速度5 →  05 0A 00 05
彩虹持续30秒速度3 →  05 1E 00 03
```

---

## 四、异步处理机制

### 设计原因

灯效函数（闪烁、呼吸、彩虹）内部调用 `vTaskDelay()` 进行阻塞延时。如果在 BLE GATT 回调中直接调用，会阻塞 NimBLE 主机任务，导致 BLE 协议栈无响应甚至断连。

### 实现方式

采用 **FreeRTOS 队列 + 独立任务** 的生产者-消费者模型：

```
GATT 回调（生产者）               LED 灯效任务（消费者）
     │                                    │
     │ 解析命令字节                         │ xQueueReceive(阻塞等待)
     │                                    │
     ▼                                    ▼
 led_cmd_t cmd  ──── xQueueSend ────▶  取出 cmd
     │                                    │
     │ 立即返回，不阻塞                     │ switch(cmd.cmd)
     ▼                                    │   执行对应灯效函数（可阻塞）
   返回 0                                  ▼
                                       等待下一条命令
```

### 关键代码

```c
// 命令结构体
typedef struct {
    led_cmd_type_t cmd;    // 命令码
    led_color_t    color;  // RGB 颜色
    int            param1; // 闪烁次数 / 彩虹持续秒数
    int            param2; // 闪烁间隔ms / 彩虹速度
    int            param3; // 呼吸周期ms
} led_cmd_t;

// 队列创建（在 ble_init 中）
s_led_cmd_queue = xQueueCreate(8, sizeof(led_cmd_t));
xTaskCreate(led_effect_task, "led_effect", 4096, NULL, 5, NULL);

// GATT 回调中投递命令
xQueueSend(s_led_cmd_queue, &cmd, 0);

// 灯效任务中取出并执行
xQueueReceive(s_led_cmd_queue, &cmd, portMAX_DELAY);
switch (cmd.cmd) {
    case LED_CMD_SET_COLOR: ws2812_rgb_led_set_color(cmd.color); break;
    case LED_CMD_OFF:       ws2812_rgb_led_off(); break;
    case LED_CMD_BLINK:     ws2812_rgb_led_effect_blink(cmd.color, cmd.param1, cmd.param2); break;
    case LED_CMD_BREATHE:   ws2812_rgb_led_effect_breathe(cmd.color, cmd.param3); break;
    case LED_CMD_RAINBOW:   ws2812_rgb_led_effect_rainbow(cmd.param1, cmd.param2); break;
}
```

---

## 五、手机端操作指南

### 5.1 推荐 APP

| 平台 | APP 名称 | 获取方式 |
|------|----------|----------|
| Android | **nRF Connect for Mobile** | Google Play 搜索 "nRF Connect" |
| iOS | **nRF Connect for Mobile** | App Store 搜索 "nRF Connect" |
| Android | **BLE 调试助手** | 国内应用商店搜索 |
| iOS | **LightBlue** | App Store 搜索 "LightBlue" |

以下以 **nRF Connect** 为例说明操作步骤。

### 5.2 连接设备

1. 确认 ESP32-S3 已烧录固件并上电，串口监视器显示 `广播已启动，等待连接...`
2. 打开 nRF Connect，点击 **Scanner** 标签页
3. 点击 **SCAN** 开始扫描
4. 在设备列表中找到 **`ESP32S3-NimBLE`**
5. 点击 **CONNECT** 连接设备

### 5.3 发送命令

1. 连接成功后，在服务列表中找到 **`0x00FF`** 服务
2. 展开该服务，找到 **`0xFF01`** 特征（标注 WRITE）
3. 点击该特征右侧的 **↑（上传/写入）** 图标
4. 在弹出框中选择数据格式为 **Hexadecimal (Hex)**
5. 输入命令字节，例如：`01 FF 00 00`
6. 点击 **SEND** / **WRITE** 发送

### 5.4 验证读取

1. 找到 **`0xFF02`** 特征（标注 READ + NOTIFY）
2. 点击右侧 **↓（读取）** 图标
3. 应返回字符串 `HELLO`

---

## 六、烧录与调试

### 6.1 烧录命令

```powershell
# 设置 ESP-IDF v5.1.2 环境后执行
idf.py -p COM17 flash monitor
```

> COM17 为开发板串口号，请根据实际连接情况修改。

### 6.2 串口日志说明

烧录后通过 `idf.py monitor` 查看实时日志：

```
I (312) NimBLE-Demo: 设备初始化完毕
I (315) NimBLE-Demo: 广播已启动，等待连接...
I (5200) NimBLE-Demo: 设备已连接
I (5800) led_ctrl: 颜色 R=255 G=0 B=0        ← 收到 01 FF 00 00
I (6200) led_ctrl: 关灯                        ← 收到 02
I (7000) led_ctrl: 闪烁 R=255 G=0 B=0 次=3 间隔=1000ms
I (8500) led_ctrl: 呼吸灯 R=0 G=0 B=255 周期=5000ms
I (9200) led_ctrl: 彩虹 持续=10s 速度=5
```

### 6.3 常见问题

| 问题 | 原因 | 解决方案 |
|------|------|----------|
| 手机扫描不到设备 | 设备未上电或未烧录 | 检查供电，确认串口有广播日志 |
| 连接后发命令无反应 | 写错特征或格式错误 | 确认写入 `0xFF01`，格式选 Hex |
| 命令字节长度不足 | 数据被忽略 | 按协议表补足字节数 |
| 呼吸/彩虹中途停止 | 期间收到新命令 | 新命令会打断当前灯效 |
| BLE 断连 | 距离过远或信号干扰 | 靠近设备，设备会自动重新广播 |

---

## 七、开发环境

| 项目 | 配置 |
|------|------|
| ESP-IDF 版本 | v5.1.2 |
| 目标芯片 | ESP32-S3 |
| BLE 协议栈 | NimBLE |
| WS2812 引脚 | GPIO48 |
| RMT 分辨率 | 10MHz（0.1us/tick） |
| LED 数量 | 1（板载） |
| 串口端口 | COM17 |
| 烧录方式 | UART |

---

## 八、文件清单

```
d:\esp32_study\
├── main\
│   ├── main.c                          ← 主程序（初始化各模块）
│   └── CMakeLists.txt
├── components\
│   ├── MYBLE\
│   │   ├── myble.c                     ← BLE 协议栈 + 命令解析 + 灯效任务
│   │   └── myble.h
│   ├── WS2812_RGB_LED\
│   │   ├── ws2812_rgb_led.c            ← WS2812 RMT 驱动 + 灯效函数
│   │   └── ws2812_rgb_led.h
│   ├── LED\
│   │   ├── led.c                       ← GPIO LED 驱动（保留）
│   │   └── led.h
│   └── CMakeLists.txt
├── CMakeLists.txt
├── BLE_RGB_LED_使用说明.md              ← 本文档
└── README.md
```
