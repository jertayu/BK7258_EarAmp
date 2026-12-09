#include "cs43198.h"

#include <stddef.h>
#include <string.h>

#include <components/log.h>
#include <driver/i2c.h>
#include <os/os.h>

#include "board_config.h"

#if BOARD_DAC_GPIO_I2C
#include <bk_misc.h>
#include <driver/gpio.h>
#endif

#define TAG "audio_dac"
#define DAC_BUS I2C_ID_1
#define DAC_ADDRESS 0x30
#define I2C_TIMEOUT_MS 20
#if BOARD_DAC_GPIO_I2C
#define DAC_I2C_TRANSPORT "GPIO I2C"
#define I2C_HALF_PERIOD_US 8
#define I2C_DATA_HOLD_US 1
#else
#define DAC_I2C_TRANSPORT "I2C1"
#endif

static _Atomic uint8_t detected_model;

uint8_t cs43198_detected_model(void)
{
    return detected_model;
}

enum {
    DEVICE_ID = 0x010000,
    SYSTEM_CLOCK = 0x010006,
    ASP_SAMPLE_RATE = 0x01000b,
    SERIAL_SAMPLE_SIZE = 0x01000c,
    PAD_INTERFACE = 0x01000d,
    POP_CONTROL = 0x010010,
    POWER_DOWN = 0x020000,
    PLL_START = 0x030001,
    PLL_FRAC_LOW = 0x030002,
    PLL_FRAC_MID = 0x030003,
    PLL_FRAC_HIGH = 0x030004,
    PLL_INTEGER = 0x030005,
    PLL_OUT_DIV = 0x030008,
    PLL_CAL_RATIO = 0x03000a,
    PLL_MODE = 0x03001b,
    PLL_REF_DIV = 0x040002,
    ASP_NUMERATOR = 0x040010,
    ASP_DENOMINATOR = 0x040012,
    ASP_LRCK_HIGH = 0x040014,
    ASP_LRCK_PERIOD = 0x040016,
    ASP_CLOCK = 0x040018,
    ASP_FRAME = 0x040019,
    ASP_CHANNEL_1 = 0x05000a,
    ASP_CHANNEL_2 = 0x05000b,
    ANALOG_OUTPUT = 0x080000,
    OUTPUT_RAMP = 0x080032,
    PCM_FILTER = 0x090000,
    PCM_VOLUME_A = 0x090002,
    PCM_PATH = 0x090003,
    CLASS_H_CONTROL = 0x0b0000,
    INTERRUPT_STATUS = 0x0f0000,
    INTERRUPT_MASK = 0x0f0010,
};

enum {
    PDN_HP = 0x10,
    PDN_PLL = 0x04,
    PDN_ASP = 0x40,
    PDN_DONE = 0x01,
    PLL_ERROR = 0x02,
    PLL_READY = 0x04,
    PCM_RAMP_DOWN = 0x80,
    PCM_LINK_VOLUME = 0x40,
    PCM_SOFT_RAMP = 0x20,
    CLASS_FIXED_VP = 0x04,
    CLASS_HIGH_VOLTAGE = 0x02,
};

typedef struct {
    uint32_t address;
    uint8_t value;
} dac_register_t;

#if BOARD_DAC_GPIO_I2C
static void gpio_i2c_line(gpio_id_t pin, bool release)
{
    if (release) {
        bk_gpio_disable_output(pin);
    } else {
        bk_gpio_enable_output(pin);
    }
}

static int gpio_i2c_bit(bool release_sda)
{
    gpio_i2c_line(BOARD_DAC_SDA, release_sda);
    bk_delay_us(I2C_HALF_PERIOD_US);
    gpio_i2c_line(BOARD_DAC_SCL, true);
    bk_delay_us(I2C_HALF_PERIOD_US);
    const int bit = bk_gpio_get_input(BOARD_DAC_SCL) ? bk_gpio_get_input(BOARD_DAC_SDA) : -1;
    gpio_i2c_line(BOARD_DAC_SCL, false);
    // Keep SDA stable through the SCL falling edge at the DAC.
    bk_delay_us(I2C_DATA_HOLD_US);
    return bit;
}

