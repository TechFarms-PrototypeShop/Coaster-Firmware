#include "led.h"

#include "bflb_pwm_v2.h"
#include "bflb_gpio.h"
#include "bflb_clock.h"

#include <stddef.h>
#include <stdbool.h>

static const led_frame_t s_led_anim_off[] = {
    { 0, 0, 0, 255 }
};

const led_animation_t LED_ANIM_OFF = {
    .frames = s_led_anim_off,
    .frame_count = 1
};

#define PWM_PERIOD 255

static const led_frame_t s_led_idle[] = {
    { 255, 0, 0, 100 },
    { 255, 255, 0, 100 },
    { 0, 255, 0, 100 },
    { 0, 255, 255, 100 },
    { 0, 0, 255, 100 },
    { 255, 0, 255, 100 },
};

const led_animation_t LED_ANIM_IDLE = { 
    .frames = s_led_idle,
    .frame_count = sizeof(s_led_idle) / sizeof(led_frame_t)
};

static const led_frame_t s_led_charging[] = {
    { 255, 32, 0, 200 },
    { 0, 0, 0, 200 }
};

const led_animation_t LED_ANIM_CHARGING = { 
    .frames = s_led_charging,
    .frame_count = sizeof(s_led_charging) / sizeof(led_frame_t)
};

static const led_frame_t s_led_connected[] = {
    { 51, 136, 255, 100 },
    { 153, 51, 255, 100 },
    { 255, 51, 207, 100 }
};

const led_animation_t LED_ANIM_CONNECTED = {
    .frames = s_led_connected,
    .frame_count = sizeof(s_led_connected) / sizeof(led_frame_t)
};

#define LED_B_PIN  GPIO_PIN_27
#define LED_R_PIN  GPIO_PIN_28 // actully green
#define LED_G_PIN  GPIO_PIN_29

#define LED_B_CH   PWM_CH3
#define LED_R_CH   PWM_CH0
#define LED_G_CH   PWM_CH1

static void led_init_gpio(void) {
    struct bflb_device_s *gpio = bflb_device_get_by_name("gpio");

    bflb_gpio_init(gpio, LED_B_PIN, GPIO_FUNC_PWM0 | GPIO_ALTERNATE |
                   GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_1);
    bflb_gpio_init(gpio, LED_R_PIN, GPIO_FUNC_PWM0 | GPIO_ALTERNATE |
                   GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_1);
    bflb_gpio_init(gpio, LED_G_PIN, GPIO_FUNC_PWM0 | GPIO_ALTERNATE |
                   GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_1);

    struct bflb_device_s *pwm = bflb_device_get_by_name("pwm_v2_0");

    struct bflb_pwm_v2_config_s cfg = {
        .clk_source = BFLB_SYSTEM_PBCLK,
        .clk_div    = 40,
        .period     = PWM_PERIOD,
    };
    bflb_pwm_v2_init(pwm, &cfg);

    bflb_pwm_v2_channel_set_threshold(pwm, LED_B_CH, 0, 0);
    bflb_pwm_v2_channel_set_threshold(pwm, LED_R_CH, 0, 0);
    bflb_pwm_v2_channel_set_threshold(pwm, LED_G_CH, 0, 0);

    bflb_pwm_v2_channel_positive_start(pwm, LED_B_CH);
    bflb_pwm_v2_channel_positive_start(pwm, LED_R_CH);
    bflb_pwm_v2_channel_positive_start(pwm, LED_G_CH);

    bflb_pwm_v2_start(pwm);
}

static volatile const led_animation_t *s_current_anim = NULL;
static volatile bool                   s_anim_changed  = false;

static const led_animation_t *anim;
static int frame_index = 0;
static int keyframe_index = 0;

void led_initialize() {
    led_init_gpio();
    s_current_anim = &LED_ANIM_OFF;

    anim = s_current_anim;
    frame_index = 0;
    keyframe_index = 0;
}

void led_set(uint8_t r, uint8_t g, uint8_t b) {
    struct bflb_device_s *pwm = bflb_device_get_by_name("pwm_v2_0");
    bflb_pwm_v2_channel_set_threshold(pwm, LED_R_CH, 0, r);
    bflb_pwm_v2_channel_set_threshold(pwm, LED_G_CH, 0, g);
    bflb_pwm_v2_channel_set_threshold(pwm, LED_B_CH, 0, b);
}

void led_set_animation(const led_animation_t *animn) {
    if(animn != s_current_anim) {
        s_current_anim = animn;
        s_anim_changed = true;
    }
}

static led_frame_t lerp_frame(led_frame_t a, led_frame_t b, int frame) {
    int r1 = a.r;
    int g1 = a.g;
    int b1 = a.b;

    int total = a.frames;
    int alpha = frame;
    int beta  = total - frame;

    int r2 = b.r;
    int g2 = b.g;
    int b2 = b.b;

    return (led_frame_t){
        .r = (r1 * beta + r2 * alpha) / total,
        .g = (g1 * beta + g2 * alpha) / total,
        .b = (b1 * beta + b2 * alpha) / total,
        .frames = total
    };
}

void led_animation_update() {
    // Detect animation change
    if(s_anim_changed) {
        s_anim_changed = false;
        anim = s_current_anim;
        frame_index = 0;
        keyframe_index = 0;
    }

    // Get the two frames
    int next_keyframe_index = keyframe_index + 1;
    if(next_keyframe_index >= anim->frame_count) {
        next_keyframe_index = 0;
    }

    led_frame_t frame = lerp_frame(anim->frames[keyframe_index], anim->frames[next_keyframe_index], frame_index);

    led_set(frame.r, frame.g, frame.b);

    frame_index++;
    if(frame_index >= frame.frames) {
        keyframe_index = next_keyframe_index;
        frame_index = 0;
    }
}