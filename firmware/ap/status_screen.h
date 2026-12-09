#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CHARGER_UNPLUGGED,
    CHARGER_USB_PRESENT,
    CHARGER_CHARGING,
} charger_status_t;

typedef struct {
    uint16_t battery_mv;
    int battery_percent;
    charger_status_t charger;
    bool lcd_ready;
} screen_power_status_t;

void status_screen_start(void);
screen_power_status_t status_screen_get_power(void);
