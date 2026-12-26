#include "usb_keys.h"

#include <Arduino.h>
#include <USB.h>
#include <USBHIDConsumerControl.h>
#include <USBHIDKeyboard.h>

static USBHIDKeyboard keyboard;
static USBHIDConsumerControl media;

void usbKeysBegin() {
  keyboard.begin();
  media.begin();
}

// HID usage of one key, or -1. Keep the names the same as KEY in studio/runtime/runtime.js.
static int usage(const char* k) {
  if (!k[1]) {
    if (k[0] >= 'a' && k[0] <= 'z') return 0x04 + k[0] - 'a';
    if (k[0] >= '1' && k[0] <= '9') return 0x1e + k[0] - '1';
    if (k[0] == '0') return 0x27;
    return -1;
  }
  static const struct { const char* name; uint8_t code; } NAMED[] = {
    {"space", 0x2c}, {"enter", 0x28}, {"esc", 0x29}, {"tab", 0x2b}, {"backspace", 0x2a}, {"delete", 0x4c}, {"up", 0x52},
    {"down", 0x51}, {"left", 0x50}, {"right", 0x4f}, {"home", 0x4a}, {"end", 0x4d}, {"pageup", 0x4b}, {"pagedown", 0x4e},
    {"minus", 0x2d}, {"equal", 0x2e}, {"comma", 0x36}, {"period", 0x37}, {"slash", 0x38}};
  for (auto& n : NAMED) if (!strcmp(n.name, k)) return n.code;
  if (k[0] == 'f') {
    int f = atoi(k + 1);
    if (f >= 1 && f <= 12) return 0x3a + f - 1;
    if (f >= 13 && f <= 24) return 0x68 + f - 13;
  }
  return -1;
}

bool usbShortcut(const char* spec) {
  char s[40];
  strlcpy(s, spec, sizeof(s));
  KeyReport r = {};
  int code = -1;
  for (char* t = strtok(s, "+"); t; t = strtok(nullptr, "+")) {
    if (code >= 0) return false;  // something after the key itself
    if (!strcmp(t, "ctrl")) r.modifiers |= 1;
    else if (!strcmp(t, "shift")) r.modifiers |= 2;
    else if (!strcmp(t, "alt")) r.modifiers |= 4;
    else if (!strcmp(t, "cmd")) r.modifiers |= 8;
    else if ((code = usage(t)) < 0) return false;
  }
  if (code < 0) return false;
  if (!USB) return true;  // known, but no computer is listening
  r.keys[0] = code;
  keyboard.sendReport(&r);
  delay(20);
  KeyReport up = {};
  keyboard.sendReport(&up);
  return true;
}

bool usbMedia(const char* name) {
  static const struct { const char* name; uint16_t code; } NAMED[] = {
    {"playpause", 0xcd}, {"next", 0xb5}, {"previous", 0xb6}, {"stop", 0xb7}, {"volumeup", 0xe9}, {"volumedown", 0xea}, {"mute", 0xe2}};
  for (auto& n : NAMED) {
    if (strcmp(n.name, name)) continue;
    if (USB) { media.press(n.code); delay(5); media.release(); }
    return true;
  }
  return false;
}
