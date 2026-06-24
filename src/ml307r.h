#ifndef ML307R_H
#define ML307R_H

#include "esp_err.h"
#include "driver/gpio.h"

//==================== 硬件引脚配置 ====================
#define TXD_PIN         GPIO_NUM_32    // ESP32 UART2 TX -> ML307 RX
#define RXD_PIN         GPIO_NUM_33    // ESP32 UART2 RX -> ML307 TX
#define EN_PIN          GPIO_NUM_25     // 模组电源使能脚

//==================== 通信参数配置 ====================
#define ML307_UART_BAUD 115200
#define RX_BUF_SIZE     2048
#define UART_NUM        UART_NUM_2      // 改用UART2避开下载串口冲突

//==================== 网络APN配置（按需修改运营商） ====================
#define APN_STR         "CMNET"         // 移动:CMNET 联通:UNINET 电信:CTNET

//==================== 超时、重试宏 ====================
#define AT_DEFAULT_TIMEOUT_MS   1000
#define MODULE_POWER_ON_DELAY_MS 3500U
#define MAX_AT_RETRY_COUNT      5
#define NET_REG_MAX_RETRY       8

esp_err_t ml307r_init(void);
esp_err_t ml307r_check_network(void);
esp_err_t ml307r_http_get_via_tcp(const char *host, int port, const char *path);
void ml307r_power_on(void);
void ml307r_power_off(void);

#endif // ML307R_H
