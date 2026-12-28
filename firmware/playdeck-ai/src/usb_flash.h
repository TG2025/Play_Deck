// Restart into the bootloader when a flashing tool asks for it (no BOOT button needed)
#pragma once

#include <Arduino.h>

void usbFlashLoop();  // call every loop()
