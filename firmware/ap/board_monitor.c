#include "board_monitor.h"

#include <components/bluetooth/bk_dm_bluetooth_types.h>
#include <components/bluetooth/bk_dm_gap_ble.h>
#include <components/bluetooth/bk_dm_gatts.h>
#include <components/log.h>
#include <os/os.h>

#include "bt_manager.h"
#include "cs43198.h"
#include "headphone_audio.h"
#include "status_screen.h"

#define TAG "monitor"
#define MONITOR_UUID(number) number, 0x20, 0x82, 0x3f, 0x5a, 0xb0, 0xf4, 0x94, \
                             0x35, 0x4b, 0xb4, 0xd2, 0x60, 0x0b, 0x01, 0x54

enum { MONITOR_SERVICE, MONITOR_STATUS, MONITOR_INPUTS, MONITOR_ATTR_COUNT };
enum {
    FLAG_STREAMING = 1u << 0,
    FLAG_DAC_ON = 1u << 1,
    FLAG_AMP_ON = 1u << 2,
    FLAG_MUTED = 1u << 3,
    FLAG_LCD_READY = 1u << 4,
    FLAG_USB = 1u << 5,
    FLAG_CHARGING = 1u << 6,
    FLAG_DAC_RAILS_REQUESTED = 1u << 7,
};

// Little-endian snapshots. Both fit in a single default-MTU ATT read.
typedef struct {
    uint32_t uptime_sec;
    uint16_t sample_rate;
    uint16_t battery_mv;
    uint16_t underruns;
    uint16_t overruns;
    uint8_t version;
    uint8_t bluetooth_state;
    uint8_t flags;
    uint8_t volume;
    uint8_t battery_percent;
    uint8_t dac_model;
    uint8_t audio_state;
    uint8_t app_state;
} monitor_board_status_t;

_Static_assert(sizeof(monitor_board_status_t) == 20, "BLE status payload size");
_Static_assert(sizeof(monitor_input_status_t) == 20, "BLE input payload size");

static _Atomic uint8_t app_state;
static uint16_t attr_handles[MONITOR_ATTR_COUNT];
static monitor_board_status_t board_value;
static monitor_input_status_t input_value;

// Database layout follows the Armino dm_gatts example: service, then value handles.
static const bk_gatts_attr_db_t monitor_db[] = {
    [MONITOR_SERVICE] = {
        .att_desc = {
            .attr_type = {.len = BK_UUID_LEN_16, .uuid.uuid16 = BK_GATT_UUID_PRI_SERVICE},
            .attr_content = {.len = BK_UUID_LEN_128, .uuid.uuid128 = {MONITOR_UUID(0)}},
        },
    },
    [MONITOR_STATUS] = {
        .att_desc = {
            .attr_type = {.len = BK_UUID_LEN_16, .uuid.uuid16 = BK_GATT_UUID_CHAR_DECLARE},
            .attr_content = {.len = BK_UUID_LEN_128, .uuid.uuid128 = {MONITOR_UUID(1)}},
            .value = {sizeof(board_value), sizeof(board_value), (uint8_t *)&board_value},
            .prop = BK_GATT_CHAR_PROP_BIT_READ,
            .perm = BK_GATT_PERM_READ,
        },
        .attr_control = {.auto_rsp = BK_GATT_RSP_BY_APP},
    },
    [MONITOR_INPUTS] = {
        .att_desc = {
            .attr_type = {.len = BK_UUID_LEN_16, .uuid.uuid16 = BK_GATT_UUID_CHAR_DECLARE},
            .attr_content = {.len = BK_UUID_LEN_128, .uuid.uuid128 = {MONITOR_UUID(2)}},
            .value = {sizeof(input_value), sizeof(input_value), (uint8_t *)&input_value},
            .prop = BK_GATT_CHAR_PROP_BIT_READ,
            .perm = BK_GATT_PERM_READ,
        },
        .attr_control = {.auto_rsp = BK_GATT_RSP_BY_APP},
    },
};

static const uint8_t advertising_data[] = {
    0x02, 0x01, 0x02,
    0x11, 0x07, MONITOR_UUID(0),
    0x07, 0x09, 'E', 'a', 'r', 'A', 'm', 'p',
};

static const bk_ble_gap_ext_adv_params_t advertising_params = {
    .type = BK_BLE_GAP_SET_EXT_ADV_PROP_LEGACY_IND,
    .interval_min = 160,
    .interval_max = 240,
    .channel_map = BK_ADV_CHNL_ALL,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
    .tx_power = EXT_ADV_TX_PWR_NO_PREFERENCE,
    .primary_phy = BK_BLE_GAP_PRI_PHY_1M,
    .secondary_phy = BK_BLE_GAP_PHY_1M,
};

bool earamp_a2dp_is_playing(void);
uint8_t earamp_a2dp_volume(void);

static void check_ble(const char *operation, int result)
{
    if (result != 0) {
        BK_LOGE(TAG, "%s failed: %d\n", operation, result);
    }
}

static void start_advertising(void)
{
    static const bk_ble_gap_ext_adv_t advertisement = {.instance = 0};
    check_ble("start advertising", bk_ble_gap_adv_start(1, &advertisement));
}

