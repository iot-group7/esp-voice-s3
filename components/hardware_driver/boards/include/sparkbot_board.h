/**
 * ESP-SparkBot / 小智 板：I2S 麦克风（经 ES8311）+ ES8311 I2C 配置
 * 官方 BSP (esp_sparkbot_bsp.h): I2C SDA=4, SCL=5；
 * I2S: LCLK=41, SCLK=39, DIN=40(码片→ESP), DOUT=42(ESP→码片), MCLK=45。
 */
#pragma once

#include "driver/gpio.h"

#define FUNC_I2S_EN          (1)
/* 与乐鑫官方 esp_sparkbot_bsp.h 一致 */
#define GPIO_I2S_LRCK        (GPIO_NUM_41)   /* BSP_I2S_LCLK, WS/左右时钟 */
#define GPIO_I2S_SCLK        (GPIO_NUM_39)   /* BSP_I2S_SCLK, 位时钟 */
#define GPIO_I2S_SDIN        (GPIO_NUM_40)   /* BSP_I2S_DSIN, 数据入(ES8311→ESP) */
#define GPIO_I2S_DOUT        (GPIO_NUM_42)   /* BSP_I2S_DOUT, 数据出(ESP→ES8311) */
#define GPIO_I2S_MCLK        (GPIO_NUM_45)   /* BSP_I2S_MCLK */

/* ES8311 I2C：与官方 BSP 一致 */
#define GPIO_I2C_SDA         (GPIO_NUM_4)
#define GPIO_I2C_SCL         (GPIO_NUM_5)
#define ES8311_I2C_ADDR      (0x18u)
