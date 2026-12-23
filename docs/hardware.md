# Hardware

Both firmwares run on the same board. This page lists what they expect, so you can check a PlayDeck or wire up your own.

## Parts

| Part | Detail |
|---|---|
| Microcontroller | ESP32-S3 with 8 MB flash and no PSRAM |
| Display | 240x320 ST7789 panel over SPI, used in landscape (320x240) |
| Buttons | 4 push buttons, each between a GPIO and ground (internal pull-ups) |
| Knob | Rotary encoder with a push switch |
| USB | The ESP32-S3's native USB port, for power, flashing and serial |
| Network | 2.4 GHz WiFi |

## Pin assignments

| Signal | GPIO |
|---|---|
| Button 1, top left (Play/Pause) | 48 |
| Button 2, top right (Like) | 34 |
| Button 3, bottom left (Back / Previous) | 47 |
| Button 4, bottom right (Skip / Next) | 33 |
| Encoder A (CLK) | 26 |
| Encoder B (DT) | 21 |
| Encoder push switch | 35 |
| Display SCLK | 12 |
| Display MOSI | 11 |
| Display MISO | 13 |
| Display DC | 14 |
| Display CS | 10 |
| Display RST | 15 |
| Display backlight (PWM, 12 kHz) | 36 |

## Where the pins are defined

| Firmware | Buttons and knob | Display |
|---|---|---|
| Spotify | `firmware/spotify/src/hardware.h` | `firmware/spotify/src/LGFX_Config.hpp` |
| Claude Deck | `firmware/claude-deck/src/config.h` | `firmware/claude-deck/src/LGFX_Config.hpp` |

To use a different display or wiring, edit these files. `LGFX_Config.hpp` is a standard [LovyanGFX](https://github.com/lovyan03/LovyanGFX) configuration, so any panel that library supports can be swapped in.

## Building your own

Any ESP32-S3 board with 8 MB of flash works with the pins above. The build is configured for the `esp32-s3-devkitc-1` board definition. If your board has a different flash size, change `board_upload.flash_size` and `board_build.partitions` in the firmware's `platformio.ini`; the Spotify firmware needs an app partition larger than the 1.25 MB of the default 4 MB layout.

The Claude Deck firmware's hold-to-talk feature needs the native USB port (not a USB-to-serial bridge chip), because the deck acts as a USB keyboard.
