/**
 * Board init API for ESP-SR (feed data from I2S mic).
 * Compatible with esp-skainet hardware_driver interface.
 */
#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t esp_board_init(uint32_t sample_rate, int channel_format, int bits_per_chan);
esp_err_t esp_get_feed_data(bool is_get_raw_channel, int16_t *buffer, int buffer_len);
int esp_get_feed_channel(void);
char *esp_get_input_format(void);

/* 本工程不做播放，仅做识别；以下为占位实现 */
esp_err_t esp_audio_play(const int16_t *data, int length, uint32_t ticks_to_wait);
esp_err_t esp_audio_set_play_vol(int volume);
esp_err_t esp_audio_get_play_vol(int *volume);

#ifdef __cplusplus
}
#endif
