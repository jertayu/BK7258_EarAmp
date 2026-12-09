#include "headphone_audio.h"

#include <stdbool.h>

#include <components/log.h>
#include <driver/gpio.h>
#include <driver/i2c.h>
#include <driver/i2s.h>
#include <os/os.h>
#include <soc/soc.h>

#include "board_config.h"
#include "cs43198.h"
#include "gpio_driver.h"

#if BOARD_DAC_GPIO_I2C
#include <bk_misc.h>
#endif

#define TAG "headphone"
#define DMA_BYTES 16384
#define PCM_BLOCK_FRAMES 128
#define PCM_FRAME_BYTES (2 * sizeof(uint32_t))
#define ATTENUATION_MUTED UINT8_MAX

static const gpio_id_t raw_enable = GPIO_36;
static const gpio_id_t vp_enable = GPIO_34;
static const gpio_id_t dac_rails_enable = GPIO_53;
static const gpio_id_t amp_rails_enable = GPIO_31;
static const gpio_id_t amp_left_enable = GPIO_12;
static const gpio_id_t amp_right_enable = GPIO_37;
static const gpio_id_t dac_reset = GPIO_26;
static const gpio_id_t dac_io_enable = GPIO_13;

static RingBufferContext *dma_buffer;
static bool audio_open;
static bool i2s_initialized;
static _Atomic bool dac_rails_on;
static _Atomic bool dac_enabled;
static _Atomic bool amp_enabled;
static _Atomic uint8_t attenuation = BOARD_DEFAULT_ATTENUATION;
static uint8_t applied_attenuation;
static _Atomic bool applied_mute = true;
static uint32_t silence[PCM_BLOCK_FRAMES * 2];
static unsigned fade_frames;
static unsigned fade_in_remaining;
static int16_t tail_left;
static int16_t tail_right;
static _Atomic uint32_t underruns;
static _Atomic uint32_t overruns;
static _Atomic uint16_t requested_sample_rate;
static _Atomic uint8_t output_state;

headphone_status_t headphone_audio_get_status(void)
{
    const bool amp_on = amp_enabled;
    return (headphone_status_t){
        .underruns = underruns,
        .overruns = overruns,
        .sample_rate = requested_sample_rate,
        .state = output_state,
        .dac_rails_requested = dac_rails_on,
        .dac_enabled = dac_enabled,
        .amp_enabled = amp_on,
        .muted = !amp_on || applied_mute,
    };
}

static void output(gpio_id_t pin, bool value)
{
    gpio_dev_unmap(pin);
    bk_gpio_disable_input(pin);
    bk_gpio_set_output_value(pin, value);
    bk_gpio_enable_output(pin);
}

static void start_dac_power(void)
{
    bk_gpio_set_output_low(dac_reset);
    if (!dac_rails_on) {
        bk_gpio_set_output_high(raw_enable);
        rtos_delay_milliseconds(BOARD_RAW_RAIL_SETTLE_MS);
        bk_gpio_set_output_high(vp_enable);
        rtos_delay_milliseconds(BOARD_VP_SETTLE_MS);
        bk_gpio_set_output_high(dac_rails_enable);
        rtos_delay_milliseconds(BOARD_DAC_RAIL_SETTLE_MS);
        dac_rails_on = true;
    }
    bk_gpio_set_output_high(dac_io_enable);
    rtos_delay_milliseconds(BOARD_DAC_RESET_LOW_MS);
    bk_gpio_set_output_high(dac_reset);
    rtos_delay_milliseconds(BOARD_DAC_RESET_RELEASE_MS);
}

static void stop_dac_power(void)
{
    if (BOARD_KEEP_DAC_RAILS_ON) {
        return;
    }
    bk_gpio_set_output_low(dac_reset);
    bk_gpio_set_output_low(dac_io_enable);
    bk_gpio_set_output_low(dac_rails_enable);
    rtos_delay_milliseconds(BOARD_DAC_RAIL_OFF_MS);
    bk_gpio_set_output_low(vp_enable);
    bk_gpio_set_output_low(raw_enable);
    dac_rails_on = false;
}

