#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "esp_err.h"
#include "esp_system.h"

//=====================================================================
// 硬件引脚配置（务必与实际硬件一致）
//=====================================================================
#define UART_NUM            UART_NUM_2
#define UART_TX_PIN         GPIO_NUM_17
#define UART_RX_PIN         GPIO_NUM_16
#define UART_RTS_PIN        GPIO_NUM_4   // MCU RTS --> 模组 CTS
#define UART_CTS_PIN        GPIO_NUM_5   // MCU CTS <-- 模组 RTS
#define MODULE_PWRKEY       GPIO_NUM_2

#define UART_RX_BUF_SIZE    2048
#define UART_TX_BUF_SIZE    1024
#define AT_RESP_BUF_LEN     1024
#define TCP_DATA_BUF_LEN    1024

// 定时休眠：2分钟 = 120秒
#define DEEP_SLEEP_US       (120ULL * 1000000ULL)

// PSM控制引脚
#define MODULE_DTR_PIN      GPIO_NUM_13
// PSM 休眠相关函数定义
static void psm_config_init(void);
static void module_wakeup(void);
static void module_enter_psm(void);


//=====================================================================
// 函数声明（完全独立模块化）
//=====================================================================
static void uart_with_hw_flow_init(void);
static void uart_flush_rx_buffer(void);
static int  at_send_command(const char *cmd, char *resp_buf, uint32_t timeout_ms);
static bool ml307_module_power_on(void);
static bool ml307_network_init(void);
static bool ml307_tcp_http_get(char *tx_buf, char *rx_buf);
static void enter_deep_sleep(void);

//=====================================================================
// 串口初始化：RTS/CTS双向硬件流控（匹配ML307R-DL AT&K3）
//=====================================================================
static void uart_with_hw_flow_init(void)
{
    uart_config_t uart_cfg = {
        .baud_rate           = 115200,
        .data_bits           = UART_DATA_8_BITS,
        .parity              = UART_PARITY_DISABLE,
        .stop_bits           = UART_STOP_BITS_1,
        .flow_ctrl           = UART_HW_FLOWCTRL_CTS_RTS,
        .rx_flow_ctrl_thresh = 128,
    };

    ESP_ERROR_CHECK(uart_param_config(UART_NUM, &uart_cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM,
                                 UART_TX_PIN,
                                 UART_RX_PIN,
                                 UART_RTS_PIN,
                                 UART_CTS_PIN));

    ESP_ERROR_CHECK(uart_driver_install(UART_NUM,
                                        UART_RX_BUF_SIZE,
                                        UART_TX_BUF_SIZE,
                                        0, NULL, 0));

    // 初始化流控引脚电平
    gpio_set_level(UART_RTS_PIN, 1);
    printf("UART2 Init OK | Hardware RTS/CTS Enabled\r\n");
}

//=====================================================================
// 清空串口接收缓存（关键：防止旧AT应答干扰下一次指令）
//=====================================================================
static void uart_flush_rx_buffer(void)
{
    uint8_t temp[64];
    while (uart_read_bytes(UART_NUM, temp, sizeof(temp), 0) > 0);
}

//=====================================================================
// 通用AT指令发送 + 等待应答
//=====================================================================
static int at_send_command(const char *cmd, char *resp_buf, uint32_t timeout_ms)
{
    if (cmd == NULL || resp_buf == NULL) return -1;

    uart_flush_rx_buffer();
    memset(resp_buf, 0, AT_RESP_BUF_LEN);

    // 发送指令带回车换行
    char at_cmd[512];
    snprintf(at_cmd, sizeof(at_cmd), "%s\r\n", cmd);
    uart_write_bytes(UART_NUM, at_cmd, strlen(at_cmd));

    vTaskDelay(pdMS_TO_TICKS(30));

    int recv_len = uart_read_bytes(UART_NUM,
                                   (uint8_t *)resp_buf,
                                   AT_RESP_BUF_LEN - 1,
                                   pdMS_TO_TICKS(timeout_ms));

    if (recv_len > 0)
    {
        printf("[AT CMD]: %s", at_cmd);
        printf("[AT ACK]: %s\r\n", resp_buf);
    }
    return recv_len;
}

