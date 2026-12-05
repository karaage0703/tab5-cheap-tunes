#pragma once

#include "driver/i2s_std.h"
#include "esp_err.h"

esp_err_t board_init_capture(i2s_chan_handle_t *tx, i2s_chan_handle_t *rx);
esp_err_t board_init_microphones(void);