static bool claim_audio(void)
{
    const uint32_t critical = rtos_enter_critical();
    const bool available = !audio_open;
    audio_open = true;
    rtos_exit_critical(critical);
    return available;
}

static void log_dac_i2c_mux(void)
{
#if BOARD_DAC_GPIO_I2C
    BK_LOGI(TAG, "DAC GPIO I2C: P%u SCL=%u, P%u SDA=%u\n",
            (unsigned)BOARD_DAC_SCL, (unsigned)bk_gpio_get_input(BOARD_DAC_SCL),
            (unsigned)BOARD_DAC_SDA, (unsigned)bk_gpio_get_input(BOARD_DAC_SDA));
#else
    // BK7258 AON GPIO bit 6 enables the secondary function. Each pin has a 4-bit mode.
    const uint32_t mux = REG_READ(SOC_SYS_REG_BASE + 0xd0); // GPIO32–39 modes.
    const unsigned default_scl = REG_READ(SOC_AON_GPIO_REG_BASE + 4 * GPIO_0);
    const unsigned default_sda = REG_READ(SOC_AON_GPIO_REG_BASE + 4 * GPIO_1);
    const unsigned dac_scl = REG_READ(SOC_AON_GPIO_REG_BASE + 4 * GPIO_38);
    const unsigned dac_sda = REG_READ(SOC_AON_GPIO_REG_BASE + 4 * GPIO_39);
    BK_LOGI(TAG, "I2C1 pin mux: P0/P1 secondary %u/%u, P38/P39 secondary %u/%u, modes %u/%u\n",
            (default_scl >> 6) & 1u, (default_sda >> 6) & 1u,
            (dac_scl >> 6) & 1u, (dac_sda >> 6) & 1u,
            (unsigned)(mux >> 24) & 0xfu, (unsigned)(mux >> 28) & 0xfu);
#endif
}

bk_err_t headphone_audio_init(void)
{
    attenuation = BOARD_DEFAULT_ATTENUATION < BOARD_START_MIN_ATTENUATION
                      ? BOARD_START_MIN_ATTENUATION : BOARD_DEFAULT_ATTENUATION;
    output(amp_left_enable, false);
    output(amp_right_enable, false);
    output(dac_reset, false);
    output(dac_io_enable, false);
    output(raw_enable, false);
    output(vp_enable, false);
    output(dac_rails_enable, false);
    output(amp_rails_enable, false);
#if BOARD_DAC_GPIO_I2C
    const gpio_id_t pins[] = {BOARD_DAC_SCL, BOARD_DAC_SDA};
    for (unsigned index = 0; index < sizeof(pins) / sizeof(pins[0]); ++index) {
        const gpio_id_t pin = pins[index];
        const bk_err_t result = gpio_dev_unmap(pin);
        if (result != BK_OK) {
            return result;
        }
        // Clear the BK7258 output latch (bit 1) while the driver is disabled.
        bk_gpio_set_value(pin, bk_gpio_get_value(pin) & ~(1u << 1));
        bk_gpio_enable_input(pin);
    }
    const bk_err_t result = BK_OK;
#else
    const i2c_config_t config = {
        .baud_rate = I2C_BAUD_RATE_100KHZ,
        .addr_mode = I2C_ADDR_MODE_7BIT,
    };
    bk_err_t result = bk_i2c_driver_init();
    if (result != BK_OK) {
        return result;
    }
    result = bk_i2c_init(I2C_ID_1, &config);
    if (result != BK_OK) {
        return result;
    }
    // The SDK init enables pulls on its default P0/P1 pair. P1 controls the charger here.
    bk_gpio_disable_pull(GPIO_0);
    bk_gpio_disable_pull(GPIO_1);
    gpio_dev_unmap(BOARD_DAC_SCL);
    gpio_dev_unmap(BOARD_DAC_SDA);
    result = gpio_dev_map(BOARD_DAC_SCL, GPIO_DEV_I2C1_SCL);
    if (result != BK_OK) {
        return result;
    }
    result = gpio_dev_map(BOARD_DAC_SDA, GPIO_DEV_I2C1_SDA);
#endif
    if (result == BK_OK && BOARD_KEEP_DAC_RAILS_ON) {
        start_dac_power();
        BK_LOGI(TAG, "bench mode: DAC power and I2C kept enabled\n");
        log_dac_i2c_mux();
        cs43198_probe();
    }
    return result;
}

