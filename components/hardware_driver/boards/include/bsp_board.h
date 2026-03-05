#pragma once

#include "esp_err.h"

#if CONFIG_ESP32_S3_EYE_BOARD
#include "esp32_s3_eye_board.h"
#elif CONFIG_SPARKBOT_BOARD
#include "sparkbot_board.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t bsp_board_init(uint32_t sample_rate, int channel_format, int bits_per_chan);
esp_err_t bsp_get_feed_data(bool is_get_raw_channel, int16_t *buffer, int buffer_len);
int bsp_get_feed_channel(void);
char *bsp_get_input_format(void);
esp_err_t bsp_audio_play(const int16_t *data, int length, uint32_t ticks_to_wait);
esp_err_t bsp_audio_set_play_vol(int volume);
esp_err_t bsp_audio_get_play_vol(int *volume);

#ifdef __cplusplus
}
#endif
