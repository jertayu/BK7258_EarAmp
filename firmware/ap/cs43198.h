#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <common/bk_include.h>

bk_err_t cs43198_prepare(uint32_t sample_rate, uint8_t attenuation);
bk_err_t cs43198_probe(void);
bk_err_t cs43198_scan_addresses(void);
void cs43198_gpio_waveform(void);
uint8_t cs43198_detected_model(void);
bk_err_t cs43198_enable_output(void);
bk_err_t cs43198_set_volume(uint8_t attenuation);
bk_err_t cs43198_disable_output(void);
