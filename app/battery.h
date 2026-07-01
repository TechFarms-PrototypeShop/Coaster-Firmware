#pragma once

#include <stdint.h>
#include <stdbool.h>

void battery_initialize(void);

void battery_set_charge_enable(bool enabled);

bool battery_on_battery_power(void);

bool battery_is_fully_charged(void);

void battery_debug_print();