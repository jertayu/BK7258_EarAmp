#include <stdio.h>
#include <string.h>

#include <components/log.h>
#include <driver/adc.h>
#include <driver/gpio.h>
#include <driver/spi.h>
#include <os/os.h>

#include "board_config.h"
#include "bt_manager.h"
#include "gpio_driver.h"
#include "status_screen.h"

#define TAG "screen"

enum {
    LCD_WIDTH = 320,
    LCD_HEIGHT = 172,
    LCD_SLEEP_OUT = 0x11,
    LCD_NORMAL_ON = 0x13,
    LCD_INVERSION_OFF = 0x20,
    LCD_INVERSION_ON = 0x21,
    LCD_DISPLAY_ON = 0x29,
    LCD_COLUMN_ADDRESS = 0x2a,
    LCD_ROW_ADDRESS = 0x2b,
    LCD_MEMORY_WRITE = 0x2c,
    LCD_MEMORY_ACCESS = 0x36,
    LCD_PIXEL_FORMAT = 0x3a,
    BATTERY_INTERVAL_MS = 5000,
};

static const gpio_id_t lcd_power = GPIO_6;
static const gpio_id_t lcd_reset = GPIO_7;
static const gpio_id_t lcd_backlight = GPIO_9;
static const gpio_id_t lcd_cs = GPIO_3;
static const gpio_id_t lcd_dc = GPIO_5;
static const gpio_id_t battery_enable = GPIO_20;
static const gpio_id_t charger_power_good = GPIO_22;
static const gpio_id_t charger_charging = GPIO_23;
static const spi_id_t lcd_spi = SPI_ID_1;

static uint8_t pixel_line[LCD_WIDTH * 2];
static _Atomic uint16_t battery_sample_mv;
static _Atomic bool lcd_ready;

// 5 x 7 glyphs, in column order with the top pixel in bit 0.
static const uint8_t glyphs['Z' - ' ' + 1][5] = {
    ['%' - ' '] = {0x23, 0x13, 0x08, 0x64, 0x62},
    ['-' - ' '] = {0x08, 0x08, 0x08, 0x08, 0x08},
    ['0' - ' '] = {0x3e, 0x51, 0x49, 0x45, 0x3e},
    ['1' - ' '] = {0x00, 0x42, 0x7f, 0x40, 0x00},
    ['2' - ' '] = {0x42, 0x61, 0x51, 0x49, 0x46},
    ['3' - ' '] = {0x21, 0x41, 0x45, 0x4b, 0x31},
    ['4' - ' '] = {0x18, 0x14, 0x12, 0x7f, 0x10},
    ['5' - ' '] = {0x27, 0x45, 0x45, 0x45, 0x39},
    ['6' - ' '] = {0x3c, 0x4a, 0x49, 0x49, 0x30},
    ['7' - ' '] = {0x01, 0x71, 0x09, 0x05, 0x03},
    ['8' - ' '] = {0x36, 0x49, 0x49, 0x49, 0x36},
    ['9' - ' '] = {0x06, 0x49, 0x49, 0x29, 0x1e},
    ['A' - ' '] = {0x7e, 0x11, 0x11, 0x11, 0x7e},
    ['B' - ' '] = {0x7f, 0x49, 0x49, 0x49, 0x36},
    ['C' - ' '] = {0x3e, 0x41, 0x41, 0x41, 0x22},
    ['D' - ' '] = {0x7f, 0x41, 0x41, 0x22, 0x1c},
    ['E' - ' '] = {0x7f, 0x49, 0x49, 0x49, 0x41},
    ['G' - ' '] = {0x3e, 0x41, 0x49, 0x49, 0x7a},
    ['H' - ' '] = {0x7f, 0x08, 0x08, 0x08, 0x7f},
    ['I' - ' '] = {0x00, 0x41, 0x7f, 0x41, 0x00},
    ['L' - ' '] = {0x7f, 0x40, 0x40, 0x40, 0x40},
    ['N' - ' '] = {0x7f, 0x04, 0x08, 0x10, 0x7f},
    ['O' - ' '] = {0x3e, 0x41, 0x41, 0x41, 0x3e},
    ['P' - ' '] = {0x7f, 0x09, 0x09, 0x09, 0x06},
    ['R' - ' '] = {0x7f, 0x09, 0x19, 0x29, 0x46},
    ['S' - ' '] = {0x46, 0x49, 0x49, 0x49, 0x31},
    ['T' - ' '] = {0x01, 0x01, 0x7f, 0x01, 0x01},
    ['U' - ' '] = {0x3f, 0x40, 0x40, 0x40, 0x3f},
    ['V' - ' '] = {0x1f, 0x20, 0x40, 0x20, 0x1f},
    ['Y' - ' '] = {0x07, 0x08, 0x70, 0x08, 0x07},
};

