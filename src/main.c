#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "ml307r.h"

static const char *TAG = "APP_MAIN";
#define WORK_WINDOW_MS     10000U
#define SLEEP_WINDOW_MS    50000U

void app_main(void)
{
  ESP_LOGI(TAG, "ESP32 + ML307R-DL 4G HTTP Period Task Start");
  esp_err_t init_ret = ml307r_init();
  if (init_ret != ESP_OK) {
    ESP_LOGE(TAG, "ML307 hardware init failed");
  }

  // httpbin.org 公网IP，规避DNS异常
  const char *host = "44.205.101.90";
  int port = 80;
  const char *path = "/get?device=esp32_ml307r_dl";

  while (1) {
    uint32_t start_tick = xTaskGetTickCount();
    ml307r_power_on();

    ESP_LOGI(TAG, "Waiting for network register...");
    int retry = 0;
    bool net_ok = false;
    while (retry < NET_REG_MAX_RETRY) {
      if (ml307r_check_network() == ESP_OK) {
        net_ok = true;
        break;
      }
      retry++;
      vTaskDelay(pdMS_TO_TICKS(1000));
    }

    if (net_ok) {
      ESP_LOGI(TAG, "Network registered success, start HTTP GET");
      ml307r_http_get_via_tcp(host, port, path);
    } else {
      ESP_LOGE(TAG, "Network register timeout, check SIM card or antenna");
    }

    // 补齐固定10秒工作窗口
    uint32_t elapsed_ms = pdTICKS_TO_MS(xTaskGetTickCount() - start_tick);
    int32_t remain = WORK_WINDOW_MS - elapsed_ms;
    if (remain > 0) {
      vTaskDelay(pdMS_TO_TICKS(remain));
    }

    ml307r_power_off();
    ESP_LOGI(TAG, "Module power off, sleep %d ms", SLEEP_WINDOW_MS);
    vTaskDelay(pdMS_TO_TICKS(SLEEP_WINDOW_MS));
  }
}
