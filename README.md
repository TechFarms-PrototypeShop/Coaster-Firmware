# ILiner Demo Firmware
This repo contains the demo firmware running on the ILiner.
It outlines some the basic functions, but its up to the implementer how these functions are displayed to the user.

## User Guide
To use the demo firmware installed on the Coaster. Follow this quick device overview.

[Coaster Demo Firmware User Guide](docs/Coaster%20Demo%20Firmware%20User%20Guide.pdf)

## Building and Flashing
### Install SDK
This repo is built using  Bouffolo Labs SDK, as the board is based around the BL616.

[Bouffolo Labs SDK Github](https://github.com/bouffalolab/bouffalo_sdk)
[Bouffolo Labs SDK Environment Setup](https://bl-mcu-sdk.readthedocs.io/zh-cn/latest/get_started/get_started.html)

This SDK is best installed on Linux. Windows may be possible but is untested.

The SDK can simply be installed in your home folder as `~/bouffalo_sdk/`,
then the Makefile for the project `Makefile`, locates the SDK:
```
BL_SDK_BASE ?= ~/bouffalo_sdk/
```

The SDK uses the gcc toolchain for RISC-V. You can compile it yourself or follow the prebuilt one in the environment setup. I have used the provided prebuilt one in the Environment Setup Guide for consistency.

### Building
With the environment setup, you can build for the target using make.
In the root folder of the project, build for the target chip.
```
make CHIP=bl616 BOARD=bl616dk
```

### Connecting Flashing Cable
To flash the device your first must put it in programming mode and connect the flashing cable.
Since this is best explained with pictures, I have provided a document with pictures.

[Coaster Flashing Tool](docs/Coaster%20Flashing%20Tool.pdf)


### Flashing
With the programming tool connected you can flash the target as follows:
```
make flash CHIP=bl616 COMX=/dev/ttyUSB0 BAUDRATE=1000000
```

Here you will need to change `COMX` to be the serial port corresponding to the USB serial adapter.

The BAUDRATE defaults to `2,000,000`. I have lowered it to `1,000,000` as the default proved unreliable.

If you get a permission error, its likely because you don't have permission to that device. To give yourself permission temporarily:
```
sudo chmod +x /dev/ttyUSB0
```

## About The Firmware
The firmware runs a simple HTTP server and serves it over USB and Wifi Access Point. It mounts a FAT32 image and displays this over HTTP.

This is to provide simple demo functionality of the Coaster's multimedia capabilities.

All the code is stored in `app/`.

In here you will find the following:
```
.
├── access_point.c    - Wireless Access Point
├── access_point.h
├── battery.c         - Battery Controller
├── battery.h
├── coaster_error.c 
├── coaster_error.h
├── config.c          - Configuration
├── config.h
├── error_page.c
├── error_page.h
├── filesystem.c      - SD Card / Filesystem
├── filesystem.h
├── http_server.c     - HTTP Server
├── http_server.h
├── led.c             - LED Driver
├── led.h
├── main.c            - Code Entry Point
├── usb.c
├── usbd_rndis_lwip.c - USB RDNIS Device
├── usbd_rndis_lwip.h
└── usb.h
```

### Access Point
A wireless access point is started at boot. It has the following credentials set in `config.c`.

 * SSID: CoasterAP
 * Password: 12345678

When connected, you will be assigned an IP using a DHCP server.
Then the HTTP server is visible at `http://192.168.4.1.`

### USB RDNIS
USB RDNIS allows the Coaster to appear as a USB network adapter.
This is disabled by default as it currently interferes with the access point.
Both are still usable at the same time, but this has made it easier to debug.

First, uncomment the usb_initialize in `main.c`
```c
static void app_task(void *param)
{
    if (filesystem_initialize() != CERR_OK) {
        LOG_E("Filesystem init failed!\r\n");
    }
    if (access_point_initialize() != CERR_OK) {
        LOG_E("AP init failed!\r\n");
    }

    //usb_initialize();      <--- UNCOMMENT ME
    battery_initialize();
```

After flashing the new firmware, a new network adapter will appear when plugged in.

A DHCP server will assign you an IP address and the HTTP server will be visible at `http://192.168.7.1`

### Battery Management
The Coaster uses a `BQ24072` battery charge controller from Texas Instruments.
A simple wrapper has been made around it, and can be found in `battery.c`

### Status LED
The LED driver displays ky-framed LED animations using PWM. These animations may be adjusted in `led.c`.

### LLM Generated Code
Parts of the demo firmware have been generated using Claude.

These are here for demo purposes and should be tweaked to the implementers desire.

The biggest of these are the following:
 * http_server.c - Mostly generated, if used, should be written for better browser support and clarity.
 * usbd_rndis_lwip.c - Mix of CherryUSB example and generated. The DHCP server should be tweaked to play nicely with the access point.
# Coaster-Firmware
