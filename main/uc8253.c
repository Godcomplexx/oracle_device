#include "uc8253.h"

#include <stdbool.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define EPD_BUSY GPIO_NUM_0
#define EPD_RESET GPIO_NUM_1
#define EPD_DC GPIO_NUM_3
#define EPD_SCK GPIO_NUM_4
#define EPD_MOSI GPIO_NUM_6
#define EPD_CS GPIO_NUM_7

enum {
    CMD_PANEL_SETTING = 0x00,
    CMD_POWER_OFF = 0x02,
    CMD_POWER_ON = 0x04,
    CMD_DEEP_SLEEP = 0x07,
    CMD_WRITE_OLD = 0x10,
    CMD_REFRESH = 0x12,
    CMD_WRITE_NEW = 0x13,
    CMD_VCOM_DATA_INTERVAL = 0x50,
};

static const char *TAG = "uc8253";
static DMA_ATTR uint8_t tx_frame[EPD_FRAME_BYTES];

static esp_err_t transfer(spi_device_handle_t spi, bool data, const uint8_t *bytes, size_t length)
{
    ESP_RETURN_ON_ERROR(gpio_set_level(EPD_DC, data), TAG, "D/C");
    spi_transaction_t transaction = { .length = length * 8 };
    if (length <= sizeof(transaction.tx_data)) {
        transaction.flags = SPI_TRANS_USE_TXDATA;
        memcpy(transaction.tx_data, bytes, length);
    } else {
        transaction.tx_buffer = bytes;
    }
    return spi_device_polling_transmit(spi, &transaction);
}

static esp_err_t command(spi_device_handle_t spi, uint8_t opcode,
                         const uint8_t *data, size_t length)
{
    ESP_RETURN_ON_ERROR(transfer(spi, false, &opcode, 1), TAG, "command 0x%02x", opcode);
    return length ? transfer(spi, true, data, length) : ESP_OK;
}

static esp_err_t wait_for_busy_level(int level, int timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + timeout_ms * INT64_C(1000);
    while (gpio_get_level(EPD_BUSY) != level) {
        if (esp_timer_get_time() >= deadline) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }
    return ESP_OK;
}

static esp_err_t panel_command(spi_device_handle_t spi, uint8_t opcode, int timeout_ms)
{
    ESP_RETURN_ON_ERROR(command(spi, opcode, NULL, 0), TAG, "panel command");
    // BUSY is active low. Require a response so an open BUSY wire cannot report success.
    ESP_RETURN_ON_ERROR(wait_for_busy_level(0, 200), TAG, "BUSY did not assert after 0x%02x", opcode);
    ESP_RETURN_ON_ERROR(wait_for_busy_level(1, timeout_ms), TAG, "BUSY stayed low after 0x%02x", opcode);
    return ESP_OK;
}

static esp_err_t update_panel(spi_device_handle_t spi, const uint8_t *frame,
                              const uint8_t *previous_frame)
{
    // UC8253 full-screen black/white waveform from the panel's OTP.
    static const uint8_t soft_reset[] = { 0x1e, 0x0d };
    static const uint8_t panel_setting[] = { 0x1f, 0x0d };
    static const uint8_t vcom_interval = 0x97;
    static const uint8_t sleep_key = 0xa5;

    ESP_RETURN_ON_ERROR(gpio_set_level(EPD_RESET, 1), TAG, "release RES");
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_RETURN_ON_ERROR(gpio_set_level(EPD_RESET, 0), TAG, "assert RES");
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_RETURN_ON_ERROR(gpio_set_level(EPD_RESET, 1), TAG, "release RES");
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_RETURN_ON_ERROR(wait_for_busy_level(1, 2000), TAG, "BUSY stayed low after reset");
    ESP_RETURN_ON_ERROR(command(spi, CMD_PANEL_SETTING, soft_reset, sizeof(soft_reset)), TAG, "soft reset");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(wait_for_busy_level(1, 2000), TAG, "BUSY stayed low after soft reset");
    ESP_RETURN_ON_ERROR(command(spi, CMD_PANEL_SETTING, panel_setting, sizeof(panel_setting)), TAG, "panel settings");

    if (previous_frame == NULL) {
        memset(tx_frame, 0xff, sizeof(tx_frame));
    } else {
        memcpy(tx_frame, previous_frame, sizeof(tx_frame));
    }
    ESP_RETURN_ON_ERROR(command(spi, CMD_WRITE_OLD, tx_frame, sizeof(tx_frame)), TAG, "previous frame");
    memcpy(tx_frame, frame, sizeof(tx_frame));
    ESP_RETURN_ON_ERROR(command(spi, CMD_WRITE_NEW, tx_frame, sizeof(tx_frame)), TAG, "new frame");
    ESP_RETURN_ON_ERROR(command(spi, CMD_VCOM_DATA_INTERVAL, &vcom_interval, 1), TAG, "VCOM interval");

    esp_err_t result = panel_command(spi, CMD_POWER_ON, 2000);
    if (result == ESP_OK) {
        result = panel_command(spi, CMD_REFRESH, 12000);
    }
    esp_err_t power_off_result = wait_for_busy_level(1, 2000);
    if (power_off_result == ESP_OK) {
        power_off_result = panel_command(spi, CMD_POWER_OFF, 2000);
    }
    if (power_off_result == ESP_OK) {
        power_off_result = command(spi, CMD_DEEP_SLEEP, &sleep_key, 1);
    }
    if (result != ESP_OK) {
        return result;
    }
    return power_off_result;
}

esp_err_t uc8253_show_frame(const uint8_t *frame, size_t length, const uint8_t *previous_frame)
{
    ESP_RETURN_ON_FALSE(frame && length == EPD_FRAME_BYTES, ESP_ERR_INVALID_SIZE, TAG, "invalid frame size");

    gpio_config_t outputs = {
        .pin_bit_mask = BIT64(EPD_RESET) | BIT64(EPD_DC),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config_t busy = {
        .pin_bit_mask = BIT64(EPD_BUSY),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&outputs), TAG, "display outputs");
    ESP_RETURN_ON_ERROR(gpio_config(&busy), TAG, "BUSY input");

    spi_bus_config_t bus = {
        .mosi_io_num = EPD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = EPD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = EPD_FRAME_BYTES,
    };
    spi_device_interface_config_t device = {
        .clock_speed_hz = 2 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = EPD_CS,
        .queue_size = 1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "SPI bus");

    spi_device_handle_t spi;
    esp_err_t result = spi_bus_add_device(SPI2_HOST, &device, &spi);
    if (result == ESP_OK) {
        result = update_panel(spi, frame, previous_frame);
        spi_bus_remove_device(spi);
    }
    spi_bus_free(SPI2_HOST);
    return result;
}
