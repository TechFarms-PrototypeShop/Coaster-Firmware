#include "bflb_mtimer.h"
#include "board.h"
#include "bflb_gpio.h"
#include "bl616_glb.h"
#include "bl616_pm.h"
#include "bl_lp.h"

#include "FreeRTOS.h"
#include "task.h"

#define DBG_TAG "MAIN"
#include "log.h"

#include "access_point.h"
#include "filesystem.h"
#include "led.h"
#include "usb.h"
#include "battery.h"
#include "bl616_hbn.h"

#define LED_FRAME_TIME      20
#define SLEEP_TIMEOUT_MS    (60 * 5 * 1000)

#define WAKEUP_PIN          GPIO_PIN_17

static const bl_lp_hbn_fw_cfg_t hbn_fw_cfg = {
    .hbn_sleep_cnt = 0,
    .hbn_level     = PM_HBN_LEVEL_0,
};

static void enter_hibernate(void)
{
    led_set_animation(&LED_ANIM_OFF);
    led_set(0, 0, 0);
    LOG_I("Entering HBN sleep. Wake via button on GPIO17\r\n");

    vTaskDelay(100 / portTICK_PERIOD_MS);

    /* Select internal RC32K — no external 32.768KHz crystal on this board */
    HBN_32K_Sel(HBN_32K_RC);
    HBN_Keep_On_RC32K();

    bl_lp_io_cfg_t io_cfg = {
        .io_0_15_ie  = BL_LP_IO_INPUT_DISABLE,
        .io_16_ie    = BL_LP_IO_INPUT_DISABLE,
        .io_17_ie    = BL_LP_IO_INPUT_ENABLE,
        .io_18_ie    = BL_LP_IO_INPUT_DISABLE,
        .io_19_ie    = BL_LP_IO_INPUT_DISABLE,
        .io_20_34_ie = BL_LP_IO_INPUT_DISABLE,
        .io_0_7_pds_trig_mode   = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_8_15_pds_trig_mode  = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_16_19_aon_trig_mode = BL_LP_AON_IO_TRIG_ASYNC_RISING_EDGE,
        .io_20_27_pds_trig_mode = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_28_34_pds_trig_mode = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_0_15_res  = BL_LP_IO_RES_NONE,
        .io_16_res    = BL_LP_IO_RES_NONE,
        .io_17_res    = BL_LP_IO_RES_PULL_DOWN,
        .io_18_res    = BL_LP_IO_RES_NONE,
        .io_19_res    = BL_LP_IO_RES_NONE,
        .io_20_34_res = BL_LP_IO_RES_NONE,
        .io_wakeup_unmask = ((uint64_t)1 << WAKEUP_PIN),
    };

    bl_lp_io_wakeup_cfg(&io_cfg);
    bl_lp_hbn_init(0, 0, 0, 0);
    bl_lp_hbn_enter((bl_lp_hbn_fw_cfg_t *)&hbn_fw_cfg);

    /* Never reached */
    while (1) {}
}

static void app_task(void *param)
{
    if (filesystem_initialize() != CERR_OK) {
        LOG_E("Filesystem init failed!\r\n");
    }
    if (access_point_initialize() != CERR_OK) {
        LOG_E("AP init failed!\r\n");
    }

    //usb_initialize();
    battery_initialize();

    uint32_t idle_ms = 0;

    while (true) {
        bool on_battery = battery_on_battery_power();
        bool charging   = !on_battery && !battery_is_fully_charged();
        bool connected  = access_point_connection_count > 0;

        if (!on_battery || connected) {
            idle_ms = 0;
        } else {
            idle_ms += LED_FRAME_TIME;
            if (idle_ms >= SLEEP_TIMEOUT_MS) {
                enter_hibernate();
            }
        }

        if (connected) {
            led_set_animation(&LED_ANIM_CONNECTED);
        } else {
            if (charging) {
                led_set_animation(&LED_ANIM_CHARGING);
            } else {
                led_set_animation(&LED_ANIM_IDLE);
            }
        }

        led_animation_update();
        vTaskDelay(LED_FRAME_TIME / portTICK_PERIOD_MS);
    }

    vTaskDelete(NULL);
}

int main(void)
{
    board_init();
    led_initialize();

    /* Check wakeup reason */
    uint8_t io_bits = 0, io_edge_bits = 0;
    bl_lp_get_hbn_wakeup_io_bits(&io_bits, &io_edge_bits);
    if (io_bits & (1 << 1)) {
        LOG_I("Woke from HBN via GPIO17 button\r\n");
    } else {
        LOG_I("Cold boot\r\n");
    }

    xTaskCreate(app_task, "app", 2048, NULL, 10, NULL);
    vTaskStartScheduler();

    while (1) {}
}