/**
 * ESP-SparkBot / 小智 板级：ES8311 初始化（I2C）+ I2S 麦克风，16kHz，供 ESP-SR AFE。
 */
#include <inttypes.h>
#include <string.h>
#include "bsp_board.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "es8311.h"

#define ADC_I2S_CHANNEL 2
#define I2C_NUM_ES8311   (I2C_NUM_0)
#define I2C_FREQ_HZ      (100000u)

static const char *TAG = "bsp_sparkbot";
static i2s_chan_handle_t rx_handle = NULL;
static es8311_handle_t s_es8311 = NULL;

/* ES8311 初始化失败时扫描 I2C 总线，打印有响应的地址，便于确认引脚 */
static void bsp_i2c_scan(int sda_pin, int scl_pin)
{
    ESP_LOGW(TAG, "I2C scan (SDA=%d SCL=%d):", sda_pin, scl_pin);
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        i2c_cmd_handle_t cmd = i2c_cmd_link_create();
        if (!cmd) {
            continue;
        }
        if (i2c_master_start(cmd) != ESP_OK ||
            i2c_master_write_byte(cmd, (addr << 1) | 0, true) != ESP_OK ||
            i2c_master_stop(cmd) != ESP_OK) {
            i2c_cmd_link_delete(cmd);
            continue;
        }
        esp_err_t ret = i2c_master_cmd_begin(I2C_NUM_ES8311, cmd, pdMS_TO_TICKS(50));
        i2c_cmd_link_delete(cmd);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "  found 0x%02x (ES8311 often 0x18/0x19)", addr);
        }
    }
}

static esp_err_t bsp_es8311_init(uint32_t sample_rate)
{
    const int sda_pin = CONFIG_SPARKBOT_I2C_SDA;
    const int scl_pin = CONFIG_SPARKBOT_I2C_SCL;
    i2c_config_t i2c_cfg = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = sda_pin,
        .scl_io_num = scl_pin,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_FREQ_HZ,
        .clk_flags = 0,
    };
    esp_err_t ret = i2c_param_config(I2C_NUM_ES8311, &i2c_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_param_config: %s", esp_err_to_name(ret));
        return ret;
    }
    ret = i2c_driver_install(I2C_NUM_ES8311, I2C_MODE_MASTER, 0, 0, 0);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "i2c_driver_install: %s", esp_err_to_name(ret));
        return ret;
    }

    /* 上电后稍等，避免 ES8311 未就绪 */
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t addr = ES8311_I2C_ADDR;
    s_es8311 = es8311_create(I2C_NUM_ES8311, addr);
    if (s_es8311 == NULL) {
        ESP_LOGE(TAG, "es8311_create failed (addr=0x%02x)", addr);
        return ESP_FAIL;
    }

    es8311_clock_config_t clk_cfg = {
        .mclk_inverted = false,
        .sclk_inverted = false,
        .mclk_from_mclk_pin = false,
        .mclk_frequency = 0,
        .sample_frequency = (int)sample_rate,
    };
    /* 32bit 使 MCLK=16000*32*2=1024000Hz（驱动系数表支持）；16bit 得 512000Hz 会报错 */
    ret = es8311_init(s_es8311, &clk_cfg, ES8311_RESOLUTION_32, ES8311_RESOLUTION_32);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "es8311_init: %s (addr=0x%02x, SDA=%d SCL=%d)", esp_err_to_name(ret), addr,
                 sda_pin, scl_pin);
        es8311_delete(s_es8311);
        s_es8311 = NULL;
        /* 若 0x18 超时，尝试 0x19（部分板子 CE 接高） */
        if (addr == 0x18u) {
            ESP_LOGW(TAG, "try ES8311 addr 0x19");
            addr = 0x19u;
            s_es8311 = es8311_create(I2C_NUM_ES8311, addr);
            if (s_es8311 == NULL) {
                return ESP_FAIL;
            }
            ret = es8311_init(s_es8311, &clk_cfg, ES8311_RESOLUTION_32, ES8311_RESOLUTION_32);
        }
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "es8311_init still fail: %s", esp_err_to_name(ret));
            if (s_es8311) {
                es8311_delete(s_es8311);
                s_es8311 = NULL;
            }
            bsp_i2c_scan(sda_pin, scl_pin);
            return ret;
        }
    }
    ret = es8311_microphone_config(s_es8311, false);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "es8311_microphone_config: %s", esp_err_to_name(ret));
        return ret;
    }
    /* 官方引脚下信号很强，用 12dB 压低 peak 避免满幅削波（目标 peak 约 5000~15000） */
    ret = es8311_microphone_gain_set(s_es8311, ES8311_MIC_GAIN_12DB);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "es8311_microphone_gain_set: %s", esp_err_to_name(ret));
    }
    /* 保留 I2C 不删除：本板 I2S 用 6/7/8 与 I2C 4/5 不冲突；部分 codec 在 I2C 断开后会异常 */
    ESP_LOGI(TAG, "ES8311 init ok, mic 16kHz (I2C kept)");
    return ESP_OK;
}