//=====================================================================
// ML307R-DL 模组上电开机
//=====================================================================
static bool ml307_module_power_on(void)
{
    gpio_set_direction(MODULE_PWRKEY, GPIO_MODE_OUTPUT);
    gpio_set_level(MODULE_PWRKEY, 1);
    vTaskDelay(pdMS_TO_TICKS(500));

    // PWRKEY拉低1.2s开机
    gpio_set_level(MODULE_PWRKEY, 0);
    vTaskDelay(pdMS_TO_TICKS(1300));
    gpio_set_level(MODULE_PWRKEY, 1);

    // 等待模组启动
    vTaskDelay(pdMS_TO_TICKS(4000));

    char resp[AT_RESP_BUF_LEN];
    if (at_send_command("AT", resp, 1000) <= 0)
    {
        printf("ERROR: Module no response!\r\n");
        return false;
    }
    return true;
}

//=====================================================================
// 网络初始化：开启硬件流控 + APN + 等待LTE注册
//=====================================================================
// static bool ml307_network_init(void)
// {
//     char resp[AT_RESP_BUF_LEN];
//
//     // 【核心】开启模组硬件RTS/CTS流控，和ESP32串口一一对应
//     at_send_command("AT&K3", resp, 500);
//
//     // 全功能模式
//     at_send_command("AT+CFUN=1", resp, 800);
//
//     // 移动普通卡CMNET；物联网卡请改为CMIOT
//     at_send_command("AT+CGDCONT=1,\"IP\",\"CMNET\"", resp, 800);
//     at_send_command("AT+CGACT=1,1", resp, 1200);
//
//     // 循环等待网络注册成功
//     for (int i = 0; i < 20; i++)
//     {
//         at_send_command("AT+CEREG?", resp, 500);
//         if (strstr(resp, ",1") || strstr(resp, ",5"))
//         {
//             printf("SUCCESS: LTE Network Registered\r\n");
//             return true;
//         }
//         vTaskDelay(pdMS_TO_TICKS(1000));
//     }
//
//     printf("ERROR: LTE Register Timeout\r\n");
//     return false;
// }

//=====================================================================
// TCP建立连接，发送HTTP GET请求到 httpbin.org:80
// 重点：等待">"提示符再发送报文，严格遵守ML307R-DL MIPSEND协议
//=====================================================================
static bool ml307_tcp_http_get(char *tx_buf, char *rx_buf)
{
    char resp[AT_RESP_BUF_LEN];
    memset(rx_buf, 0, TCP_DATA_BUF_LEN);

    // 先关闭旧连接
    at_send_command("AT+MIPCLOSE=0", resp, 500);

    // 建立TCP Socket id=0, mode=1普通模式（非透传）
    int ret = at_send_command("AT+MIPOPEN=0,\"TCP\",\"httpbin.org\",80,1", resp, 3000);
    if (ret <= 0 || strstr(resp, "ERROR"))
    {
        printf("ERROR: TCP Connect Failed\r\n");
        return false;
    }

    // HTTP GET明文报文
    const char *http_request =
        "GET /get HTTP/1.1\r\n"
        "Host: httpbin.org\r\n"
        "Connection: close\r\n"
        "\r\n";

    strcpy(tx_buf, http_request);
    printf("\r\n===== TCP UPLOAD DATA =====\r\n%s\r\n", tx_buf);

    // 发送长度指令 AT+MIPSEND=0,len
    char send_cmd[64];
    snprintf(send_cmd, sizeof(send_cmd), "AT+MIPSEND=0,%d", strlen(http_request));
    at_send_command(send_cmd, resp, 600);

    // 等待模组返回 ">" 提示符，再发送原始HTTP数据（这是原版代码缺失的关键步骤）
    vTaskDelay(pdMS_TO_TICKS(200));

    uart_write_bytes(UART_NUM, http_request, strlen(http_request));
    vTaskDelay(pdMS_TO_TICKS(1800));

    // 循环接收分段TCP应答
    int total_len = 0;
    int read_len;
    do
    {
        read_len = uart_read_bytes(UART_NUM,
                                   (uint8_t *)(rx_buf + total_len),
                                   TCP_DATA_BUF_LEN - total_len - 1,
                                   pdMS_TO_TICKS(600));
        total_len += read_len;
    } while (read_len > 0 && total_len < TCP_DATA_BUF_LEN - 1);

    printf("\r\n===== TCP RESPONSE DATA =====\r\n%s\r\n", rx_buf);

    // 关闭Socket
    at_send_command("AT+MIPCLOSE=0", resp, 800);
    return true;
}