static bool gpio_i2c_send(uint8_t byte)
{
    for (unsigned mask = 0x80; mask; mask >>= 1) {
        const bool high = (byte & mask) != 0;
        if (gpio_i2c_bit(high) != high) {
            BK_LOGE(TAG, "GPIO I2C could not drive byte 0x%02x, bit mask 0x%02x\n", byte, mask);
            return false;
        }
    }
    const int ack = gpio_i2c_bit(true);
    if (ack != 0) {
        BK_LOGE(TAG, "GPIO I2C byte 0x%02x: %s\n", byte, ack < 0 ? "SCL held low" : "NACK");
    }
    return ack == 0;
}

static void gpio_i2c_start(void)
{
    gpio_i2c_line(BOARD_DAC_SDA, false);
    bk_delay_us(I2C_HALF_PERIOD_US);
    gpio_i2c_line(BOARD_DAC_SCL, false);
    bk_delay_us(I2C_DATA_HOLD_US);
}

static void gpio_i2c_stop(void)
{
    gpio_i2c_line(BOARD_DAC_SDA, false);
    bk_delay_us(I2C_HALF_PERIOD_US);
    gpio_i2c_line(BOARD_DAC_SCL, true);
    bk_delay_us(I2C_HALF_PERIOD_US);
    gpio_i2c_line(BOARD_DAC_SDA, true);
    bk_delay_us(I2C_HALF_PERIOD_US);
}

void cs43198_gpio_waveform(void)
{
    for (unsigned frame = 0; frame < 10; ++frame) {
        gpio_i2c_start();
        for (unsigned mask = 0x80; mask; mask >>= 1) {
            (void)gpio_i2c_bit(((DAC_ADDRESS << 1) & mask) != 0);
        }
        (void)gpio_i2c_bit(true);
        gpio_i2c_stop();
        rtos_delay_milliseconds(50);
    }
}

static bk_err_t gpio_i2c_transfer(uint8_t device_address, const uint8_t *tx, uint8_t *rx, uint32_t count)
{
    if (!bk_gpio_get_input(BOARD_DAC_SCL) || !bk_gpio_get_input(BOARD_DAC_SDA)) {
        BK_LOGE(TAG, "GPIO I2C bus is not idle before START\n");
        return BK_FAIL;
    }
    gpio_i2c_start();

    bool ok = gpio_i2c_send((device_address << 1) | (rx != NULL));
    for (uint32_t index = 0; ok && index < count; ++index) {
        if (tx) {
            ok = gpio_i2c_send(tx[index]);
        } else {
            uint8_t byte = 0;
            for (unsigned bit = 0; bit < 8; ++bit) {
                const int value = gpio_i2c_bit(true);
                if (value < 0) {
                    BK_LOGE(TAG, "GPIO I2C SCL held low while reading byte %u\n", (unsigned)index);
                    ok = false;
                    break;
                }
                byte = (byte << 1) | value;
            }
            if (ok) {
                rx[index] = byte;
                const bool last_byte = index + 1 == count;
                ok = gpio_i2c_bit(last_byte) == last_byte;
            }
        }
    }

    gpio_i2c_stop();
    return ok ? BK_OK : BK_FAIL;
}
#endif

static bk_err_t dac_write(uint32_t address, uint8_t value)
{
    const uint8_t message[] = {address >> 16, address >> 8, address, 0, value};
#if BOARD_DAC_GPIO_I2C
    const bk_err_t result = gpio_i2c_transfer(DAC_ADDRESS, message, NULL, sizeof(message));
#else
    const bk_err_t result = bk_i2c_master_write(DAC_BUS, DAC_ADDRESS, message,
                                                sizeof(message), I2C_TIMEOUT_MS);
#endif
    if (result != BK_OK) {
        BK_LOGE(TAG, "write 0x%06x failed: %d\n", (unsigned)address, result);
    }
    return result;
}

