/**
 * @file hwdiag.c
 * Phase 0 hardware diagnostics. Procedure: docs/bringup.md
 *
 * A check is started with "!" and its key. The prefix is there because a serial port may
 * echo the output of the board back to it before the host has switched that off.
 *
 * Deliberately harmless: never transmits, never writes to the fuel gauge or the SD card,
 * and to the charger only on request ("w"). Talks to the ESP-IDF drivers directly, the HAL
 * is built on the results.
 */
#include <furi.h>
#include <board_pins.h>

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/i2s_std.h>
#include <driver/sdspi_host.h>
#include <driver/spi_master.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_mac.h>
#include <esp_psram.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_vfs_fat.h>
#include <sdmmc_cmd.h>

#include <dirent.h>
#include <math.h>
#include <sys/stat.h>

#include "app.h"

/* The panel reset pin according to the schematic. Checks l and x try it, the board tested
 * so far ignores it. The pin is the word clock of the speaker. */
#define DIAG_PIN_LCD_RST BOARD_PIN_SPEAKER_LRCLK

#define DIAG_SPI_HOST SPI2_HOST
#define DIAG_LINES    20

/* Report a failed driver call and leave the check, the menu keeps running */
#define TRY(expr)                                                              \
    do {                                                                       \
        const esp_err_t err_ = (expr);                                         \
        if(err_ != ESP_OK) {                                                   \
            printf("  FAILED line %d: %s\n", __LINE__, esp_err_to_name(err_)); \
            return;                                                            \
        }                                                                      \
    } while(0)

static i2c_master_bus_handle_t diag_i2c = NULL;
static esp_lcd_panel_io_handle_t diag_lcd_io = NULL;
static esp_lcd_panel_handle_t diag_lcd = NULL;

static int diag_getchar(void) {
    /* The console does not block without a driver, EOF means nothing was typed */
    const int c = getchar();
    if(c == EOF) clearerr(stdin);
    return c;
}

static void diag_output(int pin, int level) {
    gpio_set_level(pin, level);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, level);
}

static void diag_input(int pin, gpio_pull_mode_t pull) {
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode(pin, pull);
}

/* Order matters: rail first, then every chip select, only then the shared bus */
static void diag_board_init(void) {
    diag_output(BOARD_PIN_PWR_EN, 1);
    furi_delay_ms(20);

    diag_output(BOARD_PIN_CC1101_CS, 1);
    diag_output(BOARD_PIN_LCD_CS, 1);
    diag_output(BOARD_PIN_SD_CS, 1);
    diag_output(BOARD_PIN_NRF24_CS, 1);
    diag_output(BOARD_PIN_NRF24_CE, 0);
    diag_output(BOARD_PIN_LCD_BL, 0);
    diag_output(BOARD_PIN_PN532_RST, 1);

    diag_input(BOARD_PIN_ENCODER_A, GPIO_PULLUP_ONLY);
    diag_input(BOARD_PIN_ENCODER_B, GPIO_PULLUP_ONLY);
    diag_input(BOARD_PIN_ENCODER_KEY, GPIO_PULLUP_ONLY);
    diag_input(BOARD_PIN_BUTTON_BACK, GPIO_PULLUP_ONLY);

    const spi_bus_config_t bus = {
        .sclk_io_num = BOARD_PIN_SPI_SCK,
        .mosi_io_num = BOARD_PIN_SPI_MOSI,
        .miso_io_num = BOARD_PIN_SPI_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BOARD_LCD_WIDTH * DIAG_LINES * 2,
    };
    furi_check(spi_bus_initialize(DIAG_SPI_HOST, &bus, SPI_DMA_CH_AUTO) == ESP_OK);

    const i2c_master_bus_config_t i2c = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_PIN_I2C_SDA,
        .scl_io_num = BOARD_PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    furi_check(i2c_new_master_bus(&i2c, &diag_i2c) == ESP_OK);
}

/* i: chip, memory, reset and wake reasons */

