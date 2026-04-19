# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

ESP-IDF v5.5.1 firmware for XIAO ESP32S3 Sense board. Periodically captures JPEG photos (OV2640 camera), saves to SD card with timestamp filenames, and uploads to a Jetson Nano server over Wi-Fi in the evening. Includes light sleep power management and battery monitoring.

## Build & Flash

```bash
# First-time setup (or after changing sdkconfig.defaults / partitions.csv)
source /Users/xdong/esp-idf/v5.5.1/esp-idf/export.sh
idf.py set-target esp32s3

# Build
idf.py build

# Flash and monitor (port may vary)
idf.py -p /dev/tty.usbmodem* flash monitor

# Clean rebuild (needed after adding/removing source files or changing CMakeLists)
rm -rf build && idf.py set-target esp32s3 && idf.py build
```

## Architecture

The system runs a single FreeRTOS task (`photo_task`) that follows a time-based state machine:

```
Boot → NVS → SD card → Battery ADC → Wi-Fi STA → Sync time from Jetson → Wi-Fi off → Camera init
  → photo_task loop:
      Daytime (7:00-19:00):  capture → save to SD → light sleep 10 min
      Evening (19:00):       Wi-Fi on → upload all photos to Jetson → Wi-Fi off
      Night (19:00-7:00):    light sleep until 7:00
```

**Key modules:**
- `camera.c` — OV2640 init with XIAO Sense DVP pins, JPEG capture/return. Pin definitions are hardcoded (not configurable via menuconfig).
- `sdcard.c` — SPI-mode SD card (MISO=8, MOSI=9, SCK=7, CS=21). Files saved as `YYYYMMDD_HHMMSS.jpg` under `/sd/photos/`.
- `network.c` — Wi-Fi STA (connects to home router for Jetson access) and AP (gallery debug server at 192.168.4.1). Time sync via `GET /api/time`, photo upload via `POST /api/upload` with raw JPEG body and query params. Uploads stream from SD card in 1KB chunks to avoid RAM pressure.
- `battery.c` — ADC on GPIO1 with external voltage divider (not wired on stock XIAO board). Non-fatal if absent.

**Companion project:** `/Users/xdong/Desktop/EdgeAI_Project/jetson_server/` — Flask server that receives photos and logs battery data.

## Hardware Configuration

PSRAM (8MB octal) is mandatory — camera frame buffers are allocated there. The `components/esp32-camera/` is a local copy of Espressif's esp32-camera driver with CMakeLists.txt updated from legacy `register_component()` to `idf_component_register()` for IDF 5.5.1 compatibility.

## Wi-Fi / Jetson Configuration

Edit `main/network.h` to set your home Wi-Fi credentials and Jetson's LAN IP:
```c
#define JETSON_WIFI_SSID    "YOUR_WIFI_SSID"
#define JETSON_WIFI_PASS    "YOUR_WIFI_PASS"
#define JETSON_IP           "192.168.0.10"
```

## Known Constraints

- OV2640 at UXGA (1600x1200) causes `NO-EOI` errors on this board; SXGA (1280x1024) with 10MHz XCLK is the stable maximum.
- The XIAO ESP32S3 Sense has no built-in battery ADC pin; battery monitoring requires soldering an external voltage divider to GPIO1.
- `esp32-camera` component uses the legacy DVP camera driver (`esp_camera.h`), not the newer `esp_video` V4L2 framework.
