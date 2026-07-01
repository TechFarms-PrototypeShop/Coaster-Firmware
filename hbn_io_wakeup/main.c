#include "bflb_mtimer.h"
#include "board.h"
#include "log.h"
#include "bl616_glb.h"
#include "bl616_glb_gpio.h"
#include "bl616_pds.h"
#include "bl616_hbn.h"
#include "bl616_aon.h"
#include "bl616_pm.h"
#include "bl_lp.h"

bl_lp_hbn_fw_cfg_t bl_lp_hbn_fw_cfg = {
    .hbn_sleep_cnt = 0,
    .hbn_level = PM_HBN_LEVEL_0,
};

int main(void)
{
    board_init();

    /* Select internal RC32K and ensure it is powered on.
     * Without a 32.768KHz crystal the HBN clock domain has no source,
     * and the AON GPIO interrupt controller cannot latch any wakeup edge. */
    HBN_32K_Sel(HBN_32K_RC);
    HBN_Keep_On_RC32K();

    /* Confirm RC32K is actually running before proceeding */
    uint32_t hbn_glb    = BL_RD_REG(HBN_BASE, HBN_GLB);
    uint32_t rc32k_ctrl = BL_RD_REG(HBN_BASE, HBN_RC32K_CTRL0);
    uint8_t  pu_rc32k   = BL_GET_REG_BITS_VAL(hbn_glb,    HBN_PU_RC32K);
    uint8_t  rc32k_rdy  = (rc32k_ctrl >> 1) & 0x1;

    printf("HBN_GLB=0x%08x RC32K_CTRL0=0x%08x\r\n", hbn_glb, rc32k_ctrl);
    printf("PU_RC32K=%d RC32K_RDY=%d\r\n", pu_rc32k, rc32k_rdy);

    if (!pu_rc32k || !rc32k_rdy) {
        printf("ERROR: RC32K not running! Cannot enter HBN safely.\r\n");
        while (1) {}
    }

    printf("RC32K OK — configuring GPIO17 wakeup\r\n");

    static bl_lp_io_cfg_t lp_wake_io_cfg = {
        /* input enable */
        .io_0_15_ie  = BL_LP_IO_INPUT_DISABLE,
        .io_16_ie    = BL_LP_IO_INPUT_DISABLE,
        .io_17_ie    = BL_LP_IO_INPUT_ENABLE,   /* GPIO17 wakeup */
        .io_18_ie    = BL_LP_IO_INPUT_DISABLE,
        .io_19_ie    = BL_LP_IO_INPUT_DISABLE,
        .io_20_34_ie = BL_LP_IO_INPUT_DISABLE,
        /* GPIO17 is active-high (button → 3.3V).
         * SYNC_RISING_FALLING_EDGE catches the press regardless of
         * whether the sync sampler catches the exact edge. */
        .io_0_7_pds_trig_mode   = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_8_15_pds_trig_mode  = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_16_19_aon_trig_mode = BL_LP_AON_IO_TRIG_ASYNC_RISING_EDGE,
        .io_20_27_pds_trig_mode = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        .io_28_34_pds_trig_mode = BL_LP_PDS_IO_TRIG_SYNC_FALLING_EDGE,
        /* pull-down: holds GPIO17 at 0V during sleep so button press
         * produces a clean rising edge */
        .io_0_15_res = BL_LP_IO_RES_NONE,
        .io_16_res   = BL_LP_IO_RES_NONE,
        .io_17_res   = BL_LP_IO_RES_PULL_DOWN,
        .io_18_res   = BL_LP_IO_RES_NONE,
        .io_19_res   = BL_LP_IO_RES_NONE,
        .io_20_34_res = BL_LP_IO_RES_NONE,
        .io_wakeup_unmask = 0,
    };

    lp_wake_io_cfg.io_wakeup_unmask |= ((uint64_t)1 << 17); /* GPIO17 */

    bl_lp_io_wakeup_cfg((void *)&lp_wake_io_cfg);
    bl_lp_hbn_init(0, 0, 0, 0);

    printf("entering HBN — press button on GPIO17 to wake\r\n");
    bflb_mtimer_delay_ms(100);

    bl_lp_hbn_enter(&bl_lp_hbn_fw_cfg);

    while (1) {}
}