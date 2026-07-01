cmake_minimum_required(VERSION 3.15)


find_package(bouffalo_sdk REQUIRED HINTS $ENV{BL_SDK_BASE})

target_sources(app PRIVATE
                   app/coaster_error.c
                   app/access_point.c
                   app/config.c
                   app/filesystem.c
                   app/usb.c
                   app/usbd_rndis_lwip.c
                   app/http_server.c
                   app/error_page.c
                   app/led.c
                   app/battery.c
                   )

sdk_set_main_file(app/main.c)

project(helloworld)