static void diag_info(void) {
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash_size = 0;
    esp_flash_get_physical_size(NULL, &flash_size);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    printf(
        "  chip model %d rev %d.%d, %d cores\n",
        chip.model,
        chip.revision / 100,
        chip.revision % 100,
        chip.cores);
    printf("  flash %lu MB (expected 16)\n", flash_size / 1024 / 1024);
    printf("  PSRAM %zu MB (expected 8)\n", esp_psram_get_size() / 1024 / 1024);
    /* Only the vendor part, the rest identifies this very device */
    printf("  MAC vendor %02x:%02x:%02x\n", mac[0], mac[1], mac[2]);
    printf(
        "  reset reason %d, wake causes 0x%lx\n",
        esp_reset_reason(),
        esp_sleep_get_wakeup_causes());
    printf(
        "  levels: A=%d B=%d KEY=%d BACK=%d GPIO40=%d PN532_IRQ=%d\n",
        gpio_get_level(BOARD_PIN_ENCODER_A),
        gpio_get_level(BOARD_PIN_ENCODER_B),
        gpio_get_level(BOARD_PIN_ENCODER_KEY),
        gpio_get_level(BOARD_PIN_BUTTON_BACK),
        gpio_get_level(DIAG_PIN_LCD_RST),
        gpio_get_level(BOARD_PIN_PN532_IRQ));
}

/* b: I2C bus, charger, fuel gauge, NFC. Reads only. */

static esp_err_t diag_i2c_read(uint8_t address, uint8_t reg, uint8_t* data, size_t size) {
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t device;
    esp_err_t err = i2c_master_bus_add_device(diag_i2c, &config, &device);
    if(err != ESP_OK) return err;
    err = i2c_master_transmit_receive(device, &reg, 1, data, size, 100);
    i2c_master_bus_rm_device(device);
    return err;
}

static void diag_charger(void) {
    uint8_t reg[0x15];
    for(size_t i = 0; i < sizeof(reg); i++) {
        TRY(diag_i2c_read(BOARD_I2C_ADDR_BQ25896, i, &reg[i], 1));
    }
    printf("  BQ25896 registers:");
    for(size_t i = 0; i < sizeof(reg); i++) {
        printf(" %02x", reg[i]);
    }
    printf("\n");
    static const char* const charge[] = {"not charging", "pre-charge", "fast charge", "done"};
    printf("    part number %d (BQ25896 is 0)\n", (reg[0x14] >> 3) & 7);
    printf("    input limit %d mA, HIZ %d\n", 100 + (reg[0x00] & 0x3F) * 50, reg[0x00] >> 7);
    printf(
        "    charge enabled %d, current limit %d mA, voltage limit %d mV\n",
        (reg[0x03] >> 4) & 1,
        (reg[0x04] & 0x7F) * 64,
        3840 + (reg[0x06] >> 2) * 16);
    printf(
        "    I2C watchdog setting %d, VBUS status %d, %s, faults 0x%02x\n",
        (reg[0x07] >> 4) & 3,
        reg[0x0B] >> 5,
        charge[(reg[0x0B] >> 3) & 3],
        reg[0x0C]);
}

/* w: the only check that changes a setting. It lasts until the charger loses power. */
static void diag_charge_limit(void) {
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_I2C_ADDR_BQ25896,
        .scl_speed_hz = 100000,
    };
    uint8_t before, after;
    TRY(diag_i2c_read(BOARD_I2C_ADDR_BQ25896, 0x04, &before, 1));
    /* ICHG in 64 mA steps, bit 7 is an unrelated setting */
    const uint8_t data[] = {0x04, (before & 0x80) | (BOARD_CHARGE_LIMIT_MA / 64)};
    i2c_master_dev_handle_t device;
    TRY(i2c_master_bus_add_device(diag_i2c, &config, &device));
    const esp_err_t err = i2c_master_transmit(device, data, sizeof(data), 100);
    i2c_master_bus_rm_device(device);
    TRY(err);
    TRY(diag_i2c_read(BOARD_I2C_ADDR_BQ25896, 0x04, &after, 1));
    printf("  charge current limit %d mA -> %d mA\n", (before & 0x7F) * 64, (after & 0x7F) * 64);
}

