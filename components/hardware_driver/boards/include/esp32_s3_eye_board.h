/**
 * ESP32-S3-EYE I2S / GPIO 定义（麦克风）
 */
#pragma once

#include "driver/gpio.h"

#define FUNC_I2S_EN          (1)
#define GPIO_I2S_LRCK        (GPIO_NUM_42)
#define GPIO_I2S_MCLK        (GPIO_NUM_NC)
#define GPIO_I2S_SCLK        (GPIO_NUM_41)
#define GPIO_I2S_SDIN        (GPIO_NUM_2)
#define GPIO_I2S_DOUT        (GPIO_NUM_NC)
