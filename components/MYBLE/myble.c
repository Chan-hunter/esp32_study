#include <string.h>                      /* strlen 等字符串函数 */
#include "myble.h"                       /* 本模块对外接口声明 */
#include "driver/gpio.h"                 /* GPIO 驱动，用于控制引脚电平 */
#include "esp_log.h"                     /* ESP 日志输出 */
#include "host/ble_hs.h"                 /* NimBLE 主机（Host）核心接口 */
#include "host/util/util.h"              /* NimBLE Host 工具函数 */
#include "nimble/nimble_port.h"          /* NimBLE 端口抽象层 */
#include "nimble/nimble_port_freertos.h" /* NimBLE 与 FreeRTOS 的适配接口 */
#include "services/gap/ble_svc_gap.h"    /* GAP 服务接口 */
#include "services/gatt/ble_svc_gatt.h"  /* GATT 服务接口 */
#include "ws2812_rgb_led.h"             /* WS2812 RGB LED 控制接口 */
#include "freertos/queue.h"             /* FreeRTOS 队列，异步处理灯效命令 */
#include "freertos/task.h"              /* FreeRTOS 任务，创建灯效处理任务 */

#define TAG "NimBLE-Demo"                /* 日志标签 */
#define DEVICE_NAME "ESP32S3-NimBLE"     /* BLE 广播设备名 */
static bool ble_adv_active = false ;     /* 广播是否处于活动状态标志，防止重复启动广播 */
static uint16_t rx_value_handler;        /* 写特征（0xFF01）的属性句柄，用于在回调中识别写入对象 */
static uint16_t tx_value_handler;        /* 读/通知特征（0xFF02）的属性句柄，用于在回调中识别读取对象 */

/* ========== RGB LED 控制命令定义 ========== */
/*
 * 手机通过 BLE 写特征（0xFF01）发送命令，第 0 字节为命令码：
 *   0x01  R   G   B                     设置 RGB 颜色（4 字节）
 *   0x02                                关灯（1 字节）
 *   0x03  R   G   B   count  iLo  iHi   闪烁（7 字节，interval 毫秒，小端 2 字节）
 *   0x04  R   G   B   dLo    dHi        呼吸灯（6 字节，duration 毫秒，小端 2 字节）
 *   0x05  dLo dHi  speed                彩虹（4 字节，duration 秒，小端 2 字节）
 */
typedef enum {
    LED_CMD_SET_COLOR = 0x01,            /* 设置 RGB 纯色 */
    LED_CMD_OFF       = 0x02,            /* 关灯 */
    LED_CMD_BLINK     = 0x03,            /* 闪烁 */
    LED_CMD_BREATHE   = 0x04,            /* 呼吸灯 */
    LED_CMD_RAINBOW   = 0x05,            /* 彩虹渐变 */
} led_cmd_type_t;

/* LED 命令结构体，通过队列传递给灯效任务 */
typedef struct {
    led_cmd_type_t cmd;                  /* 命令码 */
    led_color_t    color;                /* RGB 颜色 */
    int            param1;               /* 闪烁次数 / 彩虹持续秒数 */
    int            param2;               /* 闪烁间隔ms / 彩虹速度 */
    int            param3;               /* 呼吸周期ms */
} led_cmd_t;

static QueueHandle_t s_led_cmd_queue = NULL;  /* LED 命令队列 */

/**
 * @brief LED 灯效处理任务
 *
 * 从命令队列中取出命令并执行。灯效函数（闪烁/呼吸/彩虹）为阻塞操作，
 * 放在独立任务中执行，避免阻塞 NimBLE 主机任务。
 * @param arg 任务参数（未使用）
 */
static void led_effect_task(void *arg)
{
    led_cmd_t cmd;
    while (1) {
        /* 阻塞等待队列中的命令 */
        xQueueReceive(s_led_cmd_queue, &cmd, portMAX_DELAY);

        switch (cmd.cmd) {
            case LED_CMD_SET_COLOR:                  /* 设置纯色 */
                ws2812_rgb_led_set_color(cmd.color);
                break;
            case LED_CMD_OFF:                        /* 关灯 */
                ws2812_rgb_led_off();
                break;
            case LED_CMD_BLINK:                      /* 闪烁 */
                ws2812_rgb_led_effect_blink(cmd.color, cmd.param1, cmd.param2);
                break;
            case LED_CMD_BREATHE:                    /* 呼吸灯 */
                ws2812_rgb_led_effect_breathe(cmd.color, cmd.param3);
                break;
            case LED_CMD_RAINBOW:                    /* 彩虹渐变 */
                ws2812_rgb_led_effect_rainbow(cmd.param1, cmd.param2);
                break;
            default:
                break;
        }
    }
}