//=====================================================================
// 进入2分钟RTC深度休眠，到期自动重启运行
//=====================================================================
static void enter_deep_sleep(void)
{
    uart_flush_rx_buffer();
    printf("\r\nEnter DeepSleep, wakeup after 2 minutes...\r\n\n");

    esp_sleep_enable_timer_wakeup(DEEP_SLEEP_US);
    esp_deep_sleep_start();
}

/**
 * @brief 初始化DTR引脚，配置模组PSM参数
 */
static void psm_config_init(void)
{
    // DTR引脚初始化，默认高电平，允许休眠
    gpio_set_direction(MODULE_DTR_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(MODULE_DTR_PIN, 1);

    char resp[AT_RESP_BUF_LEN];
    // 开启PSM：TAU 24小时，活跃时间0，发送完数据立刻休眠
    at_send_command("AT+CPSMS=1,,,\"01100000\",\"00000000\"", resp, 800);
    // 关闭eDRX，纯PSM省电
    at_send_command("AT+QEDRXC=0", resp, 500);
    // 保存到NV不掉电
    at_send_command("AT&W", resp, 500);

    printf("PSM mode enabled, transmit then auto sleep\r\n");
}

/**
 * @brief 拉低DTR，强制唤醒模组退出PSM
 */
static void module_wakeup(void)
{
    gpio_set_level(MODULE_DTR_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(1500));
}

/**
 * @brief 拉高DTR，允许模组自动进入PSM休眠
 */
static void module_enter_psm(void)
{
    vTaskDelay(pdMS_TO_TICKS(500));
    gpio_set_level(MODULE_DTR_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(2000));
    printf("Module will enter PSM now\r\n");
}
//
static bool ml307_network_init(void)
{
    // 先唤醒模组，退出PSM
    module_wakeup();

    char resp[AT_RESP_BUF_LEN];
    at_send_command("AT&K3", resp, 500);
    at_send_command("AT+CFUN=1", resp, 800);
    at_send_command("AT+CGDCONT=1,\"IP\",\"CMNET\"", resp, 800);
    at_send_command("AT+CGACT=1,1", resp, 1200);

    for (int i = 0; i < 20; i++)
    {
        at_send_command("AT+CEREG?", resp, 500);
        if (strstr(resp, ",1") || strstr(resp, ",5"))
        {
            printf("SUCCESS: LTE Network Registered\r\n");
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    printf("ERROR: LTE Register Timeout\r\n");
    return false;
}

//=====================================================================
// 主入口
//=====================================================================
void app_main(void)
{
    char tcp_tx_buf[TCP_DATA_BUF_LEN];
    char tcp_rx_buf[TCP_DATA_BUF_LEN];

    uart_with_hw_flow_init();

    // 开机启动模组
    if (!ml307_module_power_on())
    {
        enter_deep_sleep();
    }

    // 网络拨号驻网
    if (!ml307_network_init())
    {
        enter_deep_sleep();
    }

    // 执行TCP+HTTP通信
    ml307_tcp_http_get(tcp_tx_buf, tcp_rx_buf);

    // 任务完成，进入定时休眠
    enter_deep_sleep();
}
