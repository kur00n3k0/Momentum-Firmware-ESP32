/**
 * @file board_pins.h
 * LilyGo T-Embed CC1101 Plus pin map
 *
 * Sources: documentation/porting/t-embed-cc1101-plus/hardware.md
 * Measurements: ports/t-embed-cc1101-plus/docs/bringup.md
 */
#pragma once

/* Power: enables the CC1101 and the LED ring rail, active high */
#define BOARD_PIN_PWR_EN      15
/* LilyGo gives 600 mA as the maximum for the 1300 mAh battery, the charger has 64 mA steps */
#define BOARD_CHARGE_LIMIT_MA 576

/* Shared SPI bus: LCD, microSD, CC1101, nRF24 */
#define BOARD_PIN_SPI_SCK  11
#define BOARD_PIN_SPI_MOSI 9
#define BOARD_PIN_SPI_MISO 10

/* LCD: ST7789, 170x320. No reset pin: the schematic routes LCD_RES to GPIO40, but the
 * panel does not react to it, and the speaker needs that pin. Use the software reset. */
#define BOARD_PIN_LCD_CS 41
#define BOARD_PIN_LCD_DC 16
#define BOARD_PIN_LCD_BL 21
#define BOARD_LCD_WIDTH  320
#define BOARD_LCD_HEIGHT 170
#define BOARD_LCD_GAP    35

/* microSD */
#define BOARD_PIN_SD_CS 13

/* CC1101 and its antenna switch */
#define BOARD_PIN_CC1101_CS   12
#define BOARD_PIN_CC1101_GDO0 3
#define BOARD_PIN_CC1101_GDO2 38
#define BOARD_PIN_CC1101_SW1  47
#define BOARD_PIN_CC1101_SW0  48

/* nRF24L01+, IRQ is not connected. Shares its pins with the external UART. */
#define BOARD_PIN_NRF24_CS 44
#define BOARD_PIN_NRF24_CE 43

/* I2C: PN532, BQ27220, BQ25896, Qwiic. Addresses are 7-bit. */
#define BOARD_PIN_I2C_SDA      8
#define BOARD_PIN_I2C_SCL      18
#define BOARD_I2C_ADDR_PN532   0x24
#define BOARD_I2C_ADDR_BQ27220 0x55
#define BOARD_I2C_ADDR_BQ25896 0x6B

/* PN532 */
#define BOARD_PIN_PN532_RST 45
#define BOARD_PIN_PN532_IRQ 17

/* Rotary encoder, its button (also BOOT) and the side button, active low.
 * The encoder gives 2 edges per detent, see hwdiag.c for the direction. */
#define BOARD_PIN_ENCODER_A   4
#define BOARD_PIN_ENCODER_B   5
#define BOARD_PIN_ENCODER_KEY 0
#define BOARD_PIN_BUTTON_BACK 6

/* Infrared */
#define BOARD_PIN_IR_TX 2
#define BOARD_PIN_IR_RX 1

/* LED ring: 8x WS2812 */
#define BOARD_PIN_WS2812       14
#define BOARD_WS2812_LED_COUNT 8

/* Speaker, I2S */
#define BOARD_PIN_SPEAKER_BCLK  46
#define BOARD_PIN_SPEAKER_LRCLK 40
#define BOARD_PIN_SPEAKER_DIN   7

/* Microphone, PDM */
#define BOARD_PIN_MIC_CLK  39
#define BOARD_PIN_MIC_DATA 42
