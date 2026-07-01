#include "usb.h"

#include "board.h"
#include "usbd_rndis_lwip.h"

cerr_t usb_initialize() {
    usbd_rndis_lwip_init();
}
