#include "battery.h"

#include "bflb_gpio.h"
#include "log.h"

#include <stdio.h>

#define DBG_TAG "AP"

#define BQ24072_CHARGE_ACTIVE_N GPIO_PIN_0
#define BQ24072_CHARGE_ENABLE_N GPIO_PIN_1
#define BQ24072_PGOOD_N         GPIO_PIN_3

void battery_initialize(void) {
    struct bflb_device_s *gpio = bflb_device_get_by_name("gpio");

    bflb_gpio_init(gpio, BQ24072_CHARGE_ACTIVE_N, GPIO_INPUT | GPIO_FLOAT);
    bflb_gpio_init(gpio, BQ24072_CHARGE_ENABLE_N, GPIO_OUTPUT | GPIO_SMT_EN | GPIO_DRV_0);
    bflb_gpio_init(gpio, BQ24072_PGOOD_N, GPIO_INPUT | GPIO_FLOAT);

    battery_set_charge_enable(true);
}

void battery_set_charge_enable(bool enabled) {
    struct bflb_device_s *gpio = bflb_device_get_by_name("gpio");
    if(enabled) {
        bflb_gpio_reset(gpio, BQ24072_CHARGE_ENABLE_N);
    } else {
        bflb_gpio_set(gpio, BQ24072_CHARGE_ENABLE_N);
    }
}

bool battery_on_battery_power(void) {
    struct bflb_device_s *gpio = bflb_device_get_by_name("gpio");
    return bflb_gpio_read(gpio, BQ24072_PGOOD_N);
}

bool battery_is_fully_charged(void) {
    struct bflb_device_s *gpio = bflb_device_get_by_name("gpio");
    return bflb_gpio_read(gpio, BQ24072_CHARGE_ACTIVE_N);
}

void battery_debug_print() {
    struct bflb_device_s *gpio = bflb_device_get_by_name("gpio");

    bool charge_active = bflb_gpio_read(gpio, BQ24072_CHARGE_ACTIVE_N);
    bool charge_enable = bflb_gpio_read(gpio, BQ24072_CHARGE_ENABLE_N);
    bool pgood = bflb_gpio_read(gpio, BQ24072_PGOOD_N);

    LOG_I("CHARGE_ACTIVE#: %d, CHARGE_ENABLE#: %d, PGOOD#: %d\r\n",
        charge_active, charge_enable, pgood);
}