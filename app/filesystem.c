#include "filesystem.h"
#include "board.h"

#include "fatfs_diskio_register.h"
#include "ff.h"

#include "log.h"

#define DBG_TAG "FS"

static MKFS_PARM fs_para = {
    .fmt = FM_EXFAT,     /* Format option (FM_FAT, FM_FAT32, FM_EXFAT and FM_SFD) */
    .n_fat = 0,          /* Number of FATs */
    .align = 0,          /* Data area alignment (sector) */
    .n_root = 0,         /* Number of root directory entries */
    .au_size = 512 * 32, /* Cluster size (byte) */
};

FATFS fs;

__attribute((aligned(64))) static uint32_t workbuf[FF_MAX_SS * 4];

cerr_t filesystem_initialize() {
    FRESULT ret;
    board_sdh_gpio_init();
    fatfs_sdh_driver_register();

    ret = f_mount(&fs, "/sd", 1);

    if (ret == FR_NO_FILESYSTEM) {
        LOG_W("No filesystem yet, try to be formatted...\r\n");

        ret = f_mkfs("/sd", &fs_para, workbuf, sizeof(workbuf));
        if (ret != FR_OK) {
            LOG_E("fail to make filesystem %d\r\n", ret);
            return CERR_FORMAT_FAILED;
        }

        LOG_W("The formatting was successful. Try mount again\r\n");

        ret = f_mount(&fs, "/sd", 1);
    }

    if (ret == FR_OK) {
        LOG_D("Succeed to mount filesystem\r\n");
        LOG_I("FileSystem type: %s\r\n", fs.fs_type == 1 ? "FAT12" :
                                         fs.fs_type == 2 ? "FAT16" :
                                         fs.fs_type == 3 ? "FAT32" :
                                         fs.fs_type == 4 ? "exFAT" :
                                                           "unknown");
        LOG_I("   Volume  size: %d MByte\r\n", (uint32_t)((uint64_t)(fs.n_fatent - 2) * fs.csize * 512 / 1024 / 1024));
        LOG_I("   Cluster size: %d-sectors (%d-Byte)\r\n", fs.csize, fs.csize * 512);

    } else {
        LOG_E("fail to mount filesystem,error= %d\r\n", ret);
        LOG_E("SD card might fail to initialise.\r\n");
        return CERR_MOUNT_FAILED;
    }

    return 0;
}