static void diag_gauge(void) {
    static const struct {
        uint8_t reg;
        const char* name;
        const char* unit;
    } words[] = {
        {0x06, "temperature", "x0.1 K"},
        {0x08, "voltage", "mV"},
        {0x0A, "battery status", ""},
        {0x0C, "current", "mA"},
        {0x10, "remaining", "mAh"},
        {0x12, "full charge", "mAh"},
        {0x2C, "state of charge", "%"},
        {0x2E, "state of health", "%"},
        {0x3A, "operation status", ""},
        {0x3C, "design capacity", "mAh (battery is 1300)"},
    };
    printf("  BQ27220:\n");
    for(size_t i = 0; i < COUNT_OF(words); i++) {
        uint8_t data[2];
        TRY(diag_i2c_read(BOARD_I2C_ADDR_BQ27220, words[i].reg, data, 2));
        const int16_t value = (int16_t)(data[0] | (data[1] << 8));
        printf("    %-16s %d (0x%04x) %s\n", words[i].name, value, (uint16_t)value, words[i].unit);
    }
}

static void diag_pn532(void) {
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_I2C_ADDR_PN532,
        .scl_speed_hz = 100000,
        .scl_wait_us = 20000, /* it stretches the clock while waking up */
    };
    i2c_master_dev_handle_t device;
    TRY(i2c_master_bus_add_device(diag_i2c, &config, &device));

    static const uint8_t get_version[] = {0x00, 0x00, 0xFF, 0x02, 0xFE, 0xD4, 0x02, 0x2A, 0x00};
    uint8_t data[14] = {0};
    esp_err_t err = i2c_master_transmit(device, get_version, sizeof(get_version), 100);
    /* First answer is the ACK frame, second one the response */
    for(size_t frame = 0; frame < 2 && err == ESP_OK; frame++) {
        for(size_t i = 0; i < 20; i++) {
            furi_delay_ms(5);
            err = i2c_master_receive(device, data, sizeof(data), 100);
            if(err == ESP_OK && data[0] == 0x01) break;
        }
    }
    i2c_master_bus_rm_device(device);
    TRY(err);
    printf("  PN532 raw:");
    for(size_t i = 0; i < sizeof(data); i++) {
        printf(" %02x", data[i]);
    }
    /* ready, 00 00 ff, len, lcs, d5 03, IC, version, revision, support */
    printf("\n    IC 0x%02x (PN532 is 0x32), firmware %d.%d\n", data[8], data[9], data[10]);
}

static void diag_i2c_all(void) {
    printf("  devices:");
    for(uint8_t address = 0x08; address < 0x78; address++) {
        if(i2c_master_probe(diag_i2c, address, 50) == ESP_OK) printf(" 0x%02x", address);
    }
    printf(" (expected 0x24 0x55 0x6b)\n");
    diag_charger();
    diag_gauge();
    diag_pn532();
}

/* c: CC1101 and its antenna switch, n: nRF24. Receive only. */

static uint8_t diag_spi_transfer(spi_device_handle_t device, uint8_t first, uint8_t second) {
    spi_transaction_t transaction = {
        .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
        .length = 16,
        .tx_data = {first, second},
    };
    furi_check(spi_device_polling_transmit(device, &transaction) == ESP_OK);
    return transaction.rx_data[1];
}

static spi_device_handle_t diag_spi_add(int cs) {
    const spi_device_interface_config_t config = {
        .clock_speed_hz = 2 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = cs,
        .queue_size = 1,
        .cs_ena_pretrans = 8, /* time for the CC1101 crystal to report ready */
    };
    spi_device_handle_t device;
    furi_check(spi_bus_add_device(DIAG_SPI_HOST, &config, &device) == ESP_OK);
    return device;
}

static void diag_spi_remove(spi_device_handle_t device, int cs) {
    spi_bus_remove_device(device);
    diag_output(cs, 1); /* removing the device releases the pin */
}