bk_err_t headphone_audio_probe_dac(bool scan_addresses)
{
    if (!claim_audio()) {
        BK_LOGW(TAG, "pause playback before probing DAC\n");
        return BK_FAIL;
    }
    if (scan_addresses || !dac_rails_on) {
        start_dac_power();
    }
    log_dac_i2c_mux();
    const bk_err_t result = scan_addresses ? cs43198_scan_addresses() : cs43198_probe();
    stop_dac_power();
    const uint32_t critical = rtos_enter_critical();
    audio_open = false;
    rtos_exit_critical(critical);
    return result;
}

#if BOARD_DAC_GPIO_I2C
void headphone_audio_probe_sda(void)
{
    if (!claim_audio()) {
        BK_LOGW(TAG, "pause playback before probing SDA\n");
        return;
    }
    if (!dac_rails_on) {
        start_dac_power();
    }
    const gpio_id_t pins[] = {BOARD_DAC_SCL, BOARD_DAC_SDA};
    // Isolate the DAC logic while leaving the translators and the rails on.
    for (unsigned phase = 0; phase < 3; ++phase) {
        const bool oe = phase != 0;
        const bool reset_n = phase != 1;
        bk_gpio_set_output_value(dac_reset, reset_n);
        bk_gpio_set_output_value(dac_io_enable, oe);
        rtos_delay_milliseconds(100);
        for (unsigned index = 0; index < 2; ++index) {
            const gpio_id_t pin = pins[index];
            const gpio_id_t other = pins[1 - index];
            const unsigned idle = bk_gpio_get_input(pin);
            bk_gpio_set_output_value(pin, false);
            bk_delay_us(20);
            const uint32_t driven = bk_gpio_get_value(pin);
            const unsigned peer = bk_gpio_get_input(other);
            bk_gpio_disable_output(pin);
            BK_LOGI(TAG, "I2C line probe: OE=%u RESET_N=%u P%u idle=%u driven=%u peer=%u GPIO=0x%08x\n",
                    (unsigned)oe, (unsigned)reset_n, (unsigned)pin, idle,
                    (unsigned)(driven & 1u), peer, (unsigned)driven);
            rtos_delay_milliseconds(10);
        }
    }
    stop_dac_power();
    const uint32_t critical = rtos_enter_critical();
    audio_open = false;
    rtos_exit_critical(critical);
}

void headphone_audio_i2c_wave(bool translator_enabled, bool strong_sda)
{
    if (!claim_audio()) {
        BK_LOGW(TAG, "pause playback before running the I2C waveform test\n");
        return;
    }
    const bool io_was_enabled = bk_gpio_get_output(dac_io_enable);
    const bool start_power = translator_enabled && !dac_rails_on;
    if (start_power) {
        start_dac_power();
    }
    bk_gpio_set_output_value(dac_io_enable, translator_enabled);
    // Bits 9:8 in the BK7258 AON GPIO register select drive capacity.
    const unsigned previous_sda_drive = (bk_gpio_get_value(BOARD_DAC_SDA) >> 8) & 3u;
    if (strong_sda) {
        bk_gpio_set_capacity(BOARD_DAC_SDA, GPIO_DRIVER_CAPACITY_3);
    }
    BK_LOGI(TAG, "I2C waveform: OE=%u, P38 SCL and P39 SDA, ten 0x30 write-address frames\n",
            (unsigned)translator_enabled);
    BK_LOGI(TAG, "I2C waveform: P39 drive capacity=%u\n",
            (unsigned)((bk_gpio_get_value(BOARD_DAC_SDA) >> 8) & 3u));
    rtos_delay_milliseconds(100);
    cs43198_gpio_waveform();
    if (strong_sda) {
        bk_gpio_set_capacity(BOARD_DAC_SDA, previous_sda_drive);
    }
    if (start_power) {
        stop_dac_power();
    }
    bk_gpio_set_output_value(dac_io_enable, io_was_enabled);
    const uint32_t critical = rtos_enter_critical();
    audio_open = false;
    rtos_exit_critical(critical);
}
#endif