static void gap_event(bk_ble_gap_cb_event_t event, bk_ble_gap_cb_param_t *param)
{
    switch (event) {
    case BK_BLE_GAP_EXT_ADV_PARAMS_SET_COMPLETE_EVT:
        if (param->adv_params_set.status == BK_BT_STATUS_SUCCESS) {
            check_ble("set advertising data", bk_ble_gap_set_adv_data_raw(0, sizeof(advertising_data),
                                                                         advertising_data));
        } else {
            check_ble("advertising parameters", param->adv_params_set.status);
        }
        break;
    case BK_BLE_GAP_EXT_ADV_DATA_RAW_SET_COMPLETE_EVT:
        if (param->adv_data_raw_set.status == BK_BT_STATUS_SUCCESS) {
            start_advertising();
        } else {
            check_ble("advertising data", param->adv_data_raw_set.status);
        }
        break;
    case BK_BLE_GAP_EXT_ADV_START_COMPLETE_EVT:
        if (param->adv_start.status == BK_BT_STATUS_SUCCESS) {
            BK_LOGI(TAG, "EarAmp BLE monitor advertising\n");
        } else {
            check_ble("advertising start", param->adv_start.status);
        }
        break;
    default:
        break;
    }
}

static monitor_board_status_t read_board_status(void)
{
    const headphone_status_t audio = headphone_audio_get_status();
    const screen_power_status_t power = status_screen_get_power();
    return (monitor_board_status_t){
        .uptime_sec = rtos_get_time() / 1000u,
        .sample_rate = audio.sample_rate,
        .battery_mv = power.battery_mv,
        .underruns = audio.underruns > UINT16_MAX ? UINT16_MAX : audio.underruns,
        .overruns = audio.overruns > UINT16_MAX ? UINT16_MAX : audio.overruns,
        .version = 1,
        .bluetooth_state = bt_manager_get_connect_state(),
        .flags = (earamp_a2dp_is_playing() ? FLAG_STREAMING : 0) |
                 (audio.dac_enabled ? FLAG_DAC_ON : 0) |
                 (audio.amp_enabled ? FLAG_AMP_ON : 0) |
                 (audio.muted ? FLAG_MUTED : 0) |
                 (power.lcd_ready ? FLAG_LCD_READY : 0) |
                 (power.charger != CHARGER_UNPLUGGED ? FLAG_USB : 0) |
                 (power.charger == CHARGER_CHARGING ? FLAG_CHARGING : 0) |
                 (audio.dac_rails_requested ? FLAG_DAC_RAILS_REQUESTED : 0),
        .volume = earamp_a2dp_volume(),
        .battery_percent = power.battery_percent < 0 ? UINT8_MAX : power.battery_percent,
        .dac_model = cs43198_detected_model(),
        .audio_state = audio.state,
        .app_state = app_state,
    };
}

static int32_t send_read_response(bk_gatt_if_t gatts_if, const struct gatts_read_evt_param *read)
{
    bk_gatt_status_t status = BK_GATT_OK;
    uint8_t *value = NULL;
    uint16_t size = 0;
    if (read->handle == attr_handles[MONITOR_STATUS]) {
        board_value = read_board_status();
        value = (uint8_t *)&board_value;
        size = sizeof(board_value);
    } else if (read->handle == attr_handles[MONITOR_INPUTS]) {
        input_value = controls_get_status();
        value = (uint8_t *)&input_value;
        size = sizeof(input_value);
    } else {
        return 0;
    }
    if (!read->need_rsp) {
        return 0;
    }

    if (read->offset > size) {
        status = BK_GATT_INVALID_OFFSET;
    }
    bk_gatt_rsp_t response = {
        .attr_value = {
            .handle = read->handle,
            .offset = read->offset,
            .auth_req = BK_GATT_AUTH_REQ_NONE,
        },
    };
    if (status == BK_GATT_OK) {
        response.attr_value.value = value + read->offset;
        response.attr_value.len = size - read->offset;
    }
    return bk_ble_gatts_send_response(gatts_if, read->conn_id, read->trans_id, status, &response);
}

static int32_t gatt_event(bk_gatts_cb_event_t event, bk_gatt_if_t gatts_if, bk_ble_gatts_cb_param_t *param)
{
    switch (event) {
    case BK_GATTS_REG_EVT:
        if (param->reg.status == BK_GATT_OK) {
            check_ble("create attributes", bk_ble_gatts_create_attr_tab(monitor_db, param->reg.gatt_if,
                                                                        MONITOR_ATTR_COUNT, 5));
        } else {
            check_ble("register application event", param->reg.status);
        }
        break;
    case BK_GATTS_CREAT_ATTR_TAB_EVT:
        if (param->add_attr_tab.status == BK_GATT_OK && param->add_attr_tab.num_handle == MONITOR_ATTR_COUNT) {
            for (unsigned index = 0; index < MONITOR_ATTR_COUNT; ++index) {
                attr_handles[index] = param->add_attr_tab.handles[index];
            }
            check_ble("start GATT service", bk_ble_gatts_start_service(attr_handles[MONITOR_SERVICE]));
        } else {
            BK_LOGE(TAG, "GATT attributes failed: %d, handles %u\n",
                    param->add_attr_tab.status, param->add_attr_tab.num_handle);
        }
        break;
    case BK_GATTS_START_EVT:
        if (param->start.status == BK_GATT_OK) {
            check_ble("set advertising parameters", bk_ble_gap_set_adv_params(0, &advertising_params));
        } else {
            check_ble("start service event", param->start.status);
        }
        break;
    case BK_GATTS_READ_EVT:
        return send_read_response(gatts_if, &param->read);
    case BK_GATTS_DISCONNECT_EVT:
        start_advertising();
        break;
    default:
        break;
    }
    return 0;
}

void board_monitor_set_app_state(monitor_app_state_t state)
{
    app_state = state;
}

void board_monitor_start(void)
{
    int result = bk_ble_gap_register_callback(gap_event);
    if (result == 0) {
        result = bk_ble_gatts_register_callback(gatt_event);
    }
    if (result == 0) {
        result = bk_ble_gatts_app_register(0);
    }
    check_ble("initialize BLE monitor", result);
}