static void diag_cc1101(void) {
    spi_device_handle_t cc = diag_spi_add(BOARD_PIN_CC1101_CS);
    diag_spi_transfer(cc, 0x30, 0x3D); /* SRES, SNOP */
    furi_delay_ms(5);

    const uint8_t part = diag_spi_transfer(cc, 0x30 | 0xC0, 0);
    const uint8_t version = diag_spi_transfer(cc, 0x31 | 0xC0, 0);
    printf("  CC1101 part 0x%02x version 0x%02x (expected 0x00, 0x14 or 0x04)\n", part, version);

    diag_spi_transfer(cc, 0x0A, 0x5A); /* scratch write and read back, CHANNR */
    const uint8_t readback = diag_spi_transfer(cc, 0x0A | 0x80, 0);
    diag_spi_transfer(cc, 0x0A, 0x00);
    printf("  register write/read %s (0x%02x)\n", readback == 0x5A ? "ok" : "FAILED", readback);

    static const struct {
        const char* name;
        int sw1, sw0;
    } paths[] = {{"315", 1, 0}, {"434", 1, 1}, {"868/915", 0, 1}};
    static const float bands[] = {315.0f, 433.92f, 868.35f, 915.0f};

    if(readback == 0x5A) {
        printf("  RSSI, dBm. A signal or noise should be strongest on the matching path:\n");
        printf("    path      315.00  433.92  868.35  915.00\n");
        for(size_t p = 0; p < COUNT_OF(paths); p++) {
            diag_output(BOARD_PIN_CC1101_SW1, paths[p].sw1);
            diag_output(BOARD_PIN_CC1101_SW0, paths[p].sw0);
            printf("    %-8s", paths[p].name);
            for(size_t b = 0; b < COUNT_OF(bands); b++) {
                const uint32_t freq = (uint32_t)(bands[b] * 65536.0f / 26.0f);
                diag_spi_transfer(cc, 0x36, 0x3D); /* SIDLE */
                diag_spi_transfer(cc, 0x0D, freq >> 16);
                diag_spi_transfer(cc, 0x0E, freq >> 8);
                diag_spi_transfer(cc, 0x0F, freq);
                diag_spi_transfer(cc, 0x18, 0x18); /* calibrate when leaving idle */
                diag_spi_transfer(cc, 0x34, 0x3D); /* SRX */
                furi_delay_ms(5);
                int32_t sum = 0;
                for(size_t i = 0; i < 32; i++) {
                    sum += (int8_t)diag_spi_transfer(cc, 0x34 | 0xC0, 0);
                    furi_delay_ms(1);
                }
                printf("  %6.1f", (double)((float)sum / 32.0f / 2.0f - 74.0f));
            }
            printf("\n");
        }
    }
    diag_spi_transfer(cc, 0x36, 0x39); /* SIDLE, SPWD */
    diag_spi_remove(cc, BOARD_PIN_CC1101_CS);
}

static void diag_nrf24(void) {
    spi_device_handle_t nrf = diag_spi_add(BOARD_PIN_NRF24_CS);
    const uint8_t config = diag_spi_transfer(nrf, 0x00, 0xFF);
    const uint8_t aw = diag_spi_transfer(nrf, 0x03, 0xFF);
    const uint8_t status = diag_spi_transfer(nrf, 0x07, 0xFF);
    diag_spi_remove(nrf, BOARD_PIN_NRF24_CS);
    printf("  nRF24 CONFIG 0x%02x SETUP_AW 0x%02x STATUS 0x%02x", config, aw, status);
    printf(" (reset values 0x08 0x03 0x0e, all 0x00 or 0xff: not there)\n");
}

/* s: microSD, read only */

static void diag_sd_list(const char* path, int depth) {
    DIR* dir = opendir(path);
    if(!dir) return;
    struct dirent* entry;
    while((entry = readdir(dir)) != NULL) {
        char child[320];
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        struct stat info = {};
        stat(child, &info);
        if(entry->d_type == DT_DIR) {
            printf("  %s/\n", child);
            if(depth > 1) diag_sd_list(child, depth - 1);
        } else {
            printf("  %s (%ld bytes)\n", child, info.st_size);
        }
    }
    closedir(dir);
}

static void diag_sd(void) {
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = DIAG_SPI_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = DIAG_SPI_HOST;
    slot.gpio_cs = BOARD_PIN_SD_CS;
    const esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 2,
    };
    sdmmc_card_t* card = NULL;
    const esp_err_t err = esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &mount, &card);
    diag_output(BOARD_PIN_SD_CS, 1);
    TRY(err);
    printf(
        "  %llu MB, %s\n",
        (uint64_t)card->csd.capacity * card->csd.sector_size / 1000000,
        card->cid.name);
    diag_sd_list("/sd", 2);
    /* The card has to keep its CS while mounted */
    esp_vfs_fat_sdcard_unmount("/sd", card);
    diag_output(BOARD_PIN_SD_CS, 1);
    printf("  mounted and unmounted, FAT file system found\n");
}