static bk_err_t dac_read_bytes(uint8_t device_address, uint32_t address, uint8_t *values, uint32_t count)
{
    // Cirrus I2C read preamble: set the 24-bit MAP and enable auto-increment.
    const uint8_t preamble[] = {address >> 16, address >> 8, address, 1};
#if BOARD_DAC_GPIO_I2C
    bk_err_t result = gpio_i2c_transfer(device_address, preamble, NULL, sizeof(preamble));
#else
    bk_err_t result = bk_i2c_master_write(DAC_BUS, device_address, preamble,
                                          sizeof(preamble), I2C_TIMEOUT_MS);
#endif
    if (result != BK_OK) {
        BK_LOGE(TAG, "%s 0x%02x preamble for 0x%06x failed: %d\n",
                DAC_I2C_TRANSPORT, device_address, (unsigned)address, result);
        return result;
    }
#if BOARD_DAC_GPIO_I2C
    result = gpio_i2c_transfer(device_address, NULL, values, count);
#else
    result = bk_i2c_master_read(DAC_BUS, device_address, values, count, I2C_TIMEOUT_MS);
#endif
    if (result != BK_OK) {
        BK_LOGE(TAG, "%s 0x%02x data read at 0x%06x failed: %d\n",
                DAC_I2C_TRANSPORT, device_address, (unsigned)address, result);
    }
    return result;
}

static bk_err_t dac_read(uint32_t address, uint8_t *value)
{
    return dac_read_bytes(DAC_ADDRESS, address, value, 1);
}

static bk_err_t write_registers(const dac_register_t *registers, size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        const bk_err_t result = dac_write(registers[index].address, registers[index].value);
        if (result != BK_OK) {
            return result;
        }
    }
    return BK_OK;
}

static bk_err_t wait_status(uint8_t ready, uint8_t error, unsigned attempts)
{
    for (unsigned index = 0; index < attempts; ++index) {
        uint8_t status;
        const bk_err_t result = dac_read(INTERRUPT_STATUS, &status);
        if (result != BK_OK || (status & error)) {
            return BK_FAIL;
        }
        if (status & ready) {
            return BK_OK;
        }
        rtos_delay_milliseconds(2);
    }
    BK_LOGE(TAG, "timeout waiting for status 0x%02x\n", ready);
    return BK_FAIL;
}

static bk_err_t set_power(uint8_t mask, bool down)
{
    uint8_t power;
    const bk_err_t result = dac_read(POWER_DOWN, &power);
    if (result != BK_OK) {
        return result;
    }
    return dac_write(POWER_DOWN, down ? power | mask : power & ~mask);
}

static unsigned dac_device_id(const uint8_t id[3])
{
    return ((unsigned)id[0] << 12) | ((unsigned)id[1] << 4) | (id[2] >> 4);
}

bk_err_t cs43198_scan_addresses(void)
{
    bool found = false;
    // The DAC's ADR strap selects one of these four addresses.
    for (uint8_t address = 0x30; address <= 0x33; ++address) {
        uint8_t id[3] = {0xff, 0xff, 0xff};
        if (dac_read_bytes(address, DEVICE_ID, id, sizeof(id)) == BK_OK) {
            BK_LOGI(TAG, "DAC scan 0x%02x: ID bytes %02x %02x %02x\n", address, id[0], id[1], id[2]);
            const unsigned model = dac_device_id(id);
            found |= model == 0x43131 || model == 0x43198;
        }
    }
    if (!found) {
        BK_LOGE(TAG, "DAC scan 0x30-0x33: no valid CS43131 or CS43198 ID\n");
    }
    return found ? BK_OK : BK_FAIL;
}

bk_err_t cs43198_probe(void)
{
    static const uint8_t untouched[] = {0xa5, 0x5a, 0xc3};
    uint8_t id[sizeof(untouched)];
    memcpy(id, untouched, sizeof(id));
    detected_model = 0;
    const bk_err_t result = dac_read_bytes(DAC_ADDRESS, DEVICE_ID, id, sizeof(id));
    if (result != BK_OK) {
        return result;
    }
    if (memcmp(id, untouched, sizeof(id)) == 0) {
        BK_LOGE(TAG, "%s 0x%02x completed without updating DAC ID buffer\n", DAC_I2C_TRANSPORT, DAC_ADDRESS);
        return BK_FAIL;
    }
    const unsigned device_id = dac_device_id(id);
    if (device_id != 0x43131 && device_id != 0x43198) {
        detected_model = 0xff;
        BK_LOGE(TAG, "unexpected device ID %02x %02x %02x at %s 0x%02x\n",
                id[0], id[1], id[2], DAC_I2C_TRANSPORT, DAC_ADDRESS);
        return BK_FAIL;
    }
    detected_model = device_id == 0x43131 ? 31 : 98;
    BK_LOGI(TAG, "CS%05x detected, ID bytes %02x %02x %02x\n", device_id, id[0], id[1], id[2]);
    return BK_OK;
}

