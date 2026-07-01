#include "usbd_core.h"
#include "usbd_rndis.h"
#include "rndis_protocol.h"
#include "usbd_rndis_lwip.h"
#include "dhcp_server.h"

#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/tcpip.h"
#include "lwip/pbuf.h"
#include "netif/ethernet.h"

#include "FreeRTOS.h"
#include "task.h"

#define DBG_TAG "RNDIS_LWIP"
#include "log.h"

/* ------------------------------------------------------------------ */
/* RX buffer — owned by us, passed to CherryUSB via start_read        */
/* The ethernet frame payload sits at                                  */
/* rndis_rx_buf + sizeof(rndis_data_packet_t) after rndis_bulk_out    */
/* strips the RNDIS header.                                            */
/* ------------------------------------------------------------------ */
static USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t
    rndis_rx_buf[USB_ALIGN_UP(CONFIG_USBDEV_RNDIS_ETH_MAX_FRAME_SIZE,
                              CONFIG_USB_ALIGN_SIZE)];

static uint8_t rndis_mac[6] = {0x18, 0xB9, 0x05, 0x12, 0x34, 0x56};

/* Heap-allocated so its address is far from WiFi BSS/DMA regions     */
static struct netif       *rndis_netif       = NULL;
static TaskHandle_t        rndis_task_handle = NULL;

/* Set true only after netif_add + netif_set_up have completed.       */
static volatile bool       rndis_lwip_ready  = false;

/* Reentrancy guard — set in recv_done, cleared in task after done    */
static volatile bool       recv_in_progress  = false;

/* Length of the pending RX packet, set by recv_done, read by task    */
static volatile uint32_t   pending_rx_len    = 0;

/* Task notification bit definitions */
#define RNDIS_NOTIFY_CONFIGURED (1 << 0)
#define RNDIS_NOTIFY_RESET      (1 << 1)
#define RNDIS_NOTIFY_RX         (1 << 2)

/* ------------------------------------------------------------------ */
/* Helper — re-arm the USB OUT endpoint and log any failure           */
/* ------------------------------------------------------------------ */
static void rndis_rearm_read(void)
{
    int ret = usbd_rndis_start_read(rndis_rx_buf, sizeof(rndis_rx_buf));
    if (ret != 0) {
        LOG_E("start_read failed: %d\r\n", ret);
    }
}

/* ------------------------------------------------------------------ */
/* lwIP netif callbacks                                                 */
/* ------------------------------------------------------------------ */

static err_t rndis_netif_output(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    int ret = usbd_rndis_eth_tx(p);
    if (ret != 0) {
        LOG_W("TX failed: %d\r\n", ret);
        return ERR_BUF;
    }
    return ERR_OK;
}

static err_t rndis_netif_init(struct netif *netif)
{
    netif->name[0]    = 'r';
    netif->name[1]    = 'n';
    netif->linkoutput = rndis_netif_output;
    netif->output     = etharp_output;
    netif->mtu        = 1500;
    netif->flags      = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
    netif->hwaddr_len = ETH_HWADDR_LEN;
    memcpy(netif->hwaddr, rndis_mac, 6);
    LOG_I("netif initialized\r\n");
    return ERR_OK;
}

/* ------------------------------------------------------------------ */
/* CherryUSB weak override — recv_done                                 */
/* Runs in USB interrupt/task context with limited stack.              */
/* Does the minimum: records length, notifies the management task.    */
/* All heavy work (pbuf_alloc, memcpy, netif->input) happens in the   */
/* management task where the stack is large enough.                   */
/* ------------------------------------------------------------------ */
void usbd_rndis_data_recv_done(uint32_t len)
{
    if (!rndis_lwip_ready || rndis_netif == NULL) {
        LOG_W("recv_done: lwIP not ready, re-arming\r\n");
        rndis_rearm_read();
        return;
    }

    if (recv_in_progress) {
        /* In-progress call will re-arm when done — don't double-arm  */
        LOG_W("recv_done: reentrant call len=%lu, dropping\r\n", len);
        return;
    }

    if (len == 0) {
        LOG_W("recv_done: zero length, re-arming\r\n");
        rndis_rearm_read();
        return;
    }

    recv_in_progress = true;
    pending_rx_len   = len;

    /* Notify management task to do the heavy lifting                  */
    BaseType_t woken = pdFALSE;
    if (xPortIsInsideInterrupt()) {
        xTaskNotifyFromISR(rndis_task_handle, RNDIS_NOTIFY_RX,
                           eSetBits, &woken);
        portYIELD_FROM_ISR(woken);
    } else {
        xTaskNotify(rndis_task_handle, RNDIS_NOTIFY_RX, eSetBits);
    }
}