static bk_err_t dma_start(uint32_t sample_rate)
{
    i2s_config_t config = DEFAULT_I2S_CONFIG();
    config.role = I2S_ROLE_SLAVE;
    config.data_length = 32;
    config.samp_rate = sample_rate == 44100 ? I2S_SAMP_RATE_44100 : I2S_SAMP_RATE_48000;

    if (bk_i2s_driver_init() != BK_OK ||
        bk_i2s_init_without_gpio(I2S_GPIO_GROUP_1, &config) != BK_OK) {
        return BK_FAIL;
    }
    i2s_initialized = true;
    // Use the DAC's clocks and leave P28 available for the battery ADC.
    if (gpio_dev_map(GPIO_40, GPIO_DEV_I2S2_CLK) != BK_OK ||
        gpio_dev_map(GPIO_41, GPIO_DEV_I2S2_SYNC) != BK_OK ||
        gpio_dev_map(GPIO_43, GPIO_DEV_I2S2_DOUT) != BK_OK) {
        return BK_FAIL;
    }

    if (bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX, DMA_BYTES, NULL, &dma_buffer) != BK_OK) {
        return BK_FAIL;
    }
    for (unsigned offset = 0; offset < DMA_BYTES; offset += sizeof(silence)) {
        ring_buffer_write(dma_buffer, (uint8_t *)silence, sizeof(silence));
    }
    return bk_i2s_start();
}

bk_err_t headphone_audio_open(uint32_t sample_rate)
{
    if (!claim_audio()) {
        return BK_FAIL;
    }

    requested_sample_rate = sample_rate;
    if (sample_rate != 44100 && sample_rate != 48000) {
        BK_LOGE(TAG, "unsupported sample rate %u\n", (unsigned)sample_rate);
        output_state = HEADPHONE_RATE_ERROR;
        const uint32_t critical = rtos_enter_critical();
        audio_open = false;
        rtos_exit_critical(critical);
        return BK_FAIL;
    }
    output_state = HEADPHONE_STARTING;
    underruns = 0;
    overruns = 0;
    const uint8_t startup_attenuation = attenuation;
    applied_attenuation = startup_attenuation == ATTENUATION_MUTED ? BOARD_DEFAULT_ATTENUATION : startup_attenuation;
    applied_mute = true;
    fade_frames = (sample_rate * BOARD_PCM_FADE_MS + 999u) / 1000u;
    fade_in_remaining = fade_frames;
    tail_left = 0;
    tail_right = 0;
    start_dac_power();

    headphone_state_t failure = HEADPHONE_DAC_SETUP_ERROR;
    bk_err_t result = cs43198_prepare(sample_rate, applied_attenuation);
    if (result == BK_OK) {
        failure = HEADPHONE_I2S_ERROR;
        result = dma_start(sample_rate);
    }
    if (result == BK_OK) {
        failure = HEADPHONE_DAC_OUTPUT_ERROR;
        result = cs43198_enable_output();
    }
    if (result != BK_OK) {
        output_state = failure;
        BK_LOGE(TAG, "audio start failed at stage %u: %d\n", failure, result);
        headphone_audio_close();
        return BK_FAIL;
    }
    dac_enabled = true;
    bk_gpio_set_output_high(amp_rails_enable);
    rtos_delay_milliseconds(BOARD_AMP_RAIL_SETTLE_MS);
    headphone_audio_idle();
    bk_gpio_set_output_high(amp_left_enable);
    bk_gpio_set_output_high(amp_right_enable);
    rtos_delay_milliseconds(BOARD_AMP_ENABLE_SETTLE_MS);
    amp_enabled = true;
    output_state = HEADPHONE_READY;
    return BK_OK;
}

