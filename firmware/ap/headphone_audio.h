#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <common/bk_include.h>

typedef enum {
    HEADPHONE_IDLE,
    HEADPHONE_STARTING,
    HEADPHONE_READY,
    HEADPHONE_PLAYING,
    HEADPHONE_DAC_SETUP_ERROR,
    HEADPHONE_I2S_ERROR,
    HEADPHONE_DAC_OUTPUT_ERROR,
    HEADPHONE_BUFFER_FULL,
    HEADPHONE_VOLUME_ERROR,
    HEADPHONE_RATE_ERROR,
} headphone_state_t;

typedef struct {
    uint32_t underruns;
    uint32_t overruns;
    uint16_t sample_rate;
    headphone_state_t state;
    bool dac_rails_requested;
    bool dac_enabled;
    bool amp_enabled;
    bool muted;
} headphone_status_t;

bk_err_t headphone_audio_init(void);
bk_err_t headphone_audio_probe_dac(bool scan_addresses);
void headphone_audio_probe_sda(void);
void headphone_audio_i2c_wave(bool translator_enabled, bool strong_sda);
headphone_status_t headphone_audio_get_status(void);
bk_err_t headphone_audio_open(uint32_t sample_rate);
bk_err_t headphone_audio_write(const int16_t *pcm, unsigned frame_count, unsigned channels);
bk_err_t headphone_audio_pause(void);
void headphone_audio_idle(void);
void headphone_audio_close(void);
void headphone_audio_set_gain(uint8_t gain);
uint8_t headphone_audio_restore_volume(uint8_t volume);
bk_err_t headphone_audio_test_tone(void);