/* ------------------------------------------------------------------ */
/* CherryUSB weak override — send_done                                 */
/* ------------------------------------------------------------------ */
void usbd_rndis_data_send_done(uint32_t len)
{
    //LOG_I("send done, len=%lu\r\n", len);
}

/* ------------------------------------------------------------------ */
/* USB event handler — posts notifications only, no lwIP calls        */
/* ------------------------------------------------------------------ */
static void usbd_event_handler(uint8_t busid, uint8_t event)
{
    (void)busid;
    if (rndis_task_handle == NULL) return;

    BaseType_t woken = pdFALSE;
    switch (event) {
        case USBD_EVENT_CONFIGURED:
            LOG_I("USB configured\r\n");
            xTaskNotifyFromISR(rndis_task_handle,
                               RNDIS_NOTIFY_CONFIGURED, eSetBits, &woken);
            break;
        case USBD_EVENT_RESET:
            LOG_W("USB reset\r\n");
            xTaskNotifyFromISR(rndis_task_handle,
                               RNDIS_NOTIFY_RESET, eSetBits, &woken);
            break;
        case USBD_EVENT_DISCONNECTED:
            LOG_W("USB disconnected\r\n");
            xTaskNotifyFromISR(rndis_task_handle,
                               RNDIS_NOTIFY_RESET, eSetBits, &woken);
            break;
        case USBD_EVENT_CONNECTED:
            LOG_I("USB connected\r\n");
            break;
        case USBD_EVENT_SUSPEND:
            LOG_W("USB suspended\r\n");
            break;
        case USBD_EVENT_RESUME:
            LOG_I("USB resumed\r\n");
            break;
        default:
            break;
    }
    portYIELD_FROM_ISR(woken);
}

/* ------------------------------------------------------------------ */
/* Management task — all lwIP and heavy work runs here                 */
/* ------------------------------------------------------------------ */
static void rndis_task(void *param)
{
    (void)param;
    LOG_I("management task started\r\n");

    while (1) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, 0xFFFFFFFF, &bits, portMAX_DELAY);

        /* ---- Link down ---- */
        if (bits & RNDIS_NOTIFY_RESET) {
            LOG_W("link down\r\n");
            recv_in_progress = false;
            netif_set_link_down(rndis_netif);
        }

        /* ---- Link up ---- */
        if (bits & RNDIS_NOTIFY_CONFIGURED) {
            LOG_I("link up, notifying host\r\n");
            recv_in_progress = false;
            netif_set_link_up(rndis_netif);
            /* Safe here — normal task context, not ISR/timer         */
            usbd_rndis_set_connect(true);
            LOG_I("priming first read\r\n");
            rndis_rearm_read();
        }

        /* ---- RX packet ---- */
        if (bits & RNDIS_NOTIFY_RX) {
            uint32_t len = pending_rx_len;

            if (rndis_netif == NULL || rndis_netif->input == NULL) {
                LOG_E("RX: netif invalid, dropping\r\n");
                recv_in_progress = false;
                rndis_rearm_read();
                continue;
            }

            struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_RAM);
            if (p == NULL) {
                LOG_E("RX: pbuf_alloc failed (len=%lu), dropping\r\n", len);
                recv_in_progress = false;
                rndis_rearm_read();
                continue;
            }

            if (p->payload == NULL) {
                LOG_E("RX: pbuf payload NULL, dropping\r\n");
                pbuf_free(p);
                recv_in_progress = false;
                rndis_rearm_read();
                continue;
            }

            memcpy(p->payload,
                   rndis_rx_buf + sizeof(rndis_data_packet_t),
                   len);
            p->len     = len;
            p->tot_len = len;

            //LOG_I("RX packet len=%lu\r\n", len);

            /* Re-arm BEFORE input so the USB endpoint isn't stalled
               while lwIP processes this packet                        */
            recv_in_progress = false;
            rndis_rearm_read();

            if (rndis_netif->input(p, rndis_netif) != ERR_OK) {
                LOG_E("RX: netif input failed, dropping\r\n");
                pbuf_free(p);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Descriptor setup                                                     */
/* ------------------------------------------------------------------ */

#define CDC_RNDIS_IN_EP  0x81
#define CDC_RNDIS_OUT_EP 0x02
#define CDC_RNDIS_INT_EP 0x83
#define USBD_VID         0xFFFF
#define USBD_PID         0xFFFF
#define USBD_MAX_POWER   100
#define USB_CONFIG_SIZE  (9 + CDC_RNDIS_DESCRIPTOR_LEN)

#ifdef CONFIG_USB_HS
#define CDC_MAX_MPS 512
#else
#define CDC_MAX_MPS 64
#endif

static const uint8_t device_descriptor[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_0, 0xEF, 0x02, 0x01,
                               USBD_VID, USBD_PID, 0x0100, 0x01)
};
static const uint8_t config_descriptor[] = {
    USB_CONFIG_DESCRIPTOR_INIT(USB_CONFIG_SIZE, 0x02, 0x01,
                               USB_CONFIG_BUS_POWERED, USBD_MAX_POWER),
    CDC_RNDIS_DESCRIPTOR_INIT(0x00, CDC_RNDIS_INT_EP,
                              CDC_RNDIS_OUT_EP, CDC_RNDIS_IN_EP,
                              CDC_MAX_MPS, 0x02)
};
static const uint8_t device_quality_descriptor[] = {
    0x0a, USB_DESCRIPTOR_TYPE_DEVICE_QUALIFIER,
    0x00, 0x02, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00,
};
static const char *string_descriptors[] = {
    (const char[]){ 0x09, 0x04 },
    "CherryUSB",
    "RNDIS_LWIP",
    "2022123456",
};

