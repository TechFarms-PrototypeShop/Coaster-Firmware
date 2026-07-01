#pragma once

#include <stdint.h>

typedef struct {
    uint8_t r, g, b;
    uint8_t frames;
} led_frame_t;

typedef struct {
    const led_frame_t* frames;
    uint16_t           frame_count;
} led_animation_t;

extern const led_animation_t LED_ANIM_OFF;
extern const led_animation_t LED_ANIM_IDLE;
extern const led_animation_t LED_ANIM_CHARGING;
extern const led_animation_t LED_ANIM_CONNECTED;

void led_initialize();

void led_set(uint8_t r, uint8_t g, uint8_t b);

void led_set_animation(const led_animation_t* animation);

void led_animation_update();