bool earamp_a2dp_is_playing(void);
uint8_t earamp_a2dp_volume(void);

static void gpio_output(gpio_id_t pin, bool level)
{
    gpio_dev_unmap(pin);
    bk_gpio_disable_input(pin);
    bk_gpio_set_output_value(pin, level);
    bk_gpio_enable_output(pin);
}

static void spi_command(uint8_t command)
{
    bk_gpio_set_output_low(lcd_dc);
    bk_spi_write_bytes(lcd_spi, &command, 1);
    bk_gpio_set_output_high(lcd_dc);
}

static void lcd_command(uint8_t command, const void *data, size_t size)
{
    bk_gpio_set_output_low(lcd_cs);
    spi_command(command);
    if (size) {
        bk_spi_write_bytes(lcd_spi, data, size);
    }
    bk_gpio_set_output_high(lcd_cs);
}

static void lcd_address(uint8_t command, unsigned first, unsigned last)
{
    const uint8_t data[] = {first >> 8, first, last >> 8, last};
    lcd_command(command, data, sizeof(data));
}

static void begin_pixels(unsigned x, unsigned y, unsigned width, unsigned height)
{
    x += BOARD_LCD_X_OFFSET;
    y += BOARD_LCD_Y_OFFSET;
    lcd_address(LCD_COLUMN_ADDRESS, x, x + width - 1);
    lcd_address(LCD_ROW_ADDRESS, y, y + height - 1);
    bk_gpio_set_output_low(lcd_cs);
    spi_command(LCD_MEMORY_WRITE);
}

static void draw_text(unsigned x, unsigned y, unsigned width, unsigned scale,
                      const char *text, uint16_t color)
{
    begin_pixels(x, y, width, 7 * scale);
    for (unsigned row = 0; row < 7; ++row) {
        memset(pixel_line, 0, width * 2);
        unsigned start = 0;
        for (const char *letter = text; *letter && start + 5 * scale <= width; ++letter) {
            const uint8_t *glyph = glyphs[*letter - ' '];
            for (unsigned col = 0; col < 5; ++col) {
                if ((glyph[col] & (1u << row)) == 0) {
                    continue;
                }
                for (unsigned px = 0; px < scale; ++px) {
                    unsigned offset = (start + col * scale + px) * 2;
                    pixel_line[offset] = color >> 8;
                    pixel_line[offset + 1] = color;
                }
            }
            start += 6 * scale;
        }
        for (unsigned py = 0; py < scale; ++py) {
            bk_spi_write_bytes(lcd_spi, pixel_line, width * 2);
        }
    }
    bk_gpio_set_output_high(lcd_cs);
}

