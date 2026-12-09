#pragma once

#include <stdint.h>

typedef enum {
    MONITOR_BOOTING,
    MONITOR_READY,
    MONITOR_AUDIO_INIT_ERROR,
    MONITOR_BT_MANAGER_ERROR,
    MONITOR_A2DP_INIT_ERROR,
    MONITOR_CONTROLS_ERROR,
} monitor_app_state_t;

enum {
    INPUT_ENCODER_BUTTON,
    INPUT_SW1,
    INPUT_SW2,
    INPUT_SW3,
    INPUT_SW5,
    INPUT_BUTTON_COUNT,
};

typedef struct {
    int32_t encoder_position;
    uint16_t encoder_turns;
    uint16_t press_count[INPUT_BUTTON_COUNT];
    uint8_t encoder_ab;
    uint8_t pressed;
    uint8_t raw_pressed;
    uint8_t version;
} monitor_input_status_t;

void board_monitor_start(void);
void board_monitor_set_app_state(monitor_app_state_t state);
monitor_input_status_t controls_get_status(void);
