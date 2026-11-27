#include <stdbool.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "uc8253.h"

extern const uint8_t card_intro_start[] asm("_binary_card_intro_bin_start");
extern const uint8_t card_intro_end[] asm("_binary_card_intro_bin_end");
extern const uint8_t threshold_start[] asm("_binary_threshold_bin_start");
extern const uint8_t threshold_end[] asm("_binary_threshold_bin_end");
extern const uint8_t threshold_text_start[] asm("_binary_threshold_text_bin_start");
extern const uint8_t threshold_text_end[] asm("_binary_threshold_text_bin_end");

#define BOOT_BUTTON GPIO_NUM_9
#define ACTION_BUTTON GPIO_NUM_5
#define BACK_BUTTON GPIO_NUM_10

enum {
    INTRO_CARD_BACK,
    INTRO_PROMPT,
    INTRO_FRAME_COUNT,
};

typedef enum {
    CARD_BACK,
    CARD_ARTWORK,
    CARD_CAPTION,
} card_view_t;

static void watch_buttons(void *context)
{
    QueueHandle_t events = context;
    static const gpio_num_t pins[] = { BOOT_BUTTON, ACTION_BUTTON, BACK_BUTTON };
    enum { INPUT_COUNT = sizeof(pins) / sizeof(pins[0]), DEBOUNCE_SAMPLES = 4 };
    // Arm each input only after it is released. Holding it down generates one event.
    bool released[INPUT_COUNT] = {0};
    unsigned samples[INPUT_COUNT] = {0};
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10));
        for (size_t i = 0; i < INPUT_COUNT; ++i) {
            bool level_high = gpio_get_level(pins[i]) != 0;
            if (level_high == released[i]) {
                samples[i] = 0;
                continue;
            }
            if (++samples[i] == DEBOUNCE_SAMPLES) {
                released[i] = level_high;
                samples[i] = 0;
                if (!level_high) {
                    xQueueSend(events, &pins[i], 0);
                }
            }
        }
    }
}

static QueueHandle_t setup_buttons(void)
{
    const gpio_config_t inputs = {
        .pin_bit_mask = BIT64(BOOT_BUTTON) | BIT64(ACTION_BUTTON) | BIT64(BACK_BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&inputs) != ESP_OK) {
        return NULL;
    }
    QueueHandle_t events = xQueueCreate(8, sizeof(gpio_num_t));
    if (events && xTaskCreate(watch_buttons, "buttons", 2048, events,
                              tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        vQueueDelete(events);
        return NULL;
    }
    return events;
}

static bool back_requested_during_reveal(QueueHandle_t events)
{
    gpio_num_t button;
    bool back_requested = false;
    // Coalesce repeat action presses during the reveal and honor a request to go back.
    while (xQueueReceive(events, &button, 0) == pdTRUE) {
        if (button == BACK_BUTTON) {
            back_requested = true;
        }
    }
    return back_requested;
}

static bool refresh_frame(const uint8_t *frame, const char *name, const uint8_t **previous)
{
    esp_err_t result = uc8253_show_frame(frame, EPD_FRAME_BYTES, *previous);
    if (result != ESP_OK) {
        ESP_LOGE("oracle", "%s update failed: %s", name, esp_err_to_name(result));
        *previous = NULL;
        return false;
    }
    *previous = frame;
    ESP_LOGI("oracle", "%s refreshed; panel asleep", name);
    return true;
}

void app_main(void)
{
    // Let the panel and the USB console start after a cold boot.
    vTaskDelay(pdMS_TO_TICKS(500));
    size_t length = (uintptr_t)threshold_end - (uintptr_t)threshold_start;
    size_t text_length = (uintptr_t)threshold_text_end - (uintptr_t)threshold_text_start;
    size_t intro_length = (uintptr_t)card_intro_end - (uintptr_t)card_intro_start;
    if (length != EPD_FRAME_BYTES || text_length != EPD_FRAME_BYTES ||
        intro_length != INTRO_FRAME_COUNT * EPD_FRAME_BYTES) {
        ESP_LOGE("oracle", "Invalid embedded bitmap size");
        return;
    }

    QueueHandle_t events = setup_buttons();
    if (events) {
        ESP_LOGI("oracle", "Buttons ready: action GPIO5, back GPIO10, BOOT GPIO9");
    } else {
        ESP_LOGE("oracle", "Buttons could not be initialized");
    }

    const uint8_t *previous_frame = NULL;
    const uint8_t *back = card_intro_start + INTRO_CARD_BACK * EPD_FRAME_BYTES;
    const uint8_t *prompt = card_intro_start + INTRO_PROMPT * EPD_FRAME_BYTES;
    refresh_frame(back, "Card back", &previous_frame);
    if (!events) {
        return;
    }

    card_view_t view = CARD_BACK;
    gpio_num_t button;
    while (xQueueReceive(events, &button, portMAX_DELAY) == pdTRUE) {
        if (view == CARD_BACK && button != BACK_BUTTON) {
            if (refresh_frame(prompt, "Reveal prompt", &previous_frame)) {
                vTaskDelay(pdMS_TO_TICKS(900));
            }
            bool back_requested = back_requested_during_reveal(events);
            if (!back_requested) {
                if (refresh_frame(threshold_start, "Full-screen artwork", &previous_frame)) {
                    view = CARD_ARTWORK;
                }
                back_requested = back_requested_during_reveal(events);
            }
            if (!back_requested) {
                continue;
            }
            button = BACK_BUTTON;
        }

        if (button == BACK_BUTTON) {
            if (previous_frame != back && refresh_frame(back, "Card back", &previous_frame)) {
                view = CARD_BACK;
            }
        } else if (view == CARD_ARTWORK) {
            if (refresh_frame(threshold_text_start, "Caption", &previous_frame)) {
                view = CARD_CAPTION;
            }
        } else if (refresh_frame(threshold_start, "Full-screen artwork", &previous_frame)) {
            view = CARD_ARTWORK;
        }
    }
}