/* l/L/x/a: display and the GPIO40 question */

static uint16_t diag_rgb(uint8_t r, uint8_t g, uint8_t b) {
    const uint16_t color = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return (color >> 8) | (color << 8); /* the panel wants the high byte first */
}

static void diag_lcd_pattern(void) {
    uint16_t* lines =
        heap_caps_malloc(BOARD_LCD_WIDTH * DIAG_LINES * sizeof(uint16_t), MALLOC_CAP_DMA);
    furi_check(lines);
    static const uint8_t bars[8][3] = {
        {255, 255, 255},
        {255, 255, 0},
        {0, 255, 255},
        {0, 255, 0},
        {255, 0, 255},
        {255, 0, 0},
        {0, 0, 255},
        {0, 0, 0}};

    for(int y0 = 0; y0 < BOARD_LCD_HEIGHT; y0 += DIAG_LINES) {
        const int y1 = MIN(y0 + DIAG_LINES, BOARD_LCD_HEIGHT);
        for(int y = y0; y < y1; y++) {
            for(int x = 0; x < BOARD_LCD_WIDTH; x++) {
                const uint8_t* c = bars[x * 8 / BOARD_LCD_WIDTH];
                uint16_t color = diag_rgb(c[0], c[1], c[2]);
                /* White outline: missing or doubled edges reveal a wrong gap */
                if(x == 0 || y == 0 || x == BOARD_LCD_WIDTH - 1 || y == BOARD_LCD_HEIGHT - 1) {
                    color = 0xFFFF;
                }
                /* Red block marks the top left corner */
                if(x > 3 && x < 24 && y > 3 && y < 24) color = diag_rgb(255, 0, 0);
                lines[(y - y0) * BOARD_LCD_WIDTH + x] = color;
            }
        }
        esp_lcd_panel_draw_bitmap(diag_lcd, 0, y0, BOARD_LCD_WIDTH, y1, lines);
        furi_delay_ms(5); /* the transfer is asynchronous and shares the buffer */
    }
    heap_caps_free(lines);
}

static void diag_lcd_start(int reset_pin) {
    if(diag_lcd) {
        esp_lcd_panel_del(diag_lcd);
        esp_lcd_panel_io_del(diag_lcd_io);
        diag_lcd = NULL;
        diag_output(BOARD_PIN_LCD_CS, 1);
    }
    gpio_reset_pin(DIAG_PIN_LCD_RST);

    const esp_lcd_panel_io_spi_config_t io = {
        .cs_gpio_num = BOARD_PIN_LCD_CS,
        .dc_gpio_num = BOARD_PIN_LCD_DC,
        .pclk_hz = 40 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .trans_queue_depth = 4,
    };
    TRY(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)DIAG_SPI_HOST, &io, &diag_lcd_io));
    const esp_lcd_panel_dev_config_t panel = {
        .reset_gpio_num = reset_pin,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    TRY(esp_lcd_new_panel_st7789(diag_lcd_io, &panel, &diag_lcd));
    TRY(esp_lcd_panel_reset(diag_lcd)); /* a software reset without a pin */
    TRY(esp_lcd_panel_init(diag_lcd));
    TRY(esp_lcd_panel_invert_color(diag_lcd, true));
    TRY(esp_lcd_panel_swap_xy(diag_lcd, true));
    TRY(esp_lcd_panel_mirror(diag_lcd, false, true));
    TRY(esp_lcd_panel_set_gap(diag_lcd, 0, BOARD_LCD_GAP));
    TRY(esp_lcd_panel_disp_on_off(diag_lcd, true));
    diag_lcd_pattern();
    gpio_set_level(BOARD_PIN_LCD_BL, 1);
    printf(
        "  reset pin %d. LOOK: 8 colour bars, full white outline, red block top left?\n",
        reset_pin);
}

