// USB keyboard for talking and stopping: the deck presses the assistant's own keys.
//
// The ESP32-S3's USB port runs TinyUSB (ARDUINO_USB_MODE=0): one serial port
// (Serial, as before) plus a HID keyboard. Nothing is typed except those keys.
//
// Every assistant has its own keys (Agent in deck_state.h), and different ones in a terminal
// and in an editor or desktop app. Claude Code's voice dictation, for example:
//   VS Code extension:  "tap cmd+d"   Cmd+D toggles dictation; tapped on press and on release
//   terminal (CLI):     "hold space"  /voice hold mode; held while the button is held
// The helper can override them.
#pragma once

#include <Arduino.h>

enum KeyUi : uint8_t { UI_CLI = 0, UI_VSCODE = 1 };  // UI_VSCODE: any editor or desktop app

struct KeySpec {
  bool hold;      // true: held while talking; false: tapped at start and at stop
  uint8_t mods;
  uint8_t code;   // HID usage id; 0 = there is no such key
  uint8_t times;  // taps in a row
};

void kbBegin();
void kbLoop();                      // call every loop(): safety timeout
bool kbReady();                     // a computer has set up the USB keyboard
bool kbTalkStart(const KeySpec& key);  // false if USB isn't ready
void kbTalkStop();
bool kbPressEnter();                // send the dictated message (false if USB isn't ready)
bool kbPress(const KeySpec& key);   // false if USB isn't ready or there is no key
bool kbTalking();
// "tap cmd+d", "hold space", "tap esc x2", "" for no key. False (and unchanged) if it can't parse.
bool kbParseKey(const char* spec, KeySpec& key);
// Capture mode: act as if a computer is connected, but send nothing
extern bool kbMuted;
