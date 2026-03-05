/**
 * ESP32-S3-EYE 板级：I2S 麦克风采集，16kHz 单声道，供 ESP-SR AFE 使用。
 * 使用 ESP-IDF 5.x I2S 标准模式 API。
 */
#include <inttypes.h>
#include <string.h>
#include "bsp_board.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

#define ADC_I2S_CHANNEL 2
static const char *TAG = "bsp_s3_eye";

static i2s_chan_handle_t rx_handle = NULL;

static esp_err_t bsp_i2s_init(i2s_port_t i2s_num, uint32_t sample_rate, int channel_format, int bits_per_chan)
{
    (void)channel_format;
    (void)bits_per_chan;
    esp_err_t ret;

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(i2s_num, I2S_ROLE_MASTER);
    ret = i2s_new_channel(&chan_cfg, NULL, &rx_handle);
    if (ret != ESP_OK)
        return ret;

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(32, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = GPIO_I2S_MCLK,
            .bclk = GPIO_I2S_SCLK,
            .ws = GPIO_I2S_LRCK,
            .dout = GPIO_I2S_DOUT,
            .din = GPIO_I2S_SDIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    /* 同时读左右声道，避免板子只接了一路导致一直为 0 */
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    ret = i2s_channel_init_std_mode(rx_handle, &std_cfg);
    if (ret != ESP_OK)
        return ret;
    ret = i2s_channel_enable(rx_handle);
    return ret;
}

esp_err_t bsp_get_feed_data(bool is_get_raw_channel, int16_t *buffer, int buffer_len)
{
    (void)is_get_raw_channel;
    esp_err_t ret;
    size_t bytes_read;
    int num_32 = buffer_len / (int)sizeof(int32_t);

    ret = i2s_channel_read(rx_handle, buffer, buffer_len, &bytes_read, portMAX_DELAY);
    if (ret != ESP_OK)
        return ret;

    int32_t *raw = (int32_t *)buffer;
    static bool first_log = true;
    if (first_log && num_32 >= 2)
    {
        ESP_LOGI(TAG, "I2S stereo first: L=0x%08" PRIx32 " R=0x%08" PRIx32, (uint32_t)raw[0], (uint32_t)raw[1]);
        first_log = false;
    }

    /* 立体声：raw[0]=L0, raw[1]=R0, raw[2]=L1, raw[3]=R1... 取高 16 位，复制一份填满 AFE 所需长度 */
    int n = num_32 / 2;
    for (int i = n - 1; i >= 0; i--)
    {
        int16_t L = (int16_t)(raw[i * 2] >> 16);
        int16_t R = (int16_t)(raw[i * 2 + 1] >> 16);
        buffer[i * 4] = L;
        buffer[i * 4 + 1] = R;
        buffer[i * 4 + 2] = L;
        buffer[i * 4 + 3] = R;
    }
    return ESP_OK;
}

int bsp_get_feed_channel(void)
{
    return ADC_I2S_CHANNEL;
}

char *bsp_get_input_format(void)
{
    return "MN";
}

esp_err_t bsp_board_init(uint32_t sample_rate, int channel_format, int bits_per_chan)
{
    ESP_LOGI(TAG, "I2S mic init: %" PRIu32 " Hz", sample_rate);
    return bsp_i2s_init(I2S_NUM_1, sample_rate, channel_format, bits_per_chan);
}

esp_err_t bsp_audio_play(const int16_t *data, int length, uint32_t ticks_to_wait)
{
    (void)data;
    (void)length;
    (void)ticks_to_wait;
    return ESP_OK;
}

esp_err_t bsp_audio_set_play_vol(int volume)
{
    (void)volume;
    return ESP_OK;
}

esp_err_t bsp_audio_get_play_vol(int *volume)
{
    if (volume)
        *volume = 0;
    return ESP_OK;
}