static const uint8_t *device_descriptor_callback(uint8_t speed)
    { (void)speed; return device_descriptor; }
static const uint8_t *config_descriptor_callback(uint8_t speed)
    { (void)speed; return config_descriptor; }
static const uint8_t *device_quality_descriptor_callback(uint8_t speed)
    { (void)speed; return device_quality_descriptor; }
static const char *string_descriptor_callback(uint8_t speed, uint8_t index)
{
    (void)speed;
    if (index > 3) return NULL;
    return string_descriptors[index];
}

static const struct usb_descriptor rndis_lwip_descriptor = {
    .device_descriptor_callback         = device_descriptor_callback,
    .config_descriptor_callback         = config_descriptor_callback,
    .device_quality_descriptor_callback = device_quality_descriptor_callback,
    .string_descriptor_callback         = string_descriptor_callback,
};

static struct usbd_interface intf0;
static struct usbd_interface intf1;

/* ------------------------------------------------------------------ */
/* Public init                                                          */
/* Call after tcpip_init(NULL, NULL) in main. Do not call tcpip_init  */
/* again here. WiFi netif remains the default route.                  */
/* ------------------------------------------------------------------ */
void usbd_rndis_lwip_init(void)
{
    LOG_I("Initializing RNDIS+lwIP\r\n");

    rndis_netif = pvPortMalloc(sizeof(struct netif));
    if (rndis_netif == NULL) {
        LOG_E("Failed to allocate rndis_netif\r\n");
        return;
    }
    memset(rndis_netif, 0, sizeof(struct netif));
    LOG_I("rndis_netif allocated at %p\r\n", rndis_netif);

    /* Create management task BEFORE usbd_initialize so the handle is
       valid when the first USB event fires                            */
    if (xTaskCreate(rndis_task, "rndis_mgmt", 4096, NULL, 14,
                    &rndis_task_handle) != pdPASS) {
        LOG_E("Failed to create management task\r\n");
        return;
    }

    /* USB init */
    usbd_desc_register(0, &rndis_lwip_descriptor);
    usbd_add_interface(0, usbd_rndis_init_intf(&intf0, CDC_RNDIS_OUT_EP,
                       CDC_RNDIS_IN_EP, CDC_RNDIS_INT_EP, rndis_mac));
    usbd_add_interface(0, usbd_rndis_init_intf(&intf1, CDC_RNDIS_OUT_EP,
                       CDC_RNDIS_IN_EP, CDC_RNDIS_INT_EP, rndis_mac));
    usbd_initialize(0, 0, usbd_event_handler);
    LOG_I("USB stack initialized\r\n");

    /* Add RNDIS netif — NOT set as default, WiFi remains default     */
    ip4_addr_t ipaddr, netmask, gw;
    IP4_ADDR(&ipaddr,  192, 168, 7, 1);
    IP4_ADDR(&netmask, 255, 255, 255, 0);
    IP4_ADDR(&gw,      0,   0,   0, 0);

    struct netif *added = netif_add(rndis_netif, &ipaddr, &netmask, &gw,
                                    NULL, rndis_netif_init, tcpip_input);
    if (added == NULL) {
        LOG_E("netif_add failed\r\n");
        return;
    }
    netif_set_up(rndis_netif);
    LOG_I("netif up: 192.168.7.1/24, addr=%p, input_fn=%p, flags=0x%02x\r\n",
          rndis_netif, rndis_netif->input, rndis_netif->flags);

    /* Start DHCP server — pool of exactly one address so the host
       always receives 192.168.7.2 regardless of MAC address changes  */
    dhcpd_start(rndis_netif, 2, 2);
    LOG_I("DHCP server started: will assign 192.168.7.2\r\n");

    /* lwIP fully ready — recv_done may now notify the task           */
    rndis_lwip_ready = true;

    LOG_I("Ready — connect USB and browse http://192.168.7.1\r\n");
}