/**
 * @brief GATT 访问事件回调
 *
 * 当手机对特征值进行读/写操作时由协议栈调用。
 * - 写 0xFF01：解析 RGB 控制命令（设置颜色/关灯/闪烁/呼吸/彩虹），放入队列异步执行；
 * - 读 0xFF02：返回字符串 "HELLO" 给手机。
 *
 * @param conn_handle 连接句柄
 * @param attr_handle 被访问的属性句柄
 * @param ctxt        GATT 访问上下文（含操作类型与数据）
 * @param arg         用户自定义参数（未使用）
 * @return 0 表示成功
 */
static int gatt_event_handler(uint16_t conn_handle, uint16_t attr_handle,
                               struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if(ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR)    /* 判断是否为写特征操作 */
    {
        /* 写操作：判断是否为接收特征的属性句柄 */
        if(attr_handle == rx_value_handler)          /* 当前属性句柄是否为 0xFF01 写特征 */
        {
            uint8_t *data = ctxt->om->om_data;       /* 获取写入数据指针 */
            uint16_t len  = OS_MBUF_PKTLEN(ctxt->om);/* 获取写入数据总长度 */

            if (len < 1) return 0;                   /* 数据为空则忽略 */

            led_cmd_t cmd = {0};
            cmd.cmd = (led_cmd_type_t)data[0];       /* 第 0 字节为命令码 */

            switch (cmd.cmd) {
                case LED_CMD_SET_COLOR:              /* [0x01, R, G, B] */
                    if (len >= 4) {
                        cmd.color = (led_color_t){ data[1], data[2], data[3] };
                        xQueueSend(s_led_cmd_queue, &cmd, 0);
                        ESP_LOGI(TAG, "颜色 R=%d G=%d B=%d", data[1], data[2], data[3]);
                    }
                    break;
                case LED_CMD_OFF:                    /* [0x02] */
                    xQueueSend(s_led_cmd_queue, &cmd, 0);
                    ESP_LOGI(TAG, "关灯");
                    break;
                case LED_CMD_BLINK:                  /* [0x03, R, G, B, count, iLo, iHi] */
                    if (len >= 7) {
                        cmd.color  = (led_color_t){ data[1], data[2], data[3] };
                        cmd.param1 = data[4];                         /* 闪烁次数 */
                        cmd.param2 = data[5] | (data[6] << 8);       /* 间隔ms（小端） */
                        xQueueSend(s_led_cmd_queue, &cmd, 0);
                        ESP_LOGI(TAG, "闪烁 R=%d G=%d B=%d 次=%d 间隔=%dms",
                                 data[1], data[2], data[3], cmd.param1, cmd.param2);
                    }
                    break;
                case LED_CMD_BREATHE:                /* [0x04, R, G, B, dLo, dHi] */
                    if (len >= 6) {
                        cmd.color  = (led_color_t){ data[1], data[2], data[3] };
                        cmd.param3 = data[4] | (data[5] << 8);       /* 周期ms（小端） */
                        xQueueSend(s_led_cmd_queue, &cmd, 0);
                        ESP_LOGI(TAG, "呼吸灯 R=%d G=%d B=%d 周期=%dms",
                                 data[1], data[2], data[3], cmd.param3);
                    }
                    break;
                case LED_CMD_RAINBOW:                /* [0x05, dLo, dHi, speed] */
                    if (len >= 4) {
                        cmd.param1 = data[1] | (data[2] << 8);       /* 持续秒数（小端） */
                        cmd.param2 = data[3];                         /* 速度 */
                        xQueueSend(s_led_cmd_queue, &cmd, 0);
                        ESP_LOGI(TAG, "彩虹 持续=%ds 速度=%d", cmd.param1, cmd.param2);
                    }
                    break;
                default:
                    ESP_LOGW(TAG, "未知命令: 0x%02X", data[0]);
                    break;
            }
        }
    }
    else if(ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) /* 判断是否为读特征操作 */
    {
        /* 读操作：判断是否为发送特征的属性句柄，返回固定字符串 */
        if(attr_handle == tx_value_handler)          /* 当前属性句柄是否为 0xFF02 读特征 */
        {
            const char *value = "HELLO";             /* 待返回给手机的字符串数据 */
            os_mbuf_append(ctxt->om, value, strlen(value)); /* 将字符串追加到响应 mbuf 中发送给手机 */
        }
    }
    return 0;                                        /* 返回 0 表示处理成功 */
}

