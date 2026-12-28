// USB keyboard for hold-to-talk: the deck presses Claude Code's voice dictation key.
//
// The ESP32-S3's USB port runs TinyUSB (ARDUINO_USB_MODE=0): one serial port
// (Serial, as before) plus a HID keyboard. Nothing is typed except the voice key.
//
// Each Claude Code surface has its own key, set per session from the hook's
// CLAUDE_CODE_ENTRYPOINT:
//   VS Code extension:  "tap cmd+d"   Cmd+D toggles dictation; tapped on press and on release
//   terminal (CLI):     "hold space"  /voice hold mode; held while the button is held
// The helper can override both (config "voice_keys").
#pragma once

#include <Arduino.h>

enum KeyUi : uint8_t { UI_CLI = 0, UI_VSCODE = 1 };

void kbBegin();
void kbLoop();                      // call every loop(): safety timeout
bool kbReady();                     // a computer has set up the USB keyboard
bool kbTalkStart(uint8_t ui);       // false if USB isn't ready
void kbTalkStop();
bool kbPressEnter();                // send the dictated message (false if USB isn't ready)
bool kbPressEsc();                  // interrupt Claude (false if USB isn't ready)
bool kbTalking();
// "tap cmd+d", "hold space", "hold ctrl+shift+k", ... Returns false if it can't parse.
bool kbSetKey(uint8_t ui, const char* spec);
// Capture mode: act as if a computer is connected, but send nothing
extern bool kbMuted;
