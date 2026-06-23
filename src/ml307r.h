#ifndef ML307R_H
#define ML307R_H

#include "esp_err.h"
#include "driver/gpio.h"

// 串口引脚切换至 32 和 33
#define TXD_PIN (GPIO_NUM_33)
#define RXD_PIN (GPIO_NUM_32)
#define RX_BUF_SIZE (2048)

esp_err_t ml307r_init(void);
esp_err_t ml307r_check_network(void);
esp_err_t ml307r_http_get(const char *url);

// 【已修正】通过串口活动直接管理功耗
void ml307r_wake_up_by_uart(void);

#endif // ML307R_H
