#include <string.h>

#include <components/log.h>
#include <driver/gpio.h>
#include <os/os.h>

#include "bk_private/bk_init.h"
#include "bk_private/bk_cli.h"
#include "gpio_driver.h"
#include "a2dp_sink_demo.h"
#include "bluetooth_storage.h"
#include "bt_manager.h"
#include "board_config.h"
#include "board_monitor.h"
#include "headphone_audio.h"
#include "status_screen.h"

#define TAG "earamp"

static const gpio_id_t encoder_a = GPIO_44;
static const gpio_id_t encoder_b = GPIO_55;
static const gpio_id_t buttons[INPUT_BUTTON_COUNT] = {
    [INPUT_ENCODER_BUTTON] = GPIO_45,
    [INPUT_SW1] = GPIO_46,
    [INPUT_SW2] = GPIO_54,
    [INPUT_SW3] = GPIO_51,
    [INPUT_SW5] = GPIO_47,
};
static _Atomic bool a2dp_ready;
static monitor_input_status_t controls_status = {.version = 1};

bool earamp_a2dp_is_playing(void);
void bk_bt_enter_pairing_mode(void);
void bk_bt_app_avrcp_ct_play(void);
void bk_bt_app_avrcp_ct_pause(void);
void bk_bt_app_avrcp_ct_vol_up(void);
void bk_bt_app_avrcp_ct_vol_down(void);

static void button_input(gpio_id_t pin)
{
    gpio_dev_unmap(pin);
    bk_gpio_disable_output(pin);
    bk_gpio_enable_input(pin);
}

static unsigned encoder_state(void)
{
    return (bk_gpio_get_input(encoder_a) << 1) | bk_gpio_get_input(encoder_b);
}

monitor_input_status_t controls_get_status(void)
{
    uint32_t critical = rtos_enter_critical();
    monitor_input_status_t snapshot = controls_status;
    rtos_exit_critical(critical);
    return snapshot;
}

static void controls(void *arg)
{
    (void)arg;
    const int8_t encoder_delta[] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
    monitor_input_status_t inputs = {.version = 1};
    unsigned previous_encoder = encoder_state();
    int steps = 0;
    uint8_t history[INPUT_BUTTON_COUNT] = {0xff, 0xff, 0xff, 0xff, 0xff};
    uint32_t last_volume_change = 0;
    bool volume_save_pending = false;

    for (;;) {
        unsigned current_encoder = encoder_state();
        steps += encoder_delta[4 * previous_encoder + current_encoder];
        previous_encoder = current_encoder;
        const bool encoder_changed = current_encoder != inputs.encoder_ab;
        inputs.encoder_ab = current_encoder;
        int turn = 0;
        if (steps >= 4 || steps <= -4) {
            turn = steps > 0 ? 1 : -1;
            inputs.encoder_position += turn;
            ++inputs.encoder_turns;
            steps = 0;
        }

        uint8_t press_events = 0;
        const uint8_t previous_pressed = inputs.pressed;
        const uint8_t previous_raw = inputs.raw_pressed;
        inputs.raw_pressed = 0;
        for (unsigned index = 0; index < INPUT_BUTTON_COUNT; ++index) {
            unsigned bit = 1u << index;
            bool released = bk_gpio_get_input(buttons[index]);
            if (!released) {
                inputs.raw_pressed |= bit;
            }
            history[index] = (history[index] << 1) | released;
            if (history[index] == 0x80 && !(inputs.pressed & bit)) {
                inputs.pressed |= bit;
                press_events |= bit;
                ++inputs.press_count[index];
            } else if (history[index] == 0xff) {
                inputs.pressed &= ~bit;
            }
        }
        if (encoder_changed || turn || press_events ||
            previous_pressed != inputs.pressed || previous_raw != inputs.raw_pressed) {
            uint32_t critical = rtos_enter_critical();
            controls_status = inputs;
            rtos_exit_critical(critical);
        }

        if (a2dp_ready && (press_events & (1u << INPUT_SW1))) {
            bk_bt_enter_pairing_mode();
        }
        if (a2dp_ready && bt_manager_get_connect_state() == BT_STATE_PROFILE_CONNECTED) {
            if (turn) {
                if (turn > 0) {
                    bk_bt_app_avrcp_ct_vol_up();
                } else {
                    bk_bt_app_avrcp_ct_vol_down();
                }
                last_volume_change = rtos_get_time();
                volume_save_pending = true;
            }
            if (press_events & (1u << INPUT_ENCODER_BUTTON)) {
                if (earamp_a2dp_is_playing()) {
                    bk_bt_app_avrcp_ct_pause();
                } else {
                    bk_bt_app_avrcp_ct_play();
                }
            }
        }
        if (volume_save_pending && rtos_get_time() - last_volume_change >= BOARD_VOLUME_SAVE_IDLE_MS) {
            bluetooth_storage_sync_to_flash();
            volume_save_pending = false;
        }
        rtos_delay_milliseconds(2);
    }
}