static bk_err_t queue_slots(uint32_t *slots, unsigned frames)
{
    const unsigned bytes = frames * PCM_FRAME_BYTES;
    for (unsigned wait = 0; wait < 20; ++wait) {
        if (ring_buffer_get_free_size(dma_buffer) >= bytes + PCM_FRAME_BYTES &&
            ring_buffer_write(dma_buffer, (uint8_t *)slots, bytes) == bytes) {
            return BK_OK;
        }
        rtos_delay_milliseconds(1);
    }
    ++overruns;
    output_state = HEADPHONE_BUFFER_FULL;
    return BK_FAIL;
}

static uint32_t pcm_slot(int16_t sample)
{
    return (uint32_t)(uint16_t)sample << 16;
}

static bk_err_t fade_to_silence(void)
{
    const int32_t left = tail_left;
    const int32_t right = tail_right;
    for (unsigned remaining = left || right ? fade_frames : 0; remaining; ) {
        uint32_t slots[PCM_BLOCK_FRAMES * 2];
        const unsigned frames = remaining < PCM_BLOCK_FRAMES ? remaining : PCM_BLOCK_FRAMES;
        int16_t next_left;
        int16_t next_right;
        for (unsigned index = 0; index < frames; ++index) {
            const int32_t scale = (int32_t)--remaining;
            next_left = left * scale / (int32_t)fade_frames;
            next_right = right * scale / (int32_t)fade_frames;
            slots[2 * index] = pcm_slot(next_left);
            slots[2 * index + 1] = pcm_slot(next_right);
        }
        if (queue_slots(slots, frames) != BK_OK) {
            return BK_FAIL;
        }
        tail_left = next_left;
        tail_right = next_right;
    }
    fade_in_remaining = fade_frames;
    applied_mute = true;
    return BK_OK;
}

bk_err_t headphone_audio_write(const int16_t *pcm, unsigned frame_count, unsigned channels)
{
    const uint8_t requested = attenuation;
    const bool muted = requested == ATTENUATION_MUTED;
    if (muted) {
        if (fade_to_silence() != BK_OK) {
            return BK_FAIL;
        }
    } else if (applied_attenuation != requested) {
        if (cs43198_set_volume(requested) != BK_OK) {
            output_state = HEADPHONE_VOLUME_ERROR;
            return BK_FAIL;
        }
        applied_attenuation = requested;
    }

    while (frame_count) {
        uint32_t slots[PCM_BLOCK_FRAMES * 2];
        const unsigned frames = frame_count < PCM_BLOCK_FRAMES ? frame_count : PCM_BLOCK_FRAMES;
        unsigned remaining = fade_in_remaining;
        int16_t left = 0;
        int16_t right = 0;

        if (!muted) {
            for (unsigned index = 0; index < frames; ++index) {
                left = pcm[0];
                right = pcm[channels - 1];
                pcm += channels;
                if (remaining) {
                    const int32_t scale = (int32_t)(fade_frames - --remaining);
                    left = (int32_t)left * scale / (int32_t)fade_frames;
                    right = (int32_t)right * scale / (int32_t)fade_frames;
                }
                slots[2 * index] = pcm_slot(left);
                slots[2 * index + 1] = pcm_slot(right);
            }
        }
        if (queue_slots(muted ? silence : slots, frames) != BK_OK) {
            return BK_FAIL;
        }
        tail_left = left;
        tail_right = right;
        fade_in_remaining = remaining;
        frame_count -= frames;
    }
    applied_mute = muted;
    output_state = HEADPHONE_PLAYING;
    return BK_OK;
}

void headphone_audio_idle(void)
{
    if (ring_buffer_get_fill_size(dma_buffer) < 2 * sizeof(silence)) {
        if (output_state == HEADPHONE_PLAYING && !applied_mute) {
            ++underruns;
        }
        if (fade_to_silence() != BK_OK) {
            return;
        }
        while (ring_buffer_get_fill_size(dma_buffer) < 4 * sizeof(silence)) {
            if (queue_slots(silence, PCM_BLOCK_FRAMES) != BK_OK) {
                return;
            }
        }
    }
}