bk_err_t cs43198_prepare(uint32_t sample_rate, uint8_t attenuation)
{
    const bk_err_t probe_result = cs43198_probe();
    if (probe_result != BK_OK) {
        return probe_result;
    }
    BK_LOGI(TAG, "configuring sample rate %u\n", (unsigned)sample_rate);

    if (sample_rate == 44100) {
        // DS1156F2 Table 4-5, external 24.576 MHz to 22.5792 MHz.
        const dac_register_t pll[] = {
            {PLL_REF_DIV, 3}, {PLL_OUT_DIV, 0x0a},
            {PLL_FRAC_LOW, 0}, {PLL_FRAC_MID, 0}, {PLL_FRAC_HIGH, 0x80},
            {PLL_INTEGER, 0x49}, {PLL_MODE, 0x13}, {PLL_CAL_RATIO, 118},
            {INTERRUPT_MASK, 0xf9}, {PLL_START, 1},
        };
        uint8_t status;
        if (set_power(PDN_PLL, false) != BK_OK ||
            dac_read(INTERRUPT_STATUS, &status) != BK_OK ||
            write_registers(pll, sizeof(pll) / sizeof(pll[0])) != BK_OK ||
            wait_status(PLL_READY, PLL_ERROR, 10) != BK_OK) {
            return BK_FAIL;
        }
    }

    // Switch away from RCO, then allow the specified 150 us before another I2C access.
    if (dac_write(SYSTEM_CLOCK, sample_rate == 44100 ? 0x05 : 0x00) != BK_OK) {
        return BK_FAIL;
    }
    rtos_delay_milliseconds(2);

    // DS1156F2 Example 5-5, I2S master, 64 clocks per stereo frame.
    const dac_register_t format[] = {
        {ASP_SAMPLE_RATE, sample_rate == 44100 ? 1 : 2},
        {SERIAL_SAMPLE_SIZE, 0x04},
        {ASP_NUMERATOR, 1}, {ASP_DENOMINATOR, 8},
        {ASP_LRCK_HIGH, 31}, {ASP_LRCK_PERIOD, 63},
        {ASP_CLOCK, 0x1c}, {ASP_FRAME, 0x0a},
        {ASP_CHANNEL_1, 0x07}, {ASP_CHANNEL_2, 0x0f},
        {PCM_FILTER, 0x02}, {PCM_VOLUME_A, attenuation},
        {PCM_PATH, PCM_RAMP_DOWN | PCM_LINK_VOLUME | PCM_SOFT_RAMP},
        {CLASS_H_CONTROL, CLASS_FIXED_VP | CLASS_HIGH_VOLTAGE},
        {ANALOG_OUTPUT, 0x30}, // CS43131: keep the grounded HPIN inputs switched off.
        {PAD_INTERFACE, 0x02},
    };
    return write_registers(format, sizeof(format) / sizeof(format[0]));
}

bk_err_t cs43198_enable_output(void)
{
    // DS1156F2 Example 5-3, internal charge-pump PCM output start.
    const dac_register_t start[] = {{POP_CONTROL, 0x99}, {OUTPUT_RAMP, 0x20}};
    if (write_registers(start, sizeof(start) / sizeof(start[0])) != BK_OK ||
        set_power(PDN_ASP, false) != BK_OK || set_power(PDN_HP, false) != BK_OK) {
        return BK_FAIL;
    }
    rtos_delay_milliseconds(15);
    const dac_register_t complete[] = {{OUTPUT_RAMP, 0}, {POP_CONTROL, 0}};
    return write_registers(complete, sizeof(complete) / sizeof(complete[0]));
}

bk_err_t cs43198_set_volume(uint8_t attenuation)
{
    return dac_write(PCM_VOLUME_A, attenuation);
}

bk_err_t cs43198_disable_output(void)
{
    uint8_t status;
    if (dac_read(INTERRUPT_STATUS, &status) != BK_OK ||
        dac_write(INTERRUPT_MASK, 0xfe) != BK_OK ||
        set_power(PDN_HP, true) != BK_OK || wait_status(PDN_DONE, 0, 20) != BK_OK) {
        return BK_FAIL;
    }
    return set_power(PDN_ASP, true);
}
