#include "ml307r.h"
#include <stdio.h>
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

// 【新增】硬通电控制：拉高通电
void ml307r_power_on(void) {
    ESP_LOGI(TAG, "Powering ON ML307R-DL (EN Pin HIGH)...");
    gpio_set_level(EN_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(2000)); // 官方写默认自动开机，给 2 秒启动时间
}

// 【新增】硬断电控制：拉低彻底断电（关机电流仅9μA，比任何休眠都省电！）
void ml307r_power_off(void) {
    ESP_LOGI(TAG, "Powering OFF ML307R-DL (EN Pin LOW)...");
    gpio_set_level(EN_PIN, 0);
}

esp_err_t ml307r_init(void) {
    // 初始化 EN 引脚
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << EN_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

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

    ml307r_power_on();

    // 握手同步
    for (int i = 0; i < 5; i++) {
        if (send_at_cmd("AT", "OK", 800, NULL, 0) == ESP_OK) {
            send_at_cmd("ATE0", "OK", 500, NULL, 0);
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return ESP_FAIL;
}

esp_err_t ml307r_check_network(void) {
    // 【修正】根据手册，改为专用的 AT+CEREG? 指令，检查 0,1 或 0,5
    if (send_at_cmd("AT+CEREG?", "+CEREG: 0,1", 1000, NULL, 0) != ESP_OK &&
        send_at_cmd("AT+CEREG?", "+CEREG: 0,5", 1000, NULL, 0) != ESP_OK) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

// 【重构】使用官方指定的 TCP 指令集模拟 HTTP GET，规避固件不匹配风险
esp_err_t ml307r_http_get_via_tcp(const char *host, int port, const char *path) {
    char cmd[256];
    char http_req[512];
    char *resp_buf = malloc(RX_BUF_SIZE);
    if (!resp_buf) return ESP_ERR_NO_MEM;

    esp_err_t ret = ESP_FAIL;

    // 1. 关闭之前可能残存的 Socket 0
    send_at_cmd("AT+MIPCLOSE=0", "OK", 500, NULL, 0);

    // 2. 建立 TCP 连接 (使用手册推荐的命令格式：AT+MIPOPEN=id,"TCP","ip/host",port)
    snprintf(cmd, sizeof(cmd), "AT+MIPOPEN=0,\"TCP\",\"%s\",%d", host, port);
    ESP_LOGI(TAG, "Connecting to server...");
    if (send_at_cmd(cmd, "OK", 10000, NULL, 0) != ESP_OK) goto cleanup;

    // 3. 构造标准的 HTTP 报文
    snprintf(http_req, sizeof(http_req),
             "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32\r\nConnection: close\r\n\r\n",
             path, host);

    // 4. 发送数据准备指令 (AT+MIPSEND=id,长度)
    int req_len = strlen(http_req);
    snprintf(cmd, sizeof(cmd), "AT+MIPSEND=0,%d", req_len);

    // 模组收到该指令后会返回发送提示符 "> "
    if (send_at_cmd(cmd, ">", 2000, NULL, 0) == ESP_OK) {
        // 5. 写入真实的 HTTP 请求内容
        ESP_LOGI(TAG, "Sending HTTP request headers...");
        // 官方指令接收到数据包后，会主动上报网络接收提示
        if (send_at_cmd(http_req, "MIPURC:", 8000, resp_buf, RX_BUF_SIZE) == ESP_OK) {
            ESP_LOGI(TAG, "--- HTTP RESPONSE PAYLOAD START ---");
            // 直接将网络回包透传输出到串口
            printf("%s\n", resp_buf);
            ESP_LOGI(TAG, "--- HTTP RESPONSE PAYLOAD END ---");
            ret = ESP_OK;
        }
    }

cleanup:
    send_at_cmd("AT+MIPCLOSE=0", "OK", 1000, NULL, 0);
    free(resp_buf);
    return ret;
}
