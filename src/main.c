#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "ml307r.h"

static const char *TAG = "APP_MAIN";

void app_main(void) {
  ESP_LOGI(TAG, "Initializing hardware...");
  if (ml307r_init() != ESP_OK) {
    ESP_LOGE(TAG, "Failed to init ML307R!");
    return;
  }

  const char *test_url = "http://httpbin.org";

  while(1) {
    // --- 10秒工作窗口开始 ---
    uint32_t start_tick = xTaskGetTickCount();

    // 1. 串口唤醒模组
    ml307r_wake_up_by_uart();

    // 2. 检查注网状态
    int retry = 0;
    while (ml307r_check_network() != ESP_OK && retry < 5) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      retry++;
    }

    // 3. 执行 HTTP 请求
    if (retry < 5) {
      ml307r_http_get(test_url);
    }

    // 维持 10 秒的总工作周期平衡
    uint32_t elapsed_ms = pdTICKS_TO_MS(xTaskGetTickCount() - start_tick);
    int32_t remaining_work_time = 10000 - elapsed_ms;
    if (remaining_work_time > 0) {
      vTaskDelay(pdMS_TO_TICKS(remaining_work_time));
    }
    // --- 10秒工作窗口结束 ---

    // --- 50秒休眠窗口开始 ---
    // 由于之前配置了 AT+CSCLK=1，此处的 50 秒内无任何串口通信，
    // ML307R 会自动进入内部慢速时钟休眠状态，将功耗降到最低。
    ESP_LOGI(TAG, "No UART traffic. ML307R enters auto-sleep for 50s...");
    vTaskDelay(pdMS_TO_TICKS(50000));
    // --- 50秒休眠窗口结束 ---
  }
}