static bk_err_t lcd_init(void)
{
    const spi_config_t spi = {
        .role = SPI_ROLE_MASTER,
        .bit_width = SPI_BIT_WIDTH_8BITS,
        .polarity = SPI_POLARITY_LOW,
        .phase = SPI_PHASE_1ST_EDGE,
        .wire_mode = SPI_4WIRE_MODE,
        .baud_rate = BOARD_LCD_SPI_HZ,
        .bit_order = SPI_MSB_FIRST,
    };
    bk_err_t result = bk_spi_driver_init();
    if (result == BK_OK) {
        result = bk_spi_init(lcd_spi, &spi);
    }
    if (result != BK_OK) {
        return result;
    }

    // SPI1 drives SCK/MOSI. Keep CS asserted across command and pixel data.
    gpio_output(lcd_cs, true);
    gpio_output(lcd_dc, false);
    bk_gpio_set_output_high(lcd_power);
    rtos_delay_milliseconds(20);
    bk_gpio_set_output_high(lcd_reset);
    rtos_delay_milliseconds(120);

    // ST7789 sleep-out and RGB565 sequence as used by Adafruit_ST7789.
    lcd_command(LCD_SLEEP_OUT, NULL, 0);
    rtos_delay_milliseconds(120);
    const uint8_t rgb565 = 0x55;
    const uint8_t landscape = BOARD_LCD_MADCTL;
    lcd_command(LCD_PIXEL_FORMAT, &rgb565, sizeof(rgb565));
    lcd_command(LCD_MEMORY_ACCESS, &landscape, sizeof(landscape));
    lcd_command(BOARD_LCD_INVERT ? LCD_INVERSION_ON : LCD_INVERSION_OFF, NULL, 0);
    lcd_command(LCD_NORMAL_ON, NULL, 0);

    begin_pixels(0, 0, LCD_WIDTH, LCD_HEIGHT);
    for (unsigned row = 0; row < LCD_HEIGHT; ++row) {
        bk_spi_write_bytes(lcd_spi, pixel_line, sizeof(pixel_line));
    }
    bk_gpio_set_output_high(lcd_cs);
    return BK_OK;
}

static uint16_t read_battery_mv(void)
{
    static bool adc_pin_mapped;
    static bool voltage_logged;
    if (!adc_pin_mapped) {
        adc_pin_mapped = bk_adc_chan_init_gpio(ADC_4) == BK_OK;
    }
    if (!adc_pin_mapped || bk_adc_acquire() != BK_OK) {
        return 0;
    }

    adc_config_t config = {
        .chan = ADC_4,
        .adc_mode = ADC_CONTINUOUS_MODE,
        .src_clk = ADC_SCLK_XTAL_26M,
        .clk = 0x30a0c5,
        .steady_ctrl = 7,
        .saturate_mode = ADC_SATURATE_MODE_3,
        .vol_div = ADC_VOL_DIV_NONE,
    };
    unsigned millivolts = 0;
    if (bk_adc_init(ADC_4) == BK_OK) {
        if (bk_adc_set_config(&config) == BK_OK &&
            bk_adc_enable_bypass_clalibration() == BK_OK) {
            bk_gpio_set_output_high(battery_enable);
            rtos_delay_milliseconds(5);
            if (bk_adc_start() == BK_OK) {
                uint16_t raw;
                if (bk_adc_read(&raw, 100) == BK_OK) {
                    millivolts = bk_adc_data_calculate(raw, ADC_4) *
                                 BOARD_BATTERY_SCALE_X1000 / 1000u;
                }
                bk_adc_stop();
            }
            bk_gpio_set_output_low(battery_enable);
        }
        bk_adc_deinit(ADC_4);
    }
    bk_adc_release();

    if (millivolts < BOARD_BATTERY_VALID_MIN_MV || millivolts > BOARD_BATTERY_VALID_MAX_MV) {
        return 0;
    }
    if (!voltage_logged) {
        BK_LOGI(TAG, "battery estimate %u mV\n", millivolts);
        voltage_logged = true;
    }
    return millivolts;
}

static int battery_percent(unsigned millivolts)
{
    if (millivolts == 0) {
        return -1;
    }
    if (millivolts <= BOARD_BATTERY_EMPTY_MV) {
        return 0;
    }
    if (millivolts >= BOARD_BATTERY_FULL_MV) {
        return 100;
    }
    return (millivolts - BOARD_BATTERY_EMPTY_MV) * 100 /
           (BOARD_BATTERY_FULL_MV - BOARD_BATTERY_EMPTY_MV);
}

screen_power_status_t status_screen_get_power(void)
{
    const uint16_t millivolts = battery_sample_mv;
    const charger_status_t charger = bk_gpio_get_input(charger_power_good) ? CHARGER_UNPLUGGED :
        (bk_gpio_get_input(charger_charging) ? CHARGER_USB_PRESENT : CHARGER_CHARGING);
    return (screen_power_status_t){millivolts, battery_percent(millivolts), charger, lcd_ready};
}

