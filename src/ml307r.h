#ifndef ML307R_H
#define ML307R_H

#include "esp_err.h"
#include "driver/gpio.h"

// 串口引脚（已配置为 32 / 33）
#define TXD_PIN (GPIO_NUM_32)
#define RXD_PIN (GPIO_NUM_33)

// 【新增】根据官方手册，控制模组通断电的硬件使能引脚（示例接在 GPIO25，请根据您的实际电路修改）
#define EN_PIN  (GPIO_NUM_25)

#define RX_BUF_SIZE (2048)

esp_err_t ml307r_init(void);
esp_err_t ml307r_check_network(void);
esp_err_t ml307r_http_get_via_tcp(const char *host, int port, const char *path);
void ml307r_power_on(void);
void ml307r_power_off(void);

#endif // ML307R_H
