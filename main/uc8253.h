#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

enum {
    EPD_WIDTH = 240,
    EPD_HEIGHT = 416,
    EPD_FRAME_BYTES = EPD_WIDTH / 8 * EPD_HEIGHT,
};

// Frames use one bit per pixel (1 = white), MSB first, in portrait row order.
// previous_frame may point to the currently displayed frame, with the same length.
esp_err_t uc8253_show_frame(const uint8_t *frame, size_t length, const uint8_t *previous_frame);
