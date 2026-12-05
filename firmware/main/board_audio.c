/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 * Adapted from m5stack_tab5 1.3.1 BSP audio/feature setup for standalone PCM capture:
 * Shared I2C bus and stereo I2S, with ES7210 capture.
 */
#include "board_audio.h"
#include "sdkconfig.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_io_expander_pi4ioe5v6408.h"
#include "esp_check.h"

static const char *TAG = "board";
static i2c_master_bus_handle_t bus;

esp_err_t board_init_capture(i2s_chan_handle_t *tx, i2s_chan_handle_t *rx)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_31, .scl_io_num = GPIO_NUM_32,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "I2C bus");
    esp_io_expander_handle_t expander;
    ESP_RETURN_ON_ERROR(esp_io_expander_new_i2c_pi4ioe5v6408(bus, 0x43, &expander), TAG, "speaker expander");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_dir(expander, IO_EXPANDER_PIN_NUM_1, IO_EXPANDER_OUTPUT), TAG, "speaker direction");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_1, 1), TAG, "speaker power");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_output_mode(expander, IO_EXPANDER_PIN_NUM_1, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL), TAG, "speaker mode");
    ESP_RETURN_ON_ERROR(esp_io_expander_new_i2c_pi4ioe5v6408(bus, 0x44, &expander), TAG, "USB expander");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_dir(expander, IO_EXPANDER_PIN_NUM_3, IO_EXPANDER_OUTPUT), TAG, "USB direction");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_3, 1), TAG, "USB power");
    ESP_RETURN_ON_ERROR(esp_io_expander_set_output_mode(expander, IO_EXPANDER_PIN_NUM_3, IO_EXPANDER_OUTPUT_MODE_PUSH_PULL), TAG, "USB mode");

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 8;
    chan.dma_frame_num = 256;
    chan.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan, tx, rx), TAG, "I2S channel");
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = { .mclk = GPIO_NUM_30, .bclk = GPIO_NUM_27, .ws = GPIO_NUM_29,
                      .dout = GPIO_NUM_26, .din = GPIO_NUM_28 },
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(*tx, &std), TAG, "I2S mode");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(*rx, &std), TAG, "I2S RX mode");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(*tx), TAG, "I2S enable");
    audio_codec_i2s_cfg_t data_cfg = { .port = I2S_NUM_0, .tx_handle = *tx };
    const audio_codec_data_if_t *data = audio_codec_new_i2s_data(&data_cfg);
    audio_codec_i2c_cfg_t ctrl_cfg = { .port = I2C_NUM_0, .addr = ES8388_CODEC_DEFAULT_ADDR, .bus_handle = bus };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&ctrl_cfg);
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    ESP_RETURN_ON_FALSE(data && ctrl && gpio, ESP_ERR_NO_MEM, TAG, "codec interfaces");
    es8388_codec_cfg_t es_cfg = {
        .ctrl_if = ctrl, .gpio_if = gpio, .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = GPIO_NUM_NC, .master_mode = false,
        .hw_gain = { .pa_voltage = 5.0, .codec_dac_voltage = 3.3 },
    };
    const audio_codec_if_t *es = es8388_codec_new(&es_cfg);
    ESP_RETURN_ON_FALSE(es, ESP_FAIL, TAG, "ES8388");
    esp_codec_dev_cfg_t dev = { .dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = es, .data_if = data };
    esp_codec_dev_handle_t codec = esp_codec_dev_new(&dev);
    ESP_RETURN_ON_FALSE(codec, ESP_ERR_NO_MEM, TAG, "codec device");
    esp_codec_dev_sample_info_t format = { .sample_rate = 48000, .channel = 2, .bits_per_sample = 16 };
    ESP_RETURN_ON_FALSE(esp_codec_dev_open(codec, &format) == 0, ESP_FAIL, TAG, "codec open");
    ESP_RETURN_ON_FALSE(esp_codec_dev_set_out_vol(codec, CONFIG_TAB5_OUTPUT_VOLUME) == 0, ESP_FAIL, TAG, "codec volume");
    return ESP_OK;
}

esp_err_t board_init_microphones(void)
{
    audio_codec_i2c_cfg_t config = {
        .port = I2C_NUM_0, .addr = ES7210_CODEC_DEFAULT_ADDR, .bus_handle = bus,
    };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&config);
    ESP_RETURN_ON_FALSE(ctrl, ESP_ERR_NO_MEM, TAG, "ES7210 control");
    es7210_codec_cfg_t adc_config = {
        .ctrl_if = ctrl,
        .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2,
    };
    const audio_codec_if_t *adc = es7210_codec_new(&adc_config);
    ESP_RETURN_ON_FALSE(adc, ESP_FAIL, TAG, "ES7210");
    esp_codec_dev_sample_info_t format = {
        .sample_rate = 48000, .channel = 2, .bits_per_sample = 16,
    };
    ESP_RETURN_ON_FALSE(adc->set_fs(adc, &format) == 0, ESP_FAIL, TAG, "ES7210 format");
    ESP_RETURN_ON_FALSE(adc->set_mic_gain(adc, 18.0f) == 0, ESP_FAIL, TAG, "ES7210 gain");
    ESP_RETURN_ON_FALSE(adc->enable(adc, true) == 0, ESP_FAIL, TAG, "ES7210 enable");
    return ESP_OK;
}
