#include "access_point.h"

#include "FreeRTOS.h"
#include "portmacro.h"
#include "task.h"
#include "log.h"

#include "rfparam_adapter.h"
#include "netifd_nano.h"
#include "async_event.h"
#include "wifi_mgmr.h"

#include "config.h"
#include "http_server.h"

#include "led.h"

#define DBG_TAG "AP"

static TaskHandle_t ap_start_task_handle = NULL;

int access_point_connection_count = 0;

void wifi_event_handler(async_input_event_t ev, void *priv)
{
    uint32_t code = ev->code;

    switch (code) {
        case CODE_WIFI_ON_INIT_DONE: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_INIT_DONE\r\n", __func__);
            wifi_mgmr_task_start();
        } break;
        case CODE_WIFI_ON_MGMR_DONE: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_MGMR_DONE\r\n", __func__);

            xTaskNotifyGive(ap_start_task_handle);
        } break;
        case CODE_WIFI_ON_SCAN_DONE: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_SCAN_DONE\r\n", __func__);
            wifi_mgmr_sta_scanlist();
        } break;
        case CODE_WIFI_ON_CONNECTED: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_CONNECTED\r\n", __func__);
            void mm_sec_keydump();
            mm_sec_keydump();
        } break;
        case CODE_WIFI_ON_GOT_IP: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_GOT_IP\r\n", __func__);
            LOG_I("[SYS] Memory left is %d Bytes\r\n", kfree_size(0));
        } break;
        case CODE_WIFI_ON_DISCONNECT: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_DISCONNECT\r\n", __func__);
        } break;
        case CODE_WIFI_ON_AP_STARTED: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_AP_STARTED\r\n", __func__);
            http_server_start();
        } break;
        case CODE_WIFI_ON_AP_STOPPED: {
            LOG_I("[APP] [EVT] %s, CODE_WIFI_ON_AP_STOPPED\r\n", __func__);
        } break;
        case CODE_WIFI_ON_AP_STA_ADD: {
            LOG_I("[APP] [EVT] [AP] [ADD] %lld\r\n", xTaskGetTickCount());
            access_point_connection_count++;
            //led_set_animation(&LED_ANIM_CONNECTED);
        } break;
        case CODE_WIFI_ON_AP_STA_DEL: {
            LOG_I("[APP] [EVT] [AP] [DEL] %lld\r\n", xTaskGetTickCount());
            access_point_connection_count--;
        } break;
        default: {
            LOG_I("[APP] [EVT] Unknown code %u \r\n", code);
        }
    }
}

void access_point_task(void *vparam) {
    async_register_event_filter(EV_WIFI, wifi_event_handler, NULL);
    wifi_task_create();
    fhost_init();

    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

    // Now wait to call ap start
    static wifi_mgmr_ap_params_t ap_params = {
        .ssid        = AP_SSID,
        .key         = AP_PASSWORD,
        .akm         = "WPA2",
        .channel     = 6,
        .use_dhcpd   = true,
        .use_ipcfg   = true,              // tell the driver to use our IP settings below
        .ap_ipaddr   = 0x0104A8C0,        // 192.168.4.1  (little-endian)
        .ap_mask     = 0x00FFFFFF,        // 255.255.255.0
        .start       = 2,                 // DHCP pool starts at 192.168.4.2
        .limit       = 10,                // hand out up to 10 addresses
        .hidden_ssid = false,
        .isolation   = false,
        .bcn_mode    = 2,
    };

    wifi_mgmr_ap_start(&ap_params);

    vTaskDelete(NULL);
}

cerr_t access_point_initialize() {
    access_point_connection_count = 0;
    // First lets get the phy going
    if(rfparam_init(0, NULL, 0)) {
        LOG_I("Failed to initialize RF PHY!" ENDL);
        return CERR_RFPARAM;
    }

    // Start network interface
    netifd_nano_init();
    tcpip_init(NULL, NULL);

    // This is simply just a stub task to start the main wifi task from inside of the FreeRTOS schedular
    if(xTaskCreate(access_point_task, "wifi_init", 1024, NULL, 10, &ap_start_task_handle) == NULL) {
        return CERR_MEMORY;
    }
    return CERR_OK;
}