static void earamp_tone(char *buffer, int length, int argc, char **argv)
{
    (void)buffer;
    (void)length;
    (void)argc;
    (void)argv;
    if (headphone_audio_test_tone() != BK_OK) {
        BK_LOGE(TAG, "tone failed or audio is in use\n");
    }
}

static void earamp_dac_id(char *buffer, int length, int argc, char **argv)
{
    (void)buffer;
    (void)length;
    if (argc == 1) {
        headphone_audio_probe_dac(false);
    } else if (argc == 2 && strcmp(argv[1], "scan") == 0) {
        headphone_audio_probe_dac(true);
    } else {
        BK_LOGI(TAG, "usage: earamp_dac_id [scan]\n");
    }
}

#if BOARD_DAC_GPIO_I2C
static void earamp_dac_sda(char *buffer, int length, int argc, char **argv)
{
    (void)buffer;
    (void)length;
    (void)argc;
    (void)argv;
    headphone_audio_probe_sda();
}

static void earamp_i2c_wave(char *buffer, int length, int argc, char **argv)
{
    (void)buffer;
    (void)length;
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "off") == 0)) {
        headphone_audio_i2c_wave(false, false);
    } else if ((argc == 2 || (argc == 3 && strcmp(argv[2], "strong") == 0)) &&
               strcmp(argv[1], "on") == 0) {
        headphone_audio_i2c_wave(true, argc == 3);
    } else {
        BK_LOGI(TAG, "usage: earamp_i2c_wave [off|on [strong]]\n");
    }
}
#endif

int main(void)
{
    bk_init();
    status_screen_start();
    button_input(encoder_a);
    button_input(encoder_b);
    for (unsigned index = 0; index < INPUT_BUTTON_COUNT; ++index) {
        button_input(buttons[index]);
    }
    static beken_thread_t control_thread;
    const bool controls_ready = rtos_create_thread(&control_thread, 5, "earamp_controls",
                                                  controls, 2048, NULL) == BK_OK;
    if (!controls_ready) {
        BK_LOGE(TAG, "controls task could not start\n");
    }
    board_monitor_start();
    if (headphone_audio_init() != BK_OK) {
        BK_LOGE(TAG, "board audio initialization failed\n");
        board_monitor_set_app_state(MONITOR_AUDIO_INIT_ERROR);
        return 0;
    }

    static const struct cli_command commands[] = {
        {"earamp_tone", "earamp_tone: left then right 48 kHz test tone", earamp_tone},
        {"earamp_dac_id", "earamp_dac_id [scan]: read DAC ID without playback", earamp_dac_id},
#if BOARD_DAC_GPIO_I2C
        {"earamp_dac_sda", "earamp_dac_sda: pulse SCL and SDA independently", earamp_dac_sda},
        {"earamp_i2c_wave", "earamp_i2c_wave [off|on [strong]]: send I2C address frames", earamp_i2c_wave},
#endif
    };
    cli_register_commands(commands, sizeof(commands) / sizeof(commands[0]));
    if (bt_manager_init() != 0) {
        BK_LOGE(TAG, "Bluetooth manager initialization failed\n");
        board_monitor_set_app_state(MONITOR_BT_MANAGER_ERROR);
        return 0;
    }
    if (a2dp_sink_demo_init(0) != 0) {
        BK_LOGE(TAG, "A2DP initialization failed\n");
        board_monitor_set_app_state(MONITOR_A2DP_INIT_ERROR);
        return 0;
    }
    a2dp_ready = true;
    board_monitor_set_app_state(controls_ready ? MONITOR_READY : MONITOR_CONTROLS_ERROR);
    BK_LOGI(TAG, "earamp PCB2 ready: SBC 44.1/48 kHz, ap_cmd earamp_tone\n");
    return 0;
}