/**
 * @brief GAP 事件回调
 *
 * 处理 BLE 连接相关事件：
 * - 连接成功：停止广播；
 * - 连接失败 / 断开连接：重新启动广播，等待下一次连接。
 *
 * @param event GAP 事件结构体指针
 * @param arg   用户自定义参数（未使用）
 * @return 0 表示成功
 */
static int gap_event_handler(struct ble_gap_event *event, void *arg) /* 回调函数定义：GAP 事件与用户参数 */
{
    if(event->type == BLE_GAP_EVENT_CONNECT)        /* 判断是否为连接事件 */
    {
        if(event->connect.status == 0 )             /* 连接状态为 0 表示连接成功 */
        {
            ESP_LOGI(TAG,"设备已连接");              /* 打印设备已连接日志 */
            ble_adv_active = false;     /* 连接成功后广播已停止 */
        }
        else                                        /* 连接失败 */
        {
            ESP_LOGI(TAG,"连接失败，重新广播");      /* 打印连接失败日志 */
            if(!ble_adv_active)                     /* 若当前未在广播则重新启动 */
            {
                start_advertising();                 /* 重新启动广播 */
            }
        }
    }
    else if(event->type == BLE_GAP_EVENT_DISCONNECT) /* 判断是否为断开连接事件 */
    {
        ESP_LOGI(TAG,"设备断开连接");                /* 打印设备断开连接日志 */
        if(!ble_adv_active)                         /* 若当前未在广播则重新启动 */
        {
            start_advertising();        /* 断开后自动恢复广播 */
        }
    }
    return 0;                                        /* 返回 0 表示处理成功 */
}

/**
 * @brief GATT 服务/特征定义表
 *
 * 定义一个主服务（UUID 0x00FF），包含两个特征：
 *   - 0xFF01：写特征，手机向 ESP32-S3 发送控制数据；
 *   - 0xFF02：读+通知特征，ESP32-S3 向手机上报数据。
 * 末尾以 { 0 } 结尾表示表结束。
 */
static const struct ble_gatt_svc_def gatt_svcs[] = { /* GATT 服务定义数组 */
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,           /* 服务类型：主服务 */
        .uuid = BLE_UUID16_DECLARE(0x00FF),          /* 服务 UUID：0x00FF */
        .characteristics = (struct ble_gatt_chr_def[]) /* 该服务下的特征定义数组 */
        {
            //ESP32S3接收手机数据
            {
                .uuid = BLE_UUID16_DECLARE(0xFF01),  /* 特征 UUID：0xFF01 */
                .access_cb = gatt_event_handler,     /* 读写访问回调函数 */
                .flags = BLE_GATT_CHR_F_WRITE,       /* 特征属性：可写 */
                .val_handle = &rx_value_handler,     /* 保存该特征属性句柄，供回调识别 */
                .arg = NULL,                         /* 用户参数：无 */
            },
            //ESP32S3向手机发送数据
            {
                .uuid = BLE_UUID16_DECLARE(0xFF02),  /* 特征 UUID：0xFF02 */
                .access_cb = gatt_event_handler,     /* 读写访问回调函数 */
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, /* 特征属性：可读 + 可通知 */
                .val_handle = &tx_value_handler,     /* 保存该特征属性句柄，供回调识别 */
                .arg = NULL,                         /* 用户参数：无 */
            },
            { 0 }                                    /* 特征数组结束标志 */
        }
    },
    { 0 }                                            /* 服务数组结束标志 */
};

/**
 * @brief 启动 BLE 广播
 *
 * 设置广播数据（设备名、标志、发射功率）并启动可连接广播，
 * 广播间隔为 200~500ms。启动成功后置位广播活动标志。
 */