bk_err_t headphone_audio_pause(void)
{
    const bk_err_t result = fade_to_silence();
    if (result == BK_OK) {
        output_state = HEADPHONE_READY;
    }
    return result;
}

void headphone_audio_close(void)
{
    if (amp_enabled && fade_to_silence() == BK_OK && queue_slots(silence, PCM_BLOCK_FRAMES) == BK_OK) {
        // Leave the zero tail queued while the DMA consumes the fade.
        const uint32_t pending = ring_buffer_get_fill_size(dma_buffer);
        const uint32_t audio_bytes_per_second = requested_sample_rate * PCM_FRAME_BYTES;
        rtos_delay_milliseconds(pending * 1000u / audio_bytes_per_second + 1u);
    }
    bk_gpio_set_output_low(amp_left_enable);
    bk_gpio_set_output_low(amp_right_enable);
    if (amp_enabled) {
        rtos_delay_milliseconds(BOARD_AMP_SHUTDOWN_SETTLE_MS);
    }
    amp_enabled = false;
    if (dac_enabled) {
        if (cs43198_disable_output() != BK_OK) {
            BK_LOGW(TAG, "DAC output shutdown did not complete\n");
        }
        dac_enabled = false;
    }
    if (i2s_initialized) {
        bk_i2s_stop();
        if (dma_buffer) {
            bk_i2s_chl_deinit(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX);
            dma_buffer = NULL;
        }
        bk_i2s_driver_deinit();
        i2s_initialized = false;
    }

    bk_gpio_set_output_low(amp_rails_enable);
    stop_dac_power();
    BK_LOGI(TAG, "stopped, underrun %u, full %u\n", (unsigned)underruns, (unsigned)overruns);

    const uint32_t interrupt_state = rtos_enter_critical();
    if (output_state <= HEADPHONE_PLAYING) {
        output_state = HEADPHONE_IDLE;
    }
    audio_open = false;
    rtos_exit_critical(interrupt_state);
}

void headphone_audio_set_gain(uint8_t gain)
{
    // Map AVRCP gain to the board's bench gain range in half-dB steps.
    attenuation = gain == 0 ? ATTENUATION_MUTED
                           : BOARD_MIN_ATTENUATION + (63 - gain) * (160 - BOARD_MIN_ATTENUATION) / 63;
}

uint8_t headphone_audio_restore_volume(uint8_t volume)
{
    const unsigned max_gain = (160 - BOARD_START_MIN_ATTENUATION) * 63 /
                              (160 - BOARD_MIN_ATTENUATION);
    const uint8_t max_volume = 2 * max_gain + 1;
    if (volume > max_volume) {
        volume = max_volume;
    }
    headphone_audio_set_gain(volume >> 1);
    return volume;
}

bk_err_t headphone_audio_test_tone(void)
{
    const int16_t sine[] = {
          0,  213,  424,  627,  819,  997, 1158, 1300, 1419, 1514, 1582, 1624,
       1638, 1624, 1582, 1514, 1419, 1300, 1158,  997,  819,  627,  424,  213,
          0, -213, -424, -627, -819, -997,-1158,-1300,-1419,-1514,-1582,-1624,
      -1638,-1624,-1582,-1514,-1419,-1300,-1158, -997, -819, -627, -424, -213,
    };
    bk_err_t result = headphone_audio_open(48000);
    if (result != BK_OK) {
        return result;
    }
    for (unsigned cycle = 0; cycle < 1000 && result == BK_OK; ++cycle) {
        int16_t pcm[48 * 2];
        for (unsigned index = 0; index < 48; ++index) {
            pcm[2 * index] = cycle < 500 ? sine[index] : 0;
            pcm[2 * index + 1] = cycle >= 500 ? sine[index] : 0;
        }
        result = headphone_audio_write(pcm, 48, 2);
    }
    headphone_audio_close();
    return result;
}