static unsigned render_status(unsigned previous)
{
    enum { DISCONNECTED, CONNECTING, CONNECTED, PLAYING };
    static const char *const labels[] = {"DISCONNECTED", "CONNECTING", "CONNECTED", "PLAYING"};
    unsigned state = DISCONNECTED;
    switch (bt_manager_get_connect_state()) {
    case BT_STATE_WAIT_FOR_RECONNECT:
    case BT_STATE_RECONNECTING:
    case BT_STATE_LINK_CONNECTED:
        state = CONNECTING;
        break;
    case BT_STATE_PROFILE_CONNECTED:
        state = earamp_a2dp_is_playing() ? PLAYING : CONNECTED;
        break;
    default:
        break;
    }
    if (state != previous) {
        draw_text(18, 48, 144, 2, labels[state], 0x9e99);
    }
    return state;
}

static void screen_task(void *arg)
{
    (void)arg;
    const bk_err_t result = lcd_init();
    const bool display_available = result == BK_OK;
    if (display_available) {
        draw_text(18, 18, 162, 3, "BLUETOOTH", 0xffff);
    } else {
        BK_LOGE(TAG, "SPI1 init failed: %d\n", result);
    }

    unsigned previous_state = 255;
    int previous_volume = -1;
    int previous_battery = -2;
    int previous_charger = -1;
    uint32_t last_sample = rtos_get_time() - BATTERY_INTERVAL_MS;
    bool first_frame = display_available;
    for (;;) {
        uint32_t now = rtos_get_time();
        if (!first_frame && now - last_sample >= BATTERY_INTERVAL_MS) {
            battery_sample_mv = read_battery_mv();
            last_sample = now;
        }
        if (!display_available) {
            rtos_delay_milliseconds(BATTERY_INTERVAL_MS);
            continue;
        }

        char label[12];
        previous_state = render_status(previous_state);

        int volume = (earamp_a2dp_volume() * 100 + 63) / 127;
        if (volume != previous_volume) {
            snprintf(label, sizeof(label), "VOL %d%%", volume);
            draw_text(18, 79, 200, 4, label, 0xffff);
            previous_volume = volume;
        }

        const screen_power_status_t power = status_screen_get_power();
        int battery = power.battery_percent;
        if (battery != previous_battery) {
            if (battery < 0) {
                strcpy(label, "BAT --");
            } else {
                snprintf(label, sizeof(label), "BAT %d%%", battery);
            }
            draw_text(18, 134, 110, 2, label, 0x9e99);
            previous_battery = battery;
        }

        const char *const charger_labels[] = {"", "USB", "CHG"};
        int charger = power.charger;
        if (charger != previous_charger) {
            draw_text(262, 134, 36, 2, charger_labels[charger], 0x9e99);
            previous_charger = charger;
        }
        if (first_frame) {
            lcd_command(LCD_DISPLAY_ON, NULL, 0);
            rtos_delay_milliseconds(20);
            bk_gpio_set_output_value(lcd_backlight, !BOARD_LCD_BACKLIGHT_ON);
            lcd_ready = true;
            BK_LOGI(TAG, "ST7789 %ux%u ready\n", LCD_WIDTH, LCD_HEIGHT);
            first_frame = false;
        }
        rtos_delay_milliseconds(100);
    }
}

void status_screen_start(void)
{
    gpio_output(lcd_power, false);
    gpio_output(lcd_reset, false);
    gpio_output(lcd_backlight, true);
    gpio_output(battery_enable, false);
    gpio_dev_unmap(charger_power_good);
    gpio_dev_unmap(charger_charging);
    bk_gpio_disable_output(charger_power_good);
    bk_gpio_disable_output(charger_charging);
    bk_gpio_enable_input(charger_power_good);
    bk_gpio_enable_input(charger_charging);

    static beken_thread_t screen_thread;
    if (rtos_create_thread(&screen_thread, 4, "earamp_screen", screen_task, 3072, NULL) != BK_OK) {
        BK_LOGE(TAG, "screen task could not start\n");
    }
}