static void diag_gpio40(void) {
    if(!diag_lcd) diag_lcd_start(-1);
    printf("  GPIO40 goes low for 1 s, 3 times. LOOK: does the picture vanish?\n");
    for(size_t i = 0; i < 3; i++) {
        diag_output(DIAG_PIN_LCD_RST, 0);
        printf("  low\n");
        furi_delay_ms(1000);
        gpio_set_level(DIAG_PIN_LCD_RST, 1);
        printf("  high\n");
        furi_delay_ms(1000);
    }
    gpio_reset_pin(DIAG_PIN_LCD_RST);
    printf("  if it stayed: GPIO40 is not the panel reset. If it vanished: it is, press l\n");
}

static void diag_audio(void) {
    if(!diag_lcd) diag_lcd_start(-1);
    printf("  2 s of a quiet 440 Hz tone, LRCLK on GPIO40. LISTEN, and LOOK at the display\n");

    i2s_chan_handle_t channel;
    const i2s_chan_config_t channel_config =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    TRY(i2s_new_channel(&channel_config, &channel, NULL));
    const i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg =
            {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = BOARD_PIN_SPEAKER_BCLK,
                .ws = BOARD_PIN_SPEAKER_LRCLK,
                .dout = BOARD_PIN_SPEAKER_DIN,
                .din = I2S_GPIO_UNUSED,
            },
    };
    TRY(i2s_channel_init_std_mode(channel, &config));
    TRY(i2s_channel_enable(channel));
    int16_t samples[160 * 2];
    for(size_t block = 0; block < 200; block++) {
        for(size_t i = 0; i < 160; i++) {
            const float phase = (float)((block * 160 + i) * 440 % 16000) / 16000.0f;
            samples[i * 2] = samples[i * 2 + 1] =
                (int16_t)(sinf(phase * 2.0f * (float)M_PI) * 3000.0f);
        }
        size_t written;
        i2s_channel_write(channel, samples, sizeof(samples), &written, 1000);
    }
    i2s_channel_disable(channel);
    i2s_del_channel(channel);
    gpio_reset_pin(BOARD_PIN_SPEAKER_LRCLK);
    printf("  done\n");
}

/* e: encoder and buttons, v: is there a battery divider on GPIO4 */

