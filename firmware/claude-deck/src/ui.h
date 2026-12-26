// Screens + input routing
#pragma once

#include "input.h"

void uiBegin();                       // init display; call first in setup()
void uiLoop();                        // redraw when needed, manage backlight
void uiHandleInput(const InputEvent& e);
// A computer said hello (/playdeck:ping): greet it for a few seconds. False if the screen is busy.
bool uiShowPing(const char* from);
// Debug commands (USB serial, or signed POST /api/debug): returns a one-line result.
const char* uiDebugCommand(const char* line);
// Render the current screen band by band into `sink` (raw big-endian RGB565, 320x240).
void uiScreenshot(void (*sink)(const uint8_t* data, size_t len));