void start_advertising(void)                         /* 广播启动函数定义 */
{
    /* 配置广播数据字段 */
    struct ble_hs_adv_fields fields = {0};           /* 广播数据字段结构体，清零初始化 */
    fields.name = (uint8_t *)DEVICE_NAME;            /* 广播中携带的设备名 */
    fields.name_len = strlen(DEVICE_NAME);           /* 设备名长度 */
    fields.name_is_complete = 1;                                    /* 完整设备名 */
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP; /* 通用可发现 + 不支持 BR/EDR */
    fields.tx_pwr_lvl_is_present = 1;                /* 广播中包含发射功率字段 */
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;               /* 自动填充发射功率 */
    int rc = ble_gap_adv_set_fields(&fields);        /* 将广播字段设置到协议栈，返回状态码 */
    if(rc != 0)                                      /* 设置失败 */
    {
        ESP_LOGE(TAG,"广播内容设置失败");            /* 打印错误日志 */
        return;                                      /* 设置失败直接返回，不启动广播 */
    }

    /* 配置广播参数：可连接 + 通用发现模式，间隔 200~500ms */
    struct ble_gap_adv_params adv_params = {         /* 广播参数结构体 */
        .conn_mode = BLE_GAP_CONN_MODE_UND,                        /* 可连接的非定向广播 */
        .disc_mode = BLE_GAP_DISC_MODE_GEN,                        /* 通用发现模式 */
        .itvl_min = BLE_GAP_ADV_ITVL_MS(200),       /* 最小广播间隔 200ms */
        .itvl_max = BLE_GAP_ADV_ITVL_MS(500),       /* 最大广播间隔 500ms */
    };
    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL,BLE_HS_FOREVER,&adv_params,gap_event_handler, NULL); /* 启动广播：本机公共地址、无对端、永久、回调 */
    if(rc != 0)                                      /* 启动失败 */
    {
        ESP_LOGE(TAG,"广播启动失败");                /* 打印错误日志 */
    }
    else                                             /* 启动成功 */
    {
        ESP_LOGI(TAG,"广播已启动，等待连接...");     /* 打印启动成功日志 */
        ble_adv_active = true;     /* 标记广播已启动 */
    }
}

/**
 * @brief 协议栈同步完成回调
 *
 * 当 NimBLE 主机与控制器完成同步后调用，此时即可开始广播。
 */
static void on_sync(void)                            /* 协议栈同步回调函数定义 */
{
    ESP_LOGI(TAG,"设备初始化完毕");                  /* 打印初始化完成日志 */
    start_advertising();                             /* 同步完成后启动广播 */
}

/**
 * @brief NimBLE 主机任务函数
 *
 * 该任务由 nimble_port_freertos_init 创建，运行 NimBLE 主机事件循环，
 * 正常情况下不会返回。
 * @param arg 任务参数（未使用）
 */
void host_task( void * arg)                          /* NimBLE 主机任务函数定义 */
{
    nimble_port_run();                               /* 运行 NimBLE 主机事件循环，正常不返回 */
}

/**
 * @brief 初始化 NimBLE BLE 协议栈
 *
 * 执行流程：
 *   1. 初始化 NimBLE 端口与 GAP/GATT 服务；
 *   2. 设置设备名，注册自定义 GATT 服务表；
 *   3. 注册主机同步回调（同步后自动开始广播）；
 *   4. 创建并启动 NimBLE 主机任务。
 */
void ble_init(void)                                  /* BLE 初始化函数定义 */
{
    nimble_port_init();                 /* 初始化 NimBLE 端口 */
    ble_svc_gap_init();                 /* 初始化 GAP 服务 */
    ble_svc_gatt_init();                /* 初始化 GATT 服务 */
    ble_svc_gap_device_name_set(DEVICE_NAME);   /* 设置设备名 */
    ble_gatts_count_cfg(gatt_svcs);     /* 统计服务所需的属性数量 */
    ble_gatts_add_svcs(gatt_svcs);      /* 注册自定义 GATT 服务表 */

    ble_hs_cfg.sync_cb = on_sync;       /* 注册协议栈同步回调，同步后自动广播 */

    /* 创建 LED 命令队列（容量 8 条）并启动灯效处理任务 */
    s_led_cmd_queue = xQueueCreate(8, sizeof(led_cmd_t));
    xTaskCreate(led_effect_task, "led_effect", 4096, NULL, 5, NULL);

    nimble_port_freertos_init(host_task);   /* 在 FreeRTOS 上启动 NimBLE 主机任务 */
}