static void diag_encoder(void) {
    printf("  20 s: turn the encoder one detent at a time, push it, press the side button\n");
    static const int8_t steps[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
    uint8_t ab = 0, keys = 0xFF;
    int position = 0, edges = 0, invalid = 0, reported = 0;
    const uint32_t start = furi_get_tick();
    while(furi_get_tick() - start < 20000) {
        const uint8_t now = (gpio_get_level(BOARD_PIN_ENCODER_A) << 1) |
                            gpio_get_level(BOARD_PIN_ENCODER_B);
        if(edges == 0 && keys == 0xFF) ab = (now << 2) | now;
        if(now != (ab & 3)) {
            ab = ((ab << 2) | now) & 0xF;
            edges++;
            if(steps[ab] == 0) invalid++;
            position += steps[ab];
        }
        const uint8_t pressed = (gpio_get_level(BOARD_PIN_ENCODER_KEY) << 1) |
                                gpio_get_level(BOARD_PIN_BUTTON_BACK);
        if(pressed != keys || abs(position - reported) >= 2) {
            printf(
                "    position %d edges %d invalid %d  key %s back %s\n",
                position,
                edges,
                invalid,
                (pressed & 2) ? "up" : "DOWN",
                (pressed & 1) ? "up" : "DOWN");
            keys = pressed;
            reported = position;
        }
        furi_delay_tick(1);
    }
    printf(
        "  %d edges, %d invalid. Edges per detent decide the divider (2 or 4)\n", edges, invalid);
}

static void diag_gpio4_adc(void) {
    printf("  GPIO4 voltage with each pull. A battery divider would hold it at about VBAT/2\n");
    adc_oneshot_unit_handle_t unit;
    const adc_oneshot_unit_init_cfg_t unit_config = {.unit_id = ADC_UNIT_1};
    TRY(adc_oneshot_new_unit(&unit_config, &unit));
    const adc_oneshot_chan_cfg_t channel = {
        .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    static const struct {
        const char* name;
        gpio_pull_mode_t mode;
    } pulls[] = {{"none", GPIO_FLOATING}, {"up", GPIO_PULLUP_ONLY}, {"down", GPIO_PULLDOWN_ONLY}};
    for(size_t i = 0; i < COUNT_OF(pulls); i++) {
        adc_oneshot_config_channel(unit, ADC_CHANNEL_3, &channel);
        gpio_set_pull_mode(BOARD_PIN_ENCODER_A, pulls[i].mode);
        furi_delay_ms(20);
        int raw = -1;
        adc_oneshot_read(unit, ADC_CHANNEL_3, &raw);
        printf(
            "    pull %-5s raw %4d of 4095, about %d mV\n", pulls[i].name, raw, raw * 3100 / 4095);
    }
    adc_oneshot_del_unit(unit);
    gpio_reset_pin(BOARD_PIN_ENCODER_A);
    diag_input(BOARD_PIN_ENCODER_A, GPIO_PULLUP_ONLY);
}

/* z: deep sleep */

static void diag_sleep(void) {
    printf("  deep sleep in 1 s, USB disconnects. Wake with the side button, or after 20 s\n");
    printf(
        "  the display then lights up. Wake causes: 0x%x button, 0x%x timer\n",
        1 << ESP_SLEEP_WAKEUP_EXT0,
        1 << ESP_SLEEP_WAKEUP_TIMER);
    furi_delay_ms(1000);
    gpio_set_level(BOARD_PIN_LCD_BL, 0);
    if(diag_lcd) esp_lcd_panel_disp_sleep(diag_lcd, true);
    diag_output(BOARD_PIN_PWR_EN, 0);
    TRY(esp_sleep_enable_ext0_wakeup(BOARD_PIN_BUTTON_BACK, 0));
    TRY(esp_sleep_enable_timer_wakeup(20ULL * 1000 * 1000));
    esp_deep_sleep_start();
}

static void diag_automatic(void);

static const struct {
    char key;
    const char* name;
    void (*run)(void);
} diag_checks[] = {
    {'0', "everything that needs no eyes or hands: i b c n s v", diag_automatic},
    {'i', "chip, memory, reset reason, pin levels", diag_info},
    {'b', "I2C: scan, charger, fuel gauge, PN532 (read only)", diag_i2c_all},
    {'c', "CC1101: identity, antenna paths (receive only)", diag_cc1101},
    {'n', "nRF24: identity", diag_nrf24},
    {'s', "microSD: mount and list, writes nothing", diag_sd},
    {'v', "GPIO4: battery divider or not", diag_gpio4_adc},
    {'l', "display test, trying GPIO40 as the reset pin", NULL},
    {'L', "display test, no reset pin", NULL},
    {'x', "pull GPIO40 low while the display is on", diag_gpio40},
    {'a', "tone on the speaker while the display is on", diag_audio},
    {'e', "encoder and buttons", diag_encoder},
    {'z', "deep sleep", diag_sleep},
    {'w', "WRITES: set the charge current limit to the value for this battery", diag_charge_limit},
};

static void diag_run(char key) {
    for(size_t i = 0; i < COUNT_OF(diag_checks); i++) {
        if(diag_checks[i].key != key) continue;
        printf("\n[%c] %s\n", key, diag_checks[i].name);
        if(diag_checks[i].run) {
            diag_checks[i].run();
        } else {
            diag_lcd_start(key == 'l' ? DIAG_PIN_LCD_RST : -1);
        }
        printf("[%c] end\n", key);
        return;
    }
    printf("\nT-Embed CC1101 Plus diagnostics, type ! and a key\n");
    for(size_t i = 0; i < COUNT_OF(diag_checks); i++) {
        printf("  %c  %s\n", diag_checks[i].key, diag_checks[i].name);
    }
}

static void diag_automatic(void) {
    for(const char* key = "ibcnsv"; *key; key++) {
        diag_run(*key);
    }
}

int32_t tembed_app(void* context) {
    UNUSED(context);

    diag_board_init();
    if(esp_reset_reason() == ESP_RST_DEEPSLEEP) {
        /* Visible right away, and the cause is still in the log when the host is back */
        diag_lcd_start(-1);
        printf("  woke up, causes 0x%lx\n", esp_sleep_get_wakeup_causes());
    }
    diag_run('?');
    bool prefix = false;
    while(true) {
        const int key = diag_getchar();
        if(key == EOF) {
            furi_delay_ms(20);
        } else {
            if(prefix) diag_run(key);
            prefix = !prefix && key == '!';
        }
        fflush(stdout);
    }
    return 0;
}
