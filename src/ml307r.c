#include "ml307r.h"
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ML307R";
#define UART_NUM (UART_NUM_1)

static uint8_t g_rx_temp_buf[RX_BUF_SIZE];

static esp_err_t send_at_cmd(const char *cmd, const char *expected_resp, uint32_t timeout_ms, char *out_buf, size_t out_len) {
    uart_flush_input(UART_NUM);
    uart_write_bytes(UART_NUM, cmd, strlen(cmd));
    uart_write_bytes(UART_NUM, "\r\n", 2);
    ESP_LOGD(TAG, "Sent: %s", cmd);

    int total_len = 0;
    uint32_t elapsed = 0;
    const uint32_t delay_step = 50;

    memset(g_rx_temp_buf, 0, RX_BUF_SIZE);

    while (elapsed < timeout_ms) {
        int len = uart_read_bytes(UART_NUM, g_rx_temp_buf + total_len, RX_BUF_SIZE - total_len - 1, pdMS_TO_TICKS(delay_step));
        if (len > 0) {
            total_len += len;
            g_rx_temp_buf[total_len] = '\0';

            if (strstr((char *)g_rx_temp_buf, expected_resp) != NULL) {
                if (out_buf && out_len > 0) {
                    strncpy(out_buf, (char *)g_rx_temp_buf, out_len - 1);
                    out_buf[out_len - 1] = '\0';
                }
                return ESP_OK;
            }
            if (strstr((char *)g_rx_temp_buf, "ERROR") != NULL) {
                return ESP_FAIL;
            }
        }
        elapsed += delay_step;
    }

    ESP_LOGE(TAG, "Timeout waiting for: %s", expected_resp);
    return ESP_ERR_TIMEOUT;
}

// 【已修正】通过向串口发送空数据/握手包，强行唤醒处于 Sleep 状态的 ML307R
void ml307r_wake_up_by_uart(void) {
    ESP_LOGI(TAG, "Waking up ML307R via UART pin toggle...");

    // 连续发送两次换行和AT，利用 RXD 引脚的下降沿中断唤醒模组基带
    uart_write_bytes(UART_NUM, "\r\n\r\n", 4);
    vTaskDelay(pdMS_TO_TICKS(50));

    // 尝试发送同步 AT 指令直到模组应答 OK
    for (int i = 0; i < 3; i++) {
        if (send_at_cmd("AT", "OK", 300, NULL, 0) == ESP_OK) {
            ESP_LOGI(TAG, "ML307R is awake and responsive.");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGW(TAG, "ML307R wake up retry needed.");
}

esp_err_t ml307r_init(void) {
    const uart_config_t uart_config = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    if (uart_driver_install(UART_NUM, RX_BUF_SIZE * 2, 0, 0, NULL, 0) != ESP_OK) return ESP_FAIL;
    if (uart_param_config(UART_NUM, &uart_config) != ESP_OK) return ESP_FAIL;
    if (uart_set_pin(UART_NUM, TXD_PIN, RXD_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) return ESP_FAIL;

    // 初始同步
    for (int i = 0; i < 5; i++) {
        if (send_at_cmd("AT", "OK", 500, NULL, 0) == ESP_OK) {
            send_at_cmd("ATE0", "OK", 500, NULL, 0);

            // 开启自动休眠模式（无串口数据后，模组会自动进入低功耗状态）
            send_at_cmd("AT+CSCLK=1", "OK", 1000, NULL, 0);
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return ESP_FAIL;
}

esp_err_t ml307r_check_network(void) {
    if (send_at_cmd("AT+CPIN?", "+CPIN: READY", 1000, NULL, 0) != ESP_OK) return ESP_FAIL;
    if (send_at_cmd("AT+CGREG?", "+CGREG: 0,1", 1000, NULL, 0) != ESP_OK &&
        send_at_cmd("AT+CGREG?", "+CGREG: 0,5", 1000, NULL, 0) != ESP_OK) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t ml307r_http_get(const char *url) {
    char cmd[512];
    char *resp_buf = malloc(RX_BUF_SIZE);
    if (!resp_buf) return ESP_ERR_NO_MEM;

    esp_err_t ret = ESP_FAIL;

    send_at_cmd("AT+HTTPTERM", "OK", 500, NULL, 0);
    if (send_at_cmd("AT+HTTPINIT", "OK", 1000, NULL, 0) != ESP_OK) goto cleanup;

    snprintf(cmd, sizeof(cmd), "AT+HTTPPARA=\"URL\",\"%s\"", url);
    if (send_at_cmd(cmd, "OK", 1000, NULL, 0) != ESP_OK) goto cleanup;

    ESP_LOGI(TAG, "Executing HTTP GET...");
    if (send_at_cmd("AT+HTTPACTION=0", "+HTTPACTION: 0,200", 15000, resp_buf, RX_BUF_SIZE) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP GET Action failed");
        goto cleanup;
    }

    ESP_LOGI(TAG, "--- HTTP PAYLOAD START ---");
    if (send_at_cmd("AT+HTTPREAD", "OK", 5000, resp_buf, RX_BUF_SIZE) == ESP_OK) {
        printf("%s\n", resp_buf);
        ret = ESP_OK;
    }
    ESP_LOGI(TAG, "--- HTTP PAYLOAD END ---");

cleanup:
    send_at_cmd("AT+HTTPTERM", "OK", 1000, NULL, 0);
    free(resp_buf);
    return ret;
}
