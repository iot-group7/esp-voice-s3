/**
 * Board init 封装，对接 S3-EYE 的 bsp_* 实现。
 */
#include "bsp_board.h"
#include "esp_board_init.h"

esp_err_t esp_board_init(uint32_t sample_rate, int channel_format, int bits_per_chan)
{
    return bsp_board_init(sample_rate, channel_format, bits_per_chan);
}

esp_err_t esp_get_feed_data(bool is_get_raw_channel, int16_t *buffer, int buffer_len)
{
    return bsp_get_feed_data(is_get_raw_channel, buffer, buffer_len);
}

int esp_get_feed_channel(void)
{
    return bsp_get_feed_channel();
}

char *esp_get_input_format(void)
{
    return bsp_get_input_format();
}

esp_err_t esp_audio_play(const int16_t *data, int length, uint32_t ticks_to_wait)
{
    (void)data;
    (void)length;
    (void)ticks_to_wait;
    return ESP_OK;
}

esp_err_t esp_audio_set_play_vol(int volume)
{
    (void)volume;
    return ESP_OK;
}

esp_err_t esp_audio_get_play_vol(int *volume)
{
    if (volume) *volume = 0;
    return ESP_OK;
}
