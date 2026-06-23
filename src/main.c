#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "ml307r.h"

static const char *TAG = "APP_MAIN";

void app_main(void) {
  ESP_LOGI(TAG, "Initializing hardware...");

  // 初始化串口及引脚配置
  if (ml307r_init() != ESP_OK) {
    ESP_LOGE(TAG, "Failed to communicate with ML307R-DL. Check EN pin or UART lines.");
  }

  // 测试解析的目标 HTTP 节点 (以 httpbin.org 的标准测试 API 为例)
  const char *host = "44.205.101.90"; // httpbin.org 的标准公网 IP，产品线建议直接解析好IP或直接用域名
  int port = 80;
  const char *path = "/get?device=esp32_ml307r_dl";

  while(1) {
    // --- 10秒工作窗口开始 ---
    uint32_t start_tick = xTaskGetTickCount();

    // 1. 硬件上电
    ml307r_power_on();

    // 2. 等待注网成功 (ML307R-DL 搜网非常迅速，NET 灯慢闪即代表成功)
    ESP_LOGI(TAG, "Waiting for network registration (AT+CEREG?)...");
    int retry = 0;
    while (ml307r_check_network() != ESP_OK && retry < 8) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      retry++;
    }

    // 3. 执行网络请求并串口打印 Payload
    if (retry < 8) {
      ml307r_http_get_via_tcp(host, port, path);
    } else {
      ESP_LOGE(TAG, "Network registration timeout, check antenna!");
    }

    // 维持 10 秒的总工作窗口对齐
    uint32_t elapsed_ms = pdTICKS_TO_MS(xTaskGetTickCount() - start_tick);
    int32_t remaining_work_time = 10000 - elapsed_ms;
    if (remaining_work_time > 0) {
      vTaskDelay(pdMS_TO_TICKS(remaining_work_time));
    }
    // --- 10秒工作窗口结束 ---

    // --- 50秒低功耗窗口开始 ---
    // 4. 直接拉低 EN 彻底断电，此时 4G 模组进入 9μA 极致省电模式
    ml307r_power_off();
    ESP_LOGI(TAG, "ML307R-DL powered off perfectly. Sleeping for 50s...");
    vTaskDelay(pdMS_TO_TICKS(50000));
    // --- 50秒低功耗窗口结束 ---
  }
}