static esp_err_t bsp_i2s_init(i2s_port_t i2s_num, uint32_t sample_rate, int channel_format, int bits_per_chan)
{
    (void)channel_format;
    (void)bits_per_chan;
    esp_err_t ret;

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(i2s_num, I2S_ROLE_MASTER);
    ret = i2s_new_channel(&chan_cfg, NULL, &rx_handle);
    if (ret != ESP_OK)
        return ret;

#if defined(CONFIG_SPARKBOT_I2S_LRCK)
    const int i2s_ws = CONFIG_SPARKBOT_I2S_LRCK;
    const int i2s_bck = CONFIG_SPARKBOT_I2S_SCLK;
    const int i2s_din = CONFIG_SPARKBOT_I2S_DIN;
#else
    const int i2s_ws = (int)GPIO_I2S_LRCK;
    const int i2s_bck = (int)GPIO_I2S_SCLK;
    const int i2s_din = (int)GPIO_I2S_SDIN;
#endif
    ESP_LOGI(TAG, "I2S pins: WS/LRCK=%d BCK=%d DIN=%d (official BSP: 41,39,40)", i2s_ws, i2s_bck, i2s_din);
    if ((i2s_ws == 6 && i2s_bck == 7 && i2s_din == 8) || (i2s_ws == 4 && i2s_bck == 5 && i2s_din == 6)) {
        ESP_LOGW(TAG, "当前 I2S 引脚非官方 SparkBot！请 menuconfig 改为 LRCK=41 BCK=39 DIN=40 后重新编译");
    }
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(32, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = GPIO_I2S_MCLK,
            .bclk = i2s_bck,
            .ws = i2s_ws,
            .dout = GPIO_I2S_DOUT,
            .din = i2s_din,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    ret = i2s_channel_init_std_mode(rx_handle, &std_cfg);
    if (ret != ESP_OK)
        return ret;
    ret = i2s_channel_enable(rx_handle);
    if (ret != ESP_OK)
        return ret;
    /* 给 ES8311 时间锁定并开始输出，避免首几帧全 0 */
    vTaskDelay(pdMS_TO_TICKS(150));
    return ESP_OK;
}

/* I2S 为 32bit 立体声，每帧 8 字节；AFE 需要 chunk_size 帧 = buffer_len 字节 = 4*chunk_size 字节。
 * 因此必须读 2*buffer_len 字节才能得到 chunk_size 帧，再转为 L/R 交错的 int16 写入 buffer。 */
#define BSP_FEED_RAW_BYTES_MAX  (4096u)

esp_err_t bsp_get_feed_data(bool is_get_raw_channel, int16_t *buffer, int buffer_len)
{
    (void)is_get_raw_channel;
    esp_err_t ret;
    size_t bytes_read;
    /* 需要 chunk_size 帧（每帧 8 字节），即 2*buffer_len 字节的 I2S 原始数据 */
    uint32_t read_len = (uint32_t)buffer_len * 2u;
    if (read_len > BSP_FEED_RAW_BYTES_MAX) {
        read_len = BSP_FEED_RAW_BYTES_MAX;
    }
    static uint8_t raw_buf[BSP_FEED_RAW_BYTES_MAX];

    ret = i2s_channel_read(rx_handle, raw_buf, read_len, &bytes_read, portMAX_DELAY);
    if (ret != ESP_OK)
        return ret;

    int num_frames = (int)(bytes_read / 8);  /* 每帧 8 字节 L+R 32bit */
    if (num_frames <= 0)
        return ESP_OK;
    int32_t *raw = (int32_t *)raw_buf;
    static bool first_log = true;
    static uint32_t read_count = 0;
    read_count++;
    if (num_frames >= 1) {
        uint32_t l = (uint32_t)raw[0], r = (uint32_t)raw[1];
        if (first_log) {
            ESP_LOGI(TAG, "I2S first: L=0x%08" PRIx32 " R=0x%08" PRIx32 " (hi16 L=%u R=%u, lo16 L=%u R=%u)",
                     l, r, (unsigned)(l >> 16) & 0xFFFF, (unsigned)(r >> 16) & 0xFFFF,
                     (unsigned)l & 0xFFFF, (unsigned)r & 0xFFFF);
            first_log = false;
        }
        if (read_count % 100 == 0 && (l != 0 || r != 0)) {
            ESP_LOGI(TAG, "I2S raw #%lu: L=0x%08" PRIx32 " R=0x%08" PRIx32, (unsigned long)read_count, l, r);
        }
    }

    /* 左对齐 16bit 在高 16 位；输出为 L,R 交错，共 num_frames 帧 -> 2*num_frames 个 int16 */
    int out_count = num_frames * 2;
    if (out_count > buffer_len / (int)sizeof(int16_t))
        out_count = buffer_len / (int)sizeof(int16_t);
    for (int i = 0; i < num_frames && (i * 2 + 1) < out_count; i++) {
        int16_t L = (int16_t)((raw[i * 2] >> 16) & 0xFFFF);
        int16_t R = (int16_t)((raw[i * 2 + 1] >> 16) & 0xFFFF);
        buffer[i * 2] = L;
        buffer[i * 2 + 1] = R;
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
    esp_err_t ret = bsp_es8311_init(sample_rate);
    if (ret != ESP_OK) {
        return ret;
    }
    ESP_LOGI(TAG, "I2S mic init (SparkBot): %" PRIu32 " Hz", sample_rate);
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
