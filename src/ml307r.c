#include "ml307r.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ML307R";
static uint8_t g_rx_temp_buf[RX_BUF_SIZE];

/**
 * @brief 通用AT发送函数：5参数严格匹配声明，带空指针、缓冲区越界防护
 */
static esp_err_t send_at_cmd(const char *cmd, const char *expected_resp, uint32_t timeout_ms, char *out_buf, size_t out_len)
{
    if (cmd == NULL || expected_resp == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uart_flush_input(UART_NUM);
    size_t cmd_len = strlen(cmd);
    if (cmd_len >= RX_BUF_SIZE) {
        ESP_LOGE(TAG, "AT cmd too long");
        return ESP_ERR_INVALID_SIZE;
    }

    uart_write_bytes(UART_NUM, cmd, cmd_len);
    uart_write_bytes(UART_NUM, "\r\n", 2);
    ESP_LOGD(TAG, "SEND AT: %s", cmd);

    int total_len = 0;
    uint32_t elapsed = 0;
    const uint32_t delay_step = 50;
    memset(g_rx_temp_buf, 0, RX_BUF_SIZE);

    while (elapsed < timeout_ms) {
        int remain = RX_BUF_SIZE - total_len - 1;
        if (remain <= 0) {
            ESP_LOGE(TAG, "UART RX buffer overflow");
            break;
        }

        int len = uart_read_bytes(UART_NUM, g_rx_temp_buf + total_len, remain, pdMS_TO_TICKS(delay_step));
        if (len > 0) {
            total_len += len;
            g_rx_temp_buf[total_len] = '\0';

            if (strstr((char *)g_rx_temp_buf, expected_resp) != NULL) {
                if (out_buf != NULL && out_len > 0) {
                    size_t copy_len = ((size_t)total_len < (out_len - 1)) ? (size_t)total_len : (out_len - 1);
                    strncpy(out_buf, (char *)g_rx_temp_buf, copy_len);
                    out_buf[copy_len] = '\0';
                }
                return ESP_OK;
            }
            if (strstr((char *)g_rx_temp_buf, "ERROR") != NULL) {
                ESP_LOGE(TAG, "AT CMD ERROR: %s", cmd);
                return ESP_FAIL;
            }
        }
        elapsed += delay_step;
    }

    ESP_LOGE(TAG, "AT Timeout, expect:[%s] cmd:[%s]", expected_resp, cmd);
    return ESP_ERR_TIMEOUT;
}

/**
 * @brief 模组软复位容错
 */
static esp_err_t ml307r_module_reset(void)
{
    ESP_LOGW(TAG, "Execute module AT reset");
    esp_err_t ret = send_at_cmd("AT+RESET", "OK", 3000, NULL, 0);
    vTaskDelay(pdMS_TO_TICKS(4000));
    return ret;
}

void ml307r_power_on(void)
{
    ESP_LOGI(TAG, "Power ON ML307R-DL, EN PIN HIGH");
    gpio_set_level(EN_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(MODULE_POWER_ON_DELAY_MS));
}

void ml307r_power_off(void)
{
    ESP_LOGI(TAG, "Power OFF ML307R-DL, EN PIN LOW");
    gpio_set_level(EN_PIN, 0);
}

esp_err_t ml307r_init(void)
{
    // 初始化电源引脚
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << EN_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    gpio_set_level(EN_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(500));

    // UART参数配置
    const uart_config_t uart_config = {
        .baud_rate = ML307_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(UART_NUM, RX_BUF_SIZE * 2, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM, TXD_PIN, RXD_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    ml307r_power_on();

    // AT握手重试
    esp_err_t ret = ESP_FAIL;
    for (int i = 0; i < MAX_AT_RETRY_COUNT; i++) {
        ret = send_at_cmd("AT", "OK", AT_DEFAULT_TIMEOUT_MS, NULL, 0);
        if (ret == ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    // 握手失败执行模组软复位重试一次
    if (ret != ESP_OK) {
        ml307r_module_reset();
        ret = send_at_cmd("AT", "OK", AT_DEFAULT_TIMEOUT_MS * 2, NULL, 0);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Module AT handshake failed");
            return ESP_FAIL;
        }
    }

    send_at_cmd("ATE0", "OK", AT_DEFAULT_TIMEOUT_MS, NULL, 0);

    // PDP上下文+APN激活（核心业务逻辑）
    char apn_cmd[128];
    snprintf(apn_cmd, sizeof(apn_cmd), "AT+CGDCONT=1,\"IP\",\"%s\"", APN_STR);
    send_at_cmd(apn_cmd, "OK", 2000, NULL, 0);
    send_at_cmd("AT+CGACT=1,1", "OK", 3000, NULL, 0);

    ESP_LOGI(TAG, "ML307R init success, APN:%s", APN_STR);
    return ESP_OK;
}

/**
 * @brief 检测网络注册：本地/漫游两种成功状态
 */
esp_err_t ml307r_check_network(void)
{
    esp_err_t ret1 = send_at_cmd("AT+CEREG?", "+CEREG: 0,1", 1000, NULL, 0);
    esp_err_t ret2 = send_at_cmd("AT+CEREG?", "+CEREG: 0,5", 1000, NULL, 0);
    return (ret1 == ESP_OK || ret2 == ESP_OK) ? ESP_OK : ESP_FAIL;
}

/**
 * @brief TCP方式发起HTTP GET请求，串口打印完整Payload
 */
esp_err_t ml307r_http_get_via_tcp(const char *host, int port, const char *path)
{
    if (host == NULL || path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char cmd[256];
    char http_req[512];
    char *resp_buf = calloc(1, RX_BUF_SIZE);
    if (resp_buf == NULL) {
        ESP_LOGE(TAG, "Malloc response buffer failed");
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = ESP_FAIL;
    send_at_cmd("AT+MIPCLOSE=0", "OK", 500, NULL, 0);

    // 建立TCP连接
    snprintf(cmd, sizeof(cmd), "AT+MIPOPEN=0,\"TCP\",\"%s\",%d", host, port);
    if (send_at_cmd(cmd, "OK", 10000, NULL, 0) != ESP_OK) {
        goto cleanup;
    }

    // 标准HTTP1.1 GET报文
    snprintf(http_req, sizeof(http_req),
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent:ESP32_ML307R\r\nConnection:close\r\n\r\n",
        path, host);

    int req_len = strlen(http_req);
    snprintf(cmd, sizeof(cmd), "AT+MIPSEND=0,%d", req_len);

    if (send_at_cmd(cmd, ">", 2000, NULL, 0) == ESP_OK) {
        if (send_at_cmd(http_req, "MIPURC:", 10000, resp_buf, RX_BUF_SIZE) == ESP_OK) {
            ESP_LOGI(TAG, "================ HTTP PAYLOAD START ================");
            printf("%s\n", resp_buf);
            ESP_LOGI(TAG, "================ HTTP PAYLOAD END ================");
            ret = ESP_OK;
        }
    }

cleanup:
    send_at_cmd("AT+MIPCLOSE=0", "OK", 1000, NULL, 0);
    free(resp_buf);
    return ret